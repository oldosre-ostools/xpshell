#include "shell.h"
#include "../common/theme.h"
#include <wincodec.h>
#include <cmath>

namespace {

struct DeskItem {
    PIDLIST_ABSOLUTE pidl = nullptr;   // owned
    std::wstring name;
    int order = 0;                     // special items first
};

HWND g_desk = nullptr, g_lv = nullptr;
HBITMAP g_wall = nullptr;
std::vector<DeskItem> g_items;
std::vector<HANDLE> g_watch;
size_t g_watchWanted = 0;
constexpr UINT_PTR TIMER_REFRESH = 1, TIMER_REWATCH = 2;

// ---- wallpaper --------------------------------------------------------------

void BuildWallpaper()
{
    if (g_wall) { DeleteObject(g_wall); g_wall = nullptr; }
    RECT rc;
    GetClientRect(g_desk, &rc);
    int w = std::max<int>(1, rc.right), h = std::max<int>(1, rc.bottom);
    HDC screen = GetDC(nullptr);
    g_wall = CreateCompatibleBitmap(screen, w, h);
    HDC mem = CreateCompatibleDC(screen);
    HGDIOBJ old = SelectObject(mem, g_wall);
    Wallpaper::Render(mem, RECT{ 0, 0, w, h }, w, h, Wallpaper::Current());
    SelectObject(mem, old);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

void BlitWallpaper(HDC dc, HWND from)
{
    if (!g_wall) return;
    RECT rc;
    GetClientRect(from, &rc);
    POINT origin{ 0, 0 };
    MapWindowPoints(from, g_desk, &origin, 1);
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, g_wall);
    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, origin.x, origin.y, SRCCOPY);
    SelectObject(mem, old);
    DeleteDC(mem);
}

// ---- icons ------------------------------------------------------------------

void ClearItems()
{
    for (auto& i : g_items) CoTaskMemFree(i.pidl);
    g_items.clear();
}

void AddPidl(PIDLIST_ABSOLUTE pidl, int order)
{
    if (!pidl) return;
    SHFILEINFOW sfi{};
    SHGetFileInfoW((LPCWSTR)pidl, 0, &sfi, sizeof(sfi), SHGFI_PIDL | SHGFI_DISPLAYNAME);
    g_items.push_back(DeskItem{ pidl, sfi.szDisplayName, order });
}

bool ShowIcons() { return XpTheme::Setting("DesktopIcons", "1") != "0"; }

void Populate()
{
    ListView_DeleteAllItems(g_lv);
    ClearItems();
    if (!ShowIcons()) return;   // just the wallpaper; the empty list still opens the desktop's menu

    const std::pair<int, int> specials[] = { { CSIDL_PERSONAL, 0 }, { CSIDL_DRIVES, 1 }, { CSIDL_BITBUCKET, 3 } };
    for (auto& s : specials) {
        PIDLIST_ABSOLUTE p = nullptr;
        if (SUCCEEDED(SHGetSpecialFolderLocation(nullptr, s.first, &p))) AddPidl(p, s.second);
    }

    for (int csidl : { CSIDL_DESKTOPDIRECTORY, CSIDL_COMMON_DESKTOPDIRECTORY }) {
        std::wstring dir = Platform::FolderPath(csidl);
        if (dir.empty()) continue;
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (f == INVALID_HANDLE_VALUE) continue;
        do {
            std::wstring n = fd.cFileName;
            if (n == L"." || n == L".." || (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))
                continue;
            if (!lstrcmpiW(n.c_str(), L"desktop.ini")) continue;
            AddPidl(ILCreateFromPathW((dir + L"\\" + n).c_str()), 10);
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }

    std::stable_sort(g_items.begin(), g_items.end(), [](const DeskItem& a, const DeskItem& b) {
        if (a.order != b.order) return a.order < b.order;
        return lstrcmpiW(a.name.c_str(), b.name.c_str()) < 0;
    });

    for (size_t i = 0; i < g_items.size(); ++i) {
        SHFILEINFOW sfi{};
        SHGetFileInfoW((LPCWSTR)g_items[i].pidl, 0, &sfi, sizeof(sfi), SHGFI_PIDL | SHGFI_SYSICONINDEX | SHGFI_LARGEICON);
        LVITEMW it{};
        it.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM;
        it.iItem = (int)i;
        it.pszText = &g_items[i].name[0];
        it.iImage = sfi.iIcon;
        it.lParam = (LPARAM)i;
        ListView_InsertItem(g_lv, &it);
    }
    ListView_Arrange(g_lv, LVA_DEFAULT);
}

DeskItem* ItemAt(int lvIndex)
{
    if (lvIndex < 0) return nullptr;
    LVITEMW it{};
    it.mask = LVIF_PARAM;
    it.iItem = lvIndex;
    if (!ListView_GetItem(g_lv, &it) || (size_t)it.lParam >= g_items.size()) return nullptr;
    return &g_items[it.lParam];
}

void ItemContextMenu(DeskItem* item, POINT pt)
{
    IShellFolder* parent = nullptr;
    PCUITEMID_CHILD child = nullptr;
    if (FAILED(SHBindToParent(item->pidl, IID_IShellFolder, (void**)&parent, &child))) return;
    IContextMenu* cm = nullptr;
    if (SUCCEEDED(parent->GetUIObjectOf(g_desk, 1, &child, IID_IContextMenu, nullptr, (void**)&cm))) {
        HMENU m = CreatePopupMenu();
        if (SUCCEEDED(cm->QueryContextMenu(m, 0, 1, 0x7FFF, CMF_NORMAL))) {
            UINT cmd = TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, g_desk, nullptr);
            if (cmd) {
                CMINVOKECOMMANDINFOEX ici{};
                ici.cbSize = sizeof(ici);
                ici.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
                ici.hwnd = g_desk;
                ici.lpVerb = MAKEINTRESOURCEA(cmd - 1);
                ici.lpVerbW = MAKEINTRESOURCEW(cmd - 1);
                ici.nShow = SW_SHOWNORMAL;
                ici.ptInvoke = pt;
                cm->InvokeCommand((CMINVOKECOMMANDINFO*)&ici);
            }
        }
        DestroyMenu(m);
        cm->Release();
    }
    parent->Release();
}

void BackgroundMenu(POINT pt)
{
    enum { ID_REFRESH = 1, ID_ARRANGE, ID_PROPS, ID_BACKGROUND, ID_ICONS };
    bool icons = ShowIcons();
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | (icons ? 0 : MF_GRAYED), ID_ARRANGE, L"Arrange &Icons");
    AppendMenuW(m, MF_STRING | (icons ? MF_CHECKED : 0), ID_ICONS, L"Show &Desktop Icons");
    AppendMenuW(m, MF_STRING, ID_REFRESH, L"R&efresh");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_BACKGROUND, L"Desktop &Background...");
    AppendMenuW(m, MF_STRING, ID_PROPS, L"P&roperties");
    UINT cmd = TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, g_desk, nullptr);
    DestroyMenu(m);
    switch (cmd) {
    case ID_REFRESH: Populate(); break;
    case ID_ARRANGE: ListView_Arrange(g_lv, LVA_DEFAULT); break;
    case ID_ICONS:   XpTheme::SetSetting("DesktopIcons", icons ? "0" : "1"); Populate(); break;
    case ID_PROPS:   Platform::Launch(L"control.exe", L"desk.cpl", g_desk); break;
    case ID_BACKGROUND: Wallpaper::ShowDialog(nullptr); break;
    }
}

LRESULT CALLBACK ListSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR)
{
    if (msg == WM_ERASEBKGND) {
        BlitWallpaper((HDC)wp, hwnd);
        return 1;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void LayoutList()
{
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    RECT dr;
    GetWindowRect(g_desk, &dr);
    MoveWindow(g_lv, work.left - dr.left, work.top - dr.top, work.right - work.left, work.bottom - work.top, TRUE);
    ListView_Arrange(g_lv, LVA_DEFAULT);
}

void Watch();

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        BlitWallpaper((HDC)wp, hwnd);
        return 1;

    case WM_WINDOWPOSCHANGING:
        // The desktop always stays underneath everything else.
        ((WINDOWPOS*)lp)->hwndInsertAfter = HWND_BOTTOM;
        ((WINDOWPOS*)lp)->flags &= ~SWP_NOZORDER;
        return 0;

    case WM_SETTINGCHANGE:
        if (wp == SPI_SETWORKAREA) LayoutList();
        if (wp == SPI_SETDESKWALLPAPER) Desktop::ReloadWallpaper();
        return 0;

    case WM_SYSCOLORCHANGE:   // the desktop colour behind the picture
        Desktop::ReloadWallpaper();
        return 0;

    case WM_TIMER:
        if (wp == TIMER_REFRESH) { KillTimer(hwnd, TIMER_REFRESH); Populate(); }
        if (wp == TIMER_REWATCH) {
            Watch();
            if (g_watch.size() >= g_watchWanted) { KillTimer(hwnd, TIMER_REWATCH); Populate(); }
        }
        return 0;

    case WM_NOTIFY: {
        auto nm = (NMHDR*)lp;
        if (nm->hwndFrom != g_lv) break;
        if (nm->code == LVN_ITEMACTIVATE) {
            auto ia = (NMITEMACTIVATE*)lp;
            if (DeskItem* it = ItemAt(ia->iItem)) Platform::LaunchIdList(it->pidl, hwnd);
        } else if (nm->code == NM_RCLICK) {
            auto ia = (NMITEMACTIVATE*)lp;
            POINT pt = ia->ptAction;
            ClientToScreen(g_lv, &pt);
            if (DeskItem* it = ItemAt(ia->iItem)) ItemContextMenu(it, pt);
            else BackgroundMenu(pt);
        } else if (nm->code == NM_CUSTOMDRAW) {
            // White labels with transparent background over the wallpaper.
            auto cd = (NMLVCUSTOMDRAW*)lp;
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                bool sel = ListView_GetItemState(g_lv, (int)cd->nmcd.dwItemSpec, LVIS_SELECTED) != 0;
                cd->clrText = RGB(255, 255, 255);
                cd->clrTextBk = sel ? RGB(0x31, 0x6A, 0xC5) : CLR_NONE;
                return CDRF_DODEFAULT;
            }
        }
        return 0;
    }

    case WM_DESTROY:
        ClearItems();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void Watch()
{
    for (HANDLE h : g_watch) FindCloseChangeNotification(h);
    g_watch.clear();
    for (int csidl : { CSIDL_DESKTOPDIRECTORY, CSIDL_COMMON_DESKTOPDIRECTORY }) {
        std::wstring dir = Platform::FolderPath(csidl);
        if (dir.empty()) continue;
        HANDLE h = FindFirstChangeNotificationW(dir.c_str(), FALSE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
        if (h != INVALID_HANDLE_VALUE) g_watch.push_back(h);
    }
}

} // namespace

namespace Desktop {

HWND Window() { return g_desk; }

bool Create()
{
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"XPShell_Desktop";
    if (!RegisterClassExW(&wc)) return false;

    RECT m = Platform::PrimaryMonitorRect();
    g_desk = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"Program Manager",
                             WS_POPUP | WS_CLIPCHILDREN, m.left, m.top, m.right - m.left, m.bottom - m.top,
                             nullptr, nullptr, g_hInst, nullptr);
    if (!g_desk) return false;
    BuildWallpaper();

    g_lv = CreateWindowExW(0, WC_LISTVIEWW, L"FolderView",
                           WS_CHILD | WS_VISIBLE | LVS_ICON | LVS_ALIGNLEFT | LVS_AUTOARRANGE |
                           LVS_SHAREIMAGELISTS | LVS_SINGLESEL,
                           0, 0, 10, 10, g_desk, nullptr, g_hInst, nullptr);
    SHFILEINFOW sfi{};
    HIMAGELIST big = (HIMAGELIST)SHGetFileInfoW(L"C:\\", 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX | SHGFI_LARGEICON);
    ListView_SetImageList(g_lv, big, LVSIL_NORMAL);
    ListView_SetBkColor(g_lv, CLR_NONE);
    ListView_SetTextBkColor(g_lv, CLR_NONE);
    ListView_SetTextColor(g_lv, RGB(255, 255, 255));
    ListView_SetIconSpacing(g_lv, S(75), S(75));
    SetWindowSubclass(g_lv, ListSubclass, 1, 0);

    LayoutList();
    Populate();
    Watch();
    g_watchWanted = g_watch.size();
    SetWindowPos(g_desk, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return true;
}

void Reposition()
{
    if (!g_desk) return;
    RECT m = Platform::PrimaryMonitorRect();
    SetWindowPos(g_desk, HWND_BOTTOM, m.left, m.top, m.right - m.left, m.bottom - m.top, SWP_NOACTIVATE);
    BuildWallpaper();
    LayoutList();
    InvalidateRect(g_desk, nullptr, TRUE);
    InvalidateRect(g_lv, nullptr, TRUE);
}

void ReloadWallpaper()
{
    if (!g_desk) return;
    BuildWallpaper();
    InvalidateRect(g_desk, nullptr, TRUE);
    InvalidateRect(g_lv, nullptr, TRUE);
}

int WaitHandles(HANDLE* out, int max)
{
    int n = 0;
    for (HANDLE h : g_watch) if (n < max) out[n++] = h;
    return n;
}

void OnWaitHandle(HANDLE h)
{
    if (!FindNextChangeNotification(h)) {
        // The folder went away (a redirected Desktop on a lost network drive). The handle may stay
        // signalled, so stop waiting on it and watch the folder again once it is back.
        FindCloseChangeNotification(h);
        g_watch.erase(std::remove(g_watch.begin(), g_watch.end(), h), g_watch.end());
        SetTimer(g_desk, TIMER_REWATCH, 30000, nullptr);
        return;
    }
    SetTimer(g_desk, TIMER_REFRESH, 400, nullptr);  // coalesce bursts of file events
}

} // namespace Desktop
