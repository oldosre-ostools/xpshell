#include "skin.h"
#include <objbase.h>

Config    g_cfg;
HINSTANCE g_hInst = nullptr;
int       g_dpi   = 96;

static void Usage()
{
    MessageBoxW(nullptr,
        L"xpshell [options]\n\n"
        L"  --shell       Act as the session shell (desktop, work area,\n"
        L"                startup programs, Windows key). Default on Windows\n"
        L"                when no other shell is running.\n"
        L"  --launcher    Taskbar only, never act as the shell.\n"
        L"  --desktop     Also draw desktop icons in launcher mode.\n"
        L"  --no-desktop  Never draw desktop icons.\n"
        L"  --theme NAME  Luna, or a GTK/xfwm4/Metacity/Openbox theme\n"
        L"                name or folder (as FauxDWM loads them).\n",
        L"xpshell", MB_ICONINFORMATION);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int)
{
    g_hInst = hInst;
    Platform::DetectWine();

    int forceShell = -1, forceDesktop = -1;
    std::wstring themeArg;
    DWORD previous = 0;   // set when a running xpshell restarted itself
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--shell") forceShell = 1;
        else if (a == L"--launcher") forceShell = 0;
        else if (a == L"--desktop") forceDesktop = 1;
        else if (a == L"--no-desktop") forceDesktop = 0;
        else if (a == L"--theme" && i + 1 < argc) themeArg = argv[++i];
        else if (a == L"--restarted" && i + 1 < argc) previous = wcstoul(argv[++i], nullptr, 10);   // internal
        else { Usage(); LocalFree(argv); return 2; }
    }
    if (argv) LocalFree(argv);
    if (previous) SessionWatch::WaitForPrevious(previous);

    // Default: on Windows we become the shell only if nothing else is (explorer replaced
    // via the Winlogon "Shell" value). Under Wine, Wine's own explorer.exe always owns the
    // shell window, so shell mode there is opt-in (the Linux session script passes --shell).
    if (forceShell >= 0) g_cfg.shellMode = forceShell == 1;
    else g_cfg.shellMode = !g_cfg.underWine && GetShellWindow() == nullptr &&
                           FindWindowW(L"Shell_TrayWnd", nullptr) == nullptr;
    g_cfg.wantDesktop = forceDesktop >= 0 ? forceDesktop == 1 : g_cfg.shellMode;
    g_cfg.modeArgs = std::wstring(g_cfg.shellMode ? L"--shell" : L"--launcher") +
                     (g_cfg.wantDesktop ? L" --desktop" : L" --no-desktop");
    g_cfg.themeArg = themeArg;

    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\xpshell-single-instance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (previous) return 0;   // Winlogon restarted the shell before we got here
        // Second launch just pops the Start menu of the running instance.
        HWND other = FindWindowW(nullptr, L"xpshell taskbar");
        if (other) PostMessageW(other, WM_XP_TOGGLESTART, 0, 0);
        return 0;
    }

    OleInitialize(nullptr);
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_WIN95_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    HDC sdc = GetDC(nullptr);
    g_dpi = GetDeviceCaps(sdc, LOGPIXELSY);
    ReleaseDC(nullptr, sdc);
    Theme::Init();
    {
        auto utf8 = [](const std::wstring& w) {
            int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
            std::string s(n, 0);
            WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
            return s;
        };
        std::string spec = themeArg.empty() ? XpTheme::Setting("Theme", "Luna") : utf8(themeArg), err;
        if (!Skin::Load(spec, err)) {
            std::string msg = err + "\n\nUsing the built-in Luna look.";
            int n = MultiByteToWideChar(CP_UTF8, 0, msg.c_str(), -1, nullptr, 0);
            std::wstring w(n, 0);
            MultiByteToWideChar(CP_UTF8, 0, msg.c_str(), -1, &w[0], n);
            MessageBoxW(nullptr, w.c_str(), L"xpshell theme", MB_ICONWARNING);
            Skin::Load("Luna", err);
        }
    }

    if (g_cfg.wantDesktop && !Desktop::Create()) g_cfg.wantDesktop = false;
    if (!Taskbar::Create()) {
        MessageBoxW(nullptr, L"Could not create the taskbar.", L"xpshell", MB_ICONERROR);
        return 1;
    }

    if (g_cfg.shellMode) {
        if (g_cfg.wantDesktop) Platform::SetShellWindowIfPossible(Desktop::Window());
        Hotkeys::Install();
        Platform::SignalShellReady();
        Session::RunStartupItemsOnce();
    }

    // Message loop that also waits on the desktop folders' change notifications.
    for (;;) {
        HANDLE handles[8];
        int n = g_cfg.wantDesktop ? Desktop::WaitHandles(handles, 8) : 0;
        DWORD r = MsgWaitForMultipleObjectsEx(n, handles, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        // Then always pump messages too, so a busy folder can't freeze the taskbar.
        if (r < WAIT_OBJECT_0 + (DWORD)n) Desktop::OnWaitHandle(handles[r - WAIT_OBJECT_0]);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) goto done;
            if (g_modelessDlg && IsDialogMessageW(g_modelessDlg, &msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
done:
    Hotkeys::Remove();
    Platform::RestoreWorkArea();
    OleUninitialize();
    if (mutex) CloseHandle(mutex);
    return g_cfg.exitCode;
}
