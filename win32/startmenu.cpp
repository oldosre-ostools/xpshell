#include "skin.h"
#include "../common/openshell.h"
#include "../common/theme.h"
#include <map>

namespace {

enum class Act { Launch, Pidl, AllPrograms, Run, LogOff, TurnOff };

struct Item {
    std::wstring text;
    Act act = Act::Launch;
    std::wstring file, args;
    PIDLIST_ABSOLUTE pidl = nullptr;   // owned
    HICON icon = nullptr;              // owned
    bool separatorAfter = false;
    RECT rc{};
};


HWND g_panel = nullptr;
std::vector<Item> g_left, g_right, g_footer;
int  g_hotCol = -1, g_hotIdx = -1;     // col 0 left, 1 right, 2 footer
bool g_tracking = false;
std::wstring g_user;

constexpr UINT_PTR TIMER_HOVER = 1;

int PanelW()   { return S(380); }
int ColW()     { return PanelW() / 2; }
int HeaderH()  { return Skin::Gtk() ? Skin::PanelHeaderHeight() : S(56); }
int FooterH()  { return S(40); }
int LeftRowH() { return S(38); }
int RightRowH(){ return S(28); }

const COLORREF kHeaderTop = RGB(0x1C, 0x5B, 0xD6), kHeaderBot = RGB(0x3B, 0x84, 0xEE);
const COLORREF kFootTop   = RGB(0x3B, 0x7E, 0xE8), kFootBot   = RGB(0x1A, 0x50, 0xC4);
const COLORREF kRightBg   = RGB(0xD3, 0xE5, 0xFA);
const COLORREF kSelBg     = RGB(0x31, 0x6A, 0xC5);
const COLORREF kBorder    = RGB(0x1B, 0x4C, 0xB8);

void FreeItems(std::vector<Item>& v)
{
    for (auto& i : v) {
        if (i.pidl) CoTaskMemFree(i.pidl);
        if (i.icon) DestroyIcon(i.icon);
    }
    v.clear();
}

HICON IconForPidl(PCIDLIST_ABSOLUTE pidl, bool large)
{
    SHFILEINFOW sfi{};
    UINT f = SHGFI_PIDL | SHGFI_ICON | (large ? SHGFI_LARGEICON : SHGFI_SMALLICON);
    if (SHGetFileInfoW((LPCWSTR)pidl, 0, &sfi, sizeof(sfi), f)) return sfi.hIcon;
    return nullptr;
}

HICON IconForPath(const std::wstring& path, bool large)
{
    SHFILEINFOW sfi{};
    UINT f = SHGFI_ICON | (large ? SHGFI_LARGEICON : SHGFI_SMALLICON);
    if (SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), f)) return sfi.hIcon;
    return nullptr;
}

std::wstring StripExt(const std::wstring& name)
{
    size_t dot = name.rfind(L'.');
    if (dot == std::wstring::npos) return name;
    std::wstring ext = name.substr(dot);
    for (auto e : { L".lnk", L".url", L".pif", L".desktop" })
        if (!lstrcmpiW(ext.c_str(), e)) return name.substr(0, dot);
    return name;
}

Item ProgramItem(const std::wstring& text, const std::wstring& exe)
{
    Item it;
    it.text = text;
    it.act = Act::Launch;
    it.file = exe;
    wchar_t full[MAX_PATH];
    if (SearchPathW(nullptr, exe.c_str(), nullptr, MAX_PATH, full, nullptr)) it.icon = IconForPath(full, true);
    if (!it.icon) it.icon = CopyIcon(LoadIconW(nullptr, IDI_APPLICATION));
    return it;
}

Item FolderItem(const std::wstring& text, int csidl)
{
    Item it;
    it.text = text;
    it.act = Act::Pidl;
    SHGetSpecialFolderLocation(nullptr, csidl, &it.pidl);
    if (it.pidl) it.icon = IconForPidl(it.pidl, true);
    return it;
}

void BuildItems()
{
    FreeItems(g_left);
    FreeItems(g_right);
    FreeItems(g_footer);

    // Left column: shortcuts the user dropped into %APPDATA%\xpshell\Pinned,
    // otherwise a few programs that exist on both Windows and Wine.
    std::wstring pinDir = Platform::ConfigDir() + L"\\Pinned";
    CreateDirectoryW(pinDir.c_str(), nullptr);
    std::vector<std::wstring> pins;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((pinDir + L"\\*").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
            pins.push_back(fd.cFileName);
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    std::sort(pins.begin(), pins.end(), [](auto& a, auto& b) { return lstrcmpiW(a.c_str(), b.c_str()) < 0; });
    for (auto& p : pins) {
        Item it;
        it.text = StripExt(p);
        it.act = Act::Launch;
        it.file = pinDir + L"\\" + p;
        it.icon = IconForPath(it.file, true);
        g_left.push_back(it);
    }
    if (g_left.empty()) {
        g_left.push_back(ProgramItem(L"Windows Explorer", L"explorer.exe"));
        g_left.push_back(ProgramItem(L"Command Prompt", L"cmd.exe"));
        g_left.push_back(ProgramItem(L"Notepad", L"notepad.exe"));
        if (g_cfg.underWine) g_left.push_back(ProgramItem(L"Wine Configuration", L"winecfg.exe"));
        else g_left.push_back(ProgramItem(L"Task Manager", L"taskmgr.exe"));
    }
    Item all;
    all.text = L"All Programs";
    all.act = Act::AllPrograms;
    g_left.push_back(all);

    g_right.push_back(FolderItem(L"My Documents", CSIDL_PERSONAL));
    g_right.push_back(FolderItem(L"My Pictures", CSIDL_MYPICTURES));
    g_right.push_back(FolderItem(L"My Music", CSIDL_MYMUSIC));
    g_right.back().separatorAfter = true;
    g_right.push_back(FolderItem(L"My Computer", CSIDL_DRIVES));
    g_right.back().separatorAfter = true;
    Item cp = FolderItem(L"Control Panel", CSIDL_CONTROLS);
    cp.act = Act::Launch;          // control.exe behaves the same on Windows and Wine
    cp.file = L"control.exe";
    g_right.push_back(cp);
    g_right.back().separatorAfter = true;
    Item run;
    run.text = L"Run...";
    run.act = Act::Run;
    run.icon = Platform::LoadShellIcon(25, S(32));
    if (!run.icon) run.icon = CopyIcon(LoadIconW(nullptr, IDI_APPLICATION));
    g_right.push_back(run);

    Item lo; lo.text = L"Log Off"; lo.act = Act::LogOff;
    Item to; to.text = L"Turn Off Computer"; to.act = Act::TurnOff;
    g_footer.push_back(lo);
    g_footer.push_back(to);
}

int BodyHeight()
{
    int left = S(8) + (int)(g_left.size() - 1) * LeftRowH() + S(10) + S(30) + S(8);
    int right = S(8);
    for (auto& i : g_right) right += RightRowH() + (i.separatorAfter ? S(9) : 0);
    right += S(8);
    return std::max(left, right);
}

void LayoutItems()
{
    int top = HeaderH();
    int body = BodyHeight();

    int y = top + S(8);
    for (size_t i = 0; i + 1 < g_left.size(); ++i) {
        g_left[i].rc = { S(4), y, ColW() - S(4), y + LeftRowH() };
        y += LeftRowH();
    }
    g_left.back().rc = { S(4), top + body - S(8) - S(30), ColW() - S(4), top + body - S(8) };

    y = top + S(8);
    for (auto& i : g_right) {
        i.rc = { ColW() + S(4), y, PanelW() - S(4), y + RightRowH() };
        y += RightRowH() + (i.separatorAfter ? S(9) : 0);
    }

    int fy = top + body;
    int x = PanelW() - S(8);
    for (int k = (int)g_footer.size() - 1; k >= 0; --k) {
        HDC dc = GetDC(g_panel);
        HGDIOBJ of = SelectObject(dc, Theme::Ui());
        SIZE sz{};
        GetTextExtentPoint32W(dc, g_footer[k].text.c_str(), (int)g_footer[k].text.size(), &sz);
        SelectObject(dc, of);
        ReleaseDC(g_panel, dc);
        int w = S(24) + S(6) + sz.cx + S(8);
        g_footer[k].rc = { x - w, fy + S(6), x, fy + FooterH() - S(6) };
        x -= w + S(8);
    }
}

void DrawItem(HDC dc, const Item& it, bool hot, int iconSize, bool bold)
{
    RECT r = it.rc;
    if (hot) Theme::Fill(dc, r, kSelBg);
    int iy = r.top + (r.bottom - r.top - iconSize) / 2;
    if (it.icon) DrawIconEx(dc, r.left + S(4), iy, it.icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
    RECT tr = r;
    tr.left += S(4) + iconSize + S(7);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, hot ? RGB(255, 255, 255) : (bold ? RGB(0, 0, 0) : RGB(0x00, 0x13, 0x5D)));
    HGDIOBJ of = SelectObject(dc, bold ? Theme::UiBold() : Theme::Ui());
    DrawTextW(dc, it.text.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, of);
}

// The built-in XP look.
void PaintLuna(HDC dc, const RECT& rc)
{
    int body = BodyHeight();
    RECT header{ 0, 0, rc.right, HeaderH() };
    Theme::Gradient(dc, header, kHeaderTop, kHeaderBot);
    Theme::HLine(dc, 0, rc.right, HeaderH() - 2, RGB(0xF0, 0x9C, 0x3C));  // XP's orange accent line
    Theme::HLine(dc, 0, rc.right, HeaderH() - 1, RGB(0xFB, 0xC7, 0x7A));

    // User tile + name
    RECT pic{ S(8), S(8), S(8) + S(40), S(48) };
    Theme::RoundFill(dc, pic, S(4), RGB(0xFF, 0xFF, 0xFF), RGB(0xD0, 0xE0, 0xF8));
    RECT inner = pic;
    InflateRect(&inner, -S(3), -S(3));
    Theme::Gradient(dc, inner, RGB(0x7F, 0xC4, 0x5A), RGB(0x2E, 0x8B, 0x2E));
    HGDIOBJ of = SelectObject(dc, Theme::Header());
    std::wstring initial = g_user.empty() ? L"?" : g_user.substr(0, 1);
    Theme::ShadowText(dc, initial, inner, DT_SINGLELINE | DT_VCENTER | DT_CENTER, RGB(255, 255, 255), RGB(0x1A, 0x55, 0x1A));
    RECT nameRc{ pic.right + S(10), 0, rc.right - S(8), HeaderH() };
    Theme::ShadowText(dc, g_user, nameRc, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX,
                      RGB(255, 255, 255), RGB(0x0E, 0x3A, 0x8E));
    SelectObject(dc, of);

    RECT left{ 0, HeaderH(), ColW(), HeaderH() + body };
    RECT right{ ColW(), HeaderH(), rc.right, HeaderH() + body };
    Theme::Fill(dc, left, RGB(255, 255, 255));
    Theme::Fill(dc, right, kRightBg);
    Theme::VLine(dc, ColW(), left.top, left.bottom, RGB(0x95, 0xBD, 0xEE));

    for (size_t i = 0; i < g_left.size(); ++i) {
        auto& it = g_left[i];
        bool hot = g_hotCol == 0 && g_hotIdx == (int)i;
        if (it.act == Act::AllPrograms) {
            Theme::HLine(dc, S(10), ColW() - S(10), it.rc.top - S(6), RGB(0xD5, 0xD2, 0xCA));
            RECT r = it.rc;
            if (hot) Theme::Fill(dc, r, kSelBg);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, hot ? RGB(255, 255, 255) : RGB(0, 0, 0));
            HGDIOBJ f2 = SelectObject(dc, Theme::UiBold());
            RECT tr = r;
            tr.right -= S(34);
            DrawTextW(dc, it.text.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
            SelectObject(dc, f2);
            RECT arrow{ r.right - S(28), r.top + S(6), r.right - S(10), r.bottom - S(6) };
            Theme::RoundFill(dc, arrow, S(3), RGB(0x3C, 0xA5, 0x3C), RGB(0x1E, 0x6E, 0x1E));
            int cy = (arrow.top + arrow.bottom) / 2, cx = (arrow.left + arrow.right) / 2;
            POINT tri[3] = { { cx - S(3), cy - S(5) }, { cx + S(4), cy }, { cx - S(3), cy + S(5) } };
            HBRUSH wb = CreateSolidBrush(RGB(255, 255, 255));
            HGDIOBJ obr = SelectObject(dc, wb), opn = SelectObject(dc, GetStockObject(NULL_PEN));
            Polygon(dc, tri, 3);
            SelectObject(dc, obr); SelectObject(dc, opn);
            DeleteObject(wb);
        } else {
            DrawItem(dc, it, hot, S(32), true);
        }
    }
    for (size_t i = 0; i < g_right.size(); ++i) {
        auto& it = g_right[i];
        DrawItem(dc, it, g_hotCol == 1 && g_hotIdx == (int)i, S(24), false);
        if (it.separatorAfter)
            Theme::HLine(dc, it.rc.left + S(6), it.rc.right - S(6), it.rc.bottom + S(4), RGB(0xA9, 0xC6, 0xF0));
    }

    RECT foot{ 0, HeaderH() + body, rc.right, rc.bottom };
    Theme::Gradient(dc, foot, kFootTop, kFootBot);
    for (size_t i = 0; i < g_footer.size(); ++i) {
        auto& it = g_footer[i];
        bool hot = g_hotCol == 2 && g_hotIdx == (int)i;
        if (hot) Theme::RoundFill(dc, it.rc, S(3), RGB(0x5C, 0x97, 0xF0), RGB(0x2D, 0x66, 0xD0));
        int is = S(24);
        RECT ic{ it.rc.left + S(2), (it.rc.top + it.rc.bottom - is) / 2, 0, 0 };
        ic.right = ic.left + is;
        ic.bottom = ic.top + is;
        if (it.act == Act::TurnOff) Theme::DrawPowerIcon(dc, ic);
        else Theme::DrawLogOffIcon(dc, ic);
        RECT tr = it.rc;
        tr.left = ic.right + S(6);
        HGDIOBJ f3 = SelectObject(dc, Theme::Ui());
        Theme::ShadowText(dc, it.text, tr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX,
                          RGB(255, 255, 255), RGB(0x10, 0x3C, 0x96));
        SelectObject(dc, f3);
    }

    HBRUSH bb = CreateSolidBrush(kBorder);
    FrameRect(dc, &rc, bb);
    DeleteObject(bb);
}

// A GTK theme: the palette's colours, the theme's title bar as the header.
void PaintGtk(HDC dc, const RECT& rc)
{
    int body = BodyHeight();
    Skin::PanelBackground(dc, rc);
    Skin::PanelHeader(dc, RECT{ 0, 0, rc.right, HeaderH() }, g_user);
    RECT left{ S(3), HeaderH(), ColW(), HeaderH() + body };
    RECT right{ ColW(), HeaderH(), rc.right - S(3), HeaderH() + body };
    Skin::PanelColumns(dc, left, right);

    auto text = [&](const std::wstring& t, RECT r, COLORREF c, bool bold, UINT align) {
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, c);
        HGDIOBJ of = SelectObject(dc, bold ? Theme::UiBold() : Theme::Ui());
        DrawTextW(dc, t.c_str(), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX | align);
        SelectObject(dc, of);
    };
    auto item = [&](const Item& it, bool hot, int is, bool bold, bool rightCol) {
        Skin::PanelItem(dc, it.rc, hot, rightCol);
        int iy = it.rc.top + (it.rc.bottom - it.rc.top - is) / 2;
        if (it.icon) DrawIconEx(dc, it.rc.left + S(4), iy, it.icon, is, is, 0, nullptr, DI_NORMAL);
        RECT tr = it.rc;
        tr.left += S(4) + is + S(7);
        text(it.text, tr, Skin::PanelText(hot, rightCol), bold, DT_LEFT);
    };
    for (size_t i = 0; i < g_left.size(); ++i) {
        auto& it = g_left[i];
        bool hot = g_hotCol == 0 && g_hotIdx == (int)i;
        if (it.act == Act::AllPrograms) {
            Skin::PanelSeparator(dc, S(10), ColW() - S(10), it.rc.top - S(6));
            if (Skin::PanelAllPrograms(dc, it.rc, hot, it.text)) continue;
            Skin::PanelItem(dc, it.rc, hot);
            RECT tr = it.rc;
            tr.right -= S(28);
            text(it.text, tr, Skin::PanelText(hot, false), true, DT_RIGHT);
            RECT ar{ it.rc.right - S(24), it.rc.top, it.rc.right - S(8), it.rc.bottom };
            text(L"\u25B6", ar, Skin::PanelText(hot, false), false, DT_CENTER);
        } else {
            item(it, hot, S(32), true, false);
        }
    }
    for (size_t i = 0; i < g_right.size(); ++i) {
        auto& it = g_right[i];
        item(it, g_hotCol == 1 && g_hotIdx == (int)i, S(24), false, true);
        if (it.separatorAfter) Skin::PanelSeparator(dc, it.rc.left + S(6), it.rc.right - S(6), it.rc.bottom + S(4), true);
    }
    Skin::PanelFooter(dc, RECT{ 0, HeaderH() + body, rc.right, rc.bottom });
    for (size_t i = 0; i < g_footer.size(); ++i) {
        auto& it = g_footer[i];
        Skin::PanelFooterButton(dc, it.rc, g_hotCol == 2 && g_hotIdx == (int)i);
        int is = S(20);
        RECT ic{ it.rc.left + S(4), (it.rc.top + it.rc.bottom - is) / 2, 0, 0 };
        ic.right = ic.left + is;
        ic.bottom = ic.top + is;
        if (it.act == Act::TurnOff) Theme::DrawPowerIcon(dc, ic);
        else Theme::DrawLogOffIcon(dc, ic);
        RECT tr = it.rc;
        tr.left = ic.right + S(6);
        text(it.text, tr, Skin::PanelFooterText(), false, DT_LEFT);
    }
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

    if (Skin::Gtk()) PaintGtk(dc, rc);
    else PaintLuna(dc, rc);

    BitBlt(wdc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, ob);
    DeleteObject(bmp);
    DeleteDC(dc);
    EndPaint(hwnd, &ps);
}

bool HitTest(POINT pt, int& col, int& idx)
{
    std::vector<Item>* cols[3] = { &g_left, &g_right, &g_footer };
    for (int c = 0; c < 3; ++c)
        for (size_t i = 0; i < cols[c]->size(); ++i)
            if (PtInRect(&(*cols[c])[i].rc, pt)) { col = c; idx = (int)i; return true; }
    col = idx = -1;
    return false;
}

// ---- All Programs cascade ---------------------------------------------------

// Lists one level of the merged per-user and all-users Start Menu folders; each
// folder's own contents are read only when its cascade opens.
std::vector<Menus::Item> ProgramItems(const std::vector<std::wstring>& dirs)
{
    struct Node { std::wstring name; std::vector<std::wstring> dirs; std::wstring file; };
    std::map<std::wstring, Node> folders, files;   // key: lower-case display name
    for (auto& dir : dirs) {
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (f == INVALID_HANDLE_VALUE) continue;
        do {
            std::wstring n = fd.cFileName;
            if (n == L"." || n == L".." || (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))
                continue;
            if (!lstrcmpiW(n.c_str(), L"desktop.ini")) continue;
            bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            std::wstring disp = isDir ? n : StripExt(n);
            std::wstring key = disp;
            CharLowerBuffW(&key[0], (DWORD)key.size());
            if (isDir) {
                auto& node = folders[key];
                node.name = disp;
                node.dirs.push_back(dir + L"\\" + n);
            } else if (!files.count(key)) {
                files[key] = Node{ disp, {}, dir + L"\\" + n };
            }
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }

    std::vector<Menus::Item> v;
    for (auto& kv : folders) {
        Menus::Item it;
        it.text = kv.second.name;
        it.iconPath = kv.second.dirs[0];
        auto sub = kv.second.dirs;
        it.submenu = [sub] { return ProgramItems(sub); };
        v.push_back(it);
    }
    for (auto& kv : files) {
        Menus::Item it;
        it.text = kv.second.name;
        it.iconPath = kv.second.file;
        std::wstring path = kv.second.file;
        it.action = [path] { Platform::Launch(path, L"", Taskbar::Window()); };
        v.push_back(it);
    }
    return v;
}

void ShowAllPrograms(const RECT& itemRc)
{
    if (Menus::AnyOpen()) return;   // already showing
    std::vector<std::wstring> dirs;
    for (int csidl : { CSIDL_PROGRAMS, CSIDL_COMMON_PROGRAMS }) {
        std::wstring p = Platform::FolderPath(csidl);
        if (!p.empty()) dirs.push_back(p);
    }
    // XP grows the cascade upward from the "All Programs" row, at the column edge.
    POINT pt{ itemRc.right, itemRc.bottom };
    ClientToScreen(g_panel, &pt);
    Menus::Show(ProgramItems(dirs), pt.x, pt.y, true);
}

void Activate(int col, int idx)
{
    Item* it = col == 0 ? &g_left[idx] : col == 1 ? &g_right[idx] : &g_footer[idx];
    HWND owner = Taskbar::Window();
    switch (it->act) {
    case Act::AllPrograms:
        ShowAllPrograms(it->rc);
        return;
    case Act::Launch: {
        std::wstring f = it->file, a = it->args;
        StartMenu::Hide();
        Platform::Launch(f, a, owner);
        return;
    }
    case Act::Pidl: {
        PIDLIST_ABSOLUTE p = ILClone(it->pidl);
        StartMenu::Hide();
        if (p) { Platform::LaunchIdList(p, owner); ILFree(p); }
        return;
    }
    case Act::Run:
        StartMenu::Hide();
        Platform::ShowRunDialog(owner);
        return;
    case Act::LogOff:
        StartMenu::Hide();
        Session::ConfirmLogOff(owner);
        return;
    case Act::TurnOff:
        StartMenu::Hide();
        Session::ShowTurnOffDialog(owner);
        return;
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PAINT: Paint(hwnd); return 0;
    case WM_ERASEBKGND: return 1;

    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) StartMenu::Hide();
        return 0;

    case WM_KEYDOWN:
        // The panel keeps the keyboard focus; an open cascade gets the keys first.
        if (Menus::AnyOpen()) Menus::HandleKey((UINT)wp);
        else if (wp == VK_ESCAPE) StartMenu::Hide();
        return 0;

    case WM_MOUSEWHEEL:
        // Wheel messages go to the focus window (the panel); scroll the menu under the pointer.
        Menus::HandleWheel(GET_WHEEL_DELTA_WPARAM(wp), POINT{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
        return 0;

    case WM_MOUSEMOVE: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int c, i;
        HitTest(pt, c, i);
        if (c != g_hotCol || i != g_hotIdx) {
            g_hotCol = c; g_hotIdx = i;
            InvalidateRect(hwnd, nullptr, FALSE);
            // XP opens All Programs when you rest the pointer on it.
            if (c == 0 && i >= 0 && g_left[i].act == Act::AllPrograms) SetTimer(hwnd, TIMER_HOVER, 400, nullptr);
            else {
                KillTimer(hwnd, TIMER_HOVER);
                if (i >= 0) Menus::CloseAll();   // pointing at another item closes the cascade
            }
        }
        if (!g_tracking) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            g_tracking = TrackMouseEvent(&tme) != 0;
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_tracking = false;
        g_hotCol = g_hotIdx = -1;
        KillTimer(hwnd, TIMER_HOVER);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_TIMER:
        if (wp == TIMER_HOVER) {
            KillTimer(hwnd, TIMER_HOVER);
            if (g_hotCol == 0 && g_hotIdx >= 0 && g_left[g_hotIdx].act == Act::AllPrograms)
                Activate(0, g_hotIdx);
        }
        return 0;

    case WM_LBUTTONUP: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int c, i;
        if (HitTest(pt, c, i)) { KillTimer(hwnd, TIMER_HOVER); Activate(c, i); }
        return 0;
    }

    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---- the classic Start menu (Open-Shell skins) ----------------------------------------------

std::string Style() { return XpTheme::Setting("StartMenuStyle", "XP"); }   // XP, Classic, Classic2

std::wstring W(const std::string& s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, 0);
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}

std::shared_ptr<const Os::Skin> CurrentSkin()
{
    static std::shared_ptr<const Os::Skin> cached;
    static std::string key;
    bool two = Style() == "Classic2";
    const XpTheme::Theme& theme = Skin::Theme();
    std::string name, var;
    bool automatic;
    Os::Chosen(theme, name, var, automatic);
    std::string opts = XpTheme::Setting("StartMenuSkinOptions", "CAPTION=1");
    std::string k = name + "|" + var + "|" + opts + "|" + (two ? "2" : "1") + "|" + std::to_string(g_dpi) + "|" +
                    theme.name + "|" + theme.dir;
    if (cached && k == key) return cached;
    auto sk = std::make_shared<Os::Skin>();
    const Os::Entry* e = nullptr;
    auto all = name == "Theme" ? std::vector<Os::Entry>() : Os::Available();
    for (auto& x : all) if (x.name == name) e = &x;
    std::string err;
    if (!e || !Os::Load(e->path, two, var, opts, *sk, err))
        Os::ThemeSkin(two, opts, Skin::MenuPainter(), g_dpi / 96.0, *sk);   // the desktop theme draws it
    cached = sk;
    key = k;
    return cached;
}

// "Windows 10 Pro", or "Wine 9.0" under Wine.
std::wstring CaptionText()
{
    if (g_cfg.underWine) return L"Wine " + g_cfg.wineVersion;
    wchar_t buf[128] = {};
    DWORD n = sizeof(buf);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"ProductName",
                     RRF_RT_REG_SZ, nullptr, buf, &n) == ERROR_SUCCESS && buf[0])
        return buf;
    return L"Windows";
}

Menus::Item MItem(const std::wstring& text, std::function<void()> act, const std::wstring& iconPath = L"", HICON icon = nullptr)
{
    Menus::Item m;
    m.text = text;
    m.action = std::move(act);
    m.iconPath = iconPath;
    m.icon = icon;
    return m;
}

Menus::Item MSep() { Menus::Item m; m.separator = true; return m; }

Menus::Item MFolder(const std::wstring& text, int csidl)
{
    std::wstring path = Platform::FolderPath(csidl);
    HICON icon = nullptr;
    if (path.empty()) {   // virtual folders (My Computer): their icon from the shell, kept for the session
        static std::map<int, HICON> cache;
        auto it = cache.find(csidl);
        if (it == cache.end()) {
            PIDLIST_ABSOLUTE pidl = nullptr;
            SHGetSpecialFolderLocation(nullptr, csidl, &pidl);
            it = cache.emplace(csidl, pidl ? IconForPidl(pidl, true) : nullptr).first;
            if (pidl) CoTaskMemFree(pidl);
        }
        icon = it->second;
    }
    return MItem(text, [csidl] { Platform::LaunchCsidl(csidl, Taskbar::Window()); }, path, icon);
}

Menus::Item MLaunch(const std::wstring& text, const std::wstring& file, const std::wstring& args = L"", const std::wstring& iconPath = L"")
{
    return MItem(text, [file, args] { Platform::Launch(file, args, Taskbar::Window()); }, iconPath.empty() ? file : iconPath);
}

std::wstring SysExe(const wchar_t* exe)
{
    wchar_t full[MAX_PATH];
    if (SearchPathW(nullptr, exe, nullptr, MAX_PATH, full, nullptr)) return full;
    return exe;
}

HICON ShellIcon(int id)
{
    static std::map<int, HICON> cache;   // kept for the session
    auto it = cache.find(id);
    if (it != cache.end()) return it->second;
    return cache[id] = Platform::LoadShellIcon(id, S(32));
}

std::vector<Menus::Item> ProgramsMenu()
{
    std::vector<std::wstring> dirs;
    for (int csidl : { CSIDL_PROGRAMS, CSIDL_COMMON_PROGRAMS }) {
        std::wstring p = Platform::FolderPath(csidl);
        if (!p.empty()) dirs.push_back(p);
    }
    return ProgramItems(dirs);
}

// My Documents and the 15 newest shortcuts in the Recent folder.
std::vector<Menus::Item> DocumentsMenu()
{
    std::vector<Menus::Item> v;
    v.push_back(MFolder(L"My Documents", CSIDL_PERSONAL));
    v.push_back(MFolder(L"My Pictures", CSIDL_MYPICTURES));
    v.push_back(MFolder(L"My Music", CSIDL_MYMUSIC));
    std::wstring rec = Platform::FolderPath(CSIDL_RECENT);
    std::vector<std::pair<ULONGLONG, std::wstring>> files;
    WIN32_FIND_DATAW fd;
    HANDLE f = rec.empty() ? INVALID_HANDLE_VALUE : FindFirstFileW((rec + L"\\*.lnk").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            ULONGLONG t = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
            files.push_back({ t, fd.cFileName });
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    std::sort(files.begin(), files.end(), [](auto& a, auto& b) { return a.first > b.first; });
    if (files.size() > 15) files.resize(15);
    if (!files.empty()) v.push_back(MSep());
    for (auto& fl : files) {
        std::wstring path = rec + L"\\" + fl.second;
        v.push_back(MItem(StripExt(fl.second), [path] { Platform::Launch(path, L"", Taskbar::Window()); }, path));
    }
    return v;
}

std::vector<Menus::Item> SettingsMenu()
{
    std::vector<Menus::Item> v;
    std::wstring control = SysExe(L"control.exe");
    v.push_back(MLaunch(L"Control Panel", L"control.exe", L"", control));
    if (!g_cfg.underWine) {
        v.push_back(MLaunch(L"Network Connections", L"control.exe", L"ncpa.cpl", control));
        v.push_back(MLaunch(L"Printers and Faxes", L"control.exe", L"printers", control));
    } else {
        v.push_back(MLaunch(L"Wine Configuration", L"winecfg.exe", L"", SysExe(L"winecfg.exe")));
        v.push_back(MLaunch(L"Registry Editor", L"regedit.exe", L"", SysExe(L"regedit.exe")));
    }
    v.push_back(MItem(L"Desktop Background", [] { Wallpaper::ShowDialog(nullptr); }, L"", ShellIcon(35)));
    Menus::Item tb;
    tb.text = L"Taskbar and Start Menu";
    tb.icon = ShellIcon(40);
    tb.submenu = [] { return StartMenu::StyleItems(); };
    v.push_back(tb);
    return v;
}

void ShowClassic()
{
    auto skin = CurrentSkin();
    bool two = skin->twoColumns;
    wchar_t name[256];
    DWORD n = 256;
    std::wstring user = GetUserNameW(name, &n) ? name : L"User";
    std::vector<Menus::Item> m;

    Menus::Item programs;
    programs.text = L"Programs";
    programs.iconPath = Platform::FolderPath(CSIDL_PROGRAMS);
    programs.submenu = ProgramsMenu;
    Menus::Item docs;
    docs.text = L"Documents";
    docs.iconPath = Platform::FolderPath(CSIDL_PERSONAL);
    docs.submenu = DocumentsMenu;
    Menus::Item settings;
    settings.text = L"Settings";
    settings.icon = ShellIcon(137);
    settings.submenu = SettingsMenu;
    Menus::Item find = g_cfg.underWine ? MLaunch(L"Search", L"winefile.exe", L"", SysExe(L"winefile.exe"))
                                       : MItem(L"Search", [] { Platform::Launch(L"search-ms:", L"", Taskbar::Window()); }, L"", ShellIcon(23));
    if (g_cfg.underWine) find.icon = ShellIcon(23), find.iconPath.clear();
    Menus::Item help = g_cfg.underWine ? MLaunch(L"Help and Support", L"winhlp32.exe", L"", SysExe(L"winhlp32.exe"))
                                       : MItem(L"Help and Support", [] { Platform::Launch(L"https://support.microsoft.com/", L"", Taskbar::Window()); }, L"", ShellIcon(24));
    Menus::Item run = MItem(L"Run...", [] { Platform::ShowRunDialog(Taskbar::Window()); }, L"", ShellIcon(25));
    Menus::Item logoff = MItem(L"Log Off " + user + L"...", [] { Session::ConfirmLogOff(Taskbar::Window()); }, L"", ShellIcon(45));
    Menus::Item shut = MItem(L"Shut Down...", [] { Session::ShowTurnOffDialog(Taskbar::Window()); }, L"", ShellIcon(28));

    // pinned shortcuts: %APPDATA%\xpshell\Pinned
    std::vector<Menus::Item> pins;
    std::wstring pinDir = Platform::ConfigDir() + L"\\Pinned";
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((pinDir + L"\\*").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
            std::wstring path = pinDir + L"\\" + fd.cFileName;
            pins.push_back(MItem(StripExt(fd.cFileName), [path] { Platform::Launch(path, L"", Taskbar::Window()); }, path));
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    std::sort(pins.begin(), pins.end(), [](auto& a, auto& b) { return lstrcmpiW(a.text.c_str(), b.text.c_str()) < 0; });

    if (!two) {
        m = pins;
        if (!pins.empty()) m.push_back(MSep());
        for (auto& it : { programs, docs, settings, find, help, run, MSep(), logoff, shut }) m.push_back(it);
    } else {
        if (pins.empty()) {
            pins.push_back(MLaunch(L"Windows Explorer", L"explorer.exe", L"", SysExe(L"explorer.exe")));
            pins.push_back(MLaunch(L"Command Prompt", L"cmd.exe", L"", SysExe(L"cmd.exe")));
            pins.push_back(MLaunch(L"Notepad", L"notepad.exe", L"", SysExe(L"notepad.exe")));
        }
        m = pins;
        m.push_back(MSep());
        m.push_back(programs);
        Menus::Item recent;
        recent.text = L"Recent Items";
        recent.iconPath = Platform::FolderPath(CSIDL_RECENT);
        recent.submenu = DocumentsMenu;
        std::vector<Menus::Item> right = { MFolder(L"My Documents", CSIDL_PERSONAL), MFolder(L"My Pictures", CSIDL_MYPICTURES),
                                           MFolder(L"My Music", CSIDL_MYMUSIC), MFolder(L"My Computer", CSIDL_DRIVES), MSep(),
                                           recent, settings, find, help, run, MSep(), logoff, shut };
        for (auto& r : right) { r.column = 1; m.push_back(r); }
    }
    RECT sb = Taskbar::StartButtonScreenRect();
    int y = sb.top;
    if (!Taskbar::Window()) y = Platform::PrimaryMonitorRect().bottom;
    Menus::ShowStart(std::move(m), sb.left, y, CaptionText(), skin);
}

bool EnsureWindow()
{
    if (g_panel) return true;
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"XPShell_StartMenu";
    RegisterClassExW(&wc);
    g_panel = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, L"Start Menu", WS_POPUP,
                              0, 0, 10, 10, nullptr, nullptr, g_hInst, nullptr);
    wchar_t name[256];
    DWORD n = 256;
    g_user = GetUserNameW(name, &n) ? name : L"User";
    return g_panel != nullptr;
}

} // namespace

namespace StartMenu {

bool IsVisible() { return (g_panel && IsWindowVisible(g_panel)) || Menus::StartOpen(); }

void Hide()
{
    bool classic = Menus::StartOpen();
    Menus::CloseAll();
    if (classic) Taskbar::Invalidate();
    if (!g_panel || !IsWindowVisible(g_panel)) return;
    ShowWindow(g_panel, SW_HIDE);
    g_hotCol = g_hotIdx = -1;
    Taskbar::Invalidate();
}

void Toggle()
{
    if (IsVisible()) { Hide(); return; }
    if (Style() != "XP") { ShowClassic(); return; }
    if (!EnsureWindow()) return;
    BuildItems();
    LayoutItems();

    int h = HeaderH() + BodyHeight() + FooterH();
    RECT sb = Taskbar::StartButtonScreenRect();
    int x = sb.left, y = sb.top - h;
    if (!Taskbar::Window()) { RECT m = Platform::PrimaryMonitorRect(); y = m.bottom - h; }

    HRGN rgn = CreateRoundRectRgn(0, 0, PanelW() + 1, h + S(12), S(12), S(12));  // round top corners only
    HRGN bottom = CreateRectRgn(0, h - S(8), PanelW(), h);
    CombineRgn(rgn, rgn, bottom, RGN_OR);
    HRGN clip = CreateRectRgn(0, 0, PanelW(), h);
    CombineRgn(rgn, rgn, clip, RGN_AND);
    DeleteObject(bottom);
    DeleteObject(clip);
    SetWindowRgn(g_panel, rgn, FALSE);

    SetWindowPos(g_panel, HWND_TOPMOST, x, y, PanelW(), h, SWP_SHOWWINDOW);
    SetForegroundWindow(g_panel);
    SetFocus(g_panel);
    InvalidateRect(g_panel, nullptr, FALSE);
    Taskbar::Invalidate();
}

std::vector<Menus::Item> StyleItems()
{
    std::vector<Menus::Item> v;
    std::string style = Style();
    auto set = [](const char* k, std::string val) { return [k, val] { XpTheme::SetSetting(k, val); }; };
    for (auto [id, label] : { std::pair<const char*, const wchar_t*>{ "XP", L"Windows XP Style" },
                              { "Classic", L"Classic Style" }, { "Classic2", L"Classic with Two Columns" } }) {
        Menus::Item m = MItem(label, set("StartMenuStyle", id));
        m.check = style == id ? 2 : 0;
        v.push_back(m);
    }
    v.push_back(MSep());
    std::string cur, curVar;
    bool automatic;
    Os::Chosen(Skin::Theme(), cur, curVar, automatic);
    auto all = Os::Available();
    Menus::Item skins;
    skins.text = L"Classic Skin";
    skins.disabled = style == "XP";
    skins.submenu = [all, cur, automatic] {
        std::vector<Menus::Item> v;
        Menus::Item m = MItem(L"Match Desktop Theme", [] { XpTheme::SetSetting("StartMenuSkin", "auto"); XpTheme::SetSetting("StartMenuSkinVariation", ""); });
        m.check = automatic ? 2 : 0;
        v.push_back(m);
        m = MItem(L"Desktop Theme", [] { XpTheme::SetSetting("StartMenuSkin", "Theme"); XpTheme::SetSetting("StartMenuSkinVariation", ""); });
        m.check = !automatic && cur == "Theme" ? 2 : 0;
        v.push_back(m);
        v.push_back(MSep());
        for (auto& e : all) {
            std::string n = e.name;
            Menus::Item m = MItem(W(n), [n] { XpTheme::SetSetting("StartMenuSkin", n); XpTheme::SetSetting("StartMenuSkinVariation", ""); });
            m.check = !automatic && n == cur ? 2 : 0;
            v.push_back(m);
        }
        return v;
    };
    v.push_back(skins);
    if (style == "XP") return v;
    for (auto& e : all) {
        if (e.name != cur || e.variations.empty()) continue;
        std::vector<std::string> vars = e.variations;
        std::string cv = curVar, skinName = cur;
        Menus::Item vm;
        vm.text = L"Variation";
        vm.submenu = [vars, cv, skinName] {
            std::vector<Menus::Item> v;
            for (size_t i = 0; i < vars.size(); ++i) {
                std::string n = i == 0 ? "" : vars[i];
                // picking a variation pins the skin it belongs to
                Menus::Item m = MItem(W(vars[i]), [n, skinName] {
                    XpTheme::SetSetting("StartMenuSkin", skinName);
                    XpTheme::SetSetting("StartMenuSkinVariation", n);
                });
                m.check = (cv == vars[i] || (cv.empty() && i == 0)) ? 2 : 0;
                v.push_back(m);
            }
            return v;
        };
        v.push_back(vm);
    }
    std::string opts = XpTheme::Setting("StartMenuSkinOptions", "CAPTION=1");
    for (auto [o, label, def] : { std::tuple<const char*, const wchar_t*, bool>{ "CAPTION", L"Show Caption", true },
                                  { "USER_IMAGE", L"Show User Picture", false },
                                  { "USER_NAME", L"Show User Name", false },
                                  { "SMALL_ICONS", L"Small Icons", false } }) {
        std::string opt = o;
        size_t p = ("," + opts).find("," + opt + "=");
        bool on = p == std::string::npos ? def : opts.compare(p + opt.size() + 1, 1, "1") == 0;
        Menus::Item m = MItem(label, [opts, opt, on] {
            std::string out, tok;
            for (size_t a = 0; a <= opts.size();) {
                size_t b = opts.find(',', a);
                if (b == std::string::npos) b = opts.size();
                tok = opts.substr(a, b - a);
                if (!tok.empty() && tok.compare(0, opt.size() + 1, opt + "=") != 0) out += (out.empty() ? "" : ",") + tok;
                a = b + 1;
            }
            out += (out.empty() ? "" : ",") + opt + "=" + (on ? "0" : "1");
            XpTheme::SetSetting("StartMenuSkinOptions", out);
        });
        m.check = on ? 1 : 0;
        v.push_back(m);
    }
    return v;
}

} // namespace StartMenu
