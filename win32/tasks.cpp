#include "shell.h"
#include <algorithm>

namespace {

bool ClassIn(HWND h, std::initializer_list<const wchar_t*> names)
{
    wchar_t cls[128] = L"";
    GetClassNameW(h, cls, 128);
    for (auto n : names) if (!lstrcmpiW(cls, n)) return true;
    return false;
}

HICON FetchIcon(HWND h)
{
    DWORD_PTR r = 0;
    const UINT flags = SMTO_ABORTIFHUNG | SMTO_BLOCK;
    if (SendMessageTimeoutW(h, WM_GETICON, 2 /*ICON_SMALL2*/, 0, flags, 40, &r) && r) return (HICON)r;
    if (SendMessageTimeoutW(h, WM_GETICON, ICON_SMALL, 0, flags, 40, &r) && r) return (HICON)r;
    if (SendMessageTimeoutW(h, WM_GETICON, ICON_BIG, 0, flags, 40, &r) && r) return (HICON)r;
    if ((r = GetClassLongPtrW(h, GCLP_HICONSM)) != 0) return (HICON)r;
    if ((r = GetClassLongPtrW(h, GCLP_HICON)) != 0) return (HICON)r;
    return LoadIconW(nullptr, IDI_APPLICATION);
}

BOOL CALLBACK Collect(HWND h, LPARAM lp)
{
    if (Tasks::IsTaskWindow(h)) ((std::vector<HWND>*)lp)->push_back(h);
    return TRUE;
}

} // namespace

namespace Tasks {

// The same rules explorer uses to decide what gets a taskbar button.
bool IsTaskWindow(HWND h)
{
    if (!IsWindowVisible(h)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId()) return false;

    LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    if (!(ex & WS_EX_APPWINDOW)) {
        if (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return false;
        if (GetWindow(h, GW_OWNER)) return false;
        if (Platform::WindowTitle(h).empty()) return false;
    }
    if (Platform::IsWindowCloaked(h)) return false;
    if (ClassIn(h, { L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
                     L"#32769", L"Windows.UI.Core.CoreWindow" }))
        return false;
    RECT rc;
    GetWindowRect(h, &rc);
    if (rc.right - rc.left <= 0 && rc.bottom - rc.top <= 0) return false;
    return true;
}

std::vector<HWND> AllTaskWindows()
{
    std::vector<HWND> v;
    EnumWindows(Collect, (LPARAM)&v);
    return v;
}

bool Refresh(std::vector<Task>& list, bool refreshIcons)
{
    std::vector<HWND> now = AllTaskWindows();
    bool changed = false;

    // Drop windows that went away (keeps the user's button order stable).
    auto gone = std::remove_if(list.begin(), list.end(), [&](const Task& t) {
        return std::find(now.begin(), now.end(), t.hwnd) == now.end();
    });
    if (gone != list.end()) { list.erase(gone, list.end()); changed = true; }

    for (auto& t : list) {
        std::wstring title = Platform::WindowTitle(t.hwnd);
        if (title != t.title) { t.title = title; changed = true; }
        if (refreshIcons) {
            HICON ic = FetchIcon(t.hwnd);
            if (ic != t.icon) { t.icon = ic; changed = true; }
        }
    }

    // EnumWindows returns top-most first; append new windows oldest-first.
    for (auto it = now.rbegin(); it != now.rend(); ++it) {
        HWND h = *it;
        if (std::any_of(list.begin(), list.end(), [&](const Task& t) { return t.hwnd == h; })) continue;
        Task t;
        t.hwnd = h;
        t.title = Platform::WindowTitle(h);
        t.icon = FetchIcon(h);
        list.push_back(t);
        changed = true;
    }
    return changed;
}

} // namespace Tasks
