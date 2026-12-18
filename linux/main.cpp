#include "skin.h"
#include <X11/Xresource.h>
#include <X11/extensions/Xrandr.h>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <glib.h>
#include <vector>

double g_scale = 1.0;
bool   g_sessionMode = false;
int    g_exitCode = 0;
bool   g_quit = false;

static int IgnoreXErrors(Display*, XErrorEvent*) { return 0; }   // windows vanish all the time

static double DetectScale()
{
    if (const char* env = getenv("XPSHELL_SCALE")) return std::max(0.5, atof(env));
    char* rms = XResourceManagerString(dpy);
    if (rms) {
        XrmInitialize();
        XrmDatabase db = XrmGetStringDatabase(rms);
        char* type = nullptr;
        XrmValue v;
        double s = 1.0;
        if (XrmGetResource(db, "Xft.dpi", "Xft.Dpi", &type, &v) && v.addr) s = atof(v.addr) / 96.0;
        XrmDestroyDatabase(db);
        if (s > 0.5) return s;
    }
    return 1.0;
}

int main(int argc, char** argv)
{
    bool noDesktop = false;
    std::string themeArg;
    bool bgSettings = false, newToolbar = false;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--session")) g_sessionMode = true;
        else if (!strcmp(argv[i], "--no-desktop")) noDesktop = true;
        else if (!strcmp(argv[i], "--theme") && i + 1 < argc) themeArg = argv[++i];
        else if (!strcmp(argv[i], "--background-settings")) bgSettings = true;
        else if (!strcmp(argv[i], "--new-toolbar")) newToolbar = true;
        else {
            fprintf(stderr,
                    "usage: xpshell [--session] [--no-desktop]\n"
                    "  --session     run as the session's desktop: autostart programs, Log Off ends the session\n"
                    "  --no-desktop  do not draw desktop icons/wallpaper (when another program does)\n"
                    "  --theme NAME  Luna, or a GTK/xfwm4/Metacity/Openbox theme name or folder\n"
                    "  --background-settings  open the Desktop Background dialog\n");
            return 2;
        }
    }

    dpy = XOpenDisplay(nullptr);
    if (!dpy) { fprintf(stderr, "xpshell: cannot open display\n"); return 1; }
    scr = DefaultScreen(dpy);
    root = RootWindow(dpy, scr);
    XSetErrorHandler(IgnoreXErrors);
    if (bgSettings) return Wallpaper::RunSettings();
    if (newToolbar) return Panel::RunNewToolbar();
    signal(SIGCHLD, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    setenv("XDG_CURRENT_DESKTOP", "XPShell", 0);

    g_scale = DetectScale();
    X::Init();
    X::InitCursor(g_sessionMode);
    {
        std::string spec = themeArg.empty() ? XpTheme::Setting("Theme", "Luna") : themeArg, err;
        if (!Skin::Load(spec, err)) {
            fprintf(stderr, "xpshell: %s Using Luna.\n", err.c_str());
            Skin::Load("Luna", err);
        }
    }
    if (!noDesktop) Desktop::Create();
    Panel::Create();
    Keys::Init();
    if (g_sessionMode) Session::RunAutostart();

    int rrEvent = 0, rrError = 0;
    bool haveRR = XRRQueryExtension(dpy, &rrEvent, &rrError);
    int xfd = ConnectionNumber(dpy);
    g_main_context_acquire(g_main_context_default());

    while (!g_quit) {
        while (XPending(dpy) && !g_quit) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            switch (ev.type) {
            case ButtonPress: case ButtonRelease: X::g_lastEventTime = ev.xbutton.time; break;
            case KeyPress: case KeyRelease: X::g_lastEventTime = ev.xkey.time; break;
            case MotionNotify: X::g_lastEventTime = ev.xmotion.time; break;
            case PropertyNotify: X::g_lastEventTime = ev.xproperty.time; break;
            }
            if (haveRR && ev.type == rrEvent + RRScreenChangeNotify) {
                XRRUpdateConfiguration(&ev);
                Panel::OnScreenChange();
                Desktop::OnScreenChange();
                continue;
            }
            if (ev.type == PropertyNotify) {
                if (ev.xproperty.window == root) Panel::OnRootProperty(ev.xproperty.atom);
                else Panel::OnClientProperty(ev.xproperty.window, ev.xproperty.atom);
                continue;
            }
            if (ev.type == KeyPress || ev.type == KeyRelease) {
                // While a popup holds the keyboard, keys drive it; otherwise they are our global shortcuts.
                if (ev.type == KeyPress && Popups::AnyOpen() && !StartMenu::IsVisible()) { Popups::HandleKey(ev.xkey); continue; }
                if (ev.type == KeyPress && StartMenu::IsVisible()) {
                    if (!Popups::HandleKey(ev.xkey)) Popups::CloseAll();   // Esc etc. with no cascade open
                    continue;
                }
                if (ev.xkey.window == root) { Keys::OnKey(ev.xkey); continue; }
            }
            if (XWin* w = FindWin(ev.xany.window)) w->onEvent(ev);
            else Panel::OnForeignEvent(ev);
        }
        if (g_quit) break;
        Timers::RunDue();
        XFlush(dpy);

        // One poll() for X, the desktop folder watch, and GLib's sources (D-Bus for the
        // StatusNotifierItem tray), using GLib's documented prepare/query/check/dispatch steps.
        GMainContext* ctx = g_main_context_default();
        gint prio = 0, gtimeout = -1;
        g_main_context_prepare(ctx, &prio);
        static std::vector<GPollFD> gfds(8);
        gint ng;
        while ((ng = g_main_context_query(ctx, prio, &gtimeout, gfds.data(), (gint)gfds.size())) > (gint)gfds.size())
            gfds.resize(ng);

        std::vector<pollfd> fds;
        fds.push_back({ xfd, POLLIN, 0 });
        int watchFd = Desktop::WatchFd();
        if (watchFd >= 0) fds.push_back({ watchFd, POLLIN, 0 });
        size_t gbase = fds.size();
        for (gint i = 0; i < ng; ++i) fds.push_back({ gfds[i].fd, (short)gfds[i].events, 0 });

        int timeout = Timers::NextTimeoutMs();
        if (gtimeout >= 0 && (timeout < 0 || gtimeout < timeout)) timeout = gtimeout;
        if (XPending(dpy)) timeout = 0;
        if (poll(fds.data(), fds.size(), timeout) > 0 && watchFd >= 0 && (fds[1].revents & POLLIN)) Desktop::OnWatch();
        for (gint i = 0; i < ng; ++i) gfds[i].revents = (gushort)fds[gbase + i].revents;
        if (g_main_context_check(ctx, prio, gfds.data(), ng)) g_main_context_dispatch(ctx);
    }

    XCloseDisplay(dpy);
    return g_exitCode;
}
