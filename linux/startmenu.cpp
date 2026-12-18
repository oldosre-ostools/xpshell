// The two-column XP Start panel. Mirrors win32/startmenu.cpp.
#include "skin.h"
#include "../common/openshell.h"
#include "../common/theme.h"
#include <algorithm>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <dirent.h>
#include <pwd.h>
#include <unistd.h>

namespace {

enum class Act { App, Open, AllPrograms, ControlPanel, Run, LogOff, TurnOff };

struct Item {
    std::string text, icon;
    Act act = Act::App;
    Apps::App app;
    std::string target;
    bool separatorAfter = false;
    Rect rc;
};

const Rgb kHeaderTop = C(0x1C5BD6), kHeaderBot = C(0x3B84EE);
const Rgb kFootTop = C(0x3B7EE8), kFootBot = C(0x1A50C4);
const Rgb kRightBg = C(0xD3E5FA), kSel = C(0x316AC5), kBorder = C(0x1B4CB8);

int PanelW() { return S(380); }
int ColW() { return PanelW() / 2; }
int HeaderH() { return Skin::Gtk() ? Skin::PanelHeaderHeight() : S(56); }
int FooterH() { return S(40); }
int LeftRowH() { return S(38); }
int RightRowH() { return S(28); }

std::vector<MenuItem> FolderMenu(const Apps::Folder& f)
{
    std::vector<MenuItem> v;
    for (auto& sub : f.folders) {
        MenuItem m;
        m.text = sub.name;
        m.icon = sub.icon.empty() ? "folder" : sub.icon;
        const Apps::Folder* p = &sub;   // the tree lives until the next Apps::Load()
        m.submenu = [p] { return FolderMenu(*p); };
        v.push_back(m);
    }
    for (auto& a : f.apps) {
        MenuItem m;
        m.text = a.name;
        m.icon = a.icon;
        Apps::App copy = a;
        m.action = [copy] { Apps::Launch(copy); };
        v.push_back(m);
    }
    return v;
}

class StartPanel : public XWin {
public:
    std::vector<Item> left, right, footer;
    int hotCol = -1, hotIdx = -1;
    int hoverTimer = 0;
    std::string user;

    StartPanel()
    {
        struct passwd* pw = getpwuid(getuid());
        user = pw ? (pw->pw_gecos && *pw->pw_gecos ? pw->pw_gecos : pw->pw_name) : "User";
        user = user.substr(0, user.find(','));
    }

    void Build()
    {
        left.clear(); right.clear(); footer.clear();
        Apps::Load();

        // Pinned: .desktop files in ~/.config/xpshell/pinned, else sensible defaults.
        std::string pinDir = Apps::ConfigDir() + "/pinned";
        std::vector<std::string> pins;
        if (DIR* d = opendir(pinDir.c_str())) {
            while (dirent* e = readdir(d)) {
                std::string n = e->d_name;
                if (n.size() > 8 && n.compare(n.size() - 8, 8, ".desktop") == 0) pins.push_back(pinDir + "/" + n);
            }
            closedir(d);
        }
        std::sort(pins.begin(), pins.end());
        for (auto& p : pins) {
            Item it;
            if (!Apps::ParseDesktopFile(p, it.app)) continue;
            it.text = it.app.name; it.icon = it.app.icon; it.act = Act::App;
            left.push_back(it);
        }
        if (left.empty()) {
            for (auto cat : { "WebBrowser", "FileManager", "TerminalEmulator", "TextEditor" }) {
                const Apps::App* a = Apps::FindByCategory(cat);
                if (!a) continue;
                Item it;
                it.app = *a; it.text = a->name; it.icon = a->icon; it.act = Act::App;
                left.push_back(it);
            }
        }
        Item all; all.text = "All Programs"; all.act = Act::AllPrograms;
        left.push_back(all);

        auto folder = [&](const char* text, const char* icon, std::string target) {
            Item it; it.text = text; it.icon = icon; it.act = Act::Open; it.target = target;
            right.push_back(it);
        };
        folder("My Documents", "folder-documents", Apps::UserDir("XDG_DOCUMENTS_DIR", "Documents"));
        folder("My Pictures", "folder-pictures", Apps::UserDir("XDG_PICTURES_DIR", "Pictures"));
        folder("My Music", "folder-music", Apps::UserDir("XDG_MUSIC_DIR", "Music"));
        right.back().separatorAfter = true;
        folder("My Computer", "computer", "computer:///");
        right.back().separatorAfter = true;
        Item cp; cp.text = "Control Panel"; cp.icon = "preferences-system"; cp.act = Act::ControlPanel;
        cp.separatorAfter = true;
        right.push_back(cp);
        Item run; run.text = "Run..."; run.icon = "system-run"; run.act = Act::Run;
        right.push_back(run);

        Item lo; lo.text = "Log Off"; lo.act = Act::LogOff;
        Item to; to.text = "Turn Off Computer"; to.act = Act::TurnOff;
        footer = { lo, to };
    }

    int BodyH()
    {
        int l = S(8) + (int)(left.size() - 1) * LeftRowH() + S(10) + S(30) + S(8);
        int r = S(8);
        for (auto& i : right) r += RightRowH() + (i.separatorAfter ? S(9) : 0);
        return std::max(l, r + S(8));
    }

    void LayoutItems()
    {
        int top = HeaderH(), body = BodyH();
        int y = top + S(8);
        for (size_t i = 0; i + 1 < left.size(); ++i) { left[i].rc = { S(4), y, ColW() - S(8), LeftRowH() }; y += LeftRowH(); }
        left.back().rc = { S(4), top + body - S(38), ColW() - S(8), S(30) };
        y = top + S(8);
        for (auto& i : right) {
            i.rc = { ColW() + S(4), y, ColW() - S(8), RightRowH() };
            y += RightRowH() + (i.separatorAfter ? S(9) : 0);
        }
        cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        cairo_t* cr = cairo_create(s);
        int x = PanelW() - S(8), fy = top + body;
        for (int k = (int)footer.size() - 1; k >= 0; --k) {
            int wdt = S(24) + S(6) + (Skin::Gtk() ? Skin::TextWidth(footer[k].text) + S(16) : Draw::TextWidth(cr, footer[k].text, S(11)) + S(8));
            footer[k].rc = { x - wdt, fy + S(6), wdt, FooterH() - S(12) };
            x -= wdt + S(8);
        }
        cairo_destroy(cr);
        cairo_surface_destroy(s);
    }

    void DrawItem(cairo_t* cr, const Item& it, bool hl, int is, bool bold)
    {
        if (hl) Draw::Fill(cr, it.rc, kSel);
        Draw::Icon(cr, Draw::ThemeIcon(it.icon, is), it.rc.x + S(4), it.rc.y + (it.rc.h - is) / 2, is);
        Rect tr{ it.rc.x + S(4) + is + S(7), it.rc.y, it.rc.w - is - S(15), it.rc.h };
        Draw::Text(cr, it.text, tr, S(11), hl ? C(0xFFFFFF) : bold ? C(0x000000) : C(0x00135D), Draw::Left, bold);
    }

    // With a GTK theme: the Whisker Menu window's look, the theme's title bar as the header.
    void PaintGtk(cairo_t* cr)
    {
        int body = BodyH();
        Skin::PanelBackground(cr, Rect{ 0, 0, w, h });
        Skin::PanelHeader(cr, Rect{ 0, 0, w, HeaderH() }, user);
        Rect lcol{ S(2), HeaderH(), ColW() - S(2), body }, rcol{ ColW(), HeaderH(), w - ColW() - S(2), body };
        Skin::PanelColumns(cr, lcol, rcol);

        auto item = [&](const Item& it, bool hl, int is, bool bold, bool rightCol) {
            Skin::PanelItem(cr, it.rc, hl, rightCol);
            Draw::Icon(cr, Draw::ThemeIcon(it.icon, is), it.rc.x + S(4), it.rc.y + (it.rc.h - is) / 2, is);
            Rect tr{ it.rc.x + S(4) + is + S(7), it.rc.y, it.rc.w - is - S(15), it.rc.h };
            Skin::PanelText(cr, tr, it.text, hl, rightCol, bold, Draw::Left);
        };
        for (size_t i = 0; i < left.size(); ++i) {
            auto& it = this->left[i];
            bool hl = hotCol == 0 && hotIdx == (int)i;
            if (it.act == Act::AllPrograms) {
                Skin::PanelSeparator(cr, S(10), ColW() - S(10), it.rc.y - S(6));
                if (Skin::PanelAllPrograms(cr, it.rc, hl, it.text)) continue;
                Skin::PanelItem(cr, it.rc, hl, false);
                Rect tr = it.rc;
                tr.w -= S(30);
                Skin::PanelText(cr, tr, it.text, hl, false, true, Draw::Right);
                // a plain arrow in the text colour
                Rect a{ it.rc.right() - S(24), it.rc.y, S(14), it.rc.h };
                Skin::PanelText(cr, a, "\u25B6", hl, false, false, Draw::Center);
            } else {
                item(it, hl, S(32), true, false);
            }
        }
        for (size_t i = 0; i < this->right.size(); ++i) {
            item(this->right[i], hotCol == 1 && hotIdx == (int)i, S(24), false, true);
            if (this->right[i].separatorAfter)
                Skin::PanelSeparator(cr, this->right[i].rc.x + S(6), this->right[i].rc.right() - S(6), this->right[i].rc.bottom() + S(4), true);
        }
        Skin::PanelFooter(cr, Rect{ 0, HeaderH() + body, w, FooterH() });
        for (size_t i = 0; i < footer.size(); ++i) {
            auto& it = footer[i];
            Rect ic{ it.rc.x + S(4), it.rc.y + (it.rc.h - S(20)) / 2, S(20), S(20) };
            Skin::PanelFooterButton(cr, it.rc, hotCol == 2 && hotIdx == (int)i, it.text, ic.right() + S(6));
            if (it.act == Act::TurnOff) Draw::PowerIcon(cr, ic); else Draw::LogOffIcon(cr, ic);
        }
    }

    void paint(cairo_t* cr) override
    {
        if (Skin::Gtk()) { PaintGtk(cr); return; }
        int body = BodyH();
        Draw::Gradient(cr, Rect{ 0, 0, w, HeaderH() }, kHeaderTop, kHeaderBot);
        Draw::HLine(cr, 0, w, HeaderH() - 2, C(0xF09C3C));
        Draw::HLine(cr, 0, w, HeaderH() - 1, C(0xFBC77A));

        Rect pic{ S(8), S(8), S(40), S(40) };
        Draw::RoundFill(cr, pic, S(4), C(0xFFFFFF), C(0xD0E0F8));
        Rect inner{ pic.x + S(3), pic.y + S(3), pic.w - S(6), pic.h - S(6) };
        Draw::Gradient(cr, inner, C(0x7FC45A), C(0x2E8B2E));
        std::string initial = user.empty() ? "?" : user.substr(0, 1);
        Draw::ShadowText(cr, initial, inner, S(16), C(0xFFFFFF), C(0x1A551A), Draw::Center, true);
        Draw::ShadowText(cr, user, Rect{ pic.right() + S(10), 0, w - pic.right() - S(18), HeaderH() }, S(14),
                         C(0xFFFFFF), C(0x0E3A8E), Draw::Left, true);

        Draw::Fill(cr, Rect{ 0, HeaderH(), ColW(), body }, C(0xFFFFFF));
        Draw::Fill(cr, Rect{ ColW(), HeaderH(), w - ColW(), body }, kRightBg);
        Draw::VLine(cr, ColW(), HeaderH(), HeaderH() + body, C(0x95BDEE));

        for (size_t i = 0; i < left.size(); ++i) {
            auto& it = left[i];
            bool hl = hotCol == 0 && hotIdx == (int)i;
            if (it.act == Act::AllPrograms) {
                Draw::HLine(cr, S(10), ColW() - S(10), it.rc.y - S(6), C(0xD5D2CA));
                if (hl) Draw::Fill(cr, it.rc, kSel);
                Rect tr = it.rc;
                tr.w -= S(34);
                Draw::Text(cr, it.text, tr, S(11), hl ? C(0xFFFFFF) : C(0x000000), Draw::Right, true);
                Rect arrow{ it.rc.right() - S(28), it.rc.y + S(6), S(18), it.rc.h - S(12) };
                Draw::RoundFill(cr, arrow, S(3), C(0x3CA53C), C(0x1E6E1E));
                double cx = arrow.x + arrow.w / 2.0, cy = arrow.y + arrow.h / 2.0;
                cairo_set_source_rgb(cr, 1, 1, 1);
                cairo_move_to(cr, cx - S(3), cy - S(5));
                cairo_line_to(cr, cx + S(4), cy);
                cairo_line_to(cr, cx - S(3), cy + S(5));
                cairo_close_path(cr);
                cairo_fill(cr);
            } else {
                DrawItem(cr, it, hl, S(32), true);
            }
        }
        for (size_t i = 0; i < right.size(); ++i) {
            DrawItem(cr, right[i], hotCol == 1 && hotIdx == (int)i, S(24), false);
            if (right[i].separatorAfter)
                Draw::HLine(cr, right[i].rc.x + S(6), right[i].rc.right() - S(6), right[i].rc.bottom() + S(4), C(0xA9C6F0));
        }

        Draw::Gradient(cr, Rect{ 0, HeaderH() + body, w, FooterH() }, kFootTop, kFootBot);
        for (size_t i = 0; i < footer.size(); ++i) {
            auto& it = footer[i];
            if (hotCol == 2 && hotIdx == (int)i) Draw::RoundFill(cr, it.rc, S(3), C(0x5C97F0), C(0x2D66D0));
            Rect ic{ it.rc.x + S(2), it.rc.y + (it.rc.h - S(24)) / 2, S(24), S(24) };
            if (it.act == Act::TurnOff) Draw::PowerIcon(cr, ic); else Draw::LogOffIcon(cr, ic);
            Draw::ShadowText(cr, it.text, Rect{ ic.right() + S(6), it.rc.y, it.rc.right() - ic.right() - S(6), it.rc.h },
                             S(11), C(0xFFFFFF), C(0x103C96));
        }
        cairo_set_source_rgb(cr, kBorder.r, kBorder.g, kBorder.b);
        cairo_set_line_width(cr, 1);
        cairo_rectangle(cr, 0.5, 0.5, w - 1, h - 1);
        cairo_stroke(cr);
    }

    bool HitTest(int x, int y, int& col, int& idx)
    {
        std::vector<Item>* cols[3] = { &left, &right, &footer };
        for (int c = 0; c < 3; ++c)
            for (size_t i = 0; i < cols[c]->size(); ++i)
                if ((*cols[c])[i].rc.contains(x, y)) { col = c; idx = (int)i; return true; }
        col = idx = -1;
        return false;
    }

    void ScreenPos(const Rect& r, int& x, int& y)
    {
        XWindowAttributes a;
        XGetWindowAttributes(dpy, win, &a);
        x = a.x + r.right();
        y = a.y + r.y;
    }

    void Activate(int col, int idx)
    {
        Item it = col == 0 ? left[idx] : col == 1 ? right[idx] : footer[idx];
        int x, y;
        switch (it.act) {
        case Act::AllPrograms:
            ScreenPos(it.rc, x, y);
            // XP grows the cascade upward from the "All Programs" row.
            Popups::ShowMenu(FolderMenu(Apps::Menu()), x, y + it.rc.h, true, this);
            return;
        case Act::ControlPanel:
            ScreenPos(it.rc, x, y);
            Popups::ShowMenu(FolderMenu(Apps::ControlPanel()), x, y, false, this);
            return;
        case Act::App: Popups::CloseAll(); Apps::Launch(it.app); return;
        case Act::Open:
            Popups::CloseAll();
            if (it.target == "computer:///")
                Apps::Spawn("gio open computer:/// 2>/dev/null || xdg-open /");
            else
                Apps::Open(it.target);
            return;
        case Act::Run: Popups::CloseAll(); Session::ShowRun(); return;
        case Act::LogOff: Popups::CloseAll(); Session::ShowLogOff(); return;
        case Act::TurnOff: Popups::CloseAll(); Session::ShowTurnOff(); return;
        }
    }

    bool Cascades(int col, int idx)
    {
        if (col == 0 && idx >= 0) return left[idx].act == Act::AllPrograms;
        if (col == 1 && idx >= 0) return right[idx].act == Act::ControlPanel;
        return false;
    }

    void onEvent(XEvent& ev) override
    {
        switch (ev.type) {
        case Expose: if (ev.xexpose.count == 0) redraw(); break;
        case MotionNotify: {
            int c, i;
            bool inside = ev.xmotion.x >= 0 && ev.xmotion.y >= 0 && ev.xmotion.x < w && ev.xmotion.y < h;
            if (!inside) break;
            HitTest(ev.xmotion.x, ev.xmotion.y, c, i);
            if (c != hotCol || i != hotIdx) {
                hotCol = c; hotIdx = i;
                redraw();
                if (hoverTimer) { Timers::Cancel(hoverTimer); hoverTimer = 0; }
                if (Cascades(c, i))
                    hoverTimer = Timers::Add(400, [this, c, i] { hoverTimer = 0; if (hotCol == c && hotIdx == i) Activate(c, i); });
            }
            break;
        }
        case ButtonPress: {
            if (ev.xbutton.button == 4 || ev.xbutton.button == 5) break;   // wheel never closes the menu
            int x = ev.xbutton.x, y = ev.xbutton.y;
            if (x < 0 || y < 0 || x >= w || y >= h) { Popups::CloseAll(); break; }
            break;
        }
        case ButtonRelease: {
            int c, i;
            if (HitTest(ev.xbutton.x, ev.xbutton.y, c, i)) {
                if (hoverTimer) { Timers::Cancel(hoverTimer); hoverTimer = 0; }
                Activate(c, i);
            }
            break;
        }
        }
    }
};

StartPanel* g_panel = nullptr;

// ---- the classic Start menu (Open-Shell skins) ----------------------------------------------

std::string Style() { return XpTheme::Setting("StartMenuStyle", "XP"); }   // XP, Classic, Classic2

bool HaveCmd(const std::string& cmd)
{
    const char* path = getenv("PATH");
    std::string p = path ? path : "/usr/local/bin:/usr/bin:/bin";
    size_t s = 0;
    while (s <= p.size()) {
        size_t e = p.find(':', s);
        if (e == std::string::npos) e = p.size();
        std::string f = p.substr(s, e - s) + "/" + cmd;
        if (e > s && access(f.c_str(), X_OK) == 0) return true;
        s = e + 1;
    }
    return false;
}

const char* FirstCmd(std::initializer_list<const char*> cmds)
{
    for (const char* c : cmds) if (HaveCmd(c)) return c;
    return nullptr;
}

// The loaded skin, reloaded when the settings change.
std::shared_ptr<const Os::Skin> CurrentSkin()
{
    static std::shared_ptr<const Os::Skin> cached;
    static std::string key;
    bool two = Style() == "Classic2";
    const XpTheme::Theme& theme = Skin::Theme();
    std::string name, var;
    bool automatic;
    Os::Chosen(theme, name, var, automatic);
    std::string opts = XpTheme::Setting("StartMenuSkinOptions", "CAPTION=1");
    std::string k = name + "|" + var + "|" + opts + "|" + (two ? "2" : "1") + "|" + std::to_string(S(1000)) + "|" +
                    theme.name + "|" + theme.dir;
    if (cached && k == key) return cached;
    auto sk = std::make_shared<Os::Skin>();
    if (name == "Theme") {
        Os::ThemeSkin(two, opts, Skin::MenuPainter(), S(1000) / 1000.0, *sk);
    } else {
        auto all = Os::Available();
        const Os::Entry* e = nullptr;
        for (auto& x : all) if (x.name == name) e = &x;
        std::string err;
        if (!e || !Os::Load(e->path, two, var, opts, *sk, err)) {
            if (e) fprintf(stderr, "xpshell: start menu skin: %s\n", err.c_str());
            Os::ThemeSkin(two, opts, Skin::MenuPainter(), S(1000) / 1000.0, *sk);   // the theme's own look instead
        }
    }
    cached = sk;
    key = k;
    return cached;
}

// The distribution's name for the caption ("Debian GNU/Linux 12").
std::string CaptionText()
{
    std::ifstream f("/etc/os-release");
    std::string line, name = "Linux";
    while (std::getline(f, line)) {
        std::string v;
        if (line.compare(0, 5, "NAME=") == 0 && name == "Linux") v = line.substr(5);
        else if (line.compare(0, 12, "PRETTY_NAME=") == 0) v = line.substr(12);
        else continue;
        if (v.size() > 1 && (v[0] == '"' || v[0] == '\'')) v = v.substr(1, v.size() - 2);
        name = v;
    }
    return name;
}

std::string UrlDecode(const std::string& s)
{
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) { o += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16); i += 2; }
        else o += s[i];
    }
    return o;
}

// Recent documents from GTK's recently-used.xbel, newest first.
std::vector<std::string> RecentFiles(size_t max)
{
    const char* xdh = getenv("XDG_DATA_HOME");
    const char* home = getenv("HOME");
    std::string path = (xdh && *xdh ? std::string(xdh) : std::string(home ? home : "") + "/.local/share") + "/recently-used.xbel";
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    std::string x = ss.str();
    std::vector<std::pair<std::string, std::string>> found;   // modified, path
    size_t p = 0;
    while ((p = x.find("<bookmark ", p)) != std::string::npos) {
        size_t e = x.find('>', p);
        std::string tag = x.substr(p, e - p);
        p = e;
        auto attr = [&](const char* n) {
            std::string k = std::string(n) + "=\"";
            size_t a = tag.find(k);
            if (a == std::string::npos) return std::string();
            a += k.size();
            return tag.substr(a, tag.find('"', a) - a);
        };
        std::string href = attr("href");
        if (href.compare(0, 7, "file://") != 0) continue;
        std::string file = UrlDecode(href.substr(7));
        struct stat st;
        if (stat(file.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        found.push_back({ attr("modified"), file });
    }
    std::sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first > b.first; });
    std::vector<std::string> out;
    for (auto& f2 : found) {
        if (std::find(out.begin(), out.end(), f2.second) != out.end()) continue;
        out.push_back(f2.second);
        if (out.size() >= max) break;
    }
    return out;
}

// Icon names differ between themes: "system-search" is "edit-find" in some.
std::string IconOr(const std::string& icon)
{
    static const std::map<std::string, std::vector<std::string>> alt = {
        { "system-search", { "edit-find", "search", "gtk-find", "folder-saved-search", "system-file-manager" } },
        { "applications-other", { "applications-accessories", "start-here" } },
        { "document-open-recent", { "folder-recent", "document-open" } },
        { "network-wired", { "network-workgroup", "preferences-system-network" } },
        { "help-browser", { "help-contents", "help-about" } },
    };
    if (icon.empty() || Draw::ThemeIcon(icon, S(16))) return icon;
    auto it = alt.find(icon);
    if (it != alt.end())
        for (auto& a : it->second) if (Draw::ThemeIcon(a, S(16))) return a;
    return icon;
}

MenuItem Item(const std::string& text, const std::string& icon, std::function<void()> act)
{
    MenuItem m;
    m.text = text;
    m.icon = IconOr(icon);
    m.action = std::move(act);
    return m;
}

MenuItem OpenFolder(const std::string& text, const std::string& icon, const std::string& target)
{
    return Item(text, icon, [target] {
        if (target == "computer:///") Apps::Spawn("gio open computer:/// 2>/dev/null || xdg-open /");
        else Apps::Open(target);
    });
}

MenuItem Cmd(const std::string& text, const std::string& icon, const char* cmd)
{
    MenuItem m = Item(text, icon, nullptr);
    if (cmd) { std::string c = cmd; m.action = [c] { Apps::Spawn(c); }; }
    else m.disabled = true;
    return m;
}

std::vector<MenuItem> DocumentsMenu()
{
    std::vector<MenuItem> v;
    v.push_back(OpenFolder("My Documents", "folder-documents", Apps::UserDir("XDG_DOCUMENTS_DIR", "Documents")));
    v.push_back(OpenFolder("My Pictures", "folder-pictures", Apps::UserDir("XDG_PICTURES_DIR", "Pictures")));
    v.push_back(OpenFolder("My Music", "folder-music", Apps::UserDir("XDG_MUSIC_DIR", "Music")));
    auto recent = RecentFiles(15);
    if (!recent.empty()) v.push_back(MenuItem::Sep());
    for (auto& f : recent) {
        std::string n = f.substr(f.rfind('/') + 1);
        v.push_back(Item(n, "text-x-generic", [f] { Apps::Open(f); }));
    }
    return v;
}

// The desktop's own settings manager, when one is installed.
const char* SettingsManager()
{
    return FirstCmd({ "mate-control-center", "xfce4-settings-manager", "cinnamon-settings", "gnome-control-center",
                      "systemsettings", "systemsettings5", "lxqt-config", "budgie-control-center" });
}

std::vector<MenuItem> SettingsMenu()
{
    std::vector<MenuItem> v;
    MenuItem cp;
    cp.text = "Control Panel";
    cp.icon = "preferences-system";
    cp.submenu = [] { return FolderMenu(Apps::ControlPanel()); };
    v.push_back(cp);
    if (const char* sm = SettingsManager()) v.push_back(Cmd("Settings Manager", "preferences-desktop", sm));
    v.push_back(Cmd("Network Connections", "network-wired",
                    FirstCmd({ "nm-connection-editor", "connman-gtk", "wicd-gtk" })));
    v.push_back(Cmd("Printers and Faxes", "printer", FirstCmd({ "system-config-printer", "mate-printers" })));
    v.push_back(Item("Desktop Background", "preferences-desktop-wallpaper", [] { Wallpaper::Spawn(); }));
    MenuItem tb;
    tb.text = "Taskbar and Start Menu";
    tb.icon = "preferences-desktop";
    tb.submenu = [] { return StartMenu::StyleMenu(); };
    v.push_back(tb);
    return v;
}

std::vector<MenuItem> ProgramsMenu() { return FolderMenu(Apps::Menu()); }

std::vector<MenuItem> PinnedApps()
{
    std::vector<MenuItem> v;
    std::string pinDir = Apps::ConfigDir() + "/pinned";
    std::vector<std::string> pins;
    if (DIR* d = opendir(pinDir.c_str())) {
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n.size() > 8 && n.compare(n.size() - 8, 8, ".desktop") == 0) pins.push_back(pinDir + "/" + n);
        }
        closedir(d);
    }
    std::sort(pins.begin(), pins.end());
    for (auto& p : pins) {
        Apps::App a;
        if (!Apps::ParseDesktopFile(p, a)) continue;
        v.push_back(Item(a.name, a.icon, [a] { Apps::Launch(a); }));
    }
    return v;
}

void ShowClassic()
{
    Apps::Load();
    auto skin = CurrentSkin();
    bool two = skin->twoColumns;
    struct passwd* pw = getpwuid(getuid());
    std::string user = pw ? pw->pw_name : "User";
    std::vector<MenuItem> m;

    MenuItem programs;
    programs.text = "Programs";
    programs.icon = IconOr("applications-other");
    programs.submenu = ProgramsMenu;
    MenuItem docs;
    docs.text = "Documents";
    docs.icon = "folder-documents";
    docs.submenu = DocumentsMenu;
    MenuItem settings;
    settings.text = "Settings";
    settings.icon = "preferences-system";
    settings.submenu = SettingsMenu;
    const char* search = FirstCmd({ "catfish", "mate-search-tool", "gnome-search-tool", "kfind", "fsearch" });
    MenuItem find = search ? Cmd("Search", "system-search", search)
                           : Item("Search", "system-search", [] { Apps::Open(Apps::UserDir("XDG_DOCUMENTS_DIR", "Documents")); });
    MenuItem help = Cmd("Help and Support", "help-browser", FirstCmd({ "yelp", "khelpcenter", "mate-help" }));
    MenuItem run = Item("Run...", "system-run", [] { Session::ShowRun(); });
    MenuItem logoff = Item("Log Off " + user + "...", "system-log-out", [] { Session::ShowLogOff(); });
    MenuItem shut = Item("Shut Down...", "system-shutdown", [] { Session::ShowTurnOff(); });

    if (!two) {
        auto pins = PinnedApps();
        for (auto& p : pins) m.push_back(p);
        if (!pins.empty()) m.push_back(MenuItem::Sep());
        m.insert(m.end(), { programs, docs, settings, find, help, run, MenuItem::Sep(), logoff, shut });
    } else {
        // Open-Shell's two-column style: programs on the left, places and commands on the right
        auto pins = PinnedApps();
        if (pins.empty())
            for (auto cat : { "WebBrowser", "FileManager", "TerminalEmulator", "TextEditor" })
                if (const Apps::App* a = Apps::FindByCategory(cat)) {
                    Apps::App c = *a;
                    pins.push_back(Item(a->name, a->icon, [c] { Apps::Launch(c); }));
                }
        for (auto& p : pins) m.push_back(p);
        m.push_back(MenuItem::Sep());
        m.push_back(programs);
        std::vector<MenuItem> right = {
            OpenFolder("My Documents", "folder-documents", Apps::UserDir("XDG_DOCUMENTS_DIR", "Documents")),
            OpenFolder("My Pictures", "folder-pictures", Apps::UserDir("XDG_PICTURES_DIR", "Pictures")),
            OpenFolder("My Music", "folder-music", Apps::UserDir("XDG_MUSIC_DIR", "Music")),
            OpenFolder("My Computer", "computer", "computer:///"),
            MenuItem::Sep(),
        };
        MenuItem recent;
        recent.text = "Recent Items";
        recent.icon = IconOr("document-open-recent");
        recent.submenu = DocumentsMenu;
        right.push_back(recent);
        right.push_back(settings);
        right.push_back(find);
        right.push_back(help);
        right.push_back(run);
        right.push_back(MenuItem::Sep());
        right.push_back(logoff);
        right.push_back(shut);
        for (auto& r : right) { r.column = 1; m.push_back(r); }
    }
    Rect sb = ::Panel::StartButtonRect();
    int y = sb.h ? sb.y : X::ScreenRect().bottom();
    Popups::ShowStart(std::move(m), sb.x, y, CaptionText(), skin);
}

void Apply(const std::string& key, const std::string& value)
{
    XpTheme::SetSetting(key, value);
}

} // namespace

namespace StartMenu {

XWin* Window() { return g_panel; }
bool IsVisible() { return (g_panel && g_panel->mapped) || Popups::StartOpen(); }

void Hide()
{
    if (!g_panel || !g_panel->mapped) return;
    g_panel->hide();
    g_panel->hotCol = g_panel->hotIdx = -1;
    Popups::CloseAll();
}

void Toggle()
{
    if (IsVisible() || Popups::AnyOpen()) { Popups::CloseAll(); return; }
    if (Style() != "XP") { ShowClassic(); return; }
    if (!g_panel) {
        g_panel = new StartPanel();
        g_panel->create(0, 0, 10, 10, true, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask);
    }
    g_panel->Build();
    g_panel->LayoutItems();
    int ph = HeaderH() + g_panel->BodyH() + FooterH();
    Rect sb = ::Panel::StartButtonRect();
    int y = sb.h ? sb.y - ph : X::ScreenRect().bottom() - ph;
    g_panel->moveResize(sb.x, y, PanelW(), ph);
    g_panel->show();
    Popups::Grab(g_panel->win);
    ::Panel::Invalidate();
}

std::vector<MenuItem> StyleMenu()
{
    std::vector<MenuItem> v;
    std::string style = Style();
    for (auto [id, label] : { std::pair<const char*, const char*>{ "XP", "Windows XP Style" },
                              { "Classic", "Classic Style" }, { "Classic2", "Classic with Two Columns" } }) {
        MenuItem m;
        m.text = label;
        m.check = style == id ? 2 : 0;
        std::string s = id;
        m.action = [s] { Apply("StartMenuStyle", s); };
        v.push_back(m);
    }
    v.push_back(MenuItem::Sep());
    std::string cur, curVar;
    bool automatic;
    Os::Chosen(Skin::Theme(), cur, curVar, automatic);
    MenuItem skins;
    skins.text = "Classic Skin";
    skins.disabled = style == "XP";
    skins.submenu = [cur, automatic] {
        std::vector<MenuItem> v;
        MenuItem m;
        m.text = "Match Desktop Theme";
        m.check = automatic ? 2 : 0;
        m.action = [] { Apply("StartMenuSkin", "auto"); Apply("StartMenuSkinVariation", ""); };
        v.push_back(m);
        m.text = "Desktop Theme";
        m.check = !automatic && cur == "Theme" ? 2 : 0;
        m.action = [] { Apply("StartMenuSkin", "Theme"); Apply("StartMenuSkinVariation", ""); };
        v.push_back(m);
        v.push_back(MenuItem::Sep());
        for (auto& e : Os::Available()) {
            MenuItem m;
            m.text = e.name;
            m.check = !automatic && e.name == cur ? 2 : 0;
            std::string n = e.name;
            m.action = [n] { Apply("StartMenuSkin", n); Apply("StartMenuSkinVariation", ""); };
            v.push_back(m);
        }
        return v;
    };
    v.push_back(skins);
    // the current skin's variations and options
    for (auto& e : Os::Available()) {
        if (e.name != cur || style == "XP") continue;
        if (!e.variations.empty()) {
            std::vector<std::string> vars = e.variations;
            std::string cv = curVar, skinName = cur;
            MenuItem vm;
            vm.text = "Variation";
            vm.submenu = [vars, cv, skinName] {
                std::vector<MenuItem> v;
                for (size_t i = 0; i < vars.size(); ++i) {
                    MenuItem m;
                    m.text = vars[i];
                    m.check = (cv == vars[i] || (cv.empty() && i == 0)) ? 2 : 0;
                    std::string n = i == 0 ? "" : vars[i];
                    // picking a variation pins the skin it belongs to
                    m.action = [n, skinName] { Apply("StartMenuSkin", skinName); Apply("StartMenuSkinVariation", n); };
                    v.push_back(m);
                }
                return v;
            };
            v.push_back(vm);
        }
    }
    if (style != "XP") {
        std::string opts = XpTheme::Setting("StartMenuSkinOptions", "CAPTION=1");
        auto has = [&](const std::string& o, bool def) {
            size_t p = ("," + opts).find("," + o + "=");
            if (p == std::string::npos) return def;
            return opts.compare(p + o.size() + 1, 1, "1") == 0;
        };
        auto toggle = [opts](const std::string& o, bool now) {
            std::string out;
            std::stringstream ss(opts);
            std::string tok;
            while (std::getline(ss, tok, ',')) {
                if (tok.compare(0, o.size() + 1, o + "=") == 0 || tok.empty()) continue;
                out += (out.empty() ? "" : ",") + tok;
            }
            out += (out.empty() ? "" : ",") + o + "=" + (now ? "0" : "1");
            Apply("StartMenuSkinOptions", out);
        };
        for (auto [o, label, def] : { std::tuple<const char*, const char*, bool>{ "CAPTION", "Show Caption", true },
                                      { "USER_IMAGE", "Show User Picture", false },
                                      { "USER_NAME", "Show User Name", false },
                                      { "SMALL_ICONS", "Small Icons", false } }) {
            MenuItem m;
            m.text = label;
            bool on = has(o, def);
            m.check = on ? 1 : 0;
            std::string os = o;
            m.action = [toggle, os, on] { toggle(os, on); };
            v.push_back(m);
        }
    }
    return v;
}

} // namespace StartMenu
