// Which wallpaper the Linux desktop shows.
//
// xpshell's own setting (Wallpaper=, WallpaperStyle=, WallpaperColor= in settings.ini) wins when
// it names a picture or "none". Left on automatic, xpshell takes the wallpaper other programs set:
// Nitrogen first, then feh's ~/.fehbg, then whichever desktop environment changed its wallpaper
// most recently (KDE Plasma, Xfce, LXQt, LXDE, MATE, Cinnamon, GNOME/Budgie). With none of
// those, it draws its own sky-and-hill picture.
#include "xp.h"
#include "../common/theme.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <dirent.h>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace {

std::string Home()
{
    const char* h = getenv("HOME");
    return h ? h : "";
}

std::string ConfigHome()
{
    const char* x = getenv("XDG_CONFIG_HOME");
    return x && *x ? x : Home() + "/.config";
}

std::string ReadAll(const std::string& path)
{
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

time_t MTime(const std::string& path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 ? st.st_mtime : 0;
}

bool IsFile(const std::string& path)
{
    struct stat st;
    return !path.empty() && stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && access(path.c_str(), R_OK) == 0;
}

std::string Trim(std::string s)
{
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::string Unquote(std::string s)
{
    s = Trim(s);
    if (s.size() >= 2 && (s[0] == '\'' || s[0] == '"') && s.back() == s[0]) s = s.substr(1, s.size() - 2);
    return s;
}

// file:///a%20b → /a b; a plain path stays as it is; "~/" is expanded.
std::string FromUri(std::string s)
{
    s = Unquote(s);
    if (s.compare(0, 7, "file://") == 0) {
        gchar* p = g_filename_from_uri(s.c_str(), nullptr, nullptr);
        if (!p) return "";
        std::string r = p;
        g_free(p);
        return r;
    }
    if (s.compare(0, 2, "~/") == 0) s = Home() + s.substr(1);
    return s;
}

// Simple "key=value" lookup in an INI file, optionally inside [section].
std::string IniGet(const std::string& text, const std::string& section, const std::string& key)
{
    std::istringstream in(text);
    std::string line, cur;
    while (std::getline(in, line)) {
        line = Trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line[0] == '[') { cur = line.substr(1, line.find(']') - 1); continue; }
        if (!section.empty() && cur != section) continue;
        size_t eq = line.find('=');
        if (eq != std::string::npos && Trim(line.substr(0, eq)) == key) return Trim(line.substr(eq + 1));
    }
    return "";
}

struct Candidate {
    Wallpaper::Spec spec;
    time_t when = 0;       // when its settings last changed (to choose between desktops)
};

// GNOME, MATE and Cinnamon's picture-options.
Wall::Mode GnomeMode(const std::string& o, bool& colorOnly)
{
    colorOnly = o == "none";
    if (o == "wallpaper") return Wall::TILE;
    if (o == "centered") return Wall::CENTER;
    if (o == "scaled") return Wall::FIT;
    if (o == "stretched") return Wall::STRETCH;
    if (o == "spanned") return Wall::SPAN;
    return Wall::FILL;   // zoom
}

// A GSettings picture, only when the user has set one (not the schema's default).
bool FromGSettings(const char* schemaId, const char* pictureKey, bool uri, const char* source, Candidate& c)
{
    GSettingsSchemaSource* src = g_settings_schema_source_get_default();
    if (!src) return false;
    GSettingsSchema* schema = g_settings_schema_source_lookup(src, schemaId, TRUE);
    if (!schema) return false;
    bool ok = g_settings_schema_has_key(schema, pictureKey) && g_settings_schema_has_key(schema, "picture-options");
    bool hasColor = g_settings_schema_has_key(schema, "primary-color");
    g_settings_schema_unref(schema);
    if (!ok) return false;
    GSettings* gs = g_settings_new(schemaId);
    std::string key = pictureKey;
    // GNOME 42+ keeps a second picture for the dark style
    if (!strcmp(schemaId, "org.gnome.desktop.background")) {
        GSettingsSchema* iface = g_settings_schema_source_lookup(src, "org.gnome.desktop.interface", TRUE);
        if (iface) {
            if (g_settings_schema_has_key(iface, "color-scheme")) {
                GSettings* is = g_settings_new("org.gnome.desktop.interface");
                gchar* cs = g_settings_get_string(is, "color-scheme");
                if (cs && !strcmp(cs, "prefer-dark")) {
                    GSettingsSchema* bg = g_settings_schema_source_lookup(src, schemaId, TRUE);
                    if (bg && g_settings_schema_has_key(bg, "picture-uri-dark")) key = "picture-uri-dark";
                    if (bg) g_settings_schema_unref(bg);
                }
                g_free(cs);
                g_object_unref(is);
            }
            g_settings_schema_unref(iface);
        }
    }
    GVariant* user = g_settings_get_user_value(gs, key.c_str());
    if (!user && key != pictureKey) user = g_settings_get_user_value(gs, pictureKey), key = pictureKey;
    gchar* opts = g_settings_get_string(gs, "picture-options");
    bool colorOnly = false;
    c.spec.mode = GnomeMode(opts ? opts : "", colorOnly);
    g_free(opts);
    if (hasColor) {
        gchar* col = g_settings_get_string(gs, "primary-color");
        if (col) c.spec.color = Wall::ParseColor(col, c.spec.color);
        g_free(col);
    }
    bool found = false;
    if (user) {
        const gchar* v = g_variant_get_string(user, nullptr);
        std::string path = uri ? FromUri(v ? v : "") : Unquote(v ? v : "");
        if (colorOnly) { c.spec.path.clear(); c.spec.colorOnly = true; found = true; }
        else if (IsFile(path)) { c.spec.path = path; found = true; }
        g_variant_unref(user);
    }
    g_object_unref(gs);
    c.spec.source = source;
    c.when = MTime(ConfigHome() + "/dconf/user");
    return found;
}

// ~/.config/nitrogen/bg-saved.cfg: one [group] per screen; "xin_-1" covers all of them.
// mode is Nitrogen's SetMode: 0 scaled, 1 tiled, 2 centered, 3 zoom, 4 auto, 5 zoom fill.
bool FromNitrogen(Candidate& c)
{
    std::string text = ReadAll(ConfigHome() + "/nitrogen/bg-saved.cfg");
    if (text.empty()) return false;
    std::vector<std::string> groups;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        line = Trim(line);
        if (!line.empty() && line[0] == '[') groups.push_back(line.substr(1, line.find(']') - 1));
    }
    std::vector<std::string> order = { "xin_-1", "xin_0" };
    if (const char* d = getenv("DISPLAY")) { order.push_back(d); order.push_back(std::string(d) + ".0"); }
    order.insert(order.end(), groups.begin(), groups.end());
    for (const std::string& g : order) {
        if (std::find(groups.begin(), groups.end(), g) == groups.end()) continue;
        std::string file = FromUri(IniGet(text, g, "file"));
        if (!IsFile(file)) continue;
        int mode = atoi(IniGet(text, g, "mode").c_str());
        c.spec.path = file;
        c.spec.color = Wall::ParseColor(IniGet(text, g, "bgcolor"), 0x000000);
        switch (mode) {
        case 0: c.spec.mode = Wall::STRETCH; break;
        case 1: c.spec.mode = Wall::TILE; break;
        case 2: c.spec.mode = Wall::CENTER; break;
        case 3: c.spec.mode = Wall::FIT; break;
        case 5: c.spec.mode = Wall::FILL; break;
        default: {
            // Nitrogen's "auto": big pictures are zoomed to fit, small ones centred
            int iw = 0, ih = 0;
            gdk_pixbuf_get_file_info(file.c_str(), &iw, &ih);
            Rect s = X::ScreenRect();
            c.spec.mode = iw * 2 >= s.w || ih * 2 >= s.h ? Wall::FIT : Wall::CENTER;
        }
        }
        c.spec.source = "Nitrogen";
        return true;
    }
    return false;
}

// ~/.fehbg: "feh --no-fehbg --bg-fill '/path/to/picture.jpg'".
bool FromFeh(Candidate& c)
{
    std::string path = Home() + "/.fehbg";
    std::string text = ReadAll(path);
    size_t p = text.find("--bg-");
    if (p == std::string::npos) return false;
    std::string mode = text.substr(p + 5, text.find_first_of(" \t\n", p) - p - 5);
    c.spec.mode = mode == "scale" ? Wall::STRETCH : mode == "center" ? Wall::CENTER : mode == "tile" ? Wall::TILE
                : mode == "max" ? Wall::FIT : Wall::FILL;
    // the first quoted argument after the mode is the picture
    size_t q = text.find_first_of("'\"", p);
    if (q == std::string::npos) return false;
    size_t e = text.find(text[q], q + 1);
    std::string file = FromUri(text.substr(q + 1, e - q - 1));
    if (!IsFile(file)) return false;
    c.spec.path = file;
    c.spec.color = 0x000000;
    c.spec.source = "feh";
    c.when = MTime(path);
    return true;
}

// Xfce: xfconf's xfce4-desktop.xml, the first monitor's workspace 0. image-style:
// 0 none, 1 centered, 2 tiled, 3 stretched, 4 scaled, 5 zoomed, 6 spanning.
bool FromXfce(Candidate& c)
{
    std::string path = ConfigHome() + "/xfce4/xfconf/xfce-perchannel-xml/xfce4-desktop.xml";
    std::string x = ReadAll(path);
    auto attr = [](const std::string& tag, const char* name) {
        std::string k = std::string(name) + "=\"";
        size_t a = tag.find(k);
        if (a == std::string::npos) return std::string();
        a += k.size();
        return tag.substr(a, tag.find('"', a) - a);
    };
    size_t p = 0;
    while ((p = x.find("<property name=\"last-image\"", p)) != std::string::npos) {
        std::string tag = x.substr(p, x.find('>', p) - p);
        std::string file = FromUri(attr(tag, "value"));
        // image-style is a sibling inside the same workspace block
        size_t blockEnd = x.find("</property>", p);
        size_t s = x.find("<property name=\"image-style\"", p > 400 ? p - 400 : 0);
        int style = 5;
        if (s != std::string::npos && s < blockEnd + 200) style = atoi(attr(x.substr(s, x.find('>', s) - s), "value").c_str());
        p += 10;
        if (style == 0) { c.spec.colorOnly = true; c.spec.path.clear(); }
        else if (!IsFile(file)) continue;
        else c.spec.path = file;
        static const Wall::Mode modes[] = { Wall::FILL, Wall::CENTER, Wall::TILE, Wall::STRETCH, Wall::FIT, Wall::FILL, Wall::SPAN };
        c.spec.mode = modes[style >= 0 && style <= 6 ? style : 5];
        c.spec.source = "Xfce";
        c.when = MTime(path);
        return true;
    }
    return false;
}

// LXDE's PCManFM: ~/.config/pcmanfm/<profile>/desktop-items-0.conf.
bool FromPcmanfm(Candidate& c)
{
    std::string base = ConfigHome() + "/pcmanfm";
    DIR* d = opendir(base.c_str());
    if (!d) return false;
    bool found = false;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        std::string path = base + "/" + e->d_name + "/desktop-items-0.conf";
        std::string text = ReadAll(path);
        if (text.empty() || MTime(path) <= c.when) continue;
        std::string mode = IniGet(text, "", "wallpaper_mode"), file = FromUri(IniGet(text, "", "wallpaper"));
        Candidate n;
        n.spec.color = Wall::ParseColor(IniGet(text, "", "desktop_bg"), 0x000000);
        if (mode == "color") n.spec.colorOnly = true;
        else if (IsFile(file)) n.spec.path = file;
        else continue;
        n.spec.mode = mode == "stretch" ? Wall::STRETCH : mode == "fit" ? Wall::FIT : mode == "center" ? Wall::CENTER
                    : mode == "tile" ? Wall::TILE : mode == "screen" ? Wall::SPAN : Wall::FILL;
        n.spec.source = "LXDE";
        n.when = MTime(path);
        c = n;
        found = true;
    }
    closedir(d);
    return found;
}

// LXQt's PCManFM-Qt: ~/.config/pcmanfm-qt/lxqt/settings.conf, [Desktop].
bool FromPcmanfmQt(Candidate& c)
{
    std::string path = ConfigHome() + "/pcmanfm-qt/lxqt/settings.conf";
    std::string text = ReadAll(path);
    if (text.empty()) return false;
    std::string mode = IniGet(text, "Desktop", "WallpaperMode"), file = FromUri(IniGet(text, "Desktop", "Wallpaper"));
    c.spec.color = Wall::ParseColor(IniGet(text, "Desktop", "BgColor"), 0x000000);
    if (mode == "none") c.spec.colorOnly = true;
    else if (IsFile(file)) c.spec.path = file;
    else return false;
    c.spec.mode = mode == "stretch" ? Wall::STRETCH : mode == "fit" ? Wall::FIT : mode == "center" ? Wall::CENTER
                : mode == "tile" ? Wall::TILE : Wall::FILL;
    c.spec.source = "LXQt";
    c.when = MTime(path);
    return true;
}

// A Plasma wallpaper package (a folder): its biggest picture in contents/images.
std::string PackagePicture(const std::string& dir)
{
    std::string imgs = dir + "/contents/images";
    DIR* d = opendir(imgs.c_str());
    if (!d) return "";
    std::string best;
    long bestPx = -1;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        int w = 0, h = 0;
        sscanf(e->d_name, "%dx%d", &w, &h);
        if ((long)w * h > bestPx) { bestPx = (long)w * h; best = imgs + "/" + e->d_name; }
    }
    closedir(d);
    return best;
}

// KDE Plasma: the desktop containment's org.kde.image Image= in plasma-org.kde.plasma.desktop-appletsrc.
// FillMode is Qt's Image.fillMode: 0 stretch, 1 fit, 2 crop (default), 3 tile, 6 pad (centre).
bool FromPlasma(Candidate& c)
{
    std::string path = ConfigHome() + "/plasma-org.kde.plasma.desktop-appletsrc";
    std::string text = ReadAll(path);
    if (text.empty()) return false;
    std::istringstream in(text);
    std::string line;
    bool inImage = false;
    std::string image;
    int fill = 2;
    while (std::getline(in, line)) {
        line = Trim(line);
        if (!line.empty() && line[0] == '[') {
            if (!image.empty()) break;
            inImage = line.size() > 33 && line.compare(line.size() - 33, 33, "[Wallpaper][org.kde.image][General]") == 0;
            continue;
        }
        if (!inImage) continue;
        if (line.compare(0, 6, "Image=") == 0) image = FromUri(line.substr(6));
        else if (line.compare(0, 9, "FillMode=") == 0) fill = atoi(line.c_str() + 9);
    }
    struct stat st;
    if (!image.empty() && stat(image.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) image = PackagePicture(image);
    if (!IsFile(image)) return false;
    c.spec.path = image;
    c.spec.mode = fill == 0 ? Wall::STRETCH : fill == 1 ? Wall::FIT : fill == 3 ? Wall::TILE : fill == 6 ? Wall::CENTER : Wall::FILL;
    c.spec.color = 0x000000;
    c.spec.source = "KDE Plasma";
    c.when = MTime(path);
    return true;
}

GFileMonitor* Monitor(const std::string& path, std::vector<GFileMonitor*>& out)
{
    GFile* f = g_file_new_for_path(path.c_str());
    GFileMonitor* m = g_file_monitor_file(f, G_FILE_MONITOR_WATCH_MOVES, nullptr, nullptr);
    g_object_unref(f);
    if (m) out.push_back(m);
    return m;
}

std::function<void()> g_onChange;
int g_debounce = 0;

void Changed(GFileMonitor*, GFile*, GFile*, GFileMonitorEvent ev, gpointer)
{
    if (ev == G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED) return;
    if (g_debounce) Timers::Cancel(g_debounce);
    g_debounce = Timers::Add(400, [] { g_debounce = 0; if (g_onChange) g_onChange(); });
}

} // namespace

namespace Wallpaper {

Spec Automatic()
{
    Candidate c;
    if (FromNitrogen(c)) return c.spec;   // Nitrogen comes first whenever it has a saved wallpaper
    Candidate best;
    bool have = false;
    auto consider = [&](bool (*f)(Candidate&)) {
        Candidate n;
        if (f(n) && (!have || n.when > best.when)) { best = n; have = true; }
    };
    consider(FromFeh);
    consider(FromPlasma);
    consider(FromXfce);
    consider(FromPcmanfmQt);
    consider(FromPcmanfm);
    consider([](Candidate& n) { return FromGSettings("org.mate.background", "picture-filename", false, "MATE", n); });
    consider([](Candidate& n) { return FromGSettings("org.cinnamon.desktop.background", "picture-uri", true, "Cinnamon", n); });
    consider([](Candidate& n) { return FromGSettings("org.gnome.desktop.background", "picture-uri", true, "GNOME", n); });
    if (have) return best.spec;
    Spec s;
    s.builtin = true;
    s.source = "xpshell";
    return s;
}

Spec Resolve()
{
    std::string w = XpTheme::Setting("Wallpaper");
    if (w.empty()) {
        // the older single-line ~/.config/xpshell/wallpaper file
        std::ifstream f(Apps::ConfigDir() + "/wallpaper");
        std::getline(f, w);
        w = Trim(w);
    }
    if (w.empty() || w == "auto") return Automatic();
    Spec s;
    s.mode = Wall::Parse(XpTheme::Setting("WallpaperStyle"), Wall::FILL);
    s.color = Wall::ParseColor(XpTheme::Setting("WallpaperColor"), s.color);
    s.source = "xpshell";
    if (w == "none") { s.colorOnly = true; return s; }
    s.path = FromUri(w);
    if (!IsFile(s.path)) return Automatic();
    return s;
}

void Watch(std::function<void()> onChange)
{
    static std::vector<GFileMonitor*> mons;
    g_onChange = std::move(onChange);
    if (!mons.empty()) return;
    std::string ch = ConfigHome();
    std::vector<std::string> files = {
        Apps::ConfigDir() + "/settings.ini", Apps::ConfigDir() + "/wallpaper",
        ch + "/nitrogen/bg-saved.cfg", Home() + "/.fehbg",
        ch + "/plasma-org.kde.plasma.desktop-appletsrc",
        ch + "/xfce4/xfconf/xfce-perchannel-xml/xfce4-desktop.xml",
        ch + "/pcmanfm-qt/lxqt/settings.conf", ch + "/dconf/user",
    };
    if (DIR* d = opendir((ch + "/pcmanfm").c_str())) {
        while (dirent* e = readdir(d))
            if (e->d_name[0] != '.') files.push_back(ch + "/pcmanfm/" + e->d_name + "/desktop-items-0.conf");
        closedir(d);
    }
    for (auto& f : files)
        if (GFileMonitor* m = Monitor(f, mons)) g_signal_connect(m, "changed", G_CALLBACK(Changed), nullptr);
}

std::string Key(const Spec& s)
{
    return s.path + "|" + std::to_string(s.mode) + "|" + std::to_string(s.color) + "|" + (s.builtin ? "b" : "") +
           (s.colorOnly ? "c" : "") + "|" + std::to_string(s.path.empty() ? 0 : (long)MTime(s.path));
}

} // namespace Wallpaper
