// Desktop window: wallpaper plus icons for ~/Desktop, like win32/desktop.cpp.
#include "xp.h"
#include "../common/theme.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <X11/extensions/Xrandr.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

struct Icon {
    std::string name, icon, target;   // target: file path or special URI
    bool special = false;
    Rect rc;
};

// Monitor rectangles relative to the screen's corner (RandR 1.5), or the whole screen.
std::vector<Rect> Monitors()
{
    std::vector<Rect> out;
    int n = 0;
    if (XRRMonitorInfo* m = XRRGetMonitors(dpy, root, True, &n)) {
        for (int i = 0; i < n; ++i) out.push_back(Rect{ m[i].x, m[i].y, m[i].width, m[i].height });
        XRRFreeMonitors(m);
    }
    if (out.empty()) { Rect s = X::ScreenRect(); out.push_back(Rect{ 0, 0, s.w, s.h }); }
    return out;
}

std::string MimeIcon(const std::string& path, bool dir)
{
    if (dir) return "folder";
    size_t dot = path.rfind('.');
    std::string ext = dot == std::string::npos ? "" : path.substr(dot + 1);
    for (auto& c : ext) c = (char)tolower((unsigned char)c);
    if (ext == "exe" || ext == "msi" || ext == "lnk" || ext == "bat") return "wine";
    if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "gif" || ext == "bmp" || ext == "svg" || ext == "webp")
        return "image-x-generic";
    if (ext == "mp3" || ext == "ogg" || ext == "flac" || ext == "wav") return "audio-x-generic";
    if (ext == "mp4" || ext == "mkv" || ext == "avi" || ext == "webm") return "video-x-generic";
    if (ext == "pdf") return "application-pdf";
    if (ext == "zip" || ext == "gz" || ext == "xz" || ext == "7z" || ext == "tar") return "package-x-generic";
    if (ext == "sh") return "text-x-script";
    if (ext == "doc" || ext == "docx" || ext == "odt") return "x-office-document";
    return "text-x-generic";
}

bool ShowIcons() { return XpTheme::Setting("DesktopIcons", "1") != "0"; }

class Desk : public XWin {
public:
    cairo_surface_t* wall = nullptr;
    std::vector<Icon> icons;
    int sel = -1;
    Time lastClick = 0;
    int lastClickIdx = -1;
    std::string dir;

    std::string wallKey;

    // The wallpaper, drawn once into an image the size of the screen.
    void BuildWallpaper(bool force = true)
    {
        Wallpaper::Spec spec = Wallpaper::Resolve();
        std::string key = Wallpaper::Key(spec) + "|" + std::to_string(w) + "x" + std::to_string(h);
        if (!force && wall && key == wallKey) return;
        wallKey = key;
        if (wall) cairo_surface_destroy(wall);
        wall = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
        cairo_t* cr = cairo_create(wall);
        uint32_t c = spec.color;
        cairo_set_source_rgb(cr, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0);
        cairo_paint(cr);
        cairo_surface_t* img = spec.path.empty() ? nullptr : Draw::LoadImage(spec.path);
        if (img) {
            double iw = cairo_image_surface_get_width(img), ih = cairo_image_surface_get_height(img);
            std::vector<Rect> mons = spec.mode == Wall::SPAN ? std::vector<Rect>{ Rect{ 0, 0, w, h } } : Monitors();
            for (const Rect& m : mons) {
                Wall::Place p = Wall::Position(spec.mode, iw, ih, m.w, m.h);
                cairo_save(cr);
                cairo_rectangle(cr, m.x, m.y, m.w, m.h);
                cairo_clip(cr);
                if (p.tile) {
                    // tiles start at the monitor's corner, as on Windows
                    cairo_pattern_t* pat = cairo_pattern_create_for_surface(img);
                    cairo_pattern_set_extend(pat, CAIRO_EXTEND_REPEAT);
                    cairo_matrix_t mx;
                    cairo_matrix_init_translate(&mx, -m.x, -m.y);
                    cairo_pattern_set_matrix(pat, &mx);
                    cairo_set_source(cr, pat);
                    cairo_paint(cr);
                    cairo_pattern_destroy(pat);
                } else {
                    cairo_translate(cr, m.x + p.x, m.y + p.y);
                    cairo_scale(cr, p.w / iw, p.h / ih);
                    cairo_set_source_surface(cr, img, 0, 0);
                    cairo_pattern_set_filter(cairo_get_source(cr), p.w < iw / 2 ? CAIRO_FILTER_BEST : CAIRO_FILTER_GOOD);
                    // pictures that cover the monitor keep crisp edges; others must not smear outward
                    if (spec.mode == Wall::FILL || spec.mode == Wall::STRETCH || spec.mode == Wall::SPAN)
                        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
                    cairo_paint(cr);
                }
                cairo_restore(cr);
            }
            cairo_surface_destroy(img);
        } else if (!spec.colorOnly) {
            // Nothing set anywhere (or the picture can't be read): the same generated
            // sky-and-hill picture as the Windows build.
            cairo_surface_flush(wall);
            unsigned char* d = cairo_image_surface_get_data(wall);
            int stride = cairo_image_surface_get_stride(wall);
            auto mix = [](int a, int b, double t) { return (int)(a + (b - a) * t); };
            for (int y = 0; y < h; ++y) {
                uint32_t* row = (uint32_t*)(d + y * stride);
                for (int x = 0; x < w; ++x) {
                    double fx = (double)x / w;
                    double hill = h * (0.60 + 0.07 * std::sin(fx * 3.1 + 0.4) - 0.05 * std::cos(fx * 7.3));
                    int r, g, b;
                    if (y < hill) { double t = y / hill; r = mix(0x1F, 0x9C, t); g = mix(0x5B, 0xC8, t); b = mix(0xC6, 0xF2, t); }
                    else { double t = (y - hill) / (h - hill + 1); r = mix(0x5F, 0x2C, t); g = mix(0xA8, 0x68, t); b = mix(0x2E, 0x14, t); }
                    row[x] = (uint32_t)((r << 16) | (g << 8) | b);
                }
            }
            cairo_surface_mark_dirty(wall);
        }
        cairo_destroy(cr);
    }

    void Populate()
    {
        icons.clear();
        sel = -1;
        dir = Apps::UserDir("XDG_DESKTOP_DIR", "Desktop");
        if (!ShowIcons()) { redraw(); return; }   // just the wallpaper
        auto special = [&](const char* name, const char* icon, const std::string& target) {
            Icon i; i.name = name; i.icon = icon; i.target = target; i.special = true;
            icons.push_back(i);
        };
        special("My Documents", "folder-documents", Apps::UserDir("XDG_DOCUMENTS_DIR", "Documents"));
        special("My Computer", "computer", "computer:///");
        special("Recycle Bin", "user-trash", "trash:///");

        std::vector<Icon> files;
        if (DIR* d = opendir(dir.c_str())) {
            while (dirent* e = readdir(d)) {
                std::string n = e->d_name;
                if (n.empty() || n[0] == '.') continue;
                std::string full = dir + "/" + n;
                struct stat st;
                if (stat(full.c_str(), &st)) continue;
                Icon i;
                i.target = full;
                i.name = n;
                i.icon = MimeIcon(full, S_ISDIR(st.st_mode));
                if (n.size() > 8 && n.compare(n.size() - 8, 8, ".desktop") == 0) {
                    Apps::App a;
                    if (Apps::ParseDesktopFile(full, a)) { i.name = a.name; i.icon = a.icon; }
                } else if (i.icon == "wine") {
                    size_t dot = n.rfind('.');
                    if (n.compare(dot, std::string::npos, ".lnk") == 0) i.name = n.substr(0, dot);
                }
                files.push_back(i);
            }
            closedir(d);
        }
        std::sort(files.begin(), files.end(), [](auto& a, auto& b) { return strcasecmp(a.name.c_str(), b.name.c_str()) < 0; });
        icons.insert(icons.end(), files.begin(), files.end());

        // Columns top-to-bottom from the top-left, stopping above the taskbar.
        int cellW = S(75), cellH = S(75);
        Rect wa = Panel::WorkArea(), scr = X::ScreenRect();
        int top = wa.y - scr.y + S(6), usable = wa.bottom() - scr.y - S(8);
        int x = wa.x - scr.x + S(4), y = top;
        for (auto& i : icons) {
            if (y + cellH > usable) { y = top; x += cellW; }
            i.rc = { x, y, cellW, cellH };
            y += cellH;
        }
        redraw();
    }

    void paint(cairo_t* cr) override
    {
        if (wall) { cairo_set_source_surface(cr, wall, 0, 0); cairo_paint(cr); }
        for (size_t k = 0; k < icons.size(); ++k) {
            auto& i = icons[k];
            int is = S(32);
            cairo_surface_t* ic = Draw::ThemeIcon(i.icon, is);
            if (!ic) ic = Draw::ThemeIcon("text-x-generic", is);
            Draw::Icon(cr, ic, i.rc.x + (i.rc.w - is) / 2, i.rc.y + S(4), is);
            if ((int)k == sel) {
                // XP tints a selected icon blue.
                cairo_save(cr);
                cairo_rectangle(cr, i.rc.x + (i.rc.w - is) / 2, i.rc.y + S(4), is, is);
                cairo_clip(cr);
                cairo_set_source_rgba(cr, 0.19, 0.42, 0.77, 0.45);
                if (ic) cairo_mask_surface(cr, ic, 0, 0);
                cairo_restore(cr);
            }
            Rect tr{ i.rc.x + S(2), i.rc.y + S(4) + is + S(3), i.rc.w - S(4), S(30) };
            if ((int)k == sel) {
                int tw = std::min(tr.w, Draw::TextWidth(cr, i.name, S(11)) + S(4));
                Draw::Fill(cr, Rect{ tr.x + (tr.w - tw) / 2, tr.y, tw, S(14) }, C(0x316AC5));
            }
            Draw::ShadowText(cr, i.name, tr, S(11), C(0xFFFFFF), C(0x000000), Draw::Center, false, false, 2);
        }
    }

    int HitTest(int x, int y)
    {
        for (size_t k = 0; k < icons.size(); ++k) if (icons[k].rc.contains(x, y)) return (int)k;
        return -1;
    }

    void OpenIcon(const Icon& i)
    {
        if (i.target == "computer:///") Apps::Spawn("gio open computer:/// 2>/dev/null || xdg-open /");
        else if (i.target == "trash:///") Apps::Spawn("gio open trash:/// 2>/dev/null || xdg-open ~/.local/share/Trash/files");
        else if (i.target.size() > 8 && i.target.compare(i.target.size() - 8, 8, ".desktop") == 0 &&
                 access(i.target.c_str(), X_OK) != 0) {
            // Same rule as GNOME/MATE: a launcher on the desktop must be marked executable to run.
            Apps::Spawn("xdg-open '" + dir + "'");
        } else Apps::Open(i.target);
    }

    void ItemMenu(int k, int rx, int ry)
    {
        Icon ic = icons[k];
        MenuItem open; open.text = "Open"; open.bold = true; open.action = [this, ic] { OpenIcon(ic); };
        std::vector<MenuItem> m = { open };
        if (!ic.special) {
            MenuItem del; del.text = "Delete";
            std::string t = ic.target;
            del.action = [t] { Apps::Spawn("gio trash '" + t + "'"); };
            MenuItem folder; folder.text = "Open Containing Folder";
            std::string d = dir;
            folder.action = [d] { Apps::Open(d); };
            m.push_back(MenuItem::Sep());
            m.push_back(folder);
            m.push_back(del);
        }
        Popups::ShowMenu(m, rx, ry);
    }

    void BackgroundMenu(int rx, int ry)
    {
        MenuItem arrange; arrange.text = "Arrange Icons"; arrange.action = [this] { Populate(); };
        bool shown = ShowIcons();
        arrange.disabled = !shown;
        MenuItem show; show.text = "Show Desktop Icons"; show.check = shown ? 1 : 0;
        show.action = [this, shown] { XpTheme::SetSetting("DesktopIcons", shown ? "0" : "1"); Populate(); };
        MenuItem refresh; refresh.text = "Refresh"; refresh.action = [this] { Populate(); };
        MenuItem term; term.text = "Open Terminal Here";
        term.action = [this] {
            const Apps::App* t = Apps::FindByCategory("TerminalEmulator");
            Apps::Spawn("cd '" + dir + "' && " + (t ? t->exec : std::string("x-terminal-emulator")));
        };
        MenuItem bg; bg.text = "Desktop Background...";
        bg.action = [] { Wallpaper::Spawn(); };
        MenuItem props; props.text = "Properties";
        props.action = [] {
            Apps::Spawn("mate-appearance-properties || gnome-control-center background || xdg-open ~/.config/xpshell");
        };
        Popups::ShowMenu({ arrange, show, refresh, MenuItem::Sep(), term, MenuItem::Sep(), bg, props }, rx, ry);
    }

    void onEvent(XEvent& ev) override
    {
        switch (ev.type) {
        case Expose: if (ev.xexpose.count == 0) redraw(); break;
        case ButtonPress: {
            if (Popups::AnyOpen()) { Popups::CloseAll(); break; }
            int k = HitTest(ev.xbutton.x, ev.xbutton.y);
            if (ev.xbutton.button == 1) {
                bool dbl = k >= 0 && k == lastClickIdx && ev.xbutton.time - lastClick < 400;
                lastClick = ev.xbutton.time;
                lastClickIdx = k;
                if (k != sel) { sel = k; redraw(); }
                if (dbl) { OpenIcon(icons[k]); lastClickIdx = -1; }
            } else if (ev.xbutton.button == 3) {
                if (k >= 0) { sel = k; redraw(); ItemMenu(k, ev.xbutton.x_root, ev.xbutton.y_root); }
                else BackgroundMenu(ev.xbutton.x_root, ev.xbutton.y_root);
            }
            break;
        }
        }
    }
};

Desk* g_desk = nullptr;
int g_inotify = -1;

void WatchDir()
{
    if (g_inotify < 0) g_inotify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (g_inotify >= 0)
        inotify_add_watch(g_inotify, g_desk->dir.c_str(), IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE);
}

int g_refreshTimer = 0;

} // namespace

namespace Desktop {

void OnWorkAreaChange() { if (g_desk) g_desk->Populate(); }


void Create()
{
    g_desk = new Desk();
    Rect s = X::ScreenRect();
    g_desk->create(s.x, s.y, s.w, s.h, false, ButtonPressMask | ButtonReleaseMask);
    XStoreName(dpy, g_desk->win, "Desktop");
    X::SetWindowType(g_desk->win, "_NET_WM_WINDOW_TYPE_DESKTOP");
    X::SetStates(g_desk->win, { "_NET_WM_STATE_BELOW", "_NET_WM_STATE_STICKY", "_NET_WM_STATE_SKIP_TASKBAR",
                                "_NET_WM_STATE_SKIP_PAGER" });
    X::SetSticky(g_desk->win);
    g_desk->BuildWallpaper();
    g_desk->show();
    XLowerWindow(dpy, g_desk->win);
    g_desk->Populate();
    WatchDir();
    Wallpaper::Watch([] {
        if (!g_desk) return;
        std::string before = g_desk->wallKey;
        g_desk->BuildWallpaper(false);
        if (g_desk->wallKey != before) g_desk->redraw();
    });
}

void Refresh() { if (g_desk) { g_desk->BuildWallpaper(); g_desk->Populate(); } }

int WatchFd() { return g_inotify; }

void OnWatch()
{
    char buf[4096];
    while (read(g_inotify, buf, sizeof(buf)) > 0) {}
    if (g_refreshTimer) Timers::Cancel(g_refreshTimer);
    g_refreshTimer = Timers::Add(300, [] { g_refreshTimer = 0; if (g_desk) g_desk->Populate(); });
}

void OnScreenChange()
{
    if (!g_desk) return;
    Rect s = X::ScreenRect();
    g_desk->moveResize(s.x, s.y, s.w, s.h);
    Refresh();
}

} // namespace Desktop
