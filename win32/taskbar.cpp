#include "skin.h"

namespace {

constexpr UINT_PTR TIMER_POLL = 1, TIMER_CLOCK = 2;
constexpr int HIT_NONE = -1, HIT_START = -2, HIT_TRAY = -3;

HWND g_tb = nullptr;
std::vector<Tasks::Task> g_tasks;
std::vector<RECT> g_btn;
RECT g_rcStart{}, g_rcTasks{}, g_rcTray{};
HWND g_active = nullptr;
int  g_hot = HIT_NONE;
bool g_tracking = false;
bool g_appBar = false;
bool g_belowFullscreen = false;
int  g_pollCount = 0;
UINT g_shellHookMsg = 0;
std::wstring g_clock;
int g_clockW = 0;
std::vector<HWND> g_minimizedByUs;

std::wstring ClockText()
{
    wchar_t buf[64] = L"";
    GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, nullptr, nullptr, buf, 64);
    return buf;
}

// Vista's orb is taller than the bar: as RetroBar does, it is shown whole in a layered,
// click-through window of its own over the bar.
HWND g_orb = nullptr;
int g_orbState = -1;

void UpdateOrb()
{
    int w, h;
    if (!g_tb || !Skin::FloatingStart(w, h)) {
        if (g_orb) DestroyWindow(g_orb);
        g_orb = nullptr;
        g_orbState = -1;
        return;
    }
    if (!g_orb) {
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = g_hInst;
        wc.lpszClassName = L"XPShell_StartOrb";
        RegisterClassExW(&wc);   // fails harmlessly when already registered
        g_orb = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
                                L"XPShell_StartOrb", L"", WS_POPUP, 0, 0, w, h, g_tb, nullptr, g_hInst, nullptr);
        g_orbState = -1;
    }
    if (!g_orb) return;
    int state = (StartMenu::IsVisible() ? Skin::Checked : 0) | (g_hot == HIT_START ? Skin::Hover : 0);
    RECT bar;
    GetWindowRect(g_tb, &bar);
    POINT pos{ bar.left + g_rcStart.left + (g_rcStart.right - g_rcStart.left - w) / 2, bar.top + (bar.bottom - bar.top - h) / 2 };
    if (state != g_orbState) {
        g_orbState = state;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HDC screen = GetDC(nullptr);
        HDC mem = CreateCompatibleDC(screen);
        HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bmp) {
            memset(bits, 0, (size_t)w * h * 4);
            Skin::PaintFloatingStart(bits, w, h, state);
            HGDIOBJ old = SelectObject(mem, bmp);
            SIZE sz{ w, h };
            POINT src{ 0, 0 };
            BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
            UpdateLayeredWindow(g_orb, screen, &pos, &sz, mem, &src, 0, &bf, ULW_ALPHA);
            SelectObject(mem, old);
            DeleteObject(bmp);
        }
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
    }
    SetWindowPos(g_orb, HWND_TOPMOST, pos.x, pos.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void Layout()
{
    RECT rc;
    GetClientRect(g_tb, &rc);
    int h = rc.bottom;

    HDC dc = GetDC(g_tb);
    HGDIOBJ of = SelectObject(dc, Theme::Ui());
    SIZE sz{};
    GetTextExtentPoint32W(dc, g_clock.c_str(), (int)g_clock.size(), &sz);
    SelectObject(dc, of);
    ReleaseDC(g_tb, dc);

    int sw = Skin::StartButtonWidth(h);
    g_rcStart = { 0, 0, sw ? sw : S(100), h };
    g_clockW  = sz.cx + S(22);
    g_rcTray  = { rc.right - g_clockW - S(4) - Tray::Width(), 0, rc.right, h };
    Tray::Layout(g_rcTray.left + S(8), h);
    int top = S(3), bottom = S(2), gap = S(3), maxW = S(160), minW = S(28);
    bool themed = Skin::TaskMetrics(top, bottom, gap, maxW, minW);
    g_rcTasks = { g_rcStart.right + (themed ? S(2) : S(6)), top, g_rcTray.left - S(6), h - bottom };
    UpdateOrb();

    g_btn.clear();
    int n = (int)g_tasks.size();
    if (!n) return;
    int avail = g_rcTasks.right - g_rcTasks.left;
    int w = std::min(maxW, (avail - (n - 1) * gap) / n);
    w = std::max(w, minW);
    int x = g_rcTasks.left;
    for (int i = 0; i < n; ++i) {
        g_btn.push_back(RECT{ x, g_rcTasks.top, x + w, g_rcTasks.bottom });
        x += w + gap;
    }
}

int HitTest(POINT pt)
{
    if (PtInRect(&g_rcStart, pt)) return HIT_START;
    if (PtInRect(&g_rcTray, pt)) return HIT_TRAY;
    for (size_t i = 0; i < g_btn.size(); ++i)
        if (PtInRect(&g_btn[i], pt) && g_btn[i].right <= g_rcTasks.right) return (int)i;
    return HIT_NONE;
}

void PaintStart(HDC dc)
{
    if (g_orb) UpdateOrb();
    bool pressed = StartMenu::IsVisible();
    if (Skin::Gtk()) {
        Skin::StartButton(dc, g_rcStart, (pressed ? Skin::Checked : 0) | (g_hot == HIT_START ? Skin::Hover : 0));
        return;
    }
    bool hot = g_hot == HIT_START;
    RECT r = g_rcStart;
    int rad = (r.bottom - r.top) / 2 + S(4);
    HRGN rgn = CreateRoundRectRgn(r.left - rad * 2, r.top, r.right + 1, r.bottom + 1, rad * 2, rad * 2);
    SelectClipRgn(dc, rgn);
    if (pressed)
        Theme::Gradient3(dc, r, RGB(0x2A, 0x7A, 0x2A), RGB(0x24, 0x6E, 0x24), RGB(0x2F, 0x86, 0x2F), 50);
    else if (hot)
        Theme::Gradient3(dc, r, RGB(0x6C, 0xC8, 0x6C), RGB(0x47, 0xB0, 0x47), RGB(0x34, 0x93, 0x34), 45);
    else
        Theme::Gradient3(dc, r, RGB(0x5B, 0xB8, 0x5B), RGB(0x38, 0x9E, 0x38), RGB(0x2A, 0x82, 0x2A), 45);
    Theme::HLine(dc, r.left, r.right, r.top, RGB(0x8A, 0xD6, 0x8A));
    SelectClipRgn(dc, nullptr);
    HBRUSH br = CreateSolidBrush(RGB(0x1E, 0x5E, 0x1E));
    FrameRgn(dc, rgn, br, 1, 1);
    DeleteObject(br);
    DeleteObject(rgn);

    HGDIOBJ of = SelectObject(dc, Theme::Start());
    RECT tr = r;
    tr.left += S(14);
    if (pressed) OffsetRect(&tr, 1, 1);
    Theme::ShadowText(dc, L"start", tr, DT_SINGLELINE | DT_VCENTER | DT_LEFT,
                      RGB(255, 255, 255), RGB(0x16, 0x4A, 0x16));
    SelectObject(dc, of);
}

void PaintTask(HDC dc, size_t i)
{
    const RECT& r = g_btn[i];
    if (r.right > g_rcTasks.right) return;
    const auto& t = g_tasks[i];
    bool active = t.hwnd == g_active && !IsIconic(t.hwnd);
    bool hot = g_hot == (int)i;
    if (Skin::Gtk()) {
        Skin::TaskButton(dc, r, (active ? Skin::Checked : 0) | (hot ? Skin::Hover : 0), t.flashing, t.icon, t.title);
        return;
    }

    if (t.flashing && !active)
        Theme::RoundFill(dc, r, S(3), RGB(0xF2, 0x9E, 0x2C), RGB(0xA8, 0x60, 0x08));
    else if (active)
        Theme::RoundFill(dc, r, S(3), RGB(0x1E, 0x4F, 0xB8), RGB(0x10, 0x34, 0x88));
    else {
        COLORREF fill = hot ? RGB(0x53, 0x96, 0xF8) : RGB(0x3C, 0x81, 0xF3);
        Theme::RoundFill(dc, r, S(3), fill, RGB(0x1B, 0x4C, 0xC0));
        Theme::HLine(dc, r.left + S(2), r.right - S(2), r.top + 1, hot ? RGB(0x8C, 0xBA, 0xFF) : RGB(0x6E, 0xA4, 0xF8));
    }

    int is = S(16);
    int iy = r.top + (r.bottom - r.top - is) / 2;
    int ix = r.left + S(6) + (active ? 1 : 0);
    if (t.icon) DrawIconEx(dc, ix, iy + (active ? 1 : 0), t.icon, is, is, 0, nullptr, DI_NORMAL);

    RECT tr = r;
    tr.left = ix + is + S(5);
    tr.right -= S(5);
    if (active) OffsetRect(&tr, 1, 1);
    if (tr.right > tr.left) {
        HGDIOBJ of = SelectObject(dc, Theme::Ui());
        Theme::ShadowText(dc, t.title, tr, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX,
                          RGB(255, 255, 255), active ? RGB(0x0E, 0x2C, 0x70) : RGB(0x1B, 0x4C, 0xB0));
        SelectObject(dc, of);
    }
}

void PaintTray(HDC dc)
{
    RECT r = g_rcTray;
    if (Skin::Gtk()) {
        Skin::Tray(dc, r);
        Tray::Paint(dc);
        RECT tr = r;
        tr.left = r.right - g_clockW;
        Skin::Clock(dc, tr, g_clock);
        return;
    }
    Theme::Gradient3(dc, r, RGB(0x2B, 0xA7, 0xF2), RGB(0x13, 0x91, 0xEB), RGB(0x0E, 0x76, 0xDA), 45);
    Theme::VLine(dc, r.left, r.top, r.bottom, RGB(0x0F, 0x46, 0xAE));
    Theme::VLine(dc, r.left + 1, r.top, r.bottom, RGB(0x6C, 0xC6, 0xF8));
    Theme::HLine(dc, r.left, r.right, r.top, RGB(0x7F, 0xD2, 0xFA));
    Tray::Paint(dc);
    HGDIOBJ of = SelectObject(dc, Theme::Ui());
    RECT tr = r;
    tr.left = r.right - g_clockW;
    Theme::ShadowText(dc, g_clock, tr, DT_SINGLELINE | DT_VCENTER | DT_CENTER,
                      RGB(255, 255, 255), RGB(0x0B, 0x50, 0xA8));
    SelectObject(dc, of);
}

void Paint(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC wdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    HDC dc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, rc.right, rc.bottom);
    HGDIOBJ ob = SelectObject(dc, bmp);

    if (Skin::Gtk()) Skin::Bar(dc, rc);
    else {
        // Luna-style blue bar: bright top edge, deep blue body.
        Theme::Gradient3(dc, rc, RGB(0x3D, 0x8C, 0xF5), RGB(0x24, 0x5E, 0xDC), RGB(0x1B, 0x48, 0xC0), 30);
        Theme::HLine(dc, 0, rc.right, 0, RGB(0x0E, 0x3A, 0x9E));
        Theme::HLine(dc, 0, rc.right, 1, RGB(0x6A, 0xA8, 0xFA));
    }

    PaintStart(dc);
    for (size_t i = 0; i < g_tasks.size() && i < g_btn.size(); ++i) PaintTask(dc, i);
    PaintTray(dc);

    BitBlt(wdc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, ob);
    DeleteObject(bmp);
    DeleteDC(dc);
    EndPaint(hwnd, &ps);
}

HWND RootOwner(HWND h)
{
    HWND r = GetAncestor(h, GA_ROOTOWNER);
    return r ? r : h;
}

bool IsFullscreen(HWND fg)
{
    if (!fg || fg == g_tb || fg == Desktop::Window() || fg == GetShellWindow()) return false;
    LONG style = GetWindowLongW(fg, GWL_STYLE);
    if ((style & WS_CAPTION) == WS_CAPTION) return false;
    RECT wr;
    GetWindowRect(fg, &wr);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST), &mi);
    return wr.left <= mi.rcMonitor.left && wr.top <= mi.rcMonitor.top &&
           wr.right >= mi.rcMonitor.right && wr.bottom >= mi.rcMonitor.bottom;
}

void Poll()
{
    bool changed = Tasks::Refresh(g_tasks, (g_pollCount++ % 10) == 0);
    if (Tray::Active() && Tray::Poll()) { Layout(); changed = true; }

    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    if (pid != GetCurrentProcessId()) {  // clicks on our own windows keep the last app "active"
        HWND root = fg ? RootOwner(fg) : nullptr;
        HWND active = nullptr;
        for (auto& t : g_tasks) if (t.hwnd == root || t.hwnd == fg) active = t.hwnd;
        if (active != g_active) { g_active = active; changed = true; }
        for (auto& t : g_tasks)
            if (t.flashing && t.hwnd == g_active) { t.flashing = false; changed = true; }
    }

    // Like explorer: step out of the way of fullscreen games and video players.
    bool fs = IsFullscreen(fg);
    if (fs != g_belowFullscreen) {
        g_belowFullscreen = fs;
        if (fs) SetWindowPos(g_tb, fg, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        else    SetWindowPos(g_tb, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    if (changed) {
        Layout();
        InvalidateRect(g_tb, nullptr, FALSE);
    }
}

void ClickTask(int i)
{
    HWND h = g_tasks[i].hwnd;
    if (h == g_active && !IsIconic(h)) {
        ShowWindowAsync(h, SW_MINIMIZE);
        g_active = nullptr;
    } else {
        if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
        SetForegroundWindow(h);
        g_active = h;
        g_minimizedByUs.clear();
    }
    g_tasks[i].flashing = false;
    InvalidateRect(g_tb, nullptr, FALSE);
    SetTimer(g_tb, TIMER_POLL, 150, nullptr);  // catch up quickly, then back to normal rate
}

void TaskMenu(int i, POINT screen)
{
    HWND h = g_tasks[i].hwnd;
    LONG style = GetWindowLongW(h, GWL_STYLE);
    bool iconic = IsIconic(h), zoomed = IsZoomed(h);
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, (iconic || zoomed) ? MF_STRING : MF_STRING | MF_GRAYED, SC_RESTORE, L"&Restore");
    AppendMenuW(m, (!iconic && (style & WS_MINIMIZEBOX)) ? MF_STRING : MF_STRING | MF_GRAYED, SC_MINIMIZE, L"Mi&nimize");
    AppendMenuW(m, (!zoomed && (style & WS_MAXIMIZEBOX)) ? MF_STRING : MF_STRING | MF_GRAYED, SC_MAXIMIZE, L"Ma&ximize");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, SC_CLOSE, L"&Close\tAlt+F4");
    SetMenuDefaultItem(m, SC_CLOSE, FALSE);

    SetForegroundWindow(g_tb);
    UINT cmd = TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, screen.x, screen.y, g_tb, nullptr);
    PostMessageW(g_tb, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (!cmd) return;
    if (cmd == SC_RESTORE || cmd == SC_MAXIMIZE) SetForegroundWindow(h);
    PostMessageW(h, WM_SYSCOMMAND, cmd, 0);
}

void BarMenu(POINT screen)
{
    enum { ID_TASKMGR = 1, ID_DESKTOP, ID_RUN, ID_EXIT, ID_TRAY, ID_START = 600, ID_THEME = 1000 };
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, ID_DESKTOP, L"Show the &Desktop");
    AppendMenuW(m, MF_STRING, ID_TASKMGR, L"Tas&k Manager");
    AppendMenuW(m, MF_STRING, ID_RUN, L"&Run...");
    if (Tray::Active()) AppendMenuW(m, MF_STRING, ID_TRAY, L"Customize &Notifications...");

    // Theme: Luna plus every theme folder FauxDWM's loader can read.
    auto themes = XpTheme::Available();
    HMENU tm = CreatePopupMenu();
    HMENU rb = CreatePopupMenu();   // RetroBar's taskbar styles, in a submenu of their own
    std::string current = Skin::Theme().name;
    for (size_t i = 0; i < themes.size() && i < 500; ++i) {
        const std::string& n = themes[i].name;
        int len = MultiByteToWideChar(CP_UTF8, 0, n.c_str(), -1, nullptr, 0);
        std::wstring w(len, 0);
        MultiByteToWideChar(CP_UTF8, 0, n.c_str(), -1, &w[0], len);
        for (size_t p = 0; (p = w.find(L'&', p)) != std::wstring::npos; p += 2) w.insert(p, 1, L'&');
        bool retro = themes[i].dir.compare(0, 9, "retrobar:") == 0;
        AppendMenuW(retro ? rb : tm, MF_STRING | (n == current ? MF_CHECKED : 0), ID_THEME + i, w.c_str());
    }
    if (GetMenuItemCount(rb) > 0) {
        AppendMenuW(tm, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(tm, MF_POPUP, (UINT_PTR)rb, L"&RetroBar");
    } else {
        DestroyMenu(rb);
    }
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_POPUP, (UINT_PTR)tm, L"T&heme");
    // Start Menu: the same choices as the classic menu's Settings > Taskbar and Start Menu
    std::vector<std::function<void()>> actions;
    std::function<HMENU(const std::vector<Menus::Item>&)> build = [&](const std::vector<Menus::Item>& items) {
        HMENU h = CreatePopupMenu();
        for (auto& it : items) {
            if (it.separator) { AppendMenuW(h, MF_SEPARATOR, 0, nullptr); continue; }
            UINT fl = MF_STRING | (it.disabled ? MF_GRAYED : 0) | (it.check ? MF_CHECKED : 0);
            if (it.submenu && !it.disabled) {
                AppendMenuW(h, MF_POPUP | (fl & ~MF_STRING), (UINT_PTR)build(it.submenu()), it.text.c_str());
            } else {
                actions.push_back(it.action);
                AppendMenuW(h, fl, ID_START + actions.size() - 1, it.text.c_str());
            }
        }
        return h;
    };
    AppendMenuW(m, MF_POPUP, (UINT_PTR)build(StartMenu::StyleItems()), L"&Start Menu");
    if (!g_cfg.shellMode) {
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, ID_EXIT, L"E&xit xpshell");
    }
    SetForegroundWindow(g_tb);
    UINT cmd = TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, screen.x, screen.y, g_tb, nullptr);
    PostMessageW(g_tb, WM_NULL, 0, 0);
    DestroyMenu(m);
    switch (cmd) {
    case ID_TASKMGR: Platform::Launch(L"taskmgr.exe", L"", g_tb); break;
    case ID_DESKTOP: Taskbar::ShowDesktopToggle(); break;
    case ID_RUN:     Platform::ShowRunDialog(g_tb); break;
    case ID_TRAY:    Tray::ShowCustomizeMenu(screen); break;
    case ID_EXIT:    DestroyWindow(g_tb); break;
    default:
        if (cmd >= ID_START && cmd - ID_START < actions.size()) {
            if (actions[cmd - ID_START]) actions[cmd - ID_START]();
        } else if (cmd >= ID_THEME && cmd - ID_THEME < themes.size()) {
            const auto& e = themes[cmd - ID_THEME];
            std::string err;
            if (Skin::Load(e.dir.empty() ? e.name : e.dir, err)) {
                XpTheme::SetSetting("Theme", e.name);
                StartMenu::Hide();
                Taskbar::Reposition();   // the new theme's bar may be taller or shorter
                Taskbar::Relayout();
            } else {
                MessageBoxW(g_tb, L"That theme could not be loaded.", L"xpshell", MB_ICONWARNING);
            }
        }
    }
}

void AppBarRegister()
{
    APPBARDATA abd{ sizeof(abd) };
    abd.hWnd = g_tb;
    abd.uCallbackMessage = WM_XP_APPBAR;
    g_appBar = SHAppBarMessage(ABM_NEW, &abd) != 0;
}

void AppBarRemove()
{
    if (!g_appBar) return;
    APPBARDATA abd{ sizeof(abd) };
    abd.hWnd = g_tb;
    SHAppBarMessage(ABM_REMOVE, &abd);
    g_appBar = false;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == g_shellHookMsg && g_shellHookMsg) {
        // Shell hook messages (Windows only; Wine relies on polling alone).
        HWND h = (HWND)lp;
        switch (wp & 0x7FFF) {
        case HSHELL_FLASH:
            for (auto& t : g_tasks) if (t.hwnd == h) t.flashing = true;
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        case HSHELL_WINDOWCREATED: case HSHELL_WINDOWDESTROYED:
        case HSHELL_WINDOWACTIVATED: case HSHELL_REDRAW:
            SetTimer(hwnd, TIMER_POLL, 50, nullptr);
            break;
        }
        return 0;
    }

    if (Tray::Active()) {
        switch (msg) {
        case WM_COPYDATA:
            return Tray::OnCopyData((const COPYDATASTRUCT*)lp);
        case WM_NOTIFY: {
            LRESULT r = 0;
            if (Tray::OnNotify((NMHDR*)lp, r)) return r;
            break;
        }
        case WM_MOUSELEAVE:
            Tray::Mouse(WM_MOUSELEAVE, POINT{ -1, -1 });
            break;
        case WM_MOUSEMOVE:
        case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
        case WM_MBUTTONDOWN: case WM_MBUTTONUP: case WM_MBUTTONDBLCLK: {
            // Mouse input over a notification icon belongs to the icon's program.
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            if (Tray::HitTest(pt) != -1) {
                if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) StartMenu::Hide();
                Tray::Mouse(msg, pt);
                if (msg != WM_MOUSEMOVE) return 0;
            } else if (msg == WM_MOUSEMOVE) {
                Tray::Mouse(WM_MOUSELEAVE, pt);
            }
            break;
        }
        }
    }

    switch (msg) {
    case WM_CREATE:
        g_tb = hwnd;
        g_clock = ClockText();
        SetTimer(hwnd, TIMER_POLL, 300, nullptr);
        SetTimer(hwnd, TIMER_CLOCK, 1000, nullptr);
        return 0;

    case WM_TIMER:
        if (wp == TIMER_POLL) {
            SetTimer(hwnd, TIMER_POLL, 300, nullptr);
            Poll();
        } else if (wp == TIMER_CLOCK) {
            std::wstring c = ClockText();
            if (c != g_clock) { g_clock = c; Layout(); InvalidateRect(hwnd, nullptr, FALSE); }
        } else {
            Tray::OnTimer(wp);
        }
        return 0;

    case WM_PAINT:
        Paint(hwnd);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE:
        Layout();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_MOUSEACTIVATE:
        // Never take focus: the app the user is working in stays "active",
        // and we can still call SetForegroundWindow because we received the input.
        return MA_NOACTIVATE;

    case WM_MOUSEMOVE: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int hot = HitTest(pt);
        if (hot != g_hot) { g_hot = hot; InvalidateRect(hwnd, nullptr, FALSE); }
        if (!g_tracking) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            g_tracking = TrackMouseEvent(&tme) != 0;
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        g_tracking = false;
        g_hot = HIT_NONE;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_LBUTTONDOWN: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int hit = HitTest(pt);
        if (hit == HIT_START) { StartMenu::Toggle(); return 0; }
        StartMenu::Hide();
        if (hit >= 0) ClickTask(hit);
        return 0;
    }

    case WM_LBUTTONDBLCLK: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int hit = HitTest(pt);
        if (hit == HIT_TRAY) Platform::Launch(L"control.exe", L"timedate.cpl", hwnd);
        else if (hit == HIT_START) StartMenu::Toggle();
        else if (hit >= 0) ClickTask(hit);
        return 0;
    }

    case WM_RBUTTONUP: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        StartMenu::Hide();
        int hit = HitTest(pt);
        ClientToScreen(hwnd, &pt);
        if (hit >= 0) TaskMenu(hit, pt);
        else BarMenu(pt);
        return 0;
    }

    case WM_XP_TOGGLESTART: StartMenu::Toggle(); return 0;
    case WM_XP_RUN:         StartMenu::Hide(); Platform::ShowRunDialog(hwnd); return 0;
    case WM_XP_SHOWDESKTOP: Taskbar::ShowDesktopToggle(); return 0;
    case WM_XP_MYCOMPUTER:  Platform::LaunchCsidl(CSIDL_DRIVES, hwnd); return 0;

    case WM_XP_APPBAR:
        if (wp == ABN_POSCHANGED) Taskbar::Reposition();
        return 0;

    case WM_DISPLAYCHANGE:
        Taskbar::Reposition();
        if (g_cfg.wantDesktop) Desktop::Reposition();
        return 0;

    case WM_SETTINGCHANGE:
        if (wp == SPI_SETDESKWALLPAPER && g_cfg.wantDesktop) Desktop::ReloadWallpaper();
        if (wp == 0 || wp == SPI_SETNONCLIENTMETRICS) { g_clock = ClockText(); Layout(); InvalidateRect(hwnd, nullptr, FALSE); }
        return 0;

    case WM_QUERYENDSESSION:
        return TRUE;

    case WM_CLOSE:
        // Alt+F4 on the taskbar opens the shut down dialog, like explorer.
        if (g_cfg.shellMode) Session::ShowTurnOffDialog(hwnd);
        else DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        using DeregFn = BOOL (WINAPI*)(HWND);
        if (auto f = (DeregFn)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "DeregisterShellHookWindow")) f(hwnd);
        AppBarRemove();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

namespace Taskbar {

HWND Window() { return g_tb; }
int  Height()
{
    int h = Skin::BarHeight();
    return h ? h : S(30);
}
void Invalidate() { if (g_tb) InvalidateRect(g_tb, nullptr, FALSE); }
void Relayout() { if (g_tb) { Layout(); InvalidateRect(g_tb, nullptr, FALSE); } }

RECT StartButtonScreenRect()
{
    RECT r = g_rcStart;
    MapWindowPoints(g_tb, nullptr, (POINT*)&r, 2);
    return r;
}

bool Create()
{
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    // Owning the notification area means being "Shell_TrayWnd": that is the window
    // Shell_NotifyIcon() looks for, on Windows and in Wine alike. With Explorer
    // still running (launcher mode on Windows) the tray stays Explorer's.
    bool ownTray = g_cfg.shellMode || g_cfg.underWine;
    wc.lpszClassName = ownTray ? L"Shell_TrayWnd" : L"XPShell_Taskbar";
    if (!RegisterClassExW(&wc)) return false;

    RECT mon = Platform::PrimaryMonitorRect();
    HWND h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, L"xpshell taskbar",
                             WS_POPUP | WS_CLIPCHILDREN,
                             mon.left, mon.bottom - Height(), mon.right - mon.left, Height(),
                             nullptr, nullptr, g_hInst, nullptr);
    if (!h) return false;

    // Explorer still running on Windows (launcher mode): reserve space through the AppBar API.
    if (!g_cfg.shellMode && !g_cfg.underWine) AppBarRegister();

    using RegFn = BOOL (WINAPI*)(HWND);
    if (auto f = (RegFn)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "RegisterShellHookWindow"))
        if (f(h)) g_shellHookMsg = RegisterWindowMessageW(L"SHELLHOOK");

    if (ownTray) Tray::Init(h);
    Reposition();
    ShowWindow(h, SW_SHOWNOACTIVATE);
    Poll();
    return true;
}

void Reposition()
{
    if (!g_tb) return;
    RECT mon = Platform::PrimaryMonitorRect();
    RECT bar{ mon.left, mon.bottom - Height(), mon.right, mon.bottom };

    if (g_appBar) {
        APPBARDATA abd{ sizeof(abd) };
        abd.hWnd = g_tb;
        abd.uEdge = ABE_BOTTOM;
        abd.rc = mon;
        SHAppBarMessage(ABM_QUERYPOS, &abd);
        abd.rc.top = abd.rc.bottom - Height();
        SHAppBarMessage(ABM_SETPOS, &abd);
        bar = abd.rc;
    } else {
        RECT work = mon;
        work.bottom = bar.top;
        Platform::SetWorkArea(work);
    }
    SetWindowPos(g_tb, HWND_TOPMOST, bar.left, bar.top, bar.right - bar.left, bar.bottom - bar.top,
                 SWP_NOACTIVATE);
    Layout();
}

void ShowDesktopToggle()
{
    if (!g_minimizedByUs.empty()) {
        for (HWND h : g_minimizedByUs)
            if (IsWindow(h) && IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
        g_minimizedByUs.clear();
        return;
    }
    for (auto& t : g_tasks) {
        if (IsIconic(t.hwnd)) continue;
        LONG style = GetWindowLongW(t.hwnd, GWL_STYLE);
        if (!(style & WS_MINIMIZEBOX)) continue;
        ShowWindowAsync(t.hwnd, SW_MINIMIZE);
        g_minimizedByUs.push_back(t.hwnd);
    }
    if (HWND d = Desktop::Window()) SetForegroundWindow(d);
}

} // namespace Taskbar
