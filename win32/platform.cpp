#include "shell.h"

namespace {
    bool g_workAreaSet = false;
    RECT g_origWorkArea{};
}

namespace Platform {

void DetectWine()
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    using WineVer = const char* (CDECL*)();
    auto fn = ntdll ? (WineVer)(void*)GetProcAddress(ntdll, "wine_get_version") : nullptr;
    g_cfg.underWine = fn != nullptr;
    if (fn) {
        const char* v = fn();
        while (v && *v) g_cfg.wineVersion += (wchar_t)*v++;
    }
}

static void ReportLaunchError(HWND owner, const std::wstring& what)
{
    DWORD err = GetLastError();
    if (err == ERROR_CANCELLED) return;  // user dismissed a UAC/Open With prompt
    wchar_t buf[512] = L"";
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, err, 0, buf, 512, nullptr);
    std::wstring msg = L"Could not open \"" + what + L"\".\n\n" + buf;
    MessageBoxW(owner, msg.c_str(), L"xpshell", MB_ICONERROR);
}

bool Launch(const std::wstring& file, const std::wstring& args, HWND owner)
{
    SHELLEXECUTEINFOW sei{ sizeof(sei) };
    sei.hwnd = owner;
    sei.lpFile = file.c_str();
    sei.lpParameters = args.empty() ? nullptr : args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&sei)) return true;
    ReportLaunchError(owner, file);
    return false;
}

bool LaunchIdList(PCIDLIST_ABSOLUTE pidl, HWND owner)
{
    SHELLEXECUTEINFOW sei{ sizeof(sei) };
    sei.fMask = SEE_MASK_IDLIST;
    sei.hwnd = owner;
    sei.lpIDList = (void*)pidl;
    sei.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&sei)) return true;
    wchar_t name[MAX_PATH] = L"item";
    SHGetPathFromIDListW(pidl, name);
    ReportLaunchError(owner, name);
    return false;
}

bool LaunchCsidl(int csidl, HWND owner)
{
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(SHGetSpecialFolderLocation(owner, csidl, &pidl)) || !pidl) return false;
    bool ok = LaunchIdList(pidl, owner);
    CoTaskMemFree(pidl);
    return ok;
}

void ShowRunDialog(HWND owner)
{
    // RunFileDlg is shell32 ordinal 61 on Windows and in Wine.
    using RunFileDlgFn = void (WINAPI*)(HWND, HICON, LPCWSTR, LPCWSTR, LPCWSTR, UINT);
    HMODULE sh = GetModuleHandleW(L"shell32.dll");
    auto fn = sh ? (RunFileDlgFn)(void*)GetProcAddress(sh, MAKEINTRESOURCEA(61)) : nullptr;
    if (fn) {
        SetForegroundWindow(owner);
        fn(owner, nullptr, nullptr, nullptr, nullptr, 0);
    }
}

RECT PrimaryMonitorRect()
{
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
    return mi.rcMonitor;
}

void SetWorkArea(const RECT& rc)
{
    if (!g_workAreaSet) {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &g_origWorkArea, 0);
        g_workAreaSet = true;
    }
    RECT r = rc;
    SystemParametersInfoW(SPI_SETWORKAREA, 0, &r, SPIF_SENDCHANGE);
}

void RestoreWorkArea()
{
    if (!g_workAreaSet) return;
    RECT full = PrimaryMonitorRect();
    SystemParametersInfoW(SPI_SETWORKAREA, 0, &full, SPIF_SENDCHANGE);
    g_workAreaSet = false;
}

void SignalShellReady()
{
    if (g_cfg.underWine) return;
    // Winlogon waits for one of these before it treats the shell as started.
    const wchar_t* names[] = { L"Global\\msgina: ShellReadyEvent", L"msgina: ShellReadyEvent",
                               L"ShellDesktopSwitchEvent" };
    for (auto n : names) {
        HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, n);
        if (e) { SetEvent(e); CloseHandle(e); }
    }
}

void SetShellWindowIfPossible(HWND h)
{
    using SetShellWindowFn = BOOL (WINAPI*)(HWND);
    auto fn = (SetShellWindowFn)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetShellWindow");
    if (fn && !GetShellWindow()) fn(h);
}

bool IsWindowCloaked(HWND h)
{
    // Windows 10/11 keep hidden UWP/virtual-desktop windows "visible" but cloaked.
    using DwmGetAttr = HRESULT (WINAPI*)(HWND, DWORD, PVOID, DWORD);
    static DwmGetAttr fn = []() -> DwmGetAttr {
        HMODULE m = LoadLibraryW(L"dwmapi.dll");
        return m ? (DwmGetAttr)(void*)GetProcAddress(m, "DwmGetWindowAttribute") : nullptr;
    }();
    if (!fn) return false;
    DWORD cloaked = 0;
    return SUCCEEDED(fn(h, 14 /* DWMWA_CLOAKED */, &cloaked, sizeof(cloaked))) && cloaked != 0;
}

std::wstring FolderPath(int csidl)
{
    wchar_t p[MAX_PATH] = L"";
    if (SUCCEEDED(SHGetFolderPathW(nullptr, csidl, nullptr, SHGFP_TYPE_CURRENT, p))) return p;
    return L"";
}

std::wstring ConfigDir()
{
    std::wstring d = FolderPath(CSIDL_APPDATA);
    if (d.empty()) return L"";
    d += L"\\xpshell";
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}

std::wstring WindowTitle(HWND h)
{
    // InternalGetWindowText reads the cached title and does not send WM_GETTEXT,
    // so a hung application cannot freeze the taskbar.
    using IGWT = int (WINAPI*)(HWND, LPWSTR, int);
    static IGWT fn = (IGWT)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "InternalGetWindowText");
    wchar_t buf[512] = L"";
    if (fn) fn(h, buf, 512);
    else GetWindowTextW(h, buf, 512);
    return buf;
}

std::wstring EnvVar(const wchar_t* name)
{
    wchar_t buf[1024];
    DWORD n = GetEnvironmentVariableW(name, buf, 1024);
    return (n && n < 1024) ? std::wstring(buf, n) : std::wstring();
}

HICON LoadShellIcon(int resId, int size)
{
    HMODULE sh = GetModuleHandleW(L"shell32.dll");
    if (!sh) return nullptr;
    return (HICON)LoadImageW(sh, MAKEINTRESOURCEW(resId), IMAGE_ICON, size, size, LR_DEFAULTCOLOR);
}

} // namespace Platform
