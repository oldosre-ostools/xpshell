#include "xp.h"
#include <X11/extensions/Xrandr.h>
#include <algorithm>
#include <chrono>
#include <cstring>

Display* dpy = nullptr;
int      scr = 0;
Window   root = 0;

static std::map<Window, XWin*> g_wins;

XWin* FindWin(Window w)
{
    auto it = g_wins.find(w);
    return it == g_wins.end() ? nullptr : it->second;
}

XWin::~XWin() { destroy(); }

void RepaintAll()
{
    for (auto& kv : g_wins) kv.second->redraw();
}

void XWin::create(int x, int y, int width, int height, bool overrideRedirect, long events)
{
    XSetWindowAttributes a{};
    a.override_redirect = overrideRedirect;
    a.event_mask = events | ExposureMask | StructureNotifyMask;
    a.background_pixmap = None;
    a.cursor = X::Arrow();
    a.save_under = overrideRedirect;
    w = width; h = height;
    win = XCreateWindow(dpy, root, x, y, width, height, 0, CopyFromParent, InputOutput, CopyFromParent,
                        CWOverrideRedirect | CWEventMask | CWBackPixmap | CWSaveUnder | (a.cursor ? CWCursor : 0), &a);
    g_wins[win] = this;
    XClassHint ch{ (char*)"xpshell", (char*)"XPShell" };
    XSetClassHint(dpy, win, &ch);
}

void XWin::destroy()
{
    if (!win) return;
    g_wins.erase(win);
    XDestroyWindow(dpy, win);
    win = 0;
    mapped = false;
}

void XWin::show()
{
    if (!win) return;
    XMapRaised(dpy, win);
    mapped = true;
    redraw();
}

void XWin::hide()
{
    if (!win || !mapped) return;
    XUnmapWindow(dpy, win);
    mapped = false;
}

void XWin::moveResize(int x, int y, int width, int height)
{
    w = width; h = height;
    XMoveResizeWindow(dpy, win, x, y, width, height);
}

void XWin::redraw()
{
    if (!win || !mapped) return;
    cairo_surface_t* s = cairo_xlib_surface_create(dpy, win, DefaultVisual(dpy, scr), w, h);
    cairo_t* cr = cairo_create(s);
    cairo_push_group(cr);
    paint(cr);
    cairo_pop_group_to_source(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    XFlush(dpy);
}

// ---- EWMH ---------------------------------------------------------------------

namespace X {

static std::map<std::string, Atom> g_atoms;

Atom A(const char* name)
{
    auto it = g_atoms.find(name);
    if (it != g_atoms.end()) return it->second;
    Atom a = XInternAtom(dpy, name, False);
    g_atoms[name] = a;
    return a;
}

void Init()
{
    XSelectInput(dpy, root, PropertyChangeMask | StructureNotifyMask);
    int ev, err;
    if (XRRQueryExtension(dpy, &ev, &err)) XRRSelectInput(dpy, root, RRScreenChangeNotifyMask);
}

static bool GetProp(Window w, Atom prop, Atom type, std::vector<unsigned char>& out, int& format, unsigned long& n)
{
    Atom actual;
    unsigned long after;
    unsigned char* data = nullptr;
    if (XGetWindowProperty(dpy, w, prop, 0, 1 << 20, False, type, &actual, &format, &n, &after, &data) != Success ||
        !data) {
        n = 0;
        return false;
    }
    size_t unit = format == 32 ? sizeof(long) : format / 8;
    out.assign(data, data + n * unit);
    XFree(data);
    return true;
}

std::vector<long> Cardinals(Window w, Atom prop)
{
    std::vector<unsigned char> raw;
    int fmt = 0;
    unsigned long n = 0;
    std::vector<long> v;
    if (GetProp(w, prop, AnyPropertyType, raw, fmt, n) && fmt == 32) {
        const long* p = (const long*)raw.data();
        v.assign(p, p + n);
    }
    return v;
}

std::vector<Window> ClientList()
{
    std::vector<Window> v;
    for (long l : Cardinals(root, A("_NET_CLIENT_LIST"))) v.push_back((Window)l);
    return v;
}

Window ActiveWindow()
{
    auto v = Cardinals(root, A("_NET_ACTIVE_WINDOW"));
    return v.empty() ? 0 : (Window)v[0];
}

std::string Title(Window w)
{
    std::vector<unsigned char> raw;
    int fmt;
    unsigned long n;
    if (GetProp(w, A("_NET_WM_NAME"), A("UTF8_STRING"), raw, fmt, n) && n) return std::string(raw.begin(), raw.end());
    char* name = nullptr;
    if (XFetchName(dpy, w, &name) && name) { std::string s = name; XFree(name); return s; }
    return "";
}

bool HasState(Window w, const char* state)
{
    Atom a = A(state);
    for (long s : Cardinals(w, A("_NET_WM_STATE"))) if ((Atom)s == a) return true;
    return false;
}

bool IsTaskWindow(Window w)
{
    if (FindWin(w)) return false;
    if (HasState(w, "_NET_WM_STATE_SKIP_TASKBAR")) return false;
    auto types = Cardinals(w, A("_NET_WM_WINDOW_TYPE"));
    for (long t : types) {
        Atom a = (Atom)t;
        if (a == A("_NET_WM_WINDOW_TYPE_DOCK") || a == A("_NET_WM_WINDOW_TYPE_DESKTOP") ||
            a == A("_NET_WM_WINDOW_TYPE_TOOLBAR") || a == A("_NET_WM_WINDOW_TYPE_MENU") ||
            a == A("_NET_WM_WINDOW_TYPE_SPLASH") || a == A("_NET_WM_WINDOW_TYPE_UTILITY"))
            return false;
        if (a == A("_NET_WM_WINDOW_TYPE_DIALOG")) {
            Window tf = 0;
            if (XGetTransientForHint(dpy, w, &tf) && tf) return false;
        }
    }
    return true;
}

static void SendClientMessage(Window w, Atom type, long a0, long a1 = 0, long a2 = 0, long a3 = 0)
{
    XEvent e{};
    e.xclient.type = ClientMessage;
    e.xclient.window = w;
    e.xclient.message_type = type;
    e.xclient.format = 32;
    e.xclient.data.l[0] = a0;
    e.xclient.data.l[1] = a1;
    e.xclient.data.l[2] = a2;
    e.xclient.data.l[3] = a3;
    XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
    XFlush(dpy);
}

void Activate(Window w)
{
    SendClientMessage(w, A("_NET_ACTIVE_WINDOW"), 2, (long)Now(), 0);
    if (!WindowManagerRunning()) { XMapRaised(dpy, w); XSetInputFocus(dpy, w, RevertToParent, CurrentTime); }
}

void Minimize(Window w) { XIconifyWindow(dpy, w, scr); XFlush(dpy); }

void Close(Window w) { SendClientMessage(w, A("_NET_CLOSE_WINDOW"), (long)Now(), 2); }

void SetMaximized(Window w, bool on)
{
    SendClientMessage(w, A("_NET_WM_STATE"), on ? 1 : 0, (long)A("_NET_WM_STATE_MAXIMIZED_VERT"),
                      (long)A("_NET_WM_STATE_MAXIMIZED_HORZ"), 2);
}

void SetShowingDesktop(bool on) { SendClientMessage(root, A("_NET_SHOWING_DESKTOP"), on ? 1 : 0); }

bool ShowingDesktop()
{
    auto v = Cardinals(root, A("_NET_SHOWING_DESKTOP"));
    return !v.empty() && v[0];
}

cairo_surface_t* WindowIcon(Window w, int size)
{
    auto v = Cardinals(w, A("_NET_WM_ICON"));
    // Pick the smallest icon that is at least `size`, else the largest.
    size_t best = (size_t)-1;
    long bw = 0, bh = 0;
    for (size_t i = 0; i + 2 <= v.size();) {
        long iw = v[i], ih = v[i + 1];
        if (iw <= 0 || ih <= 0 || i + 2 + (size_t)(iw * ih) > v.size()) break;
        bool better = best == (size_t)-1 || (iw >= size && (bw < size || iw < bw)) || (bw < size && iw > bw);
        if (better) { best = i; bw = iw; bh = ih; }
        i += 2 + iw * ih;
    }
    if (best == (size_t)-1) return nullptr;
    cairo_surface_t* img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, bw, bh);
    unsigned char* d = cairo_image_surface_get_data(img);
    int stride = cairo_image_surface_get_stride(img);
    for (long y = 0; y < bh; ++y) {
        uint32_t* row = (uint32_t*)(d + y * stride);
        for (long x = 0; x < bw; ++x) {
            uint32_t p = (uint32_t)v[best + 2 + y * bw + x];
            uint32_t a = p >> 24;
            uint32_t r = ((p >> 16) & 255) * a / 255, g = ((p >> 8) & 255) * a / 255, b = (p & 255) * a / 255;
            row[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    cairo_surface_mark_dirty(img);
    return img;
}

void SetWindowType(Window w, const char* type)
{
    Atom t = A(type);
    XChangeProperty(dpy, w, A("_NET_WM_WINDOW_TYPE"), XA_ATOM, 32, PropModeReplace, (unsigned char*)&t, 1);
}

void SetStates(Window w, std::initializer_list<const char*> states)
{
    std::vector<Atom> v;
    for (auto s : states) v.push_back(A(s));
    XChangeProperty(dpy, w, A("_NET_WM_STATE"), XA_ATOM, 32, PropModeReplace, (unsigned char*)v.data(), (int)v.size());
}

void SetStrutBottom(Window w, int height, int x1, int x2)
{
    long strut[12] = { 0, 0, 0, height, 0, 0, 0, 0, 0, 0, x1, x2 - 1 };
    XChangeProperty(dpy, w, A("_NET_WM_STRUT_PARTIAL"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)strut, 12);
    XChangeProperty(dpy, w, A("_NET_WM_STRUT"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)strut, 4);
}

// A strut for a panel on one edge of the screen: thickness reserved from that edge of the root
// window, over [start, end) along it.
void SetStrut(Window w, int edge, int thickness, int start, int end)
{
    long strut[12] = {};
    strut[edge] = thickness;                // left, right, top, bottom
    strut[4 + edge * 2] = start;
    strut[5 + edge * 2] = end - 1;
    XChangeProperty(dpy, w, A("_NET_WM_STRUT_PARTIAL"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)strut, 12);
    XChangeProperty(dpy, w, A("_NET_WM_STRUT"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)strut, 4);
}

void SetSticky(Window w)
{
    long all = 0xFFFFFFFF;
    XChangeProperty(dpy, w, A("_NET_WM_DESKTOP"), XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&all, 1);
}

Rect ScreenRect()
{
    // Primary monitor if RandR knows one, else the whole screen.
    Rect r{ 0, 0, DisplayWidth(dpy, scr), DisplayHeight(dpy, scr) };
    XRRScreenResources* res = XRRGetScreenResourcesCurrent(dpy, root);
    if (!res) return r;
    RROutput primary = XRRGetOutputPrimary(dpy, root);
    for (int i = 0; i < res->noutput; ++i) {
        XRROutputInfo* oi = XRRGetOutputInfo(dpy, res, res->outputs[i]);
        if (oi && oi->crtc && (res->outputs[i] == primary || !primary)) {
            XRRCrtcInfo* ci = XRRGetCrtcInfo(dpy, res, oi->crtc);
            if (ci && ci->width) r = { ci->x, ci->y, (int)ci->width, (int)ci->height };
            if (ci) XRRFreeCrtcInfo(ci);
            XRRFreeOutputInfo(oi);
            break;
        }
        if (oi) XRRFreeOutputInfo(oi);
    }
    XRRFreeScreenResources(res);
    return r;
}

Time g_lastEventTime = CurrentTime;

// Window managers compare EWMH request timestamps with server time, so use the
// time of the user input that triggered the request.
Time Now() { return g_lastEventTime; }

bool WindowManagerRunning()
{
    auto v = Cardinals(root, A("_NET_SUPPORTING_WM_CHECK"));
    return !v.empty() && v[0];
}

} // namespace X

// ---- timers -------------------------------------------------------------------

namespace Timers {

struct T { int id; long long due; int ms; bool repeat; std::function<void()> fn; };
static std::vector<T> g_t;
static int g_next = 1;

static long long NowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

int Add(int ms, std::function<void()> fn, bool repeat)
{
    g_t.push_back(T{ g_next, NowMs() + ms, ms, repeat, std::move(fn) });
    return g_next++;
}

void Cancel(int id)
{
    g_t.erase(std::remove_if(g_t.begin(), g_t.end(), [&](const T& t) { return t.id == id; }), g_t.end());
}

int NextTimeoutMs()
{
    if (g_t.empty()) return -1;
    long long now = NowMs(), best = g_t[0].due;
    for (auto& t : g_t) best = std::min(best, t.due);
    return (int)std::max(0LL, best - now);
}

void RunDue()
{
    long long now = NowMs();
    std::vector<T> due;
    for (auto it = g_t.begin(); it != g_t.end();) {
        if (it->due <= now) {
            due.push_back(*it);
            if (it->repeat) { it->due = now + it->ms; ++it; }
            else it = g_t.erase(it);
        } else ++it;
    }
    for (auto& t : due) t.fn();
}

} // namespace Timers
