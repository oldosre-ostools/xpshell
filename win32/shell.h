// xpshell - a small Windows XP-style desktop shell.
// One Win32 codebase: runs natively on Windows 10/11 and unchanged under Wine.
#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <memory>
#include "../common/wallpaper.h"
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Private window messages shared between modules.
enum : UINT {
    WM_XP_TOGGLESTART = WM_APP + 1,
    WM_XP_RUN,
    WM_XP_SHOWDESKTOP,
    WM_XP_MYCOMPUTER,
    WM_XP_APPBAR,
    WM_XP_REFRESHTASKS,
    WM_XP_EMOJI,
};

enum class EndAction { LogOff, TurnOff, Restart };

struct Config {
    bool shellMode   = false;  // we are the session shell: desktop window, work area, startup items, Win key
    bool wantDesktop = false;  // draw desktop icons/wallpaper
    bool underWine   = false;
    std::wstring wineVersion;
    int  exitCode    = 0;      // returned from wWinMain
    std::wstring modeArgs;     // --shell/--launcher and desktop options, for a restarted copy
    std::wstring themeArg;     // --theme from the command line, until another theme is chosen
};

extern Config    g_cfg;
extern HINSTANCE g_hInst;
extern int       g_dpi;

inline int S(int v) { return MulDiv(v, g_dpi, 96); }

namespace Platform {
    void DetectWine();
    bool Launch(const std::wstring& file, const std::wstring& args = L"", HWND owner = nullptr);
    bool LaunchIdList(PCIDLIST_ABSOLUTE pidl, HWND owner);
    bool LaunchCsidl(int csidl, HWND owner);
    void ShowRunDialog(HWND owner);
    void SetWorkArea(const RECT& rc);
    void RestoreWorkArea();
    RECT PrimaryMonitorRect();
    void SignalShellReady();
    void SetShellWindowIfPossible(HWND h);
    bool IsWindowCloaked(HWND h);
    std::wstring FolderPath(int csidl);
    std::wstring ConfigDir();          // %APPDATA%\xpshell
    std::wstring WindowTitle(HWND h);  // never blocks on hung windows
    std::wstring EnvVar(const wchar_t* name);
    HICON LoadShellIcon(int resId, int size);
}

namespace Tasks {
    struct Task {
        HWND hwnd = nullptr;
        std::wstring title;
        HICON icon = nullptr;
        bool flashing = false;
    };
    bool IsTaskWindow(HWND h);
    // Updates list in place (keeps existing order, appends new windows). Returns true if anything changed.
    bool Refresh(std::vector<Task>& list, bool refreshIcons);
    std::vector<HWND> AllTaskWindows();
}

namespace Theme {
    void  Init();
    HFONT Ui();
    HFONT UiBold();
    HFONT Start();
    HFONT Header();
    void  Gradient(HDC dc, const RECT& rc, COLORREF top, COLORREF bottom);
    void  Gradient3(HDC dc, const RECT& rc, COLORREF top, COLORREF mid, COLORREF bottom, int midPercent);
    void  Fill(HDC dc, const RECT& rc, COLORREF c);
    void  RoundFill(HDC dc, const RECT& rc, int radius, COLORREF fill, COLORREF border);
    void  HLine(HDC dc, int x1, int x2, int y, COLORREF c);
    void  VLine(HDC dc, int x, int y1, int y2, COLORREF c);
    void  ShadowText(HDC dc, const std::wstring& s, RECT rc, UINT fmt, COLORREF fg, COLORREF shadow);
    void  DrawPowerIcon(HDC dc, const RECT& rc);   // red "Turn Off" tile
    void  DrawLogOffIcon(HDC dc, const RECT& rc);  // orange "Log Off" tile
    void  DrawRestartIcon(HDC dc, const RECT& rc);
    void  DrawStandByIcon(HDC dc, const RECT& rc);
}

namespace EmojiPicker {
    void Toggle();                       // Win+. / Win+;: the emoji panel
}

namespace Taskbar {
    bool Create();
    HWND Window();
    int  Height();
    void Reposition();
    void ShowDesktopToggle();
    void Invalidate();
    void Relayout();
    RECT StartButtonScreenRect();
    int  Edge();                         // 0 bottom, 1 top, 2 left, 3 right
    // Shows a popup menu from a click on the bar, kept clear of the bar (which is always on top
    // and would otherwise cover the menu's lower part). Returns the command, as TPM_RETURNCMD.
    UINT TrackMenu(HMENU m, POINT screen);
    POINT MenuAnchor(POINT screen);      // the bar's inner edge at that point: where its menus open
    // Where a Start menu of w x h opens: beside the Start button, away from the bar's edge.
    void PlaceMenu(int w, int h, int& x, int& y);
}

namespace Tray {
    bool    Active();
    void    Init(HWND taskbar);
    LRESULT OnCopyData(const COPYDATASTRUCT* cds);
    int     Width();
    void    Layout(int x, int height);
    int     LayoutGrid(RECT area);       // a vertical bar's tray; returns the height it needs
    void    Paint(HDC dc);
    int     HitTest(POINT client);
    bool    Mouse(UINT msg, POINT client);
    bool    OnNotify(NMHDR* nm, LRESULT& result);
    void    OnTimer(UINT_PTR id);
    bool    Poll();
    void    ShowCustomizeMenu(POINT screen);
}

namespace Os { struct Skin; }

namespace Menus {
    struct Item {
        std::wstring text;
        std::wstring iconPath;       // icon from the system image list for this file/folder
        HICON icon = nullptr;        // used when iconPath is empty (not owned)
        std::function<void()> action;
        std::function<std::vector<Item>()> submenu;
        bool separator = false, disabled = false, bold = false;
        int check = 0;               // 1 check mark, 2 radio dot (drawn when there is no icon)
        int column = 0;              // the classic Start menu with two columns: 0 or 1
    };
    void Show(std::vector<Item> items, int x, int y, bool upward);
    // The classic Start menu: an Open-Shell skin paints it and its cascades. It opens upward
    // from (x, y) and takes the keyboard; it closes when another window is activated.
    void ShowStart(std::vector<Item> items, int x, int y, const std::wstring& caption,
                   std::shared_ptr<const Os::Skin> skin);
    bool StartOpen();
    void CloseAll();
    bool AnyOpen();
    bool Owns(HWND h);
    bool HandleWheel(int delta, POINT screen);
    bool HandleKey(UINT vk);
}

namespace StartMenu {
    std::vector<Menus::Item> StyleItems();   // "Start Menu" settings: style, skin, variation, options
    void Toggle();
    void Hide();
    bool IsVisible();
}

namespace Wallpaper {
    // Windows' own wallpaper settings; none: xpshell's "(None)" (just the desktop colour).
    // An empty path without none: nothing set at all, so xpshell draws its sky-and-hill picture.
    struct Spec { std::wstring path; Wall::Mode mode = Wall::FILL; COLORREF color = RGB(0x3A, 0x6E, 0xA5); bool none = false; };
    Spec Current();
    void Apply(const Spec& s);           // saves to Windows' settings and tells every program
    void Render(HDC dc, RECT r, int screenW, int screenH, const Spec& s);   // r: a screenW x screenH screen, scaled
    void ShowDialog(HWND owner);         // the Desktop Background dialog
}
extern HWND g_modelessDlg;

namespace Desktop {
    bool Create();
    HWND Window();
    void Reposition();
    void ReloadWallpaper();
    int  WaitHandles(HANDLE* out, int max);
    void OnWaitHandle(HANDLE h);
}

namespace Session {
    void RunStartupItemsOnce();
    void ShowTurnOffDialog(HWND owner);
    void ConfirmLogOff(HWND owner);
    void End(EndAction a, HWND owner);
}

namespace Hotkeys {
    void Install();
    void Remove();
    void Reset();                        // forget held keys and hook again, if installed
}

// Restarts xpshell when its session is connected again (user switching, Remote Desktop).
namespace SessionWatch {
    constexpr UINT_PTR TIMER_REGISTER = 0x7C01, TIMER_RESTART = 0x7C02;
    void Start(HWND taskbar);
    void OnChange(WPARAM event);         // WM_WTSSESSION_CHANGE
    bool OnTimer(UINT_PTR id);
    void WaitForPrevious(DWORD pid);     // in the new copy: until the old one is gone
}
