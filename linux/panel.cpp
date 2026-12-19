// The taskbar: Start button, one button per window, clock. Same layout and
// colours as win32/taskbar.cpp.
#include "skin.h"
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <ctime>
#include "../common/toolbars.h"
#include <gio/gio.h>
#include <dirent.h>
#include <fstream>
#include <sys/stat.h>
#include <X11/cursorfont.h>
#include <X11/extensions/shape.h>

namespace {

// Where the bar sits and how big it is (settings.ini: TaskbarEdge, TaskbarRows, TaskbarWidth,
// TaskbarLocked). A horizontal bar grows by whole rows; a vertical one by pixels.
enum Edge { BOTTOM, TOP, LEFT, RIGHT };
Edge g_edge = BOTTOM;
int g_rows = 1;          // horizontal bars
int g_vwidth = 0;        // vertical bars, at 96 dpi
bool g_locked = true;

void LoadGeometry()
{
    std::string e = XpTheme::Setting("TaskbarEdge", "bottom");
    g_edge = e == "top" ? TOP : e == "left" ? LEFT : e == "right" ? RIGHT : BOTTOM;
    g_rows = std::clamp(atoi(XpTheme::Setting("TaskbarRows", "1").c_str()), 1, 8);
    g_vwidth = std::clamp(atoi(XpTheme::Setting("TaskbarWidth", "120").c_str()), 48, 800);
    g_locked = XpTheme::Setting("TaskbarLocked", "1") != "0";
}

void SaveGeometry()
{
    static const char* names[] = { "bottom", "top", "left", "right" };
    XpTheme::SetSetting("TaskbarEdge", names[g_edge]);
    XpTheme::SetSetting("TaskbarRows", std::to_string(g_rows));
    XpTheme::SetSetting("TaskbarWidth", std::to_string(g_vwidth));
    XpTheme::SetSetting("TaskbarLocked", g_locked ? "1" : "0");
}

bool Vert() { return g_edge == LEFT || g_edge == RIGHT; }

int RowH()
{
    int h = Skin::BarHeight();
    return h ? h : S(30);
}

int Thickness() { return Vert() ? S(g_vwidth) : RowH() * g_rows; }

Rect BarRect()
{
    Rect s = X::ScreenRect();
    int t = std::min(Thickness(), Vert() ? s.w / 2 : s.h / 2);
    switch (g_edge) {
    case TOP: return Rect{ s.x, s.y, s.w, t };
    case LEFT: return Rect{ s.x, s.y, t, s.h };
    case RIGHT: return Rect{ s.right() - t, s.y, t, s.h };
    default: return Rect{ s.x, s.bottom() - t, s.w, t };
    }
}

// Paints a part drawn for a bottom bar (f gets a horizontal rectangle) into `r`, turned for
// the bar's edge: the side that faces the screen stays facing it.
template <class F> void Oriented(cairo_t* cr, Rect r, F f)
{
    if (g_edge == BOTTOM) { f(cr, r); return; }
    cairo_save(cr);
    cairo_rectangle(cr, r.x, r.y, r.w, r.h);
    cairo_clip(cr);
    if (g_edge == TOP) {
        cairo_translate(cr, 0, r.y + r.bottom());
        cairo_scale(cr, 1, -1);
        f(cr, r);
    } else {
        if (g_edge == LEFT) { cairo_translate(cr, r.right(), r.y); cairo_rotate(cr, M_PI / 2); }
        else { cairo_translate(cr, r.x, r.y); cairo_matrix_t m; cairo_matrix_init(&m, 0, 1, 1, 0, 0, 0); cairo_transform(cr, &m); }
        f(cr, Rect{ 0, 0, r.h, r.w });
    }
    cairo_restore(cr);
}

// The dotted grip of an unlocked bar's sections, across the bar.
void Gripper(cairo_t* cr, Rect r, bool vertical)
{
    Rgb dark = Skin::Gtk() ? Skin::MenuText(false, true) : C(0x0F3FA0), light = C(0xFFFFFF);
    for (int i = 0;; i += S(4)) {
        int x = vertical ? r.x + r.w / 2 - 1 : r.x + i, y = vertical ? r.y + i : r.y + r.h / 2 - 1;
        if ((vertical && y + 2 > r.bottom()) || (!vertical && x + 2 > r.right())) break;
        Draw::Fill(cr, Rect{ x + 1, y + 1, 2, 2 }, light);
        Draw::Fill(cr, Rect{ x, y, 2, 2 }, dark);
    }
}

struct Task {
    Window win;
    std::string title;
    cairo_surface_t* icon = nullptr;
    bool minimized = false, attention = false;
};

constexpr int HIT_NONE = -1, HIT_START = -2, HIT_TRAY = -3, HIT_BAND = -4;

// ---- toolbars ------------------------------------------------------------------------------

void ReloadFloaterItems();
std::vector<std::string> AllBandFolders();

struct BandButton {
    std::string text, icon;
    std::function<void()> action;
    Rect rc;
    std::string folder;          // a folder: clicking it opens its contents as a menu
};

std::vector<BandButton> BandItems(const std::string& folder, const std::string& dir);

// A folder's contents as a menu, sub-folders as cascading sub-menus (as Explorer's toolbars
// and the Start menu do). Built when opened.
std::vector<MenuItem> FolderContentsMenu(const std::string& dir)
{
    std::vector<MenuItem> v;
    for (auto& b : BandItems("", dir)) {
        MenuItem m;
        m.text = b.text;
        m.icon = b.icon;
        if (!b.folder.empty()) {
            std::string sub = b.folder;
            m.submenu = [sub] { return FolderContentsMenu(sub); };
        } else {
            m.action = b.action;
        }
        v.push_back(m);
    }
    if (v.empty()) { MenuItem e; e.text = "(Empty)"; e.disabled = true; v.push_back(e); }
    return v;
}

struct Band {
    Toolbars::Spec spec;
    std::string dir, title;
    std::vector<BandButton> items;
    Rect rc, grip, rcTitle, rcChevron;
    int shown = 0;               // buttons that fit; the rest go behind the chevron
};

std::string FileIcon(const std::string& path, bool dir)
{
    if (dir) return "folder";
    std::string icon = "text-x-generic";
    gboolean uncertain;
    gchar* ct = g_content_type_guess(path.c_str(), nullptr, 0, &uncertain);
    if (ct) {
        GIcon* gi = g_content_type_get_icon(ct);
        if (gi && G_IS_THEMED_ICON(gi)) {
            for (const gchar* const* n = g_themed_icon_get_names(G_THEMED_ICON(gi)); n && *n; ++n)
                if (Draw::ThemeIcon(*n, S(16))) { icon = *n; break; }
        }
        if (gi) g_object_unref(gi);
        g_free(ct);
    }
    return icon;
}

std::string HomeDir() { const char* h = getenv("HOME"); return h ? h : "/"; }

// The folder behind a toolbar. Quick Launch is created, with the usual programs, the first time.
std::string BandFolder(const std::string& folder)
{
    if (folder == ":desktop") return Apps::UserDir("XDG_DESKTOP_DIR", "Desktop");
    if (folder == ":quicklaunch") {
        std::string d = Apps::ConfigDir() + "/Quick Launch";
        struct stat st;
        if (stat(d.c_str(), &st) != 0) {
            mkdir(d.c_str(), 0755);
            Apps::Load();
            for (const char* cat : { "WebBrowser", "FileManager", "TerminalEmulator" })
                if (const Apps::App* a = Apps::FindByCategory(cat)) {
                    std::ifstream in(a->path, std::ios::binary);
                    std::ofstream out(d + "/" + a->path.substr(a->path.rfind('/') + 1), std::ios::binary);
                    out << in.rdbuf();
                }
        }
        return d;
    }
    return folder;
}

std::vector<BandButton> BandItems(const std::string& folder, const std::string& dir)
{
    std::vector<BandButton> v;
    if (folder == ":quicklaunch") {
        // XP's "Show Desktop" button comes with Quick Launch
        v.push_back(BandButton{ "Show Desktop", "user-desktop", [] { X::SetShowingDesktop(!X::ShowingDesktop()); }, {} });
    }
    if (folder == ":links") {
        // GTK's bookmarks: the places file managers show in their side bars
        std::ifstream f(HomeDir() + "/.config/gtk-3.0/bookmarks");
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty()) continue;
            size_t sp = line.find(' ');
            std::string uri = line.substr(0, sp), name = sp == std::string::npos ? "" : line.substr(sp + 1);
            if (name.empty()) {
                gchar* p = g_filename_from_uri(uri.c_str(), nullptr, nullptr);
                std::string path = p ? p : uri;
                g_free(p);
                name = path.substr(path.find_last_of('/') + 1);
            }
            v.push_back(BandButton{ name, "folder", [uri] { Apps::Open(uri); }, {} });
        }
        return v;
    }
    std::vector<std::pair<std::string, bool>> names;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            struct stat st;
            std::string full = dir + "/" + e->d_name;
            if (stat(full.c_str(), &st) != 0) continue;
            names.push_back({ e->d_name, S_ISDIR(st.st_mode) });
        }
        closedir(d);
    }
    std::sort(names.begin(), names.end(), [](auto& a, auto& b) { return strcasecmp(a.first.c_str(), b.first.c_str()) < 0; });
    for (auto& [n, isDir] : names) {
        std::string full = dir + "/" + n;
        BandButton b;
        b.text = n;
        b.icon = FileIcon(full, isDir);
        b.action = [full] { Apps::Open(full); };
        if (isDir) b.folder = full;
        if (!isDir && n.size() > 8 && n.compare(n.size() - 8, 8, ".desktop") == 0) {
            Apps::App a;
            if (!Apps::ParseDesktopFile(full, a)) continue;
            b.text = a.name;
            b.icon = a.icon;
            b.action = [a] { Apps::Launch(a); };
        } else if (!isDir) {
            size_t dot = n.rfind('.');
            if (dot != std::string::npos && dot > 0) b.text = n.substr(0, dot);
        }
        v.push_back(b);
    }
    return v;
}

Band MakeBand(const Toolbars::Spec& sp)
{
    Band b;
    b.spec = sp;
    b.dir = BandFolder(sp.folder);
    const char* t = Toolbars::BuiltinTitle(sp.folder);
    b.title = t ? t : sp.folder.substr(sp.folder.find_last_of('/') + 1);
    b.items = BandItems(sp.folder, b.dir);
    return b;
}

// The toolbars on the taskbar, in order (floating ones have windows of their own).
std::vector<Band> LoadBands()
{
    std::vector<Band> out;
    for (auto& sp : Toolbars::Load())
        if (!sp.floating) out.push_back(MakeBand(sp));
    // the left group first, then the right one (dragging relies on it)
    std::stable_partition(out.begin(), out.end(), [](const Band& b) { return !b.spec.right; });
    return out;
}

// Runs a program with arguments, no shell in between.
bool Run(std::vector<std::string> argv)
{
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        setsid();
        std::vector<char*> a;
        for (auto& s : argv) a.push_back((char*)s.c_str());
        a.push_back(nullptr);
        execvp(a[0], a.data());
        _exit(127);
    }
    return true;
}

std::string BaseName(const std::string& p)
{
    std::string q = p;
    while (q.size() > 1 && q.back() == '/') q.pop_back();
    return q.substr(q.find_last_of('/') + 1);
}

// Files dropped onto a toolbar. Quick Launch gets launchers (a program's .desktop file, a
// launcher for an executable, a link to anything else); Links gets bookmarks for folders; other
// toolbars get copies in their folder.
bool DropInto(const Band& b, const std::vector<std::string>& paths)
{
    if (b.spec.folder == ":links") {
        std::string file = HomeDir() + "/.config/gtk-3.0/bookmarks";
        mkdir((HomeDir() + "/.config/gtk-3.0").c_str(), 0755);
        std::ofstream f(file, std::ios::app);
        bool any = false;
        for (auto& p : paths) {
            struct stat st;
            if (stat(p.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            gchar* uri = g_filename_to_uri(p.c_str(), nullptr, nullptr);
            if (uri) { f << uri << "\n"; g_free(uri); any = true; }
        }
        return any;
    }
    if (Toolbars::ShortcutsOnDrop(b.spec.folder)) {
        for (auto& p : paths) {
            std::string name = BaseName(p), dest = b.dir + "/" + name;
            struct stat st;
            if (stat(p.c_str(), &st) != 0) continue;
            if (name.size() > 8 && name.compare(name.size() - 8, 8, ".desktop") == 0) {
                std::ifstream in(p, std::ios::binary);
                std::ofstream out(dest, std::ios::binary);
                out << in.rdbuf();
            } else if (S_ISREG(st.st_mode) && access(p.c_str(), X_OK) == 0) {
                std::ofstream out(dest + ".desktop");
                out << "[Desktop Entry]\nType=Application\nName=" << name << "\nExec=\"" << p
                    << "\"\nIcon=application-x-executable\n";
            } else {
                symlink(p.c_str(), dest.c_str());
            }
        }
        return true;
    }
    std::vector<std::string> argv = { "cp", "-rn", "--" };
    argv.insert(argv.end(), paths.begin(), paths.end());
    argv.push_back(b.dir + "/");
    return Run(argv);
}

int TextW(const std::string& t, int px = S(11))
{
    if (Skin::Gtk() && px == S(11)) return Skin::TextWidth(t) + S(2);   // the theme's font
    static cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    cairo_t* cr = cairo_create(s);
    int w = Draw::TextWidth(cr, t, px);
    cairo_destroy(cr);
    return w;
}

// Text in the bar's own colours (the clock's), centred in r.
void BarText(cairo_t* cr, const Rect& r, const std::string& text)
{
    Skin::BarLabel(cr, r, text, Draw::Center);
}

int ButtonW(const Band& b, const BandButton& it) { return b.spec.text ? S(28) + std::min(TextW(it.text), S(100)) : S(24); }


class Bar : public XWin {
public:
    std::vector<Task> tasks;
    std::vector<Rect> btn;
    Rect rcStart, rcTasks, rcTray, rcClock, rcBands, rcBandsR;   // toolbars after the Start button, and by the tray
    enum { DRAG_NONE, DRAG_MOVE, DRAG_SIZE, DRAG_BAND, DRAG_BANDMOVE } drag = DRAG_NONE;
    bool floatHint = false;      // DRAG_BANDMOVE: let go here and the toolbar floats
    int dropBand = -1;           // the toolbar files are being dragged over
    Xdnd::Target dnd;
    std::vector<Band> bands;
    int dragBand = -1;           // DRAG_BAND: the toolbar being resized
    int hotBand = -1, hotItem = -1, bandTipTimer = 0;
    Rect tasksGrip;
    Cursor sizeCursor = 0;
    bool sizeCursorOn = false;
    Window active = 0;
    int hot = HIT_NONE;
    int pressed = HIT_NONE;
    std::string clock;
    int clockW = 0;

    // System tray (freedesktop XEmbed protocol): icon windows are reparented into the bar.
    struct TrayIcon { Window win; bool visible; };
    std::vector<TrayIcon> tray;
    bool trayOwner = false;
    bool trayMoved = false;
    std::vector<int> trayPos;
    Pixmap bg = 0;
    int bgW = 0, bgH = 0;
    int TraySide() const { return S(16); }
    int TrayGap() const { return S(4); }

    // StatusNotifierItem icons are drawn by us. "Passive" items (the protocol's way of
    // saying "nothing important right now") collapse behind the XP chevron.
    bool expanded = false;
    int collapseTimer = 0, tipTimer = 0;
    Rect rcChevron;
    Sni::Item* hoverSni = nullptr;
    static bool SniShown(const Sni::Item* it, bool expanded)
    {
        return it->ready && (it->status != "Passive" || expanded);
    }
    static bool SniCollapsible(const Sni::Item* it) { return it->ready && it->status == "Passive"; }

    void Layout()
    {
        cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        cairo_t* cr = cairo_create(s);
        int cw = Draw::TextWidth(cr, clock, S(11));
        cairo_destroy(cr);
        cairo_surface_destroy(s);

        bool vert = Vert();
        int rowH = RowH();
        int sw = Skin::StartButtonWidth(rowH);
        if (!sw) sw = S(100);
        rcStart = vert ? Rect{ 0, 0, std::min(sw, w), rowH } : Rect{ 0, 0, sw, h };
        clockW = cw + S(22);
        int visible = 0, collapsible = 0;
        for (auto& t : tray) if (t.visible) ++visible;
        for (auto* it : Sni::Items()) {
            if (SniShown(it, expanded)) ++visible;
            if (SniCollapsible(it)) ++collapsible;
        }
        if (!collapsible) expanded = false;
        std::vector<Rect> slots;   // where the icons go
        int side = TraySide(), step = TraySide() + TrayGap();
        if (!vert) {
            int chevronW = collapsible ? S(20) : 0;
            int iconsW = visible ? S(8) + visible * step : 0;
            rcTray = { w - clockW - S(4) - iconsW - chevronW, 0, clockW + S(4) + iconsW + chevronW, h };
            rcClock = { rcTray.right() - clockW, 0, clockW, h };
            rcChevron = collapsible ? Rect{ rcTray.x + S(6), (h - S(15)) / 2, S(15), S(15) } : Rect{};
            int ix = rcTray.x + chevronW + S(8);
            for (int i = 0; i < visible; ++i, ix += step) slots.push_back(Rect{ ix, (h - side) / 2, side, side });
        } else {
            // at the foot of a vertical bar: the chevron, rows of icons, then the clock
            int cols = std::max(1, (w - S(8)) / step), iconRows = (visible + cols - 1) / cols;
            int chevronH = collapsible ? S(22) : 0, clockH = S(22);
            int th = S(6) + chevronH + iconRows * step + clockH;
            rcTray = { 0, h - th, w, th };
            rcClock = { 0, h - clockH, w, clockH };
            rcChevron = collapsible ? Rect{ (w - S(15)) / 2, rcTray.y + S(5), S(15), S(15) } : Rect{};
            int left = (w - std::min(visible, cols) * step + TrayGap()) / 2;
            for (int i = 0; i < visible; ++i)
                slots.push_back(Rect{ left + (i % cols) * step, rcTray.y + S(4) + chevronH + (i / cols) * step, side, side });
        }
        std::vector<int> pos;
        size_t slot = 0;
        for (auto& t : tray) {
            if (!t.visible) continue;
            Rect r = slots[slot++];
            XMoveResizeWindow(dpy, t.win, r.x, r.y, side, side);
            pos.push_back(r.x * 65536 + r.y);
        }
        if (pos != trayPos) { trayPos = pos; trayMoved = true; }
        for (auto* it : Sni::Items()) {
            if (!SniShown(it, expanded)) { it->rc = Rect{}; continue; }
            it->rc = slots[slot++];
        }

        int top = S(3), bottom = S(2), gap = S(3), maxW = S(160), minW = S(28);
        bool themed = Skin::TaskMetrics(top, bottom, gap, maxW, minW);
        int grip = g_locked ? 0 : S(8);
        UpdateOrb();
        btn.clear();
        int n = (int)tasks.size();
        if (!vert) {
            int left = rcStart.right() + (themed ? S(2) : S(6));
            rcBands = Rect{ left, 0, BandsWidth(false), h };
            LayoutBands(false, rcBands);
            int rw = BandsWidth(true);
            rcBandsR = Rect{ rcTray.x - S(2) - rw, 0, rw, h };
            LayoutBands(true, rcBandsR);
            left += rcBands.w + grip;
            tasksGrip = grip ? Rect{ left - grip, 0, grip, h } : Rect{};
            int right = rw ? rcBandsR.x - S(4) : rcTray.x - S(6);
            rcTasks = { left, top, right - left, h - top - bottom };
            if (!n) return;
            // rows of buttons, filled left to right, top to bottom
            int rows = std::max(1, h / rowH);
            int per = (n + rows - 1) / rows;
            int bw = std::max(minW, std::min(maxW, (rcTasks.w - (per - 1) * gap) / per));
            int bh = rowH - top - bottom;
            for (int i = 0; i < n; ++i) {
                int r = i / per, c = i % per;
                btn.push_back(Rect{ rcTasks.x + c * (bw + gap), r * rowH + top, bw, bh });
            }
        } else {
            int y = rcStart.bottom() + S(4);
            rcBands = Rect{ 0, y, w, BandsHeight(false) };
            LayoutBands(false, rcBands);
            int rh = BandsHeight(true);
            rcBandsR = Rect{ 0, rcTray.y - S(2) - rh, w, rh };
            LayoutBands(true, rcBandsR);
            y += rcBands.h + grip;
            tasksGrip = Rect{};
            rcTasks = { S(2), y, w - S(4), (rh ? rcBandsR.y : rcTray.y) - S(4) - y };
            int bh = rowH - top - bottom;
            for (int i = 0; i < n; ++i) btn.push_back(Rect{ rcTasks.x, y + i * (bh + S(2)), rcTasks.w, bh });
        }
    }

    // Toolbars (folders shown as buttons) sit between the Start button and the tasks.
    int GripW() const { return g_locked ? 0 : S(8); }
    int TitleW(const Band& b) const { return b.spec.title ? TextW(b.title) + S(10) : 0; }
    int NaturalW(const Band& b) const
    {
        int w = GripW() + TitleW(b) + S(4);
        for (auto& it : b.items) w += ButtonW(b, it);
        return w;
    }
    int BandW(const Band& b) const
    {
        int nat = NaturalW(b);
        return b.spec.width > 0 ? std::max(GripW() + S(24), (int)std::lround(b.spec.width * (S(1000) / 1000.0))) : nat;
    }
    int BandsWidth(bool right)
    {
        if (Vert()) return 0;
        int total = 0;
        for (auto& b : bands) if (b.spec.right == right) total += BandW(b);
        return std::min(total, right ? w / 4 : w / 2);
    }
    int BandRowsH(const Band& b) const
    {
        // a vertical bar: buttons wrap across its width
        int x = 0, rows = b.items.empty() ? 0 : 1, rowH = S(24);
        for (auto& it : b.items) {
            int bw = b.spec.text ? w - S(4) : ButtonW(b, it);
            if (x + bw > w - S(4) && x > 0) { ++rows; x = 0; }
            x += bw;
        }
        return rows * rowH;
    }
    int BandsHeight(bool right)
    {
        if (!Vert()) return 0;
        int total = 0;
        for (auto& b : bands)
            if (b.spec.right == right) total += GripW() + (b.spec.title ? S(18) : 0) + BandRowsH(b) + S(4);
        return std::min(total, right ? h / 4 : h / 2);
    }

    // Lays out one group of toolbars (the left or right one) inside its area.
    void LayoutBands(bool right, Rect area)
    {
        if (!Vert()) {
            int x = area.x, end = area.right();
            for (auto& b : bands) {
                if (b.spec.right != right) continue;
                int bw = std::min(BandW(b), std::max(0, end - x));
                b.rc = Rect{ x, 0, bw, RowH() };
                b.grip = GripW() ? Rect{ x, S(4), S(4), RowH() - S(8) } : Rect{};
                int ix = x + GripW();
                b.rcTitle = b.spec.title ? Rect{ ix, 0, TitleW(b), RowH() } : Rect{};
                ix += b.rcTitle.w;
                int limit = x + bw - S(2);
                b.shown = 0;
                b.rcChevron = Rect{};
                for (size_t i = 0; i < b.items.size(); ++i) {
                    int bwid = ButtonW(b, b.items[i]);
                    bool last = i + 1 == b.items.size();
                    if (ix + bwid > limit - (last ? 0 : S(14))) {
                        b.rcChevron = Rect{ limit - S(14), S(4), S(14), RowH() - S(8) };
                        for (size_t k = i; k < b.items.size(); ++k) b.items[k].rc = Rect{};
                        break;
                    }
                    b.items[i].rc = Rect{ ix, (RowH() - S(24)) / 2, bwid, S(24) };
                    ix += bwid;
                    ++b.shown;
                }
                x += bw;
            }
        } else {
            int y = area.y, end = area.bottom();
            for (auto& b : bands) {
                if (b.spec.right != right) continue;
                int top = y;
                b.grip = GripW() ? Rect{ S(4), y + S(2), w - S(8), S(4) } : Rect{};
                y += GripW();
                b.rcTitle = b.spec.title ? Rect{ S(4), y, w - S(8), S(18) } : Rect{};
                y += b.rcTitle.h;
                int x = S(2);
                b.shown = 0;
                b.rcChevron = Rect{};
                for (auto& it : b.items) {
                    int bw = b.spec.text ? w - S(4) : ButtonW(b, it);
                    if (x + bw > w - S(2) && x > S(2)) { x = S(2); y += S(24); }
                    if (y + S(24) > end) { it.rc = Rect{}; b.rcChevron = Rect{ w - S(18), end - S(20), S(14), S(18) }; continue; }
                    it.rc = Rect{ x, y, bw, S(24) };
                    x += bw;
                    ++b.shown;
                }
                if (!b.items.empty()) y += S(24);
                y += S(4);
                b.rc = Rect{ 0, top, w, y - top };
            }
        }
    }

    void PaintBands(cairo_t* cr)
    {
        for (size_t bi = 0; bi < bands.size(); ++bi) {
            Band& b = bands[bi];
            if (b.grip.w) Gripper(cr, b.grip, !Vert());
            if (b.rcTitle.w) BarText(cr, b.rcTitle, b.title);
            for (size_t i = 0; i < b.items.size(); ++i) {
                const BandButton& it = b.items[i];
                if (!it.rc.w) continue;
                if ((int)bi == hotBand && (int)i == hotItem) {
                    // a flat button lights up under the pointer
                    cairo_save(cr);
                    Draw::RoundPath(cr, it.rc.x + 0.5, it.rc.y + 0.5, it.rc.w - 1, it.rc.h - 1, S(3));
                    cairo_set_source_rgba(cr, 1, 1, 1, pressedBand ? 0.15 : 0.30);
                    cairo_fill_preserve(cr);
                    cairo_set_source_rgba(cr, 1, 1, 1, 0.65);
                    cairo_set_line_width(cr, 1);
                    cairo_stroke(cr);
                    cairo_restore(cr);
                }
                int is = S(16), off = (int)bi == hotBand && (int)i == hotItem && pressedBand ? 1 : 0;
                cairo_surface_t* ic = Draw::ThemeIcon(it.icon.empty() ? "application-x-executable" : it.icon, is);
                if (!ic) ic = Draw::ThemeIcon("application-x-executable", is);
                int ix = b.spec.text ? it.rc.x + S(4) : it.rc.x + (it.rc.w - is) / 2;
                Draw::Icon(cr, ic, ix + off, it.rc.y + (it.rc.h - is) / 2 + off, is);
                if (b.spec.text) {
                    // the bar's own text colour: the clock's
                    Rect tr{ ix + is + S(4), it.rc.y, it.rc.right() - (ix + is + S(4)), it.rc.h };
                    Skin::BarLabel(cr, tr, it.text, Draw::Left);
                }
            }
            if (b.rcChevron.w) BarText(cr, b.rcChevron, "\xC2\xBB");
            if ((int)bi == dropBand) {
                // files dragged over it: a frame shows where they go
                cairo_save(cr);
                cairo_set_source_rgba(cr, 1, 1, 1, 0.9);
                cairo_set_line_width(cr, S(2));
                double d[] = { (double)S(3), (double)S(2) };
                cairo_set_dash(cr, d, 2, 0);
                cairo_rectangle(cr, b.rc.x + S(1), b.rc.y + S(2), b.rc.w - S(2), b.rc.h - S(4));
                cairo_stroke(cr);
                cairo_restore(cr);
            }   // »
        }
    }

    bool pressedBand = false;

    // A toolbar's button or chevron under the point: band index, item (-2 for the chevron).
    bool BandAt(int x, int y, int& band, int& item)
    {
        for (size_t bi = 0; bi < bands.size(); ++bi) {
            const Band& b = bands[bi];
            if (!b.rc.contains(x, y)) continue;
            band = (int)bi;
            item = -1;
            if (b.rcChevron.w && b.rcChevron.contains(x, y)) item = -2;
            for (size_t i = 0; i < b.items.size(); ++i) if (b.items[i].rc.w && b.items[i].rc.contains(x, y)) item = (int)i;
            return true;
        }
        return false;
    }

    void BandMenu(int bi, int rx, int ry)
    {
        Band& b = bands[bi];
        std::string folder = b.spec.folder;
        auto edit = [folder](std::function<void(Toolbars::Spec&)> f) {
            auto v = Toolbars::Load();
            for (auto& sp : v) if (sp.folder == folder) f(sp);
            Toolbars::Save(v);
        };
        MenuItem text; text.text = "Show Text"; text.check = b.spec.text ? 1 : 0;
        text.action = [edit] { edit([](Toolbars::Spec& sp) { sp.text = !sp.text; sp.width = 0; }); };
        MenuItem title; title.text = "Show Title"; title.check = b.spec.title ? 1 : 0;
        title.action = [edit] { edit([](Toolbars::Spec& sp) { sp.title = !sp.title; }); };
        std::string dir = b.dir;
        MenuItem open; open.text = "Open Folder"; open.disabled = folder == ":links";
        open.action = [dir] { Apps::Open(dir); };
        MenuItem close; close.text = "Close Toolbar"; close.action = [folder] { Toolbars::Toggle(folder); };
        MenuItem tb; tb.text = "Toolbars"; tb.submenu = [this] { return ToolbarsMenu(); };
        Popups::ShowMenu({ text, title, MenuItem::Sep(), open, MenuItem::Sep(), tb, close }, rx, ry, g_edge == BOTTOM);
    }

    std::vector<MenuItem> ToolbarsMenu()
    {
        std::vector<MenuItem> v;
        for (const char* f : { ":links", ":desktop", ":quicklaunch" }) {
            MenuItem m;
            m.text = Toolbars::BuiltinTitle(f);
            m.check = Toolbars::Has(f) ? 1 : 0;
            std::string folder = f;
            m.action = [folder] { Toolbars::Toggle(folder); };
            v.push_back(m);
        }
        for (auto& sp : Toolbars::Load()) {
            if (Toolbars::BuiltinTitle(sp.folder)) continue;
            MenuItem m;
            m.text = sp.folder.substr(sp.folder.find_last_of('/') + 1);
            m.check = 1;
            std::string folder = sp.folder;
            m.action = [folder] { Toolbars::Toggle(folder); };
            v.push_back(m);
        }
        v.push_back(MenuItem::Sep());
        MenuItem nt; nt.text = "New Toolbar...";
        nt.action = [] {
            char exe[4096];
            ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
            if (n <= 0) return;
            exe[n] = 0;
            std::string esc;
            for (char c : std::string(exe)) { if (c == '\'') esc += "'\\''"; else esc += c; }
            Apps::Spawn("'" + esc + "' --new-toolbar");
        };
        v.push_back(nt);
        return v;
    }

    void ReloadBands()
    {
        bands = LoadBands();
        hotBand = hotItem = -1;
        Layout();
        redraw();
        Floaters();
    }

    void Floaters();   // the floating toolbars' windows, matched to the settings

    // Dragging a toolbar by its grip: it changes places with the toolbar it is dragged over,
    // and floats off in its own window if it is let go well away from the bar.
    void MoveBand(int lx, int ly, int rx, int ry)
    {
        Rect b = BarRect();
        int m = S(48);
        bool far = rx < b.x - m || rx >= b.right() + m || ry < b.y - m || ry >= b.bottom() + m;
        if (far != floatHint) {
            floatHint = far;
            XChangeActivePointerGrab(dpy, ButtonReleaseMask | PointerMotionMask,
                                     XCreateFontCursor(dpy, far ? XC_plus : XC_fleur), CurrentTime);
        }
        if (far) return;
        // over the far side of the task buttons: it goes to the other group, the toolbars that sit
        // against the clock (or back next to the Start button)
        {
            int a = Vert() ? ly : lx, lo = Vert() ? rcTasks.y : rcTasks.x, len = Vert() ? rcTasks.h : rcTasks.w;
            bool& r = bands[dragBand].spec.right;
            bool want = r;
            if (a >= lo + len * 2 / 3 || (len <= 0 && a > (Vert() ? rcBands.bottom() : rcBands.right()))) want = true;
            else if (a <= lo + len / 3 && a >= lo - S(4)) want = false;
            if (a < lo && !r) want = false;
            if (want != r) {
                r = want;
                // first in the right group (by the tasks), last in the left one
                Band moving = std::move(bands[dragBand]);
                bands.erase(bands.begin() + dragBand);
                size_t at = 0;
                if (want) { while (at < bands.size() && !bands[at].spec.right) ++at; }
                else { while (at < bands.size() && !bands[at].spec.right) ++at; }
                bands.insert(bands.begin() + at, std::move(moving));
                dragBand = (int)at;
                Layout();
                redraw();
                return;
            }
        }
        for (size_t i = 0; i < bands.size(); ++i) {
            if ((int)i == dragBand || bands[i].spec.right != bands[dragBand].spec.right) continue;
            const Rect& r = bands[i].rc;
            bool over = Vert() ? ly >= r.y && ly < r.bottom() : lx >= r.x && lx < r.right();
            if (!over) continue;
            // past the other toolbar's middle: swap them
            bool past = Vert() ? ((int)i < dragBand ? ly < r.y + r.h / 2 : ly >= r.y + r.h / 2)
                               : ((int)i < dragBand ? lx < r.x + r.w / 2 : lx >= r.x + r.w / 2);
            if (!past) continue;
            Band moving = std::move(bands[dragBand]);
            bands.erase(bands.begin() + dragBand);
            bands.insert(bands.begin() + i, std::move(moving));
            dragBand = (int)i;
            Layout();
            redraw();
            break;
        }
    }

    void EndMoveBand(int rx, int ry)
    {
        std::string folder = bands[dragBand].spec.folder;
        if (floatHint) {
            int fx = rx - S(30), fy = ry - S(12);
            Toolbars::Edit(folder, [&](Toolbars::Spec& sp) { sp.floating = true; sp.fx = fx; sp.fy = fy; sp.fw = sp.fh = 0; });
        } else {
            std::vector<Toolbars::Spec> docked;
            for (auto& b : bands) docked.push_back(b.spec);
            Toolbars::SaveDocked(docked);
        }
        floatHint = false;
        ReloadBands();
    }

    bool Fits(const Rect& r) const { return r.right() <= rcTasks.right() && r.bottom() <= rcTasks.bottom() + S(2); }

    // The edge of the bar that faces the screen: drag it to resize an unlocked bar.
    bool OnSizeEdge(int x, int y) const
    {
        int t = S(4);
        switch (g_edge) {
        case TOP: return y >= h - t;
        case LEFT: return x >= w - t;
        case RIGHT: return x < t;
        default: return y < t;
        }
    }

    void ApplyGeometry()
    {
        Panel::OnScreenChange();
    }

    // Moving: the bar goes to the edge the pointer is nearest, the screen cut by its diagonals.
    void DragTo(int rx, int ry)
    {
        Rect s = X::ScreenRect();
        if (drag == DRAG_MOVE) {
            double fx = (double)(rx - s.x) / s.w, fy = (double)(ry - s.y) / s.h;
            double d[4] = { 1 - fy, fy, fx, 1 - fx };   // bottom, top, left, right
            int best = 0;
            for (int i = 1; i < 4; ++i) if (d[i] < d[best]) best = i;
            if (best != g_edge) { g_edge = (Edge)best; ApplyGeometry(); }
            return;
        }
        int t = g_edge == TOP ? ry - s.y : g_edge == LEFT ? rx - s.x : g_edge == RIGHT ? s.right() - rx : s.bottom() - ry;
        if (Vert()) {
            int vw = std::clamp((int)std::lround(t / (S(1000) / 1000.0)), 48, (int)(s.w / 2 / (S(1000) / 1000.0)));
            if (vw != g_vwidth) { g_vwidth = vw; ApplyGeometry(); }
        } else {
            int rows = std::clamp((t + RowH() / 2) / RowH(), 1, std::max(1, s.h / 2 / RowH()));
            if (rows != g_rows) { g_rows = rows; ApplyGeometry(); }
        }
    }

    bool OnBandEnd(int x, int y) const
    {
        if (Vert()) return false;
        for (auto& b : bands) if (!b.spec.right && y >= 0 && y < h && x >= b.rc.right() - S(4) && x < b.rc.right() + S(3)) return true;
        return false;
    }

    void SetSizeCursor(bool on)
    {
        if (on == sizeCursorOn) return;
        sizeCursorOn = on;
        if (sizeCursor) XFreeCursor(dpy, sizeCursor);
        sizeCursor = on ? XCreateFontCursor(dpy, Vert() ? XC_sb_h_double_arrow : XC_sb_v_double_arrow) : 0;
        XDefineCursor(dpy, win, on ? sizeCursor : X::Arrow());
    }

    int HitTest(int x, int y)
    {
        if (rcStart.contains(x, y)) return HIT_START;
        for (auto& b : bands) if (b.rc.contains(x, y)) return HIT_BAND;
        if (rcTray.contains(x, y)) return HIT_TRAY;
        for (size_t i = 0; i < btn.size(); ++i)
            if (btn[i].contains(x, y) && Fits(btn[i])) return (int)i;
        return HIT_NONE;
    }

    // Vista's orb is taller than the bar: RetroBar shows it whole in a click-through window
    // of its own. With a compositor the window has real transparency; without one its shape
    // is cut from the picture's alpha.
    Window orb = 0;
    int orbState = -1, orbW = 0, orbH = 0;
    bool orbArgb = false;

    void DestroyOrb()
    {
        if (orb) XDestroyWindow(dpy, orb);
        orb = 0;
        orbState = -1;
    }

    void UpdateOrb()
    {
        int w, hh;
        if (!Skin::FloatingStart(w, hh) || !win) { DestroyOrb(); return; }
        int state = (StartMenu::IsVisible() ? Skin::Checked : 0) | (hot == HIT_START ? Skin::Hover : 0);
        int bx = 0, by = 0;
        Window child;
        XTranslateCoordinates(dpy, win, root, 0, 0, &bx, &by, &child);
        int x = bx + rcStart.x + (rcStart.w - w) / 2, y = by + rcStart.y + (rcStart.h - hh) / 2;
        if (orb && (w != orbW || hh != orbH)) DestroyOrb();
        if (!orb) {
            orbArgb = XGetSelectionOwner(dpy, X::A("_NET_WM_CM_S0")) != None;
            XVisualInfo vi{};
            XSetWindowAttributes a{};
            a.override_redirect = True;
            a.border_pixel = 0;
            a.background_pixmap = None;
            unsigned long mask = CWOverrideRedirect | CWBorderPixel | CWBackPixmap;
            Visual* vis = CopyFromParent;
            int depth = CopyFromParent;
            if (orbArgb && XMatchVisualInfo(dpy, DefaultScreen(dpy), 32, TrueColor, &vi)) {
                vis = vi.visual;
                depth = 32;
                a.colormap = XCreateColormap(dpy, root, vi.visual, AllocNone);
                mask |= CWColormap;
            } else {
                orbArgb = false;
            }
            orb = XCreateWindow(dpy, root, x, y, w, hh, 0, depth, InputOutput, vis, mask, &a);
            XStoreName(dpy, orb, "xpshell start orb");
            // clicks fall through to the bar beneath
            XShapeCombineRectangles(dpy, orb, ShapeInput, 0, 0, nullptr, 0, ShapeSet, Unsorted);
            orbW = w;
            orbH = hh;
            XMapWindow(dpy, orb);
            orbState = -1;
        }
        XMoveWindow(dpy, orb, x, y);
        XRaiseWindow(dpy, orb);
        if (state == orbState) return;
        orbState = state;

        cairo_surface_t* img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, hh);
        cairo_t* cr = cairo_create(img);
        Skin::PaintFloatingStart(cr, Rect{ 0, 0, w, hh }, state);
        cairo_destroy(cr);
        cairo_surface_flush(img);
        unsigned char* px = cairo_image_surface_get_data(img);
        int stride = cairo_image_surface_get_stride(img);
        if (!orbArgb) {
            // 1-bit shape from the alpha; the visible pixels are shown at full strength
            std::vector<XRectangle> rects;
            for (int yy = 0; yy < hh; ++yy) {
                uint32_t* row = (uint32_t*)(px + (size_t)yy * stride);
                for (int xx = 0; xx < w;) {
                    while (xx < w && (row[xx] >> 24) < 110) ++xx;
                    int x0 = xx;
                    while (xx < w && (row[xx] >> 24) >= 110) {
                        uint32_t p = row[xx], al = p >> 24;
                        auto u = [&](uint32_t c) { return std::min<uint32_t>(255, c * 255 / al); };
                        row[xx] = 0xff000000u | (u((p >> 16) & 255) << 16) | (u((p >> 8) & 255) << 8) | u(p & 255);
                        ++xx;
                    }
                    if (xx > x0) rects.push_back(XRectangle{ (short)x0, (short)yy, (unsigned short)(xx - x0), 1 });
                }
            }
            XShapeCombineRectangles(dpy, orb, ShapeBounding, 0, 0, rects.data(), (int)rects.size(), ShapeSet, Unsorted);
        }
        XWindowAttributes wa;
        XGetWindowAttributes(dpy, orb, &wa);
        Pixmap pm = XCreatePixmap(dpy, orb, w, hh, wa.depth);
        XImage* xi = XCreateImage(dpy, wa.visual, wa.depth, ZPixmap, 0, (char*)px, w, hh, 32, stride);
        GC gc = XCreateGC(dpy, pm, 0, nullptr);
        XPutImage(dpy, pm, gc, xi, 0, 0, 0, 0, w, hh);
        XFreeGC(dpy, gc);
        xi->data = nullptr;
        XDestroyImage(xi);
        XSetWindowBackgroundPixmap(dpy, orb, pm);
        XClearWindow(dpy, orb);
        XFreePixmap(dpy, pm);
        cairo_surface_destroy(img);
    }

    void PaintStart(cairo_t* cr)
    {
        bool down = StartMenu::IsVisible();
        bool hl = hot == HIT_START;
        Rect r = rcStart;
        if (orb) UpdateOrb();
        if (Skin::Gtk()) { Skin::StartButton(cr, r, (down ? Skin::Checked : 0) | (hl ? Skin::Hover : 0)); return; }
        double rad = r.h / 2.0 + S(4);
        cairo_save(cr);
        // Square left edge, rounded right edge like XP.
        cairo_new_path(cr);
        cairo_move_to(cr, r.x, r.y);
        cairo_line_to(cr, r.right() - rad, r.y);
        cairo_arc(cr, r.right() - rad, r.y + rad, rad, -M_PI / 2, 0);
        cairo_line_to(cr, r.right(), r.bottom());
        cairo_line_to(cr, r.x, r.bottom());
        cairo_close_path(cr);
        cairo_clip(cr);
        if (down)    Draw::Gradient3(cr, r, C(0x2A7A2A), C(0x246E24), C(0x2F862F), 0.5);
        else if (hl) Draw::Gradient3(cr, r, C(0x6CC86C), C(0x47B047), C(0x349334), 0.45);
        else         Draw::Gradient3(cr, r, C(0x5BB85B), C(0x389E38), C(0x2A822A), 0.45);
        Draw::HLine(cr, r.x, r.right(), r.y, C(0x8AD68A));
        cairo_restore(cr);
        Rect tr = r;
        tr.x += S(14);
        tr.w -= S(14);
        if (down) { tr.x += 1; tr.y += 1; }
        Draw::ShadowText(cr, "start", tr, S(18), C(0xFFFFFF), C(0x164A16), Draw::Left, true, true);
    }

    void PaintTask(cairo_t* cr, size_t i)
    {
        Rect r = btn[i];
        if (!Fits(r)) return;
        auto& t = tasks[i];
        bool act = t.win == active && !t.minimized;
        bool hl = hot == (int)i;
        if (Skin::Gtk()) {
            cairo_surface_t* ic = t.icon ? t.icon : Draw::ThemeIcon("application-x-executable", S(16));
            Skin::TaskButton(cr, r, (act ? Skin::Checked : 0) | (hl ? Skin::Hover : 0), t.attention, ic, t.title);
            return;
        }
        if (t.attention && !act) Draw::RoundFill(cr, r, S(3), C(0xF29E2C), C(0xA86008));
        else if (act) Draw::RoundFill(cr, r, S(3), C(0x1E4FB8), C(0x103488));
        else {
            Draw::RoundFill(cr, r, S(3), hl ? C(0x5396F8) : C(0x3C81F3), C(0x1B4CC0));
            Draw::HLine(cr, r.x + S(2), r.right() - S(2), r.y + 1, hl ? C(0x8CBAFF) : C(0x6EA4F8));
        }
        int is = S(16), off = act ? 1 : 0;
        int ix = r.x + S(6) + off, iy = r.y + (r.h - is) / 2 + off;
        cairo_surface_t* ic = t.icon ? t.icon : Draw::ThemeIcon("application-x-executable", is);
        Draw::Icon(cr, ic, ix, iy, is);
        Rect tr{ ix + is + S(5), r.y + off, r.right() - S(5) - (ix + is + S(5)), r.h };
        Draw::ShadowText(cr, t.title, tr, S(11), C(0xFFFFFF), act ? C(0x0E2C70) : C(0x1B4CB0));
    }

    void PaintTray(cairo_t* cr)
    {
        Rect r = rcTray;
        Rect tr = rcClock;
        bool vert = Vert();
        if (Skin::Gtk()) {
            Rect tb = vert ? Rect{ r.x, r.y + S(2), r.w, r.h - S(2) } : Rect{ r.x + S(2), r.y, r.w - S(2), r.h };
            Oriented(cr, tb, [](cairo_t* c, Rect q) { Skin::Tray(c, q); });
            Skin::Clock(cr, tr, clock);
        } else {
            Oriented(cr, r, [](cairo_t* c, Rect q) {
                Draw::Gradient3(c, q, C(0x2BA7F2), C(0x1391EB), C(0x0E76DA), 0.45);
                Draw::VLine(c, q.x, q.y, q.bottom(), C(0x0F46AE));
                Draw::VLine(c, q.x + 1, q.y, q.bottom(), C(0x6CC6F8));
                Draw::HLine(c, q.x, q.right(), q.y, C(0x7FD2FA));
            });
            Draw::ShadowText(cr, clock, tr, S(11), C(0xFFFFFF), C(0x0B50A8), Draw::Center);
        }

        for (auto* it : Sni::Items()) {
            if (!it->rc.w) continue;
            cairo_surface_t* ic = it->icon ? it->icon : Draw::ThemeIcon("application-x-executable", TraySide());
            Draw::Icon(cr, ic, it->rc.x, it->rc.y, TraySide());
        }

        if (rcChevron.w && Skin::Gtk()) {
            Rect cr2 = Vert() ? Rect{ rcChevron.x - S(4), rcChevron.y - S(2), rcChevron.w + S(8), rcChevron.h + S(4) }
                              : Rect{ rcChevron.x - S(2), S(3), rcChevron.w + S(4), h - S(6) };
            Skin::Chevron(cr, cr2, expanded, false);
        } else if (rcChevron.w) {
            // XP's round "show hidden icons" button: << when collapsed, >> when expanded.
            Rect c = rcChevron;
            double cx = c.x + c.w / 2.0, cy = c.y + c.h / 2.0, rad = c.w / 2.0;
            cairo_pattern_t* p = cairo_pattern_create_linear(0, c.y, 0, c.bottom());
            cairo_pattern_add_color_stop_rgb(p, 0, 0.62, 0.86, 0.99);
            cairo_pattern_add_color_stop_rgb(p, 1, 0.16, 0.52, 0.90);
            cairo_new_path(cr);   // text drawing leaves a current point behind
            cairo_arc(cr, cx, cy, rad - 0.5, 0, 2 * M_PI);
            cairo_set_source(cr, p);
            cairo_fill_preserve(cr);
            cairo_pattern_destroy(p);
            cairo_set_source_rgb(cr, 0.10, 0.36, 0.75);
            cairo_set_line_width(cr, 1);
            cairo_stroke(cr);
            cairo_set_source_rgb(cr, 1, 1, 1);
            cairo_set_line_width(cr, std::max(1.4, S(2) * 0.75));
            double d = expanded ? 1 : -1, a = rad * 0.32;
            cairo_new_path(cr);
            for (double off : { -a * 0.9, a * 0.9 }) {
                cairo_move_to(cr, cx + off - d * a, cy - a);
                cairo_line_to(cr, cx + off + d * a * 0.2, cy);
                cairo_line_to(cr, cx + off - d * a, cy + a);
            }
            cairo_stroke(cr);
        }
    }

    Sni::Item* SniAt(int x, int y)
    {
        for (auto* it : Sni::Items()) {
            Rect r = it->rc;
            r.x -= TrayGap() / 2; r.w += TrayGap();
            r.y -= TrayGap() / 2; r.h += TrayGap();
            if (it->rc.w && r.contains(x, y)) return it;
        }
        return nullptr;
    }

    void ArmCollapse()
    {
        if (collapseTimer) Timers::Cancel(collapseTimer);
        collapseTimer = expanded ? Timers::Add(10000, [this] { collapseTimer = 0; expanded = false; Layout(); redraw(); }) : 0;
    }

    void ScreenPoint(int x, int y, int& rx, int& ry)
    {
        Window child;
        XTranslateCoordinates(dpy, win, root, x, y, &rx, &ry, &child);
    }

    // Returns true if the press was on the tray's own controls.
    bool TrayPress(XButtonEvent& b)
    {
        if (rcChevron.w) {
            Rect hit{ rcChevron.x - S(3), rcChevron.y - S(3), rcChevron.w + S(6), rcChevron.h + S(6) };
            if (hit.contains(b.x, b.y)) {
                if (b.button == 1) { expanded = !expanded; ArmCollapse(); Layout(); redraw(); }
                return true;
            }
        }
        Sni::Item* it = SniAt(b.x, b.y);
        if (!it) return false;
        Tooltip::Hide();
        int rx, ry;
        ScreenPoint(it->rc.x + it->rc.w / 2, 0, rx, ry);
        switch (b.button) {
        case 1: Sni::Activate(it, rx, ry); break;
        case 2: Sni::SecondaryActivate(it, rx, ry); break;
        case 3: Sni::ContextMenu(it, rx, ry); break;
        case 4: Sni::Scroll(it, -120); break;
        case 5: Sni::Scroll(it, 120); break;
        }
        if (expanded) ArmCollapse();
        return true;
    }

    void TrayHover(int x, int y)
    {
        Sni::Item* it = SniAt(x, y);
        if (it == hoverSni) return;
        hoverSni = it;
        Tooltip::Hide();
        if (tipTimer) { Timers::Cancel(tipTimer); tipTimer = 0; }
        if (!it) return;
        if (expanded) ArmCollapse();
        tipTimer = Timers::Add(500, [this] {
            tipTimer = 0;
            if (!hoverSni) return;
            // Only show it if the item still exists.
            for (auto* i : Sni::Items()) {
                if (i != hoverSni) continue;
                int rx, ry;
                ScreenPoint(i->rc.x + i->rc.w / 2, 0, rx, ry);
                if (g_edge == BOTTOM) Tooltip::Show(i->tip, rx, ry - S(2));
                else {
                    int bx, by;
                    ScreenPoint(i->rc.x + i->rc.w / 2, i->rc.bottom(), bx, by);
                    Tooltip::Show(i->tip, g_edge == LEFT ? bx + w : bx, g_edge == TOP ? by + S(30) : by - i->rc.h - S(2));
                }
            }
        });
    }

    // Paint into a pixmap and make it the window background: tray icons with a
    // ParentRelative background then show the tray gradient behind them.
    void redraw() override
    {
        if (!win || !mapped) return;
        if (!bg || bgW != w || bgH != h) {
            if (bg) XFreePixmap(dpy, bg);
            bg = XCreatePixmap(dpy, win, w, h, DefaultDepth(dpy, scr));
            bgW = w; bgH = h;
            trayMoved = true;
        }
        cairo_surface_t* s = cairo_xlib_surface_create(dpy, bg, DefaultVisual(dpy, scr), w, h);
        cairo_t* cr = cairo_create(s);
        paint(cr);
        cairo_destroy(cr);
        cairo_surface_flush(s);
        cairo_surface_destroy(s);
        XSetWindowBackgroundPixmap(dpy, win, bg);
        XClearWindow(dpy, win);
        if (trayMoved) {
            for (auto& t : tray) if (t.visible) XClearArea(dpy, t.win, 0, 0, 0, 0, True);
            trayMoved = false;
        }
        XFlush(dpy);
    }

    static bool XembedMapped(Window icon)
    {
        auto v = X::Cardinals(icon, X::A("_XEMBED_INFO"));
        return v.size() < 2 || (v[1] & 1);   // XEMBED_MAPPED; no property means "show it"
    }

    void AcquireTray()
    {
        char name[64];
        snprintf(name, sizeof(name), "_NET_SYSTEM_TRAY_S%d", scr);
        Atom sel = X::A(name);
        if (XGetSelectionOwner(dpy, sel) != None) {
            fprintf(stderr, "xpshell: another system tray is already running; tray icons stay there\n");
            return;
        }
        long orientation = 0;   // horizontal
        XChangeProperty(dpy, win, X::A("_NET_SYSTEM_TRAY_ORIENTATION"), XA_CARDINAL, 32, PropModeReplace,
                        (unsigned char*)&orientation, 1);
        long visual = (long)XVisualIDFromVisual(DefaultVisual(dpy, scr));
        XChangeProperty(dpy, win, X::A("_NET_SYSTEM_TRAY_VISUAL"), XA_VISUALID, 32, PropModeReplace,
                        (unsigned char*)&visual, 1);
        long icon = TraySide();
        XChangeProperty(dpy, win, X::A("_NET_SYSTEM_TRAY_ICON_SIZE"), XA_CARDINAL, 32, PropModeReplace,
                        (unsigned char*)&icon, 1);
        XSetSelectionOwner(dpy, sel, win, CurrentTime);
        if (XGetSelectionOwner(dpy, sel) != win) return;
        trayOwner = true;
        XEvent ev{};
        ev.xclient.type = ClientMessage;
        ev.xclient.window = root;
        ev.xclient.message_type = X::A("MANAGER");
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = CurrentTime;
        ev.xclient.data.l[1] = (long)sel;
        ev.xclient.data.l[2] = (long)win;
        XSendEvent(dpy, root, False, StructureNotifyMask, &ev);
        XFlush(dpy);
    }

    void Dock(Window icon)
    {
        for (auto& t : tray) if (t.win == icon) return;
        XSelectInput(dpy, icon, StructureNotifyMask | PropertyChangeMask);
        XAddToSaveSet(dpy, icon);          // if we exit, icons go back to the root instead of dying
        XReparentWindow(dpy, icon, win, 0, 0);
        bool vis = XembedMapped(icon);
        tray.push_back(TrayIcon{ icon, vis });
        Layout();
        if (vis) XMapRaised(dpy, icon);
        XEvent ev{};
        ev.xclient.type = ClientMessage;
        ev.xclient.window = icon;
        ev.xclient.message_type = X::A("_XEMBED");
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = (long)X::Now();
        ev.xclient.data.l[1] = 0;          // XEMBED_EMBEDDED_NOTIFY
        ev.xclient.data.l[3] = (long)win;
        ev.xclient.data.l[4] = 0;          // protocol version
        XSendEvent(dpy, icon, False, NoEventMask, &ev);
        redraw();
    }

    void Undock(Window icon)
    {
        auto it = std::find_if(tray.begin(), tray.end(), [&](const TrayIcon& t) { return t.win == icon; });
        if (it == tray.end()) return;
        tray.erase(it);
        Layout();
        redraw();
    }

    void TrayEvent(XEvent& ev)
    {
        switch (ev.type) {
        case DestroyNotify: Undock(ev.xdestroywindow.window); break;
        case ReparentNotify:
            if (ev.xreparent.parent != win) Undock(ev.xreparent.window);
            break;
        case ConfigureNotify:
            // Icons may try to resize themselves; keep them the tray size.
            for (auto& t : tray)
                if (t.win == ev.xconfigure.window && (ev.xconfigure.width != TraySide() || ev.xconfigure.height != TraySide()))
                    XResizeWindow(dpy, t.win, TraySide(), TraySide());
            break;
        }
    }

    void TrayInfoChanged(Window icon)
    {
        for (auto& t : tray) {
            if (t.win != icon) continue;
            bool vis = XembedMapped(icon);
            if (vis == t.visible) return;
            t.visible = vis;
            if (vis) XMapRaised(dpy, icon); else XUnmapWindow(dpy, icon);
            Layout();
            redraw();
            return;
        }
    }

    void paint(cairo_t* cr) override
    {
        Rect all{ 0, 0, w, h };
        Oriented(cr, all, [](cairo_t* c, Rect q) {
            if (Skin::Gtk()) { Skin::Bar(c, q); return; }
            Draw::Gradient3(c, q, C(0x3D8CF5), C(0x245EDC), C(0x1B48C0), 0.3);
            Draw::HLine(c, q.x, q.right(), q.y, C(0x0E3A9E));
            Draw::HLine(c, q.x, q.right(), q.y + 1, C(0x6AA8FA));
        });
        if (!g_locked) {
            // grips before the tasks (and the toolbars), as on an unlocked XP taskbar
            if (Vert()) Gripper(cr, Rect{ S(4), rcTasks.y - S(7), w - S(8), S(4) }, false);
            else Gripper(cr, Rect{ rcTasks.x - S(7), S(4), S(4), h - S(8) }, true);
        }
        PaintStart(cr);
        PaintBands(cr);
        for (size_t i = 0; i < tasks.size() && i < btn.size(); ++i) PaintTask(cr, i);
        PaintTray(cr);
    }

    void ClickTask(int i)
    {
        auto& t = tasks[i];
        if (t.win == active && !t.minimized) X::Minimize(t.win);
        else X::Activate(t.win);
    }

    void TaskMenu(int i, int rx, int ry)
    {
        Window win = tasks[i].win;
        bool minimized = tasks[i].minimized;
        bool maxed = X::HasState(win, "_NET_WM_STATE_MAXIMIZED_VERT") && X::HasState(win, "_NET_WM_STATE_MAXIMIZED_HORZ");
        std::vector<MenuItem> m;
        MenuItem restore; restore.text = "Restore"; restore.disabled = !(minimized || maxed);
        restore.action = [win, maxed] { if (maxed) X::SetMaximized(win, false); X::Activate(win); };
        MenuItem minimize; minimize.text = "Minimize"; minimize.disabled = minimized;
        minimize.action = [win] { X::Minimize(win); };
        MenuItem maximize; maximize.text = "Maximize"; maximize.disabled = maxed;
        maximize.action = [win] { X::Activate(win); X::SetMaximized(win, true); };
        MenuItem close; close.text = "Close"; close.bold = true;
        close.action = [win] { X::Close(win); };
        m = { restore, minimize, maximize, MenuItem::Sep(), close };
        Popups::ShowMenu(m, rx, ry, true);
    }

    void BarMenu(int rx, int ry)
    {
        MenuItem desk; desk.text = "Show the Desktop"; desk.action = [] { X::SetShowingDesktop(!X::ShowingDesktop()); };
        MenuItem tm; tm.text = "Task Manager";
        tm.action = [] {
            Apps::Spawn("mate-system-monitor || gnome-system-monitor || xfce4-taskmanager || "
                        "x-terminal-emulator -e top");
        };
        MenuItem run; run.text = "Run..."; run.action = [] { Session::ShowRun(); };
        MenuItem theme; theme.text = "Theme";
        theme.submenu = [] {
            std::vector<MenuItem> v, retro;   // RetroBar's taskbar styles go in a submenu of their own
            std::string current = Skin::Theme().name;
            for (auto& e : XpTheme::Available()) {
                MenuItem t; t.text = e.name; t.check = e.name == current ? 2 : 0;
                std::string spec = e.dir.empty() ? e.name : e.dir, name = e.name;
                t.action = [spec, name] {
                    std::string err;
                    if (!Skin::Load(spec, err)) { fprintf(stderr, "xpshell: %s\n", err.c_str()); return; }
                    XpTheme::SetSetting("Theme", name);
                    Panel::OnScreenChange();   // the new theme's bar may be taller or shorter
                    Panel::Update();
                    RepaintAll();
                };
                (e.dir.compare(0, 9, "retrobar:") == 0 ? retro : v).push_back(t);
            }
            if (!retro.empty()) {
                MenuItem sub;
                sub.text = "RetroBar";
                sub.check = std::any_of(retro.begin(), retro.end(), [](const MenuItem& m) { return m.check != 0; }) ? 2 : 0;
                sub.submenu = [retro] { return retro; };
                v.push_back(MenuItem::Sep());
                v.push_back(sub);
            }
            return v;
        };
        MenuItem start; start.text = "Start Menu";
        start.submenu = [] { return StartMenu::StyleMenu(); };
        MenuItem toolbars; toolbars.text = "Toolbars"; toolbars.submenu = [this] { return ToolbarsMenu(); };
        MenuItem lock; lock.text = "Lock the Taskbar"; lock.check = g_locked ? 1 : 0;
        lock.action = [] { g_locked = !g_locked; SaveGeometry(); Panel::OnScreenChange(); };
        std::vector<MenuItem> m = { toolbars, MenuItem::Sep(), desk, tm, run, MenuItem::Sep(), theme, start, MenuItem::Sep(), lock };
        if (!g_sessionMode) {
            MenuItem ex; ex.text = "Exit xpshell"; ex.action = [] { g_quit = true; };
            m.push_back(MenuItem::Sep());
            m.push_back(ex);
        }
        Popups::ShowMenu(m, rx, ry, true);
    }

    void onEvent(XEvent& ev) override
    {
        if (dnd.Handle(ev)) return;
        switch (ev.type) {
        case Expose: if (ev.xexpose.count == 0) redraw(); break;
        case ClientMessage:
            if (ev.xclient.message_type == X::A("_NET_SYSTEM_TRAY_OPCODE") && ev.xclient.data.l[1] == 0)
                Dock((Window)ev.xclient.data.l[2]);       // SYSTEM_TRAY_REQUEST_DOCK
            break;
        case SelectionClear:
            trayOwner = false;
            break;
        case ConfigureNotify:
            if (ev.xconfigure.width != w || ev.xconfigure.height != h) {
                w = ev.xconfigure.width; h = ev.xconfigure.height; Layout(); redraw();
            }
            break;
        case MotionNotify: {
            if (drag == DRAG_BANDMOVE) { MoveBand(ev.xmotion.x, ev.xmotion.y, ev.xmotion.x_root, ev.xmotion.y_root); break; }
            if (drag == DRAG_BAND) {
                // the band's right end follows the pointer
                Band& b = bands[dragBand];
                int nw = std::max(GripW() + S(24), ev.xmotion.x - b.rc.x);
                b.spec.width = (int)std::lround(nw / (S(1000) / 1000.0));
                Layout();
                redraw();
                break;
            }
            if (drag != DRAG_NONE) { DragTo(ev.xmotion.x_root, ev.xmotion.y_root); break; }
            {
                int bi = -1, it = -1;
                BandAt(ev.xmotion.x, ev.xmotion.y, bi, it);
                if (it < 0) bi = -1;
                if (bi != hotBand || it != hotItem) {
                    hotBand = bi;
                    hotItem = it;
                    redraw();
                    Tooltip::Hide();
                    if (bandTipTimer) { Timers::Cancel(bandTipTimer); bandTipTimer = 0; }
                    if (bi >= 0) bandTipTimer = Timers::Add(500, [this] {
                        bandTipTimer = 0;
                        if (hotBand < 0 || hotItem < 0) return;
                        const BandButton& b = bands[hotBand].items[hotItem];
                        int rx, ry;
                        ScreenPoint(b.rc.x + b.rc.w / 2, b.rc.y, rx, ry);
                        Tooltip::Show(b.text, rx, g_edge == TOP ? ry + h + S(24) : ry - S(2));
                    });
                }
            }
            SetSizeCursor(!g_locked && (OnSizeEdge(ev.xmotion.x, ev.xmotion.y) || OnBandEnd(ev.xmotion.x, ev.xmotion.y)));
            TrayHover(ev.xmotion.x, ev.xmotion.y);
            int ht = HitTest(ev.xmotion.x, ev.xmotion.y);
            if (ht != hot) { hot = ht; redraw(); }
            break;
        }
        case LeaveNotify:
            hot = HIT_NONE;
            hotBand = hotItem = -1;
            if (bandTipTimer) { Timers::Cancel(bandTipTimer); bandTipTimer = 0; }
            TrayHover(-1, -1);
            redraw();
            break;
        case ButtonRelease:
            if (drag == DRAG_BANDMOVE && ev.xbutton.button == 1) {
                drag = DRAG_NONE;
                XUngrabPointer(dpy, CurrentTime);
                EndMoveBand(ev.xbutton.x_root, ev.xbutton.y_root);
                break;
            }
            if (drag == DRAG_BAND && ev.xbutton.button == 1) {
                drag = DRAG_NONE;
                XUngrabPointer(dpy, CurrentTime);
                int keep = bands[dragBand].spec.width;
                std::string folder = bands[dragBand].spec.folder;
                auto v = Toolbars::Load();
                for (auto& sp : v) if (sp.folder == folder) sp.width = keep;
                Toolbars::Save(v);
                break;
            }
            if (drag != DRAG_NONE && ev.xbutton.button == 1) {
                drag = DRAG_NONE;
                XUngrabPointer(dpy, CurrentTime);
                SaveGeometry();
                SetSizeCursor(false);
            }
            if (pressedBand && ev.xbutton.button == 1) {
                pressedBand = false;
                int bi = -1, it = -1;
                if (BandAt(ev.xbutton.x, ev.xbutton.y, bi, it) && bi == hotBand && it == hotItem && it >= 0) {
                    const BandButton& bb = bands[bi].items[it];
                    auto act = bb.action;
                    redraw();
                    if (!bb.folder.empty()) {
                        // a folder: its contents drop down from the button, away from the screen edge
                        int sx, sy;
                        ScreenPoint(bb.rc.x, bb.rc.y, sx, sy);
                        Rect bar = BarRect();
                        switch (g_edge) {
                        case TOP: Popups::ShowMenu(FolderContentsMenu(bb.folder), sx, bar.bottom()); break;
                        case LEFT: Popups::ShowMenu(FolderContentsMenu(bb.folder), bar.right(), sy); break;
                        case RIGHT: Popups::ShowMenu(FolderContentsMenu(bb.folder), bar.x - S(180), sy); break;
                        default: Popups::ShowMenu(FolderContentsMenu(bb.folder), sx, bar.y, true); break;
                        }
                    } else if (act) act();
                } else {
                    redraw();
                }
            }
            break;
        case ButtonPress: {
            if (!g_locked && ev.xbutton.button == 1 && !Popups::AnyOpen()) {
                int x = ev.xbutton.x, y = ev.xbutton.y;
                // a toolbar's grip or title moves it (first, as the next grip touches the end of
                // the toolbar before it); its far end resizes it
                for (int pass = 0; pass < 2 && drag == DRAG_NONE; ++pass)
                for (size_t bi = 0; bi < bands.size() && drag == DRAG_NONE; ++bi) {
                    const Band& b = bands[bi];
                    Rect g = b.grip;
                    if (Vert()) { g.x = 0; g.w = w; g.y -= S(2); g.h += S(4); }
                    else { g.x -= S(2); g.w += S(4); g.y = 0; g.h = h; }
                    bool onGrip = pass == 0 && ((b.grip.w && g.contains(x, y)) || (b.rcTitle.w && b.rcTitle.contains(x, y)));
                    bool onEnd = pass == 1 && !Vert() && !b.spec.right && x >= b.rc.right() - S(4) && x < b.rc.right() + S(3) && y >= 0 && y < h;
                    if (onGrip || onEnd) {
                        drag = onGrip ? DRAG_BANDMOVE : DRAG_BAND;
                        dragBand = (int)bi;
                        floatHint = false;
                        XGrabPointer(dpy, win, False, ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync,
                                     None, XCreateFontCursor(dpy, onGrip ? XC_fleur : XC_sb_h_double_arrow), CurrentTime);
                    }
                }
                if (drag != DRAG_NONE) break;
            }
            {
                int bi = -1, it = -1;
                if (BandAt(ev.xbutton.x, ev.xbutton.y, bi, it)) {
                    if (Popups::AnyOpen()) Popups::CloseAll();
                    Tooltip::Hide();
                    if (ev.xbutton.button == 1 && it >= 0) { pressedBand = true; redraw(); break; }
                    if (ev.xbutton.button == 1 && it == -2) {
                        // the chevron: the buttons that did not fit, as a menu
                        std::vector<MenuItem> m;
                        Band& b = bands[bi];
                        for (size_t k = b.shown; k < b.items.size(); ++k) {
                            MenuItem mi; mi.text = b.items[k].text; mi.icon = b.items[k].icon; mi.action = b.items[k].action;
                            if (!b.items[k].folder.empty()) {
                                std::string sub = b.items[k].folder;
                                mi.action = nullptr;
                                mi.submenu = [sub] { return FolderContentsMenu(sub); };
                            }
                            m.push_back(mi);
                        }
                        Popups::ShowMenu(m, ev.xbutton.x_root, ev.xbutton.y_root, g_edge == BOTTOM);
                        break;
                    }
                    if (ev.xbutton.button == 3) { BandMenu(bi, ev.xbutton.x_root, ev.xbutton.y_root); break; }
                }
            }
            if (!g_locked && ev.xbutton.button == 1 && !Popups::AnyOpen()) {
                // an unlocked bar: drag its inner edge to resize it, or an empty spot to move it
                bool edge = OnSizeEdge(ev.xbutton.x, ev.xbutton.y);
                if (edge || HitTest(ev.xbutton.x, ev.xbutton.y) == HIT_NONE) {
                    drag = edge ? DRAG_SIZE : DRAG_MOVE;
                    XGrabPointer(dpy, win, False, ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync,
                                 None, edge ? sizeCursor : XCreateFontCursor(dpy, XC_fleur), CurrentTime);
                    break;
                }
            }
            if (rcTray.contains(ev.xbutton.x, ev.xbutton.y)) {
                if (Popups::AnyOpen()) Popups::CloseAll();
                if (TrayPress(ev.xbutton)) break;
            }
            int ht = HitTest(ev.xbutton.x, ev.xbutton.y);
            if (ev.xbutton.button == 1) {
                if (ht == HIT_START) { StartMenu::Toggle(); break; }
                if (Popups::AnyOpen()) Popups::CloseAll();
                static Time lastTray = 0;
                if (ht == HIT_TRAY) {
                    // Double-click the clock: date/time settings.
                    if (ev.xbutton.time - lastTray < 400)
                        Apps::Spawn("mate-time-admin || gnome-control-center datetime || time-admin");
                    lastTray = ev.xbutton.time;
                }
                if (ht >= 0) ClickTask(ht);
            } else if (ev.xbutton.button == 3) {
                if (Popups::AnyOpen()) Popups::CloseAll();
                if (ht >= 0) TaskMenu(ht, ev.xbutton.x_root, ev.xbutton.y_root);
                else BarMenu(ev.xbutton.x_root, ev.xbutton.y_root);
            } else if (ev.xbutton.button == 4 || ev.xbutton.button == 5) {
                // Scroll wheel over buttons cycles windows, a small Linux convenience.
                if (!tasks.empty()) {
                    int cur = 0;
                    for (size_t i = 0; i < tasks.size(); ++i) if (tasks[i].win == active) cur = (int)i;
                    int n = (int)tasks.size();
                    cur = (cur + (ev.xbutton.button == 5 ? 1 : n - 1)) % n;
                    X::Activate(tasks[cur].win);
                }
            }
            break;
        }
        }
    }

    void Refresh()
    {
        auto list = X::ClientList();
        std::vector<Task> next;
        for (Window wnd : list) {
            if (!X::IsTaskWindow(wnd)) continue;
            Task t;
            t.win = wnd;
            auto it = std::find_if(tasks.begin(), tasks.end(), [&](const Task& o) { return o.win == wnd; });
            if (it != tasks.end()) { t.icon = it->icon; it->icon = nullptr; }
            else {
                // Follow title/state/icon changes of new windows.
                XSelectInput(dpy, wnd, PropertyChangeMask);
                t.icon = X::WindowIcon(wnd, S(16));
            }
            t.title = X::Title(wnd);
            t.minimized = X::HasState(wnd, "_NET_WM_STATE_HIDDEN");
            t.attention = X::HasState(wnd, "_NET_WM_STATE_DEMANDS_ATTENTION");
            next.push_back(t);
        }
        for (auto& t : tasks) if (t.icon) cairo_surface_destroy(t.icon);
        tasks = std::move(next);
        active = X::ActiveWindow();
        Layout();
        redraw();
    }

    void UpdateClock()
    {
        char buf[64];
        time_t now = time(nullptr);
        strftime(buf, sizeof(buf), "%l:%M %p", localtime(&now));
        std::string c = buf;
        while (!c.empty() && c[0] == ' ') c.erase(0, 1);
        if (c != clock) { clock = c; Layout(); redraw(); }
    }
};

Bar* g_bar = nullptr;

// ---- floating toolbars -----------------------------------------------------------------------

// A toolbar dragged off the taskbar: a small tool window of its own (Windows 98 let toolbars
// float like this). Dragging it back over the taskbar docks it again.
class FloatBar : public XWin {
public:
    Band band;
    int hot = -1;
    bool pressed = false, dropOver = false;
    int saveTimer = 0;
    Xdnd::Target dnd;

    int Cell() const { return S(28); }
    int RowH() const { return S(24); }

    void LayoutItems()
    {
        int x = S(4), y = S(4);
        for (auto& it : band.items) {
            int bw = band.spec.text ? w - S(8) : Cell();
            if (x + bw > w - S(4) && x > S(4)) { x = S(4); y += band.spec.text ? RowH() : Cell(); }
            it.rc = Rect{ x, y, bw, band.spec.text ? RowH() : Cell() };
            x += bw;
        }
    }

    // A size for the items: up to six across, or one column with their names.
    void NaturalSize(int& nw, int& nh) const
    {
        int n = std::max<int>(1, (int)band.items.size());
        if (band.spec.text) {
            int tw = S(80);
            for (auto& it : band.items) tw = std::max(tw, std::min(TextW(it.text), S(200)));
            nw = tw + S(40);
            nh = n * RowH() + S(8);
        } else {
            int cols = std::min(n, 6), rows = (n + cols - 1) / cols;
            nw = cols * Cell() + S(8);
            nh = rows * Cell() + S(8);
        }
    }

    void paint(cairo_t* cr) override
    {
        Rect all{ 0, 0, w, h };
        bool gtk = Skin::Gtk();
        if (gtk) Skin::DialogBackground(cr, all);
        else Draw::Fill(cr, all, C(0xECE9D8));   // Luna's window face
        LayoutItems();
        for (size_t i = 0; i < band.items.size(); ++i) {
            const BandButton& it = band.items[i];
            if ((int)i == hot) {
                if (Skin::Gtk()) Skin::MenuItem(cr, it.rc, true, false);
                else Draw::RoundFill(cr, it.rc, S(3), pressed ? C(0x98B5E2) : C(0xC1D2EE), C(0x316AC5));
            }
            int is = S(16);
            cairo_surface_t* ic = Draw::ThemeIcon(it.icon.empty() ? "application-x-executable" : it.icon, is);
            if (!ic) ic = Draw::ThemeIcon("application-x-executable", is);
            int ix = band.spec.text ? it.rc.x + S(4) : it.rc.x + (it.rc.w - is) / 2;
            Draw::Icon(cr, ic, ix, it.rc.y + (it.rc.h - is) / 2, is);
            if (band.spec.text) {
                Rect tr{ ix + is + S(6), it.rc.y, it.rc.right() - ix - is - S(8), it.rc.h };
                if (!gtk) Draw::Text(cr, it.text, tr, S(11), C(0x000000));
                else if ((int)i == hot) Draw::Text(cr, it.text, tr, S(11), Skin::MenuText(true, false));
                else Skin::DialogText(cr, tr, it.text);
            }
        }
        if (band.items.empty()) {
            Rect er{ S(6), 0, w - S(12), h };
            if (gtk) Skin::DialogText(cr, er, "(Empty)", Draw::Center);
            else Draw::Text(cr, "(Empty)", er, S(11), C(0x808080), Draw::Center);
        }
        if (dropOver) {
            cairo_set_source_rgba(cr, 0.19, 0.42, 0.77, 0.9);
            cairo_set_line_width(cr, S(2));
            cairo_rectangle(cr, S(1), S(1), w - S(2), h - S(2));
            cairo_stroke(cr);
        }
    }

    int At(int x, int y) const
    {
        for (size_t i = 0; i < band.items.size(); ++i) if (band.items[i].rc.contains(x, y)) return (int)i;
        return -1;
    }

    // Where the window is on screen now (its own corner, inside the frame).
    void ScreenPos(int& x, int& y) const
    {
        Window child;
        XTranslateCoordinates(dpy, win, root, 0, 0, &x, &y, &child);
    }

    void Remember()
    {
        int x, y;
        ScreenPos(x, y);
        std::string folder = band.spec.folder;
        // let go over the taskbar: back onto it
        Rect bar = BarRect();
        Rect me{ x, y, w, h };
        bool overBar = me.x < bar.right() && me.right() > bar.x && me.y < bar.bottom() && me.bottom() > bar.y;
        double k = S(1000) / 1000.0;
        Toolbars::Edit(folder, [&](Toolbars::Spec& sp) {
            if (overBar) { sp.floating = false; return; }
            sp.fx = x; sp.fy = y;
            sp.fw = (int)std::lround(w / k); sp.fh = (int)std::lround(h / k);
            band.spec = sp;
        });
        if (overBar && g_bar) g_bar->ReloadBands();
    }

    void Menu(int rx, int ry)
    {
        std::string folder = band.spec.folder, dir = band.dir;
        MenuItem text; text.text = "Show Text"; text.check = band.spec.text ? 1 : 0;
        text.action = [folder] {
            Toolbars::Edit(folder, [](Toolbars::Spec& sp) { sp.text = !sp.text; sp.fw = sp.fh = 0; });
            if (g_bar) g_bar->ReloadBands();
        };
        MenuItem open; open.text = "Open Folder"; open.disabled = folder == ":links";
        open.action = [dir] { Apps::Open(dir); };
        MenuItem dock; dock.text = "Dock to Taskbar";
        dock.action = [folder] {
            Toolbars::Edit(folder, [](Toolbars::Spec& sp) { sp.floating = false; });
            if (g_bar) g_bar->ReloadBands();
        };
        MenuItem close; close.text = "Close Toolbar";
        close.action = [folder] { Toolbars::Toggle(folder); if (g_bar) g_bar->ReloadBands(); };
        Popups::ShowMenu({ text, MenuItem::Sep(), open, dock, MenuItem::Sep(), close }, rx, ry);
    }

    void onEvent(XEvent& ev) override
    {
        if (dnd.Handle(ev)) return;
        switch (ev.type) {
        case Expose: if (ev.xexpose.count == 0) redraw(); break;
        case ConfigureNotify:
            if (ev.xconfigure.width != w || ev.xconfigure.height != h) { w = ev.xconfigure.width; h = ev.xconfigure.height; redraw(); }
            // moved or resized: remember it a moment after it settles
            if (saveTimer) Timers::Cancel(saveTimer);
            saveTimer = Timers::Add(700, [this] { saveTimer = 0; Remember(); });
            break;
        case ClientMessage:
            if ((Atom)ev.xclient.data.l[0] == X::A("WM_DELETE_WINDOW")) {
                std::string folder = band.spec.folder;
                Timers::Add(0, [folder] { Toolbars::Toggle(folder); if (g_bar) g_bar->ReloadBands(); });
            }
            break;
        case MotionNotify: {
            int i = At(ev.xmotion.x, ev.xmotion.y);
            if (i != hot) {
                hot = i;
                redraw();
                Tooltip::Hide();
                if (i >= 0 && !band.spec.text) {
                    int rx, ry;
                    ScreenPos(rx, ry);
                    const Rect& r = band.items[i].rc;
                    Tooltip::Show(band.items[i].text, rx + r.x + r.w / 2, ry + r.bottom() + S(22));
                }
            }
            break;
        }
        case LeaveNotify: hot = -1; Tooltip::Hide(); redraw(); break;
        case ButtonPress:
            Tooltip::Hide();
            if (ev.xbutton.button == 1 && hot >= 0) { pressed = true; redraw(); }
            if (ev.xbutton.button == 3) Menu(ev.xbutton.x_root, ev.xbutton.y_root);
            break;
        case ButtonRelease:
            if (ev.xbutton.button == 1 && pressed) {
                pressed = false;
                int i = At(ev.xbutton.x, ev.xbutton.y);
                redraw();
                if (i >= 0 && i == hot && !band.items[i].folder.empty()) {
                    int sx, sy;
                    ScreenPos(sx, sy);
                    Popups::ShowMenu(FolderContentsMenu(band.items[i].folder), sx + band.items[i].rc.x, sy + band.items[i].rc.bottom());
                } else if (i >= 0 && i == hot && band.items[i].action) band.items[i].action();
            }
            break;
        }
    }
};

std::vector<FloatBar*> g_floats;

void OpenFloat(const Toolbars::Spec& sp)
{
    FloatBar* f = new FloatBar();
    f->band = MakeBand(sp);
    int nw, nh;
    f->NaturalSize(nw, nh);
    double k = S(1000) / 1000.0;
    if (sp.fw > 0 && sp.fh > 0) { nw = (int)std::lround(sp.fw * k); nh = (int)std::lround(sp.fh * k); }
    f->create(sp.fx, sp.fy, nw, nh, false,
              ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask);
    XStoreName(dpy, f->win, f->band.title.c_str());
    XChangeProperty(dpy, f->win, X::A("_NET_WM_NAME"), X::A("UTF8_STRING"), 8, PropModeReplace,
                    (const unsigned char*)f->band.title.c_str(), (int)f->band.title.size());
    X::SetWindowType(f->win, "_NET_WM_WINDOW_TYPE_UTILITY");
    X::SetStates(f->win, { "_NET_WM_STATE_ABOVE", "_NET_WM_STATE_SKIP_TASKBAR", "_NET_WM_STATE_SKIP_PAGER" });
    Atom del = X::A("WM_DELETE_WINDOW");
    XSetWMProtocols(dpy, f->win, &del, 1);
    XSizeHints sh{};
    sh.flags = USPosition | PPosition | PMinSize;
    sh.x = sp.fx; sh.y = sp.fy;
    sh.min_width = S(40); sh.min_height = S(32);
    XSetWMNormalHints(dpy, f->win, &sh);
    XWMHints wh{};
    wh.flags = InputHint;
    wh.input = False;   // like the taskbar, it never takes the keyboard
    XSetWMHints(dpy, f->win, &wh);
    f->dnd.Enable(f->win);
    f->dnd.onOver = [f](int, int) { if (!f->dropOver) { f->dropOver = true; f->redraw(); } return true; };
    f->dnd.onLeave = [f] { if (f->dropOver) { f->dropOver = false; f->redraw(); } };
    f->dnd.onDrop = [f](const std::vector<std::string>& paths, int, int) {
        bool ok = DropInto(f->band, paths);
        Timers::Add(300, [] { ReloadFloaterItems(); });
        return ok;
    };
    f->show();
    XMoveWindow(dpy, f->win, sp.fx, sp.fy);
    g_floats.push_back(f);
}

} // namespace

// Keeps a window per floating toolbar: new ones open, gone ones close, others stay put.
void Bar::Floaters()
{
    auto specs = Toolbars::Load();
    for (size_t i = 0; i < g_floats.size();) {
        FloatBar* f = g_floats[i];
        auto it = std::find_if(specs.begin(), specs.end(), [&](const Toolbars::Spec& sp) {
            return sp.floating && sp.folder == f->band.spec.folder && sp.text == f->band.spec.text;
        });
        if (it == specs.end()) {
            if (f->saveTimer) Timers::Cancel(f->saveTimer);
            delete f;
            g_floats.erase(g_floats.begin() + i);
        } else {
            f->band.spec = *it;
            ++i;
        }
    }
    for (auto& sp : specs) {
        if (!sp.floating) continue;
        bool open = std::any_of(g_floats.begin(), g_floats.end(), [&](FloatBar* f) { return f->band.spec.folder == sp.folder; });
        if (!open) OpenFloat(sp);
    }
}

namespace {

std::vector<std::string> AllBandFolders()
{
    std::vector<std::string> v;
    if (g_bar) for (auto& b : g_bar->bands) v.push_back(b.dir);
    for (auto* f : g_floats) v.push_back(f->band.dir);
    return v;
}

void ReloadFloaterItems()
{
    for (auto* f : g_floats) {
        f->band.items = BandItems(f->band.spec.folder, f->band.dir);
        f->hot = -1;
        f->redraw();
    }
}

} // namespace

namespace Panel {

int Height() { return RowH(); }

int Edge() { return g_edge; }

Rect WorkArea()
{
    Rect s = X::ScreenRect(), b = BarRect();
    switch (g_edge) {
    case TOP: return Rect{ s.x, b.bottom(), s.w, s.h - b.h };
    case LEFT: return Rect{ b.right(), s.y, s.w - b.w, s.h };
    case RIGHT: return Rect{ s.x, s.y, s.w - b.w, s.h };
    default: return Rect{ s.x, s.y, s.w, s.h - b.h };
    }
}

void PlaceMenu(int mw, int mh, int& x, int& y)
{
    Rect sb = StartButtonRect(), s = X::ScreenRect(), b = BarRect();
    switch (g_edge) {
    case TOP: x = sb.x; y = b.bottom(); break;
    case LEFT: x = b.right(); y = sb.y; break;
    case RIGHT: x = b.x - mw; y = sb.y; break;
    default: x = sb.x; y = sb.y - mh; break;
    }
    if (!sb.h) { x = s.x; y = s.bottom() - mh; }
    x = std::clamp(x, s.x, std::max(s.x, s.right() - mw));
    y = std::clamp(y, s.y, std::max(s.y, s.bottom() - mh));
}

// Size hints and struts for the bar where it is now.
void Place(Window w)
{
    Rect b = BarRect();
    int rootW = DisplayWidth(dpy, scr), rootH = DisplayHeight(dpy, scr);
    switch (g_edge) {
    case TOP: X::SetStrut(w, 2, b.bottom(), b.x, b.right()); break;
    case LEFT: X::SetStrut(w, 0, b.right(), b.y, b.bottom()); break;
    case RIGHT: X::SetStrut(w, 1, rootW - b.x, b.y, b.bottom()); break;
    default: X::SetStrut(w, 3, rootH - b.y, b.x, b.right()); break;
    }
    XSizeHints sh{};
    sh.flags = PPosition | PMinSize | PMaxSize;
    sh.x = b.x; sh.y = b.y;
    sh.min_width = sh.max_width = b.w;
    sh.min_height = sh.max_height = b.h;
    XSetWMNormalHints(dpy, w, &sh);
}

void Create()
{
    LoadGeometry();
    g_bar = new Bar();
    Rect b = BarRect();
    g_bar->create(b.x, b.y, b.w, b.h, false,
                  ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask);
    Window w = g_bar->win;
    XStoreName(dpy, w, "xpshell taskbar");
    X::SetWindowType(w, "_NET_WM_WINDOW_TYPE_DOCK");
    X::SetStates(w, { "_NET_WM_STATE_ABOVE", "_NET_WM_STATE_STICKY", "_NET_WM_STATE_SKIP_TASKBAR",
                      "_NET_WM_STATE_SKIP_PAGER" });
    X::SetSticky(w);
    // The bar never takes keyboard focus.
    XWMHints hints{};
    hints.flags = InputHint;
    hints.input = False;
    XSetWMHints(dpy, w, &hints);
    Place(w);

    g_bar->bands = LoadBands();
    g_bar->dnd.Enable(w);
    g_bar->dnd.onOver = [](int x, int y) {
        int found = -1;
        for (size_t i = 0; i < g_bar->bands.size(); ++i) if (g_bar->bands[i].rc.contains(x, y)) found = (int)i;
        if (found != g_bar->dropBand) { g_bar->dropBand = found; g_bar->redraw(); }
        return found >= 0;
    };
    g_bar->dnd.onLeave = [] { if (g_bar->dropBand >= 0) { g_bar->dropBand = -1; g_bar->redraw(); } };
    g_bar->dnd.onDrop = [](const std::vector<std::string>& paths, int x, int y) {
        for (auto& b : g_bar->bands)
            if (b.rc.contains(x, y)) {
                bool ok = DropInto(b, paths);
                Timers::Add(300, [] { g_bar->ReloadBands(); });
                return ok;
            }
        return false;
    };
    g_bar->UpdateClock();
    g_bar->show();
    g_bar->AcquireTray();
    Sni::Init([] {
        // Keep a pointer we hand to timers valid: drop it if its item went away.
        bool found = false;
        for (auto* i : Sni::Items()) if (i == g_bar->hoverSni) found = true;
        if (!found) { g_bar->hoverSni = nullptr; Tooltip::Hide(); }
        g_bar->Layout();
        g_bar->redraw();
    });
    XMoveWindow(dpy, w, b.x, b.y);
    g_bar->Refresh();
    Timers::Add(1000, [] { g_bar->UpdateClock(); }, true);
    Desktop::OnWorkAreaChange();   // its icons keep clear of the bar

    // Toolbars added from another process (New Toolbar...) or by editing settings.ini;
    // and the toolbars' folders themselves, rescanned when a toolbar's contents change.
    static std::string lastToolbars = XpTheme::Setting("Toolbars");
    GFile* f = g_file_new_for_path((Apps::ConfigDir() + "/settings.ini").c_str());
    GFileMonitor* mon = g_file_monitor_file(f, G_FILE_MONITOR_WATCH_MOVES, nullptr, nullptr);
    g_object_unref(f);
    if (mon)
        g_signal_connect(mon, "changed", G_CALLBACK(+[](GFileMonitor*, GFile*, GFile*, GFileMonitorEvent, gpointer) {
            std::string now = XpTheme::Setting("Toolbars");
            if (now == lastToolbars || !g_bar) return;
            lastToolbars = now;
            g_bar->ReloadBands();
        }), nullptr);
    g_bar->Floaters();
    Timers::Add(3000, [] {
        // cheap rescan: a folder's entry count or modification time changed
        static std::string sig;
        std::string now;
        for (auto& b : AllBandFolders()) {
            struct stat st;
            if (stat(b.c_str(), &st) == 0) now += std::to_string(st.st_mtime) + ";";
        }
        if (!sig.empty() && now != sig) { g_bar->ReloadBands(); ReloadFloaterItems(); }
        sig = now;
    }, true);
}

void Update() { if (g_bar) g_bar->Refresh(); }

void OnRootProperty(Atom a)
{
    if (!g_bar) return;
    if (a == X::A("_NET_CLIENT_LIST") || a == X::A("_NET_ACTIVE_WINDOW")) g_bar->Refresh();
}

void OnClientProperty(Window w, Atom a)
{
    if (!g_bar) return;
    if (a == X::A("_XEMBED_INFO")) { g_bar->TrayInfoChanged(w); return; }
    for (auto& t : g_bar->tasks) {
        if (t.win != w) continue;
        if (a == X::A("_NET_WM_ICON")) {
            if (t.icon) cairo_surface_destroy(t.icon);
            t.icon = X::WindowIcon(w, S(16));
        }
        if (a == X::A("_NET_WM_NAME") || a == XA_WM_NAME || a == X::A("_NET_WM_STATE") || a == X::A("_NET_WM_ICON")) {
            t.title = X::Title(w);
            t.minimized = X::HasState(w, "_NET_WM_STATE_HIDDEN");
            t.attention = X::HasState(w, "_NET_WM_STATE_DEMANDS_ATTENTION");
            g_bar->redraw();
        }
        return;
    }
}

Rect StartButtonRect()
{
    Rect r = g_bar ? g_bar->rcStart : Rect{};
    if (g_bar) {
        // The window manager may have reparented the bar; ask for root coordinates.
        int rx = 0, ry = 0;
        Window child;
        XTranslateCoordinates(dpy, g_bar->win, root, 0, 0, &rx, &ry, &child);
        r.x += rx;
        r.y += ry;
    }
    return r;
}

void Invalidate() { if (g_bar) g_bar->redraw(); }

void OnForeignEvent(XEvent& ev) { if (g_bar) g_bar->TrayEvent(ev); }

void OnScreenChange()
{
    if (!g_bar) return;
    Rect b = BarRect();
    Place(g_bar->win);
    g_bar->moveResize(b.x, b.y, b.w, b.h);
    g_bar->w = b.w;
    g_bar->h = b.h;
    g_bar->Layout();
    g_bar->redraw();
    Desktop::OnWorkAreaChange();
}

} // namespace Panel
