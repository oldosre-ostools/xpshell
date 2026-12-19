// xpshell for Linux: a native X11 desktop environment (panel, Start menu, desktop)
// with the same look and controls as the Windows/Wine build. Works with any
// EWMH window manager; the session script prefers Openbox with the bundled XP theme.
#pragma once

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <cairo.h>
#include <cairo-xlib.h>
#include <pango/pangocairo.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include "../common/wallpaper.h"
#include <string>
#include <vector>

extern Display* dpy;
extern int      scr;
extern Window   root;
extern double   g_scale;
extern bool     g_sessionMode;
extern int      g_exitCode;
extern bool     g_quit;

inline int S(int v) { return (int)(v * g_scale + 0.5); }

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    int right() const { return x + w; }
    int bottom() const { return y + h; }
    bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

struct Rgb { double r, g, b; };
constexpr Rgb C(uint32_t hex) { return { ((hex >> 16) & 255) / 255.0, ((hex >> 8) & 255) / 255.0, (hex & 255) / 255.0 }; }

// ---- windows ------------------------------------------------------------------

class XWin {
public:
    virtual ~XWin();
    Window win = 0;
    int w = 0, h = 0;
    bool mapped = false;

    void create(int x, int y, int width, int height, bool overrideRedirect, long events);
    void destroy();
    void show();
    void hide();
    void moveResize(int x, int y, int width, int height);
    virtual void redraw();               // paints synchronously, double-buffered
    virtual void paint(cairo_t* cr) = 0;
    virtual void onEvent(XEvent& ev) { (void)ev; }
};

XWin* FindWin(Window w);
void  RepaintAll();                    // after a theme change

// ---- EWMH / X helpers ---------------------------------------------------------

namespace X {
    void   Init();
    void   InitCursor(bool setRoot);   // the pointer for our windows (and the root in a session)
    Cursor Arrow();
    Atom   A(const char* name);
    std::vector<Window> ClientList();
    Window ActiveWindow();
    std::string Title(Window w);
    bool   IsTaskWindow(Window w);
    bool   HasState(Window w, const char* state);
    void   Activate(Window w);
    void   Minimize(Window w);
    void   Close(Window w);
    void   SetMaximized(Window w, bool on);
    void   SetShowingDesktop(bool on);
    bool   ShowingDesktop();
    cairo_surface_t* WindowIcon(Window w, int size);   // caller owns
    void   SetWindowType(Window w, const char* type);
    void   SetStates(Window w, std::initializer_list<const char*> states);
    void   SetStrutBottom(Window w, int height, int x1, int x2);
    void   SetStrut(Window w, int edge, int thickness, int start, int end);   // edge: 0 left, 1 right, 2 top, 3 bottom
    void   SetSticky(Window w);
    Rect   ScreenRect();
    Time   Now();
    extern Time g_lastEventTime;
    bool   WindowManagerRunning();
    std::vector<long> Cardinals(Window w, Atom prop);
}

// ---- drawing ------------------------------------------------------------------

namespace Draw {
    enum Align { Left, Center, Right };
    void Fill(cairo_t* cr, const Rect& r, Rgb c);
    void Gradient(cairo_t* cr, const Rect& r, Rgb top, Rgb bottom);
    void Gradient3(cairo_t* cr, const Rect& r, Rgb top, Rgb mid, Rgb bottom, double midAt);
    void RoundPath(cairo_t* cr, double x, double y, double w, double h, double r);
    void RoundFill(cairo_t* cr, const Rect& r, double radius, Rgb fill, Rgb border);
    void HLine(cairo_t* cr, int x1, int x2, int y, Rgb c);
    void VLine(cairo_t* cr, int x, int y1, int y2, Rgb c);
    int  TextWidth(cairo_t* cr, const std::string& s, int px, bool bold = false);
    void Text(cairo_t* cr, const std::string& s, const Rect& r, int px, Rgb c, Align a = Left,
              bool bold = false, bool italic = false, int maxLines = 1);
    void ShadowText(cairo_t* cr, const std::string& s, const Rect& r, int px, Rgb c, Rgb shadow,
                    Align a = Left, bool bold = false, bool italic = false, int maxLines = 1);
    void Icon(cairo_t* cr, cairo_surface_t* icon, int x, int y, int size);
    void PowerIcon(cairo_t* cr, const Rect& r);
    void LogOffIcon(cairo_t* cr, const Rect& r);
    void RestartIcon(cairo_t* cr, const Rect& r);
    void StandByIcon(cairo_t* cr, const Rect& r);
    cairo_surface_t* LoadImage(const std::string& path);           // any format gdk-pixbuf reads; caller owns
    cairo_surface_t* ThemeIcon(const std::string& nameOrPath, int size);  // cached, do not free
}

// ---- applications (.desktop files) -------------------------------------------

namespace Apps {
    struct App {
        std::string id, name, exec, icon, path;
        std::vector<std::string> categories;
        bool terminal = false;
    };
    struct Folder {
        std::string name, icon;
        std::vector<Folder> folders;
        std::vector<App> apps;
    };
    void   Load();
    const Folder& Menu();           // "All Programs" tree
    const Folder& ControlPanel();   // Settings apps
    const App* FindByCategory(const char* category);
    bool   ParseDesktopFile(const std::string& path, App& out, bool forAutostart = false);
    void   Launch(const App& app);
    void   Spawn(const std::string& shellCommand);
    void   Open(const std::string& pathOrUri);
    std::string UserDir(const char* xdgName, const char* fallback);
    std::string ConfigDir();
}

// ---- popups: menus and the Start panel share one pointer grab -----------------

struct MenuItem {
    std::string text, icon;
    std::function<void()> action;
    std::function<std::vector<MenuItem>()> submenu;
    bool separator = false, disabled = false, bold = false;
    int  check = 0;                      // 1 check mark, 2 radio dot (drawn when there is no icon)
    int  column = 0;                     // the classic Start menu with two columns: 0 or 1
    static MenuItem Sep() { MenuItem m; m.separator = true; return m; }
};

namespace Os { struct Skin; }

namespace Popups {
    // The classic Start menu: a root menu painted with an Open-Shell skin (its sub-menus too),
    // with the skin's vertical caption, opening upward from (x, y).
    void ShowStart(std::vector<MenuItem> items, int x, int y, const std::string& caption,
                   std::shared_ptr<const Os::Skin> skin);
    bool StartOpen();                    // the classic Start menu is showing
    // anchor: the menu opens to the right of/above (x,y) when it would not fit otherwise.
    void ShowMenu(std::vector<MenuItem> items, int x, int y, bool upward = false, XWin* parentPopup = nullptr);
    void CloseAll();
    bool AnyOpen();
    void Grab(Window w);
    bool HandleKey(XKeyEvent& ev);
}

// ---- StatusNotifierItem tray icons (D-Bus) -----------------------------------

namespace Sni {
    struct Item {
        std::string key;                 // "bus.name/object/path"
        std::string id, title, status, tip, menuPath;
        bool itemIsMenu = false;
        bool ready = false;              // properties fetched
        cairo_surface_t* icon = nullptr; // owned
        unsigned subscription = 0;
        Rect rc;
    };
    bool Init(std::function<void()> onChange);
    const std::vector<Item*>& Items();
    void Activate(Item* it, int x, int y);
    void SecondaryActivate(Item* it, int x, int y);
    void ContextMenu(Item* it, int x, int y);
    void Scroll(Item* it, int delta);
}

// A plain XP tooltip (pale yellow box).
// XDND drop target (files dragged in from other programs).
namespace Xdnd {
    struct Target {
        Window self = 0, source = 0;
        bool accepting = false, waiting = false;
        int dropX = 0, dropY = 0;                       // where the drop happened, in self's coordinates
        std::function<bool(int x, int y)> onOver;      // true: something here takes the drop
        std::function<bool(const std::vector<std::string>& paths, int x, int y)> onDrop;
        std::function<void()> onLeave;
        void Enable(Window w);                         // sets XdndAware
        bool Handle(XEvent& ev);                       // true when ev was part of a drag and drop
        void Reply(bool accept);
        void Finish(bool ok);
    };
}

namespace EmojiPicker {
    void Toggle();                       // Win+. / Win+;: the emoji panel
    bool IsOpen();
}

namespace Tooltip {
    void Show(const std::string& text, int x, int bottomY);
    void Hide();
}

// ---- top-level components -----------------------------------------------------

namespace Panel {
    void Create();
    void Update();                 // re-read client list
    void OnRootProperty(Atom a);
    void OnClientProperty(Window w, Atom a);
    void OnForeignEvent(XEvent& ev);     // events for windows we do not own (tray icons)
    int  Height();                 // one row of the bar (its thickness when it is horizontal)
    Rect StartButtonRect();
    int  Edge();                   // 0 bottom, 1 top, 2 left, 3 right
    Rect WorkArea();               // the screen less the bar
    // Where a Start menu of w x h opens: beside the Start button, away from the bar's edge.
    void PlaceMenu(int w, int h, int& x, int& y);
    void Invalidate();
    void OnScreenChange();
    int  RunNewToolbar();          // xpshell --new-toolbar: pick a folder for a new toolbar
}

namespace StartMenu {
    std::vector<MenuItem> StyleMenu();   // "Start Menu" settings: style, skin, variation, options
    void Toggle();
    void Hide();
    bool IsVisible();
    XWin* Window();
}

namespace Wallpaper {
    struct Spec {
        std::string path;                // the picture; empty: plain colour, or the built-in picture
        Wall::Mode mode = Wall::FILL;
        uint32_t color = 0x3A6EA5;       // behind the picture, 0xRRGGBB (XP's default blue)
        bool builtin = false;            // nothing set anywhere: xpshell's sky-and-hill picture
        bool colorOnly = false;          // "none": just the colour
        std::string source;              // "xpshell", "Nitrogen", "feh", "MATE", ...
    };
    Spec Resolve();                      // xpshell's own setting, else Automatic()
    Spec Automatic();                    // Nitrogen, then feh or the desktop that changed last
    std::string Key(const Spec& s);      // changes when the picture to draw changes
    void Watch(std::function<void()> onChange);   // calls back when any of those settings change
    int  RunSettings();                  // xpshell --background-settings: the Desktop Background dialog
    void Spawn();                        // opens that dialog as its own process
}

namespace Desktop {
    void Create();
    void Refresh();
    int  WatchFd();
    void OnWatch();
    void OnScreenChange();
    void OnWorkAreaChange();       // the taskbar moved or changed size
}

namespace Session {
    void RunAutostart();
    void ShowTurnOff();
    void ShowLogOff();
    void ShowRun();
}

namespace Timers {
    int  Add(int ms, std::function<void()> fn, bool repeat = false);
    void Cancel(int id);
    int  NextTimeoutMs();
    void RunDue();
}

namespace Keys {
    void Init();
    void OnKey(XKeyEvent& ev);
}
