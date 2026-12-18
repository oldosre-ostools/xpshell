#include "theme.h"
#include <algorithm>
#include <cstdio>

// Platform file helpers (no <filesystem>: MinGW's is unreliable with UTF-8 names).
std::vector<std::string> platListDir(const std::string& dir);   // entry names, no "." or ".."
bool platWriteFile(const std::string& path, const std::string& data);

namespace XpTheme {

static bool HasThemeParts(const std::string& d)
{
    for (const char* f : { "/gtk-3.0/gtk.css", "/gtk-3.20/gtk.css", "/gtk-3.24/gtk.css", "/gtk-2.0/gtkrc",
                           "/metacity-1/metacity-theme-3.xml", "/metacity-1/metacity-theme-2.xml",
                           "/metacity-1/metacity-theme-1.xml", "/openbox-3/themerc" })
        if (platIsFile(d + f)) return true;
    return platIsDir(d + "/xfwm4");   // xfwm4 themerc is optional
}

static bool IsMsstyles(const std::string& p)
{
    return p.size() > 9 && lower(p.substr(p.size() - 9)) == ".msstyles";
}

// The visual style a folder holds: aero.msstyles first (FauxDWM's choice), else the first one.
static std::string StyleInDir(const std::string& d)
{
    if (platIsFile(d + "/aero.msstyles")) return d + "/aero.msstyles";
    auto v = Mss::StylesIn(d);
    return v.empty() ? "" : d + "/" + v[0];
}

// "Default (blue)" -> "Blue"
static std::string SchemeLabel(std::string s)
{
    std::string l = lower(s);
    if (l.compare(0, 9, "default (") == 0 && s.back() == ')') s = s.substr(9, s.size() - 10);
    if (!s.empty()) s[0] = (char)toupper((unsigned char)s[0]);
    return s;
}

std::vector<Entry> Available()
{
    std::vector<Entry> v{ Entry{ "Luna", "" } };
    for (const Rb::Theme* t : Rb::Themes()) v.push_back(Entry{ t->name, std::string("retrobar:") + t->name });
    auto add = [&](const std::string& name, const std::string& dir) {
        bool dup = std::any_of(v.begin(), v.end(), [&](const Entry& e) { return lower(e.name) == lower(name); });
        if (!dup) v.push_back(Entry{ name, dir });
    };
    for (const std::string& root : platThemeDirs()) {
        for (const std::string& n : platListDir(root)) {
            std::string d = root + "/" + n;
            if (!platIsDir(d)) continue;
            std::vector<std::string> files = Mss::StylesIn(d);
            if (!files.empty()) {
                // Each style in the folder is a theme; a folder holding just one is named after
                // the folder. An XP style is one theme per colour scheme ("luna (Blue)"...).
                std::stable_sort(files.begin(), files.end(), [](const std::string& a, const std::string& b) {
                    return lower(a) == "aero.msstyles" && lower(b) != "aero.msstyles"; });
                for (const std::string& f : files) {
                    std::string path = d + "/" + f;
                    std::string base = files.size() > 1 ? f.substr(0, f.size() - 9) : n;
                    auto schemes = Mss::Style::Schemes(path);
                    if (schemes.empty()) add(base, files.size() > 1 ? path : d);
                    for (auto& sc : schemes) {
                        std::string label = SchemeLabel(sc.second);
                        add(lower(label) == lower(base) ? base : base + " (" + label + ")", path + "#" + sc.first);
                    }
                }
                continue;
            }
            if (HasThemeParts(d)) add(n, d);
        }
    }
    std::sort(v.begin() + 1, v.end(), [](const Entry& a, const Entry& b) { return lower(a.name) < lower(b.name); });
    return v;
}

static std::string FindGtk3Css(const std::string& dir)
{
    // GTK 3 picks the newest gtk-3.N folder that is not newer than itself; 3.24 is current.
    for (const char* v : { "/gtk-3.24/gtk.css", "/gtk-3.22/gtk.css", "/gtk-3.20/gtk.css", "/gtk-3.0/gtk.css" })
        if (platIsFile(dir + v)) return dir + v;
    return "";
}

static bool LooksBeveled(const Theme& t)
{
    // Classic themes draw raised/sunken 3D edges; modern ones are flat. GTK3 CSS says so with
    // outset/inset borders, GTK2 with the Redmond engine; the name is a last hint.
    std::string css;
    if (!t.gtk3Css.empty() && platReadFile(t.gtk3Css, css)) {
        std::string l = lower(css);
        if (l.find("outset") != std::string::npos || l.find("inset") != std::string::npos) return true;
    }
    std::string rc;
    if (platReadFile(t.dir + "/gtk-2.0/gtkrc", rc) && lower(rc).find("redmond") != std::string::npos) return true;
    std::string n = lower(t.name);
    for (const char* k : { "chicago", "redmond", "95", "98", "classic", "win2k", "raleigh" })
        if (n.find(k) != std::string::npos) return true;
    return false;
}

// Colours for the parts of xpshell that ask the palette rather than the style.
static void PaletteFromStyle(const Mss::Style& st, GtkPalette& p)
{
    p.found = true;
    if (st.gen == Mss::Gen::XP) {
        p.bg = st.Sys("Btnface", RGBA{ 236, 233, 216, 255 });
        p.fg = st.Sys("BtnText", RGBA{ 0, 0, 0, 255 });
        p.base = st.Sys("Window", RGBA{ 255, 255, 255, 255 });
        p.text = st.Sys("WindowText", RGBA{ 0, 0, 0, 255 });
        p.sel = st.Sys("Highlight", RGBA{ 49, 106, 197, 255 });
        p.selfg = st.Sys("HilightText", RGBA{ 255, 255, 255, 255 });
        p.named["tooltip_bg_color"] = st.Sys("InfoBk", RGBA{ 255, 255, 225, 255 });
        p.named["tooltip_fg_color"] = st.Sys("InfoText", RGBA{ 0, 0, 0, 255 });
        p.named["menu_bg_color"] = st.Sys("Menu", RGBA{ 255, 255, 255, 255 });
    } else {
        p.bg = RGBA{ 240, 240, 240, 255 };
        p.fg = RGBA{ 0, 0, 0, 255 };
        p.base = RGBA{ 255, 255, 255, 255 };
        p.text = RGBA{ 0, 0, 0, 255 };
        p.sel = st.gen == Mss::Gen::Ten ? RGBA{ 0, 120, 215, 255 } : RGBA{ 51, 153, 255, 255 };
        p.selfg = RGBA{ 255, 255, 255, 255 };
    }
}

static bool LoadStyle(const std::string& spec, const std::string& dir, const std::string& file, const std::string& scheme,
                      Theme& out, std::string& err)
{
    auto st = std::make_shared<Mss::Style>();
    if (!st->Open(file, scheme, err)) { out = Theme(); return false; }
    std::string engErr;
    out.frame = loadThemeEngine(file, "msstyles", engErr);   // FauxDWM's glass frame (Vista and later only)
    if (out.frame) out.frameKind = out.frame->kind();
    out.dir = dir;
    std::string folder = baseName(dirName(file));
    out.name = folder.empty() ? baseName(file) : folder;
    if (st->gen == Mss::Gen::XP) {
        for (auto& sc : Mss::Style::Schemes(file))
            if (lower(sc.first) == lower(st->scheme)) out.name += " (" + SchemeLabel(sc.second) + ")";
    }
    // Keep the name the user picked when it differs only in case or is a path.
    for (auto& e : Available()) if (e.dir == dir) out.name = e.name;
    (void)spec;
    PaletteFromStyle(*st, out.pal);
    out.mss = std::move(st);
    return true;
}

bool Load(const std::string& specIn, Theme& out, std::string& err)
{
    out = Theme();
    std::string spec = trim(specIn);
    if (spec.empty() || lower(spec) == "luna") return true;

    // RetroBar's taskbar styles are built in.
    {
        std::string n = lower(spec).compare(0, 9, "retrobar:") == 0 ? spec.substr(9) : spec;
        if (const Rb::Theme* t = Rb::Find(n)) {
            out.name = t->name;
            out.dir = std::string("retrobar:") + t->name;
            out.retro = t;
            GtkPalette& p = out.pal;
            p.found = true;
            bool classic = std::string(t->family) == "classic";
            p.bg = classic ? Rb::Col(t->classic[0] | 0xff000000u) : RGBA{ 236, 233, 216, 255 };
            p.fg = RGBA{ 0, 0, 0, 255 };
            p.base = RGBA{ 255, 255, 255, 255 };
            p.text = RGBA{ 0, 0, 0, 255 };
            p.sel = classic ? Rb::Col(t->classic[5] | 0xff000000u) : RGBA{ 49, 106, 197, 255 };
            p.selfg = RGBA{ 255, 255, 255, 255 };
            out.bevel = classic;
            return true;
        }
    }

    std::string dir = spec;
    std::replace(dir.begin(), dir.end(), '\\', '/');
    auto exists = [](const std::string& d) {
        size_t h = d.rfind('#');
        std::string f = h != std::string::npos && IsMsstyles(d.substr(0, h)) ? d.substr(0, h) : d;
        return platIsDir(f) || platIsFile(f);
    };
    if (!exists(dir)) {
        dir.clear();
        for (auto& e : Available())
            if (lower(e.name) == lower(spec)) dir = e.dir;
        if (dir.empty()) { err = "Theme \"" + spec + "\" was not found."; return false; }
    }
    while (!dir.empty() && dir.back() == '/') dir.pop_back();

    // A Windows visual style: a .msstyles file (with an optional "#scheme"), or a folder holding one.
    std::string mssFile, scheme;
    {
        size_t h = dir.rfind('#');
        if (h != std::string::npos && IsMsstyles(dir.substr(0, h))) { mssFile = dir.substr(0, h); scheme = dir.substr(h + 1); }
        else if (IsMsstyles(dir) && platIsFile(dir)) mssFile = dir;
        else if (platIsDir(dir)) mssFile = StyleInDir(dir);
    }
    if (!mssFile.empty()) return LoadStyle(spec, dir, mssFile, scheme, out, err);

    std::string engErr;
    out.frame = loadThemeEngine(dir, "", engErr);   // FauxDWM's loader, unchanged
    if (out.frame) out.frameKind = out.frame->kind();
    out.dir = dir;
    out.name = baseName(dir);
    out.pal.load(dir);
    out.gtk3Css = FindGtk3Css(dir);
    if (!out.frame && !out.pal.found && out.gtk3Css.empty()) {
        err = engErr.empty() ? "Nothing usable in " + dir : engErr;
        out = Theme();
        return false;
    }
    out.bevel = LooksBeveled(out);
    return true;
}

bool TitleStrip(const Theme& t, int width, int dpi, int captionH, bool active, const std::wstring& title, Image& out)
{
    if (!t.frame || width <= 0) return false;
    // The engine lays out a frame around an "inner" client box. Make one as tall as needed,
    // measure the borders, then size the client so the whole frame is exactly `width` wide.
    FrameIn in;
    in.dpi = dpi;
    in.active = active;
    in.title = title;
    in.closeEn = false;
    in.nativeTitleH = std::max(8, captionH);
    const int H = 200;
    in.inner = IRect{ 0, 0, width, H };
    in.nativeVis = in.inner;
    FrameOut fo;
    t.frame->layout(in, fo);
    int bl = in.inner.l - fo.outer.l, br = fo.outer.r - in.inner.r, top = in.inner.t - fo.outer.t;
    if (top <= 0 || width - bl - br <= 0) return false;

    in.inner = IRect{ bl, top, width - br, top + H };
    in.nativeVis = in.inner;
    fo = FrameOut();
    t.frame->layout(in, fo);
    top = in.inner.t - fo.outer.t;

    Image full;
    full.alloc(fo.outer.w(), fo.outer.h());
    Surface s = surfaceOf(full, fo.outer.l, fo.outer.t);
    t.frame->draw(s, in, fo);

    out.alloc(width, top);
    int sx = std::max(0, -fo.outer.l);   // where x = 0 of the strip sits inside `full`
    for (int y = 0; y < top; ++y)
        for (int x = 0; x < width && sx + x < full.w; ++x)
            out.px[(size_t)y * width + x] = full.px[(size_t)y * full.w + sx + x];
    return true;
}

static std::string SettingsPath() { return platConfigDir() + "/settings.ini"; }

std::string Setting(const std::string& key, const std::string& def)
{
    std::string text;
    if (!platReadFile(SettingsPath(), text)) return def;
    std::string v = iniValue(text, key);
    return v.empty() ? def : v;
}

void SetSetting(const std::string& key, const std::string& value)
{
    std::string text, out;
    platReadFile(SettingsPath(), text);
    bool done = false;
    for (std::string line : splitLines(text)) {
        if (trim(line).compare(0, key.size() + 1, key + "=") == 0) {
            if (!done) out += key + "=" + value + "\n";
            done = true;
        } else if (!trim(line).empty()) {
            out += line + "\n";
        }
    }
    if (!done) out += key + "=" + value + "\n";
    platWriteFile(SettingsPath(), out);
}

} // namespace XpTheme
