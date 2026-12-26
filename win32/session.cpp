#include "skin.h"
#include <wtsapi32.h>

namespace {

// Windows 10/11 record "disabled in Task Manager" here; honour it like explorer does.
bool StartupApproved(const wchar_t* subkey, const std::wstring& name)
{
    std::wstring path = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\";
    path += subkey;
    for (HKEY root : { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE }) {
        BYTE data[16];
        DWORD size = sizeof(data), type = 0;
        if (RegGetValueW(root, path.c_str(), name.c_str(), RRF_RT_REG_BINARY, &type, data, &size) == ERROR_SUCCESS &&
            size >= 1 && (data[0] & 1))
            return false;
    }
    return true;
}

void RunCommandLine(const std::wstring& raw)
{
    wchar_t expanded[2048];
    if (!ExpandEnvironmentStringsW(raw.c_str(), expanded, 2048)) return;
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, expanded, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

void RunKey(HKEY root, const wchar_t* path, const wchar_t* approvedSubkey)
{
    HKEY k;
    if (RegOpenKeyExW(root, path, 0, KEY_READ, &k) != ERROR_SUCCESS) return;
    for (DWORD i = 0;; ++i) {
        wchar_t name[256];
        BYTE data[4096];
        DWORD nlen = 256, dlen = sizeof(data) - sizeof(wchar_t), type = 0;
        LONG r = RegEnumValueW(k, i, name, &nlen, nullptr, &type, data, &dlen);
        if (r == ERROR_NO_MORE_ITEMS) break;
        if (r != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) continue;
        data[dlen] = data[dlen + 1] = 0;
        if (!StartupApproved(approvedSubkey, name)) continue;
        RunCommandLine((const wchar_t*)data);
    }
    RegCloseKey(k);
}

void RunFolder(int csidl)
{
    std::wstring dir = Platform::FolderPath(csidl);
    if (dir.empty()) return;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        if (!lstrcmpiW(fd.cFileName, L"desktop.ini")) continue;
        if (!StartupApproved(L"StartupFolder", fd.cFileName)) continue;
        std::wstring full = dir + L"\\" + fd.cFileName;
        ShellExecuteW(nullptr, nullptr, full.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
    } while (FindNextFileW(f, &fd));
    FindClose(f);
}

bool EnableShutdownPrivilege()
{
    HANDLE tok;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) return false;
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid);
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    BOOL ok = AdjustTokenPrivileges(tok, FALSE, &tp, 0, nullptr, nullptr);
    CloseHandle(tok);
    return ok && GetLastError() == ERROR_SUCCESS;
}

// The XP "Turn off computer" box, identical in layout to linux/session.cpp.
// Returns the id of the chosen button, or 0 for Cancel/Escape.
struct BoxState {
    std::wstring title, message;
    std::vector<std::pair<int, std::wstring>> buttons;
    std::vector<RECT> rc;
    RECT cancel{};
    int hot = -1;     // index, or 100 for Cancel
    int result = 0;
    bool done = false;
};

void DrawBoxIcon(HDC dc, int id, const RECT& r)
{
    switch (id) {
    case 100: case 200: Theme::DrawPowerIcon(dc, r); break;
    case 101: case 201: Theme::DrawRestartIcon(dc, r); break;
    case 202: Theme::DrawStandByIcon(dc, r); break;
    default: Theme::DrawLogOffIcon(dc, r); break;
    }
}

int BoxHit(BoxState* st, POINT pt)
{
    for (size_t i = 0; i < st->rc.size(); ++i) {
        RECT big = st->rc[i];
        InflateRect(&big, S(20), 0);
        big.bottom += S(26);
        if (PtInRect(&big, pt)) return (int)i;
    }
    return PtInRect(&st->cancel, pt) ? 100 : -1;
}

LRESULT CALLBACK BoxProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto st = (BoxState*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)lp)->lpCreateParams);
        break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC wdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HDC dc = CreateCompatibleDC(wdc);
        HBITMAP bmp = CreateCompatibleBitmap(wdc, rc.right, rc.bottom);
        HGDIOBJ ob = SelectObject(dc, bmp);
        if (Skin::Gtk()) {
            // Theme look: a plain dialog with the theme's title bar.
            Skin::DialogBackground(dc, rc);
            int th = Skin::DialogTitleHeight();
            Skin::DialogTitle(dc, RECT{ S(3), S(3), rc.right - S(3), S(3) + th }, st->title);
            HGDIOBJ f0 = SelectObject(dc, Theme::Ui());
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, Skin::DialogText());
            if (!st->message.empty()) {
                RECT mr{ S(14), th + S(10), rc.right - S(14), th + S(30) };
                DrawTextW(dc, st->message.c_str(), -1, &mr, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            }
            for (size_t i = 0; i < st->rc.size(); ++i) {
                RECT r = st->rc[i];
                if ((int)i == st->hot) InflateRect(&r, 1, 1);
                DrawBoxIcon(dc, st->buttons[i].first, r);
                RECT lr{ st->rc[i].left - S(24), st->rc[i].bottom + S(6), st->rc[i].right + S(24), st->rc[i].bottom + S(22) };
                DrawTextW(dc, st->buttons[i].second.c_str(), -1, &lr, DT_SINGLELINE | DT_CENTER | DT_NOPREFIX);
            }
            SelectObject(dc, f0);
            Skin::Button(dc, st->cancel, L"Cancel", st->hot == 100, true);
            BitBlt(wdc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
            SelectObject(dc, ob);
            DeleteObject(bmp);
            DeleteDC(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        int head = S(44), foot = S(46);
        RECT h{ 0, 0, rc.right, head }, b{ 0, head, rc.right, rc.bottom - foot }, f{ 0, rc.bottom - foot, rc.right, rc.bottom };
        Theme::Gradient(dc, h, RGB(0x0A, 0x3D, 0xA0), RGB(0x00, 0x2A, 0x8C));
        Theme::Gradient(dc, b, RGB(0x7D, 0xA2, 0xEE), RGB(0x51, 0x74, 0xD4));
        Theme::HLine(dc, 0, rc.right, head, RGB(0xB6, 0xCC, 0xF5));
        Theme::Gradient(dc, f, RGB(0x00, 0x2A, 0x8C), RGB(0x0A, 0x3D, 0xA0));
        HGDIOBJ of = SelectObject(dc, Theme::Header());
        RECT tr{ S(12), 0, rc.right - S(12), head };
        Theme::ShadowText(dc, st->title, tr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX, RGB(255, 255, 255), RGB(0, 0x1A, 0x60));
        SelectObject(dc, Theme::Ui());
        if (!st->message.empty()) {
            RECT mr{ S(14), head + S(4), rc.right - S(14), head + S(24) };
            Theme::ShadowText(dc, st->message, mr, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX,
                              RGB(255, 255, 255), RGB(0x10, 0x3C, 0x96));
        }
        for (size_t i = 0; i < st->rc.size(); ++i) {
            RECT r = st->rc[i];
            if ((int)i == st->hot) InflateRect(&r, 1, 1);
            DrawBoxIcon(dc, st->buttons[i].first, r);
            RECT lr{ st->rc[i].left - S(24), st->rc[i].bottom + S(6), st->rc[i].right + S(24), st->rc[i].bottom + S(22) };
            Theme::ShadowText(dc, st->buttons[i].second, lr, DT_SINGLELINE | DT_CENTER | DT_NOPREFIX,
                              RGB(255, 255, 255), RGB(0x10, 0x3C, 0x96));
        }
        Theme::RoundFill(dc, st->cancel, S(3), st->hot == 100 ? RGB(0xFF, 0xF8, 0xE0) : RGB(0xF4, 0xF2, 0xE8), RGB(0, 0x3C, 0x74));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(0, 0, 0));
        DrawTextW(dc, L"Cancel", -1, &st->cancel, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        SelectObject(dc, of);
        HBRUSH bb = CreateSolidBrush(RGB(0, 0x26, 0x73));
        FrameRect(dc, &rc, bb);
        DeleteObject(bb);
        BitBlt(wdc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
        SelectObject(dc, ob);
        DeleteObject(bmp);
        DeleteDC(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        int k = BoxHit(st, POINT{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
        if (k != st->hot) { st->hot = k; InvalidateRect(hwnd, nullptr, FALSE); }
        return 0;
    }
    case WM_LBUTTONUP: {
        int k = BoxHit(st, POINT{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
        if (k == 100) st->done = true;
        else if (k >= 0) { st->result = st->buttons[k].first; st->done = true; }
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) st->done = true;
        return 0;
    case WM_CLOSE:
        st->done = true;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int AskButtons(HWND owner, const wchar_t* title, const wchar_t* text, const std::vector<std::pair<int, std::wstring>>& buttons,
               int /*unused*/)
{
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = BoxProc;
        wc.hInstance = g_hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"XPShell_Box";
        registered = RegisterClassExW(&wc) != 0;
    }
    BoxState st;
    st.title = title;
    st.message = (text && lstrcmpW(text, title)) ? text : L"";
    st.buttons = buttons;
    int bw = S(312), bh = S(196);
    int n = (int)buttons.size(), slot = S(80), x0 = (bw - n * slot) / 2;
    for (int i = 0; i < n; ++i) {
        int x = x0 + i * slot + (slot - S(33)) / 2;
        st.rc.push_back(RECT{ x, S(68), x + S(33), S(68) + S(33) });
    }
    st.cancel = { bw - S(84), bh - S(34), bw - S(12), bh - S(11) };

    RECT m = Platform::PrimaryMonitorRect();
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"XPShell_Box", title, WS_POPUP,
                                m.left + (m.right - m.left - bw) / 2, m.top + (m.bottom - m.top - bh) / 2, bw, bh,
                                owner, nullptr, g_hInst, &st);
    if (!hwnd) return 0;
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    MSG msg;
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (!st.done) PostQuitMessage((int)msg.wParam);   // WM_QUIT arrived while the box was open
    DestroyWindow(hwnd);
    return st.result;
}

// Wine has no machine to shut down: close the programs in this Wine session like
// Windows would (WM_CLOSE, wait, offer "End Now"), then hand the action to the
// session script through the exit code / XPSHELL_ACTION_FILE.
bool CloseAllPrograms(HWND owner)
{
    for (HWND h : Tasks::AllTaskWindows()) PostMessageW(h, WM_CLOSE, 0, 0);
    for (;;) {
        DWORD start = GetTickCount();
        while (GetTickCount() - start < 15000) {
            if (Tasks::AllTaskWindows().empty()) return true;
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 200, QS_ALLINPUT);
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                if (m.message == WM_QUIT) { PostQuitMessage((int)m.wParam); return false; }
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
        }
        auto left = Tasks::AllTaskWindows();
        if (left.empty()) return true;
        std::wstring text = L"Still running: ";
        for (size_t i = 0; i < left.size() && i < 3; ++i) text += (i ? L", " : L"") + Platform::WindowTitle(left[i]);
        int r = AskButtons(owner, L"End Programs", text.c_str(),
                           { { 100, L"End Now" }, { 101, L"Wait" } }, 0);
        if (r == 100) {
            for (HWND h : left) {
                DWORD pid = 0;
                GetWindowThreadProcessId(h, &pid);
                if (!pid || pid == GetCurrentProcessId()) continue;
                HANDLE p = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
                if (p) { TerminateProcess(p, 1); CloseHandle(p); }
            }
            return true;
        }
        if (r == 101) continue;
        return false;  // cancelled: abort the log off
    }
}

} // namespace

namespace Session {

void RunStartupItemsOnce()
{
    // A volatile key disappears at log off (Windows) or when wineserver stops (Wine),
    // so restarting xpshell inside a session does not launch everything twice.
    HKEY k;
    DWORD disp = 0;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\xpshell\\Session", 0, nullptr, REG_OPTION_VOLATILE,
                        KEY_READ, nullptr, &k, &disp) != ERROR_SUCCESS)
        return;
    RegCloseKey(k);
    if (disp == REG_OPENED_EXISTING_KEY) return;

    const wchar_t* run = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    RunKey(HKEY_LOCAL_MACHINE, run, L"Run");
    RunKey(HKEY_CURRENT_USER, run, L"Run");
    RunFolder(CSIDL_COMMON_STARTUP);
    RunFolder(CSIDL_STARTUP);
}

void ShowTurnOffDialog(HWND owner)
{
    std::vector<std::pair<int, std::wstring>> b;
    if (!g_cfg.underWine) b.push_back({ 202, L"Stand By" });   // nothing to suspend under Wine
    b.push_back({ 200, L"Turn Off" });
    b.push_back({ 201, L"Restart" });
    int r = AskButtons(owner, L"Turn off computer", L"Turn off computer", b, 0);
    if (r == 200) End(EndAction::TurnOff, owner);
    else if (r == 201) End(EndAction::Restart, owner);
    else if (r == 202) {
        using Suspend = BOOLEAN (WINAPI*)(BOOLEAN, BOOLEAN, BOOLEAN);
        HMODULE pp = LoadLibraryW(L"powrprof.dll");
        if (auto fn = pp ? (Suspend)(void*)GetProcAddress(pp, "SetSuspendState") : nullptr) fn(FALSE, FALSE, FALSE);
    }
}

void ConfirmLogOff(HWND owner)
{
    int r = AskButtons(owner, L"Log Off", L"Are you sure you want to log off?", { { 300, L"Log Off" } }, 0);
    if (r == 300) End(EndAction::LogOff, owner);
}

void End(EndAction a, HWND owner)
{
    if (!g_cfg.underWine) {
        UINT flags = a == EndAction::LogOff ? EWX_LOGOFF : a == EndAction::Restart ? EWX_REBOOT : EWX_POWEROFF;
        if (a != EndAction::LogOff) EnableShutdownPrivilege();
        if (!ExitWindowsEx(flags, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED))
            MessageBoxW(owner, L"Windows refused the request.", L"xpshell", MB_ICONERROR);
        return;
    }

    if (!CloseAllPrograms(owner)) return;

    const wchar_t* word = a == EndAction::LogOff ? L"logoff" : a == EndAction::Restart ? L"reboot" : L"poweroff";
    std::wstring file = Platform::EnvVar(L"XPSHELL_ACTION_FILE");
    if (!file.empty()) {
        HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            char buf[16];
            int n = 0;
            while (word[n]) { buf[n] = (char)word[n]; ++n; }
            buf[n++] = '\n';
            DWORD w;
            WriteFile(h, buf, n, &w, nullptr);
            CloseHandle(h);
        }
    }
    g_cfg.exitCode = a == EndAction::LogOff ? 0 : a == EndAction::Restart ? 11 : 10;
    DestroyWindow(Taskbar::Window());
}

} // namespace Session

// ---- Windows key ------------------------------------------------------------

namespace {
HHOOK g_hook = nullptr;
bool g_winDown = false, g_winCombo = false;

LRESULT CALLBACK KeyboardProc(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION) {
        auto k = (KBDLLHOOKSTRUCT*)lp;
        bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
        HWND tb = Taskbar::Window();
        if (k->vkCode == VK_LWIN || k->vkCode == VK_RWIN) {
            if (down) {
                if (!g_winDown) { g_winDown = true; g_winCombo = false; }
            } else {
                g_winDown = false;
                if (!g_winCombo) PostMessageW(tb, WM_XP_TOGGLESTART, 0, 0);
            }
            return 1;
        }
        if (g_winDown && down) {
            g_winCombo = true;
            switch (k->vkCode) {
            case 'R': PostMessageW(tb, WM_XP_RUN, 0, 0); break;
            case 'E': PostMessageW(tb, WM_XP_MYCOMPUTER, 0, 0); break;
            case 'D': case 'M': PostMessageW(tb, WM_XP_SHOWDESKTOP, 0, 0); break;
            case VK_OEM_PERIOD: case VK_OEM_1: PostMessageW(tb, WM_XP_EMOJI, 0, 0); break;
            }
            return 1;
        }
        if (down && k->vkCode == VK_ESCAPE && (GetAsyncKeyState(VK_CONTROL) & 0x8000)) {
            PostMessageW(tb, WM_XP_TOGGLESTART, 0, 0);
            return 1;
        }
    }
    return CallNextHookEx(g_hook, code, wp, lp);
}
}

namespace Hotkeys {
void Install()
{
    if (!g_hook) g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, g_hInst, 0);
}
void Remove()
{
    if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = nullptr; }
}
void Reset()
{
    // The key-up of Win+L goes to the lock screen: without this, Win would count as held (and
    // every key be swallowed) after unlocking. Windows also drops hooks that were too slow.
    g_winDown = g_winCombo = false;
    if (g_hook) { Remove(); Install(); }
}
}

// ---- user switching and Remote Desktop --------------------------------------

namespace {

bool g_restartPending = false;

// Programs' dialogs in our process (Run, file copy progress, Properties) and our own ones.
BOOL CALLBACK FindDialog(HWND h, LPARAM lp)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h)) return TRUE;
    wchar_t cls[64] = L"";
    GetClassNameW(h, cls, 64);
    if (!lstrcmpiW(cls, L"XPShell_FloatBar")) return TRUE;
    bool caption = (GetWindowLongW(h, GWL_STYLE) & WS_CAPTION) == WS_CAPTION;
    if (!caption && lstrcmpiW(cls, L"XPShell_Box")) return TRUE;
    *(bool*)lp = true;
    return FALSE;
}

bool DialogOpen()
{
    bool open = false;
    EnumWindows(FindDialog, (LPARAM)&open);
    return open;
}

// Starts a new copy, which waits for this one to exit. Returns only if that failed.
void RestartSelf()
{
    wchar_t exe[4096];
    DWORD n = GetModuleFileNameW(nullptr, exe, 4096);
    if (!n || n >= 4096) return;
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" " + g_cfg.modeArgs +
                       L" --restarted " + std::to_wstring(GetCurrentProcessId());
    if (!g_cfg.themeArg.empty()) {
        cmd += L" --theme \"" + g_cfg.themeArg;
        for (size_t i = g_cfg.themeArg.size(); i-- > 0 && g_cfg.themeArg[i] == L'\\';) cmd += L'\\';
        cmd += L'"';
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    Hotkeys::Remove();
    DestroyWindow(Taskbar::Window());   // gives an AppBar's space back
    ExitProcess(0);                     // not WM_QUIT: a menu's or dialog's own loop could take it
}

} // namespace

namespace SessionWatch {

void Start(HWND taskbar)
{
    // Fails while the session service is still starting, early in a sign-in: try again later.
    if (WTSRegisterSessionNotification(taskbar, NOTIFY_FOR_THIS_SESSION)) KillTimer(taskbar, TIMER_REGISTER);
    else SetTimer(taskbar, TIMER_REGISTER, 5000, nullptr);
}

void OnChange(WPARAM event)
{
    HWND tb = Taskbar::Window();
    Hotkeys::Reset();
    switch (event) {
    case WTS_CONSOLE_CONNECT: case WTS_REMOTE_CONNECT:
        g_restartPending = true;
        break;
    case WTS_CONSOLE_DISCONNECT: case WTS_REMOTE_DISCONNECT:
        g_restartPending = false;
        KillTimer(tb, TIMER_RESTART);
        break;
    }
    // The screen size and DPI settle, and an unlock may follow: restart once, after the last event.
    if (g_restartPending) SetTimer(tb, TIMER_RESTART, 2000, nullptr);
}

bool OnTimer(UINT_PTR id)
{
    if (id == TIMER_REGISTER) { Start(Taskbar::Window()); return true; }
    if (id != TIMER_RESTART) return false;
    if (DialogOpen()) return true;      // the timer keeps running: ask again until it is closed
    KillTimer(Taskbar::Window(), TIMER_RESTART);
    g_restartPending = false;
    RestartSelf();
    return true;
}

void WaitForPrevious(DWORD pid)
{
    HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!p) return;                     // already gone
    WaitForSingleObject(p, 10000);
    CloseHandle(p);
}

} // namespace SessionWatch
