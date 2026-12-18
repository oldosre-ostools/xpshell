#include "skin.h"
#include <X11/keysym.h>
#include <algorithm>
#include <csignal>
#include <cstring>
#include <dirent.h>
#include <set>
#include <unistd.h>

namespace {

// ---- Turn Off / Log Off / End Programs: the XP blue box ----------------------

struct Choice {
    std::string label;
    void (*icon)(cairo_t*, const Rect&);
    std::function<void()> action;
    Rect rc;
};

class Box : public XWin {
public:
    std::string title;
    std::string message;
    std::vector<Choice> choices;
    Rect cancel;
    int hot = -1;   // index into choices, or 100 for Cancel

    void Open(const std::string& t, const std::string& msg, std::vector<Choice> cs)
    {
        title = t; message = msg; choices = std::move(cs);
        int bw = S(312), bh = S(196);
        Rect s = X::ScreenRect();
        create(s.x + (s.w - bw) / 2, s.y + (s.h - bh) / 2, bw, bh, true,
               ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask);
        int n = (int)choices.size();
        int slot = S(80);
        int x0 = (bw - n * slot) / 2;
        for (int i = 0; i < n; ++i) choices[i].rc = { x0 + i * slot + (slot - S(33)) / 2, S(68), S(33), S(33) };
        cancel = { bw - S(84), bh - S(34), S(72), S(23) };
        show();
        Popups::Grab(win);
    }

    void PaintGtk(cairo_t* cr)
    {
        Skin::DialogBackground(cr, Rect{ 0, 0, w, h });
        Skin::DialogFrame(cr, Rect{ 0, 0, w, h });   // the raised border first: it has a background of its own
        int th = Skin::DialogTitleHeight();
        Skin::DialogTitle(cr, Rect{ S(3), S(3), w - S(6), th }, title);
        if (!message.empty()) Skin::DialogText(cr, Rect{ S(14), th + S(10), w - S(28), S(20) }, message);
        for (size_t i = 0; i < choices.size(); ++i) {
            auto& c = choices[i];
            Rect r = c.rc;
            if ((int)i == hot) { r.x -= 1; r.y -= 1; r.w += 2; r.h += 2; }
            c.icon(cr, r);
            Skin::DialogText(cr, Rect{ c.rc.x - S(24), c.rc.bottom() + S(6), c.rc.w + S(48), S(16) }, c.label, Draw::Center);
        }
        Skin::Button(cr, cancel, "Cancel", hot == 100, true);
    }

    void paint(cairo_t* cr) override
    {
        if (Skin::Gtk()) { PaintGtk(cr); return; }
        int head = S(44), foot = S(46);
        Draw::Gradient(cr, Rect{ 0, 0, w, head }, C(0x0A3DA0), C(0x002A8C));
        Draw::Gradient(cr, Rect{ 0, head, w, h - head - foot }, C(0x7DA2EE), C(0x5174D4));
        Draw::HLine(cr, 0, w, head, C(0xB6CCF5));
        Draw::Gradient(cr, Rect{ 0, h - foot, w, foot }, C(0x002A8C), C(0x0A3DA0));
        Draw::ShadowText(cr, title, Rect{ S(12), 0, w - S(24), head }, S(16), C(0xFFFFFF), C(0x001A60), Draw::Left, true);
        if (!message.empty())
            Draw::Text(cr, message, Rect{ S(14), head + S(4), w - S(28), S(20) }, S(11), C(0xFFFFFF));
        for (size_t i = 0; i < choices.size(); ++i) {
            auto& c = choices[i];
            Rect r = c.rc;
            if ((int)i == hot) { r.x -= 1; r.y -= 1; r.w += 2; r.h += 2; }
            c.icon(cr, r);
            Draw::ShadowText(cr, c.label, Rect{ c.rc.x - S(24), c.rc.bottom() + S(6), c.rc.w + S(48), S(16) }, S(11),
                             C(0xFFFFFF), C(0x103C96), Draw::Center);
        }
        Draw::RoundFill(cr, cancel, S(3), hot == 100 ? C(0xFFF8E0) : C(0xF4F2E8), C(0x003C74));
        Draw::Text(cr, "Cancel", cancel, S(11), C(0x000000), Draw::Center);
        cairo_set_source_rgb(cr, 0, 0.15, 0.45);
        cairo_rectangle(cr, 0.5, 0.5, w - 1, h - 1);
        cairo_stroke(cr);
    }

    int HitTest(int x, int y)
    {
        for (size_t i = 0; i < choices.size(); ++i) {
            Rect r = choices[i].rc;
            Rect big{ r.x - S(20), r.y, r.w + S(40), r.h + S(26) };
            if (big.contains(x, y)) return (int)i;
        }
        return cancel.contains(x, y) ? 100 : -1;
    }

    void Close();

    void onEvent(XEvent& ev) override
    {
        switch (ev.type) {
        case Expose: if (ev.xexpose.count == 0) redraw(); break;
        case MotionNotify: { int k = HitTest(ev.xmotion.x, ev.xmotion.y); if (k != hot) { hot = k; redraw(); } break; }
        case ButtonRelease: {
            int k = HitTest(ev.xbutton.x, ev.xbutton.y);
            if (k == 100) Close();
            else if (k >= 0) { auto a = choices[k].action; Close(); a(); }
            break;
        }
        case KeyPress:
            if (XLookupKeysym(&ev.xkey, 0) == XK_Escape) Close();
            break;
        }
    }
};

Box* g_box = nullptr;
void Box::Close()
{
    XUngrabPointer(dpy, CurrentTime);
    XUngrabKeyboard(dpy, CurrentTime);
    Box* self = this;
    g_box = nullptr;
    Timers::Add(0, [self] { delete self; });   // not while inside our own event handler
}

void OpenBox(const std::string& title, const std::string& msg, std::vector<Choice> cs)
{
    Popups::CloseAll();
    if (g_box) g_box->Close();
    g_box = new Box();
    g_box->Open(title, msg, std::move(cs));
}

// ---- closing programs before log off / shut down ------------------------------

std::vector<Window> TaskWindows()
{
    std::vector<Window> v;
    for (Window w : X::ClientList()) if (X::IsTaskWindow(w)) v.push_back(w);
    return v;
}

void Finish(const std::string& action)
{
    if (action == "poweroff") Apps::Spawn("systemctl poweroff || loginctl poweroff");
    else if (action == "reboot") Apps::Spawn("systemctl reboot || loginctl reboot");
    g_exitCode = 0;
    g_quit = true;
}

void EndNow()
{
    for (Window w : TaskWindows()) {
        auto pid = X::Cardinals(w, X::A("_NET_WM_PID"));
        if (!pid.empty() && pid[0] > 1 && pid[0] != getpid()) kill((pid_t)pid[0], SIGTERM);
        else XKillClient(dpy, w);
    }
    XSync(dpy, False);
}

void CloseProgramsThen(const std::string& action)
{
    for (Window w : TaskWindows()) X::Close(w);
    auto start = std::make_shared<int>(0);
    auto poll = std::make_shared<std::function<void()>>();
    *poll = [action, start, poll] {
        if (TaskWindows().empty()) { Finish(action); return; }
        if (++*start < 60) { Timers::Add(250, *poll); return; }   // ~15 s, as Windows waits
        Choice end{ "End Now", Draw::PowerIcon, [action] { EndNow(); Timers::Add(1500, [action] { Finish(action); }); }, {} };
        Choice wait{ "Wait", Draw::RestartIcon, [action] { CloseProgramsThen(action); }, {} };
        OpenBox("End Programs", "Some programs are still running.", { end, wait });
    };
    Timers::Add(250, *poll);
}

// ---- Run dialog: a normal managed window in XP "Luna" beige -------------------

class RunDlg : public XWin {
public:
    std::string text;
    size_t cursor = 0;
    Rect field, ok, cancel;
    int hot = -1;

    void Open()
    {
        int bw = S(347), bh = S(150);
        Rect s = Panel::WorkArea();
        create(s.x + S(12), s.bottom() - bh - S(40), bw, bh, false,
               ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask | FocusChangeMask);
        XStoreName(dpy, win, "Run");
        X::SetWindowType(win, "_NET_WM_WINDOW_TYPE_DIALOG");
        Atom del = X::A("WM_DELETE_WINDOW");
        XSetWMProtocols(dpy, win, &del, 1);
        XSizeHints sh{};
        sh.flags = PMinSize | PMaxSize | PPosition;
        sh.min_width = sh.max_width = bw;
        sh.min_height = sh.max_height = bh;
        XSetWMNormalHints(dpy, win, &sh);
        field = { S(56), S(64), bw - S(68), S(21) };
        cancel = { bw - S(12) - S(75), bh - S(12) - S(23), S(75), S(23) };
        ok = { cancel.x - S(8) - S(75), cancel.y, S(75), S(23) };
        show();
        X::Activate(win);
    }

    void Button(cairo_t* cr, const Rect& r, const char* label, bool hl, bool def)
    {
        cairo_save(cr);
        Draw::RoundPath(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1, S(3));
        cairo_clip(cr);
        Draw::Gradient(cr, r, C(0xFFFFFF), hl ? C(0xF5E3B5) : C(0xE6E3D6));
        cairo_restore(cr);
        Draw::RoundPath(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1, S(3));
        cairo_set_source_rgb(cr, 0, 0.235, 0.455);
        cairo_set_line_width(cr, def ? 1.6 : 1);
        cairo_stroke(cr);
        Draw::Text(cr, label, r, S(11), C(0x000000), Draw::Center);
    }

    void PaintGtk(cairo_t* cr)
    {
        Skin::DialogBackground(cr, Rect{ 0, 0, w, h });
        Draw::Icon(cr, Draw::ThemeIcon("system-run", S(32)), S(12), S(12), S(32));
        Skin::DialogText(cr, Rect{ S(56), S(12), w - S(68), S(40) },
                         "Type the name of a program, folder, document, or Internet resource, and xpshell will open it for you.",
                         Draw::Left, 3);
        Skin::DialogText(cr, Rect{ S(12), field.y, S(40), field.h }, "Open:");
        Skin::Entry(cr, field);
        Rect tr{ field.x + S(4), field.y, field.w - S(8), field.h };
        Skin::DialogText(cr, tr, text);
        int cx = tr.x + Draw::TextWidth(cr, text.substr(0, cursor), S(11));
        Draw::VLine(cr, cx, field.y + S(4), field.bottom() - S(4), C(0x000000));
        Skin::Button(cr, ok, "OK", hot == 0, true);
        Skin::Button(cr, cancel, "Cancel", hot == 1, false);
    }

    void paint(cairo_t* cr) override
    {
        if (Skin::Gtk()) { PaintGtk(cr); return; }
        Draw::Fill(cr, Rect{ 0, 0, w, h }, C(0xECE9D8));
        Draw::Icon(cr, Draw::ThemeIcon("system-run", S(32)), S(12), S(12), S(32));
        Draw::Text(cr, "Type the name of a program, folder, document, or Internet resource, and xpshell will open it for you.",
                   Rect{ S(56), S(12), w - S(68), S(40) }, S(11), C(0x000000), Draw::Left, false, false, 3);
        Draw::Text(cr, "Open:", Rect{ S(12), field.y, S(40), field.h }, S(11), C(0x000000));
        Draw::Fill(cr, field, C(0xFFFFFF));
        cairo_set_source_rgb(cr, 0.5, 0.62, 0.73);
        cairo_rectangle(cr, field.x + 0.5, field.y + 0.5, field.w - 1, field.h - 1);
        cairo_stroke(cr);
        Rect tr{ field.x + S(4), field.y, field.w - S(8), field.h };
        Draw::Text(cr, text, tr, S(11), C(0x000000));
        int cx = tr.x + Draw::TextWidth(cr, text.substr(0, cursor), S(11));
        Draw::VLine(cr, cx, field.y + S(4), field.bottom() - S(4), C(0x000000));
        Button(cr, ok, "OK", hot == 0, true);
        Button(cr, cancel, "Cancel", hot == 1, false);
    }

    void Submit()
    {
        std::string cmd = text;
        while (!cmd.empty() && cmd.back() == ' ') cmd.pop_back();
        if (cmd.empty()) return;
        Close();
        bool looksLikePath = cmd[0] == '/' || cmd[0] == '~' || cmd.find("://") != std::string::npos;
        if (cmd[0] == '~') if (const char* home = getenv("HOME")) cmd = home + cmd.substr(1);
        if (looksLikePath || cmd.find(".exe") != std::string::npos) Apps::Open(cmd);
        else Apps::Spawn(cmd);
    }

    void Close();

    void onEvent(XEvent& ev) override
    {
        switch (ev.type) {
        case Expose: if (ev.xexpose.count == 0) redraw(); break;
        case ClientMessage:
            if ((Atom)ev.xclient.data.l[0] == X::A("WM_DELETE_WINDOW")) Close();
            break;
        case FocusIn: XSetInputFocus(dpy, win, RevertToParent, CurrentTime); break;
        case MotionNotify: {
            int k = ok.contains(ev.xmotion.x, ev.xmotion.y) ? 0 : cancel.contains(ev.xmotion.x, ev.xmotion.y) ? 1 : -1;
            if (k != hot) { hot = k; redraw(); }
            break;
        }
        case ButtonPress: XSetInputFocus(dpy, win, RevertToParent, CurrentTime); break;
        case ButtonRelease:
            if (ok.contains(ev.xbutton.x, ev.xbutton.y)) Submit();
            else if (cancel.contains(ev.xbutton.x, ev.xbutton.y)) Close();
            break;
        case KeyPress: {
            char buf[32];
            KeySym ks;
            int n = XLookupString(&ev.xkey, buf, sizeof(buf), &ks, nullptr);
            switch (ks) {
            case XK_Return: case XK_KP_Enter: Submit(); return;
            case XK_Escape: Close(); return;
            case XK_BackSpace:
                if (cursor) {
                    size_t p = cursor - 1;
                    while (p > 0 && ((unsigned char)text[p] & 0xC0) == 0x80) --p;   // whole UTF-8 char
                    text.erase(p, cursor - p);
                    cursor = p;
                }
                break;
            case XK_Delete:
                if (cursor < text.size()) {
                    size_t e = cursor + 1;
                    while (e < text.size() && ((unsigned char)text[e] & 0xC0) == 0x80) ++e;
                    text.erase(cursor, e - cursor);
                }
                break;
            case XK_Left: while (cursor && ((unsigned char)text[--cursor] & 0xC0) == 0x80) {} break;
            case XK_Right: if (cursor < text.size()) { ++cursor; while (cursor < text.size() && ((unsigned char)text[cursor] & 0xC0) == 0x80) ++cursor; } break;
            case XK_Home: cursor = 0; break;
            case XK_End: cursor = text.size(); break;
            default:
                for (int i = 0; i < n; ++i) {
                    unsigned char c = (unsigned char)buf[i];
                    if (c < 32 || c == 127) continue;
                    std::string u;
                    if (c < 0x80) u = (char)c;
                    else { u += (char)(0xC0 | (c >> 6)); u += (char)(0x80 | (c & 0x3F)); }   // Latin-1 -> UTF-8
                    text.insert(cursor, u);
                    cursor += u.size();
                }
            }
            redraw();
            break;
        }
        }
    }
};

RunDlg* g_run = nullptr;
void RunDlg::Close()
{
    RunDlg* self = this;
    g_run = nullptr;
    hide();
    Timers::Add(0, [self] { delete self; });
}

} // namespace

namespace Session {

void ShowTurnOff()
{
    Choice standBy{ "Stand By", Draw::StandByIcon, [] { Apps::Spawn("systemctl suspend || loginctl suspend"); }, {} };
    Choice off{ "Turn Off", Draw::PowerIcon, [] { CloseProgramsThen("poweroff"); }, {} };
    Choice restart{ "Restart", Draw::RestartIcon, [] { CloseProgramsThen("reboot"); }, {} };
    OpenBox("Turn off computer", "", { standBy, off, restart });
}

void ShowLogOff()
{
    Choice lo{ g_sessionMode ? "Log Off" : "Exit xpshell", Draw::LogOffIcon,
               [] { if (g_sessionMode) CloseProgramsThen("logoff"); else g_quit = true; }, {} };
    OpenBox(g_sessionMode ? "Log Off" : "Exit xpshell", "", { lo });
}

void ShowRun()
{
    Popups::CloseAll();
    if (g_run) { X::Activate(g_run->win); return; }
    g_run = new RunDlg();
    g_run->Open();
}

void RunAutostart()
{
    // XDG autostart: user entries override system ones with the same file name.
    std::vector<std::string> dirs;
    const char* home = getenv("HOME");
    const char* xch = getenv("XDG_CONFIG_HOME");
    dirs.push_back(xch && *xch ? std::string(xch) + "/autostart" : std::string(home ? home : "") + "/.config/autostart");
    const char* xcd = getenv("XDG_CONFIG_DIRS");
    std::string sys = xcd && *xcd ? xcd : "/etc/xdg";
    size_t s = 0;
    while (s <= sys.size()) {
        size_t e = sys.find(':', s);
        if (e == std::string::npos) e = sys.size();
        if (e > s) dirs.push_back(sys.substr(s, e - s) + "/autostart");
        s = e + 1;
    }
    std::set<std::string> seen;
    for (auto& d : dirs) {
        DIR* dir = opendir(d.c_str());
        if (!dir) continue;
        while (dirent* e = readdir(dir)) {
            std::string n = e->d_name;
            if (n.size() < 9 || n.compare(n.size() - 8, 8, ".desktop") || seen.count(n)) continue;
            seen.insert(n);   // also hides the system entry when a user entry is Hidden=true
            Apps::App a;
            if (Apps::ParseDesktopFile(d + "/" + n, a, true)) Apps::Launch(a);
        }
        closedir(dir);
    }
}

} // namespace Session

// ---- keyboard shortcuts ----------------------------------------------------------

namespace Keys {

static bool g_superDown = false, g_superCombo = false;

static void GrabKey(KeySym ks, unsigned mods)
{
    KeyCode kc = XKeysymToKeycode(dpy, ks);
    if (!kc) return;
    // Also grab with NumLock (Mod2) and CapsLock so the shortcut works regardless.
    for (unsigned extra : { 0u, (unsigned)Mod2Mask, (unsigned)LockMask, (unsigned)(Mod2Mask | LockMask) })
        XGrabKey(dpy, kc, mods | extra, root, True, GrabModeAsync, GrabModeAsync);
}

void Init()
{
    GrabKey(XK_Super_L, AnyModifier);
    GrabKey(XK_Super_R, AnyModifier);
    GrabKey(XK_Escape, ControlMask);
    XSync(dpy, False);
}

void OnKey(XKeyEvent& ev)
{
    KeySym ks = XLookupKeysym(&ev, 0);
    bool press = ev.type == KeyPress;
    if (ks == XK_Super_L || ks == XK_Super_R) {
        if (press) { g_superDown = true; g_superCombo = false; }
        else { if (g_superDown && !g_superCombo) StartMenu::Toggle(); g_superDown = false; }
        return;
    }
    if (!press) return;
    if (g_superDown) {
        g_superCombo = true;
        switch (ks) {
        case XK_r: Session::ShowRun(); break;
        case XK_e: Apps::Open(getenv("HOME") ? getenv("HOME") : "/"); break;
        case XK_d: case XK_m: X::SetShowingDesktop(!X::ShowingDesktop()); break;
        case XK_l: Apps::Spawn("loginctl lock-session || xdg-screensaver lock"); break;
        case XK_period: case XK_semicolon: EmojiPicker::Toggle(); break;
        }
        return;
    }
    if (ks == XK_Escape && (ev.state & ControlMask)) StartMenu::Toggle();
}

} // namespace Keys
