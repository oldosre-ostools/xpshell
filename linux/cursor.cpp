// The mouse pointer. xpshell sets its own instead of relying on the window manager
// (or nobody) having set one on the root window, as a desktop environment should.
//
// Order: the user's Xcursor theme (XCURSOR_THEME / Xcursor.theme, else GTK's
// gtk-cursor-theme-name, else "default"), then common themes, then a built-in
// Windows-style arrow, so there is always a visible pointer.
#include "xp.h"
#include <X11/Xcursor/Xcursor.h>
#include <cmath>
#include <fstream>

namespace {

Cursor g_arrow = None;

const char* kArrow[] = {   // X = black, . = white
    "X           ",
    "XX          ",
    "X.X         ",
    "X..X        ",
    "X...X       ",
    "X....X      ",
    "X.....X     ",
    "X......X    ",
    "X.......X   ",
    "X........X  ",
    "X.........X ",
    "X......XXXXX",
    "X...X..X    ",
    "X..XX..X    ",
    "X.X  X..X   ",
    "XX   X..X   ",
    "X     X..X  ",
    "      X..X  ",
    "       XX   ",
};

Cursor BuiltIn(int size)
{
    int z = std::max(1, size / 19);   // 19 rows: 1x at 24 px, 2x at 48 px
    int w = 12 * z, h = 19 * z;
    XcursorImage* im = XcursorImageCreate(w, h);
    if (!im) return None;
    im->xhot = 0;
    im->yhot = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            char c = kArrow[y / z][x / z];
            im->pixels[y * w + x] = c == 'X' ? 0xFF000000 : c == '.' ? 0xFFFFFFFF : 0;
        }
    Cursor cur = XcursorImageLoadCursor(dpy, im);   // falls back to a 2-colour core cursor without ARGB support
    XcursorImageDestroy(im);
    return cur;
}

// gtk-cursor-theme-name / size from GTK's settings.ini, which GTK desktops write.
void GtkCursorSettings(std::string& theme, int& size)
{
    const char* x = getenv("XDG_CONFIG_HOME");
    const char* home = getenv("HOME");
    std::string base = x && *x ? x : std::string(home ? home : "") + "/.config";
    for (const char* f : { "/gtk-3.0/settings.ini", "/gtk-4.0/settings.ini" }) {
        std::ifstream in(base + f);
        std::string line;
        while (std::getline(in, line)) {
            auto val = [&](const char* key) -> std::string {
                if (line.compare(0, strlen(key), key)) return "";
                size_t eq = line.find('=');
                if (eq == std::string::npos) return "";
                std::string v = line.substr(eq + 1);
                while (!v.empty() && (v[0] == ' ' || v[0] == '"')) v.erase(0, 1);
                while (!v.empty() && (v.back() == ' ' || v.back() == '"' || v.back() == '\r')) v.pop_back();
                return v;
            };
            std::string t = val("gtk-cursor-theme-name"), s = val("gtk-cursor-theme-size");
            if (!t.empty() && theme.empty()) theme = t;
            if (!s.empty() && !size) size = atoi(s.c_str());
        }
    }
}

Cursor Themed(const std::string& theme, int size)
{
    for (const char* name : { "left_ptr", "default", "arrow", "top_left_arrow" }) {
        if (XcursorImage* im = XcursorLibraryLoadImage(name, theme.c_str(), size)) {
            Cursor c = XcursorImageLoadCursor(dpy, im);
            XcursorImageDestroy(im);
            if (c) return c;
        }
    }
    return None;
}

} // namespace

namespace X {

Cursor Arrow() { return g_arrow; }

void InitCursor(bool setRoot)
{
    // Explicit settings first (the environment and X resources), then GTK's.
    const char* envTheme = getenv("XCURSOR_THEME");
    const char* resTheme = XGetDefault(dpy, "Xcursor", "theme");
    std::string theme = envTheme && *envTheme ? envTheme : resTheme && *resTheme ? resTheme : "";
    int size = 0;
    if (getenv("XCURSOR_SIZE") || XGetDefault(dpy, "Xcursor", "size")) size = XcursorGetDefaultSize(dpy);
    GtkCursorSettings(theme, size);
    if (!size) size = std::max(XcursorGetDefaultSize(dpy), S(24));

    std::vector<std::string> tries;
    if (!theme.empty()) tries.push_back(theme);
    for (const char* t : { "default", "Adwaita", "DMZ-White", "breeze_cursors", "Breeze", "Vanilla-DMZ", "whiteglass" })
        if (theme != t) tries.push_back(t);
    for (auto& t : tries)
        if ((g_arrow = Themed(t, size)) != None) break;
    if (g_arrow == None) {
        fprintf(stderr, "xpshell: no cursor theme found; using the built-in arrow\n");
        g_arrow = BuiltIn(size);
    }
    if (setRoot && g_arrow != None) XDefineCursor(dpy, root, g_arrow);
}

} // namespace X
