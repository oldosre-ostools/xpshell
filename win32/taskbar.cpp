#include "skin.h"
#include "../common/toolbars.h"
#include <shlobj.h>

namespace {

constexpr UINT_PTR TIMER_POLL = 1, TIMER_CLOCK = 2;
constexpr int HIT_NONE = -1, HIT_START = -2, HIT_TRAY = -3, HIT_BAND = -4;
constexpr UINT_PTR TIMER_BANDS = 77;

HWND g_tb = nullptr;
std::vector<Tasks::Task> g_tasks;
std::vector<RECT> g_btn;
RECT g_rcStart{}, g_rcTasks{}, g_rcTray{}, g_rcClock{};

// Where the bar sits and how big it is (settings.ini: TaskbarEdge, TaskbarRows, TaskbarWidth,
// TaskbarLocked), as on Linux. A horizontal bar grows by rows, a vertical one by pixels.
enum Edge { BOTTOM, TOP, LEFT, RIGHT };
Edge g_edge = BOTTOM;
int g_rows = 1, g_vwidth = 120;
bool g_locked = true;
enum { DRAG_NONE, DRAG_MOVE, DRAG_SIZE } g_drag = DRAG_NONE;

void LoadGeometry()
{
    std::string e = XpTheme::Setting("TaskbarEdge", "bottom");
    g_edge = e == "top" ? TOP : e == "left" ? LEFT : e == "right" ? RIGHT : BOTTOM;
    g_rows = std::clamp(atoi(XpTheme::Setting("TaskbarRows", "1").c_str()), 1, 8);
    g_vwidth = std::clamp(atoi(XpTheme::Setting("TaskbarWidth", "120").c_str()), 48, 800);
    g_locked = XpTheme::Setting("TaskbarLocked", "1") != "0";
}

void SaveGeometry()
{
    static const char* names[] = { "bottom", "top", "left", "right" };
    XpTheme::SetSetting("TaskbarEdge", names[g_edge]);
    XpTheme::SetSetting("TaskbarRows", std::to_string(g_rows));
    XpTheme::SetSetting("TaskbarWidth", std::to_string(g_vwidth));
    XpTheme::SetSetting("TaskbarLocked", g_locked ? "1" : "0");
}

bool Vert() { return g_edge == LEFT || g_edge == RIGHT; }
int RowH() { int h = Skin::BarHeight(); return h ? h : S(30); }

RECT BarRect()
{
    RECT m = Platform::PrimaryMonitorRect();
    int t = Vert() ? std::min<int>(S(g_vwidth), (m.right - m.left) / 2) : std::min<int>(RowH() * g_rows, (m.bottom - m.top) / 2);
    switch (g_edge) {
    case TOP: return RECT{ m.left, m.top, m.right, m.top + t };
    case LEFT: return RECT{ m.left, m.top, m.left + t, m.bottom };
    case RIGHT: return RECT{ m.right - t, m.top, m.right, m.bottom };
    default: return RECT{ m.left, m.bottom - t, m.right, m.bottom };
    }
}

// Paints a part drawn for a bottom bar into `r`, turned for the bar's edge: f draws into a
// horizontal bitmap, whose pixels are then turned so the side that faces the screen still does.
template <class F> void Oriented(HDC dc, RECT r, F f)
{
    if (g_edge == BOTTOM) { f(dc, r); return; }
    int W = r.right - r.left, H = r.bottom - r.top;
    int len = Vert() ? H : W, thick = Vert() ? W : H;
    if (W <= 0 || H <= 0) return;
    auto dib = [&](int w, int h, uint32_t** bits) {
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        return CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void**)bits, nullptr, 0);
    };
    uint32_t *src = nullptr, *dst = nullptr;
    HBITMAP hs = dib(len, thick, &src), hd = dib(W, H, &dst);
    if (!hs || !hd) { if (hs) DeleteObject(hs); if (hd) DeleteObject(hd); return; }
    HDC m = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(m, hs);
    f(m, RECT{ 0, 0, len, thick });
    GdiFlush();
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            int u, v;   // along the bar, and across it from the side that faces the screen
            switch (g_edge) {
            case TOP: u = x; v = H - 1 - y; break;
            case LEFT: u = y; v = W - 1 - x; break;
            default: u = y; v = x; break;   // RIGHT
            }
            dst[(size_t)y * W + x] = src[(size_t)v * len + u];
        }
    SelectObject(m, hd);
    BitBlt(dc, r.left, r.top, W, H, m, 0, 0, SRCCOPY);
    SelectObject(m, old);
    DeleteDC(m);
    DeleteObject(hs);
    DeleteObject(hd);
}

// The dotted grip of an unlocked bar's sections.
void Gripper(HDC dc, RECT r, bool vertical)
{
    COLORREF dark = Skin::Gtk() ? Skin::MenuText(false, true) : RGB(0x0F, 0x3F, 0xA0), light = RGB(255, 255, 255);
    for (int i = 0;; i += S(4)) {
        int x = vertical ? (r.left + r.right) / 2 - 1 : r.left + i, y = vertical ? r.top + i : (r.top + r.bottom) / 2 - 1;
        if ((vertical && y + 2 > r.bottom) || (!vertical && x + 2 > r.right)) break;
        Theme::Fill(dc, RECT{ x + 1, y + 1, x + 3, y + 3 }, light);
        Theme::Fill(dc, RECT{ x, y, x + 2, y + 2 }, dark);
    }
}

// ---- toolbars ------------------------------------------------------------------------------

struct BandButton {
    std::wstring text, path;
    HICON icon = nullptr;        // owned
    std::function<void()> action;
    RECT rc{};
    bool folder = false;         // a folder: clicking it opens its contents as a menu
};

// A folder's contents as a menu, sub-folders as cascading sub-menus (as Explorer's toolbars
// and the Start menu do). Built when opened.
std::vector<Menus::Item> FolderContents(const std::wstring& dir)
{
    std::vector<std::pair<std::wstring, bool>> names;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (fd.cFileName[0] == L'.' || (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) continue;
            if (!lstrcmpiW(fd.cFileName, L"desktop.ini")) continue;
            names.push_back({ fd.cFileName, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 });
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    // folders first, then files, each by name (as the Start menu sorts)
    std::sort(names.begin(), names.end(), [](auto& a, auto& b) {
        if (a.second != b.second) return a.second;
        return lstrcmpiW(a.first.c_str(), b.first.c_str()) < 0;
    });
    std::vector<Menus::Item> v;
    for (auto& [n, isDir] : names) {
        Menus::Item m;
        std::wstring full = dir + L"\\" + n;
        m.text = n;
        m.iconPath = full;
        size_t dot = n.rfind(L'.');
        if (!isDir && dot != std::wstring::npos && dot > 0) {
            std::wstring ext = n.substr(dot);
            for (auto& c : ext) c = towlower(c);
            if (ext == L".lnk" || ext == L".url" || ext == L".pif" || ext == L".exe" || ext == L".scf") m.text = n.substr(0, dot);
        }
        if (isDir) m.submenu = [full] { return FolderContents(full); };
        else m.action = [full] { Platform::Launch(full, L"", nullptr); };
        v.push_back(m);
    }
    if (v.empty()) { Menus::Item e; e.text = L"(Empty)"; e.disabled = true; v.push_back(e); }
    return v;
}

// A folder button's menu, dropping away from the screen edge the bar is on.
void ShowFolderMenu(const std::wstring& dir, RECT buttonScreen);

struct Band {
    Toolbars::Spec spec;
    std::wstring dir, title;
    std::vector<BandButton> items;
    RECT rc{}, grip{}, rcTitle{}, rcChevron{};
    int shown = 0;
};

std::vector<Band> g_bands;
int g_hotBand = -1, g_hotItem = -1, g_dragBand = -1;
int g_moveBand = -1;             // a toolbar being dragged by its grip
bool g_floatHint = false;        // ... let go here, it floats
bool g_pressedBand = false;
RECT g_tasksGrip{};
std::wstring g_bandSig;

std::wstring Wd(const std::string& s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, 0);
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}

std::string Nw(const std::wstring& w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, 0);
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    return s;
}

// The folder behind a toolbar; Quick Launch is Windows' own (created when missing).
std::wstring BandFolder(const std::string& folder)
{
    if (folder == ":desktop") return Platform::FolderPath(CSIDL_DESKTOPDIRECTORY);
    if (folder == ":links") return Platform::FolderPath(CSIDL_FAVORITES) + L"\\Links";
    if (folder == ":quicklaunch") {
        std::wstring d = Platform::FolderPath(CSIDL_APPDATA) + L"\\Microsoft\\Internet Explorer\\Quick Launch";
        SHCreateDirectoryExW(nullptr, d.c_str(), nullptr);
        return d;
    }
    return Wd(folder);
}

void FreeBands()
{
    for (auto& b : g_bands)
        for (auto& it : b.items) if (it.icon) DestroyIcon(it.icon);
    g_bands.clear();
}

void FreeBand(Band& b)
{
    for (auto& it : b.items) if (it.icon) DestroyIcon(it.icon);
    b.items.clear();
}

void FillBand(Band& b);

Band MakeBand(const Toolbars::Spec& sp)
{
    Band b;
    b.spec = sp;
    b.dir = BandFolder(sp.folder);
    const char* t = Toolbars::BuiltinTitle(sp.folder);
    b.title = t ? Wd(t) : b.dir.substr(b.dir.find_last_of(L"\\/") + 1);
    FillBand(b);
    return b;
}

std::wstring FolderSig(const std::wstring& dir)
{
    WIN32_FILE_ATTRIBUTE_DATA ad;
    if (!GetFileAttributesExW(dir.c_str(), GetFileExInfoStandard, &ad)) return L"-;";
    return std::to_wstring(ad.ftLastWriteTime.dwLowDateTime) + L";";
}

void LoadBands()
{
    FreeBands();
    g_bandSig.clear();
    for (auto& sp : Toolbars::Load()) {
        if (sp.floating) continue;   // these have windows of their own
        g_bands.push_back(MakeBand(sp));
        g_bandSig += FolderSig(g_bands.back().dir);
    }
    // the left group first, then the right one (dragging relies on it)
    std::stable_partition(g_bands.begin(), g_bands.end(), [](const Band& b) { return !b.spec.right; });
}

void FillBand(Band& b)
{
    {
        const Toolbars::Spec& sp = b.spec;
        if (sp.folder == ":quicklaunch") {
            // XP's "Show Desktop" button comes with Quick Launch
            BandButton sd;
            sd.text = L"Show Desktop";
            sd.icon = Platform::LoadShellIcon(35, S(16));
            sd.action = [] { Taskbar::ShowDesktopToggle(); };
            b.items.push_back(sd);
        }
        std::vector<std::wstring> names;
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileW((b.dir + L"\\*").c_str(), &fd);
        if (f != INVALID_HANDLE_VALUE) {
            do {
                if (fd.cFileName[0] == L'.' || (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) continue;
                names.push_back(fd.cFileName);
            } while (FindNextFileW(f, &fd));
            FindClose(f);
        }
        std::sort(names.begin(), names.end(), [](auto& a, auto& c) { return lstrcmpiW(a.c_str(), c.c_str()) < 0; });
        for (auto& n : names) {
            BandButton it;
            it.path = b.dir + L"\\" + n;
            it.text = n;
            size_t dot = n.rfind(L'.');
            if (dot != std::wstring::npos && dot > 0) {
                std::wstring ext = n.substr(dot);
                for (auto& c : ext) c = towlower(c);
                if (ext == L".lnk" || ext == L".url" || ext == L".pif" || ext == L".exe" || ext == L".scf") it.text = n.substr(0, dot);
            }
            SHFILEINFOW sfi{};
            if (SHGetFileInfoW(it.path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_SMALLICON)) it.icon = sfi.hIcon;
            std::wstring path = it.path;
            it.action = [path] { Platform::Launch(path, L"", g_tb); };
            DWORD attr = GetFileAttributesW(path.c_str());
            it.folder = attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
            b.items.push_back(it);
        }
    }
}

// Files dropped onto a toolbar: Quick Launch and Links get shortcuts, as Explorer makes them;
// other toolbars get copies in their folder (Windows' own copy, with its progress and questions).
bool DropInto(const Band& b, const std::vector<std::wstring>& files)
{
    if (files.empty()) return false;
    SHCreateDirectoryExW(nullptr, b.dir.c_str(), nullptr);
    if (Toolbars::ShortcutsOnDrop(b.spec.folder)) {
        for (auto& f : files) {
            std::wstring name = f.substr(f.find_last_of(L"\\/") + 1), ext;
            size_t dot = name.rfind(L'.');
            if (dot != std::wstring::npos) ext = name.substr(dot);
            for (auto& c : ext) c = towlower(c);
            if (ext == L".lnk" || ext == L".url") {   // already a shortcut: copy it
                CopyFileW(f.c_str(), (b.dir + L"\\" + name).c_str(), TRUE);
                continue;
            }
            if (dot != std::wstring::npos && dot > 0) name = name.substr(0, dot);
            IShellLinkW* sl = nullptr;
            if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl))) continue;
            sl->SetPath(f.c_str());
            std::wstring wd = f.substr(0, f.find_last_of(L"\\/"));
            sl->SetWorkingDirectory(wd.c_str());
            IPersistFile* pf = nullptr;
            if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) {
                std::wstring lnk = b.dir + L"\\" + name + L".lnk";
                for (int n = 2; GetFileAttributesW(lnk.c_str()) != INVALID_FILE_ATTRIBUTES; ++n)
                    lnk = b.dir + L"\\" + name + L" (" + std::to_wstring(n) + L").lnk";
                pf->Save(lnk.c_str(), TRUE);
                pf->Release();
            }
            sl->Release();
        }
        return true;
    }
    std::wstring from;
    for (auto& f : files) { from += f; from.push_back(0); }
    from.push_back(0);
    std::wstring to = b.dir;
    to.push_back(0);
    SHFILEOPSTRUCTW op{};
    op.hwnd = g_tb;
    op.wFunc = FO_COPY;
    op.pFrom = from.c_str();
    op.pTo = to.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_RENAMEONCOLLISION;
    return SHFileOperationW(&op) == 0;
}

std::vector<std::wstring> DroppedFiles(HDROP d)
{
    std::vector<std::wstring> v;
    UINT n = DragQueryFileW(d, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < n; ++i) {
        UINT len = DragQueryFileW(d, i, nullptr, 0);
        std::wstring f(len, 0);
        DragQueryFileW(d, i, &f[0], len + 1);
        v.push_back(f);
    }
    return v;
}

// ---- floating toolbars --------------------------------------------------------------------

int TextWidth(const std::wstring& t);

// A toolbar dragged off the taskbar: a small tool window of its own, as in Windows 98.
// Moving it back over the taskbar docks it again.
struct FloatWin {
    HWND hwnd = nullptr;
    Band band;
    int hot = -1;
    bool pressed = false, inSizeMove = false;
    bool opening = true;          // its first moves are its own placement, not the user's
};
std::vector<FloatWin*> g_floats;
void ReloadBands();

FloatWin* FloatOf(HWND h)
{
    for (auto* f : g_floats) if (f->hwnd == h) return f;
    return nullptr;
}

void FloatLayout(FloatWin* f)
{
    RECT rc;
    GetClientRect(f->hwnd, &rc);
    int w = rc.right, x = S(4), y = S(4), cell = S(28), rowH = S(24);
    for (auto& it : f->band.items) {
        int bw = f->band.spec.text ? w - S(8) : cell, bh = f->band.spec.text ? rowH : cell;
        if (x + bw > w - S(4) && x > S(4)) { x = S(4); y += bh; }
        it.rc = RECT{ x, y, x + bw, y + bh };
        x += bw;
    }
}

void FloatPaint(FloatWin* f, HDC wdc)
{
    RECT rc;
    GetClientRect(f->hwnd, &rc);
    HDC dc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, rc.right, rc.bottom);
    HGDIOBJ ob = SelectObject(dc, bmp);
    SetBkMode(dc, TRANSPARENT);
    FillRect(dc, &rc, GetSysColorBrush(COLOR_BTNFACE));
    FloatLayout(f);
    HGDIOBJ of = SelectObject(dc, Theme::Ui());
    for (size_t i = 0; i < f->band.items.size(); ++i) {
        const BandButton& it = f->band.items[i];
        RECT r = it.rc;
        if ((int)i == f->hot) DrawEdge(dc, &r, f->pressed ? BDR_SUNKENOUTER : BDR_RAISEDINNER, BF_RECT);
        int is = S(16), off = (int)i == f->hot && f->pressed ? 1 : 0;
        int ix = f->band.spec.text ? r.left + S(4) : (r.left + r.right - is) / 2;
        DrawIconEx(dc, ix + off, (r.top + r.bottom - is) / 2 + off, it.icon ? it.icon : LoadIconW(nullptr, IDI_APPLICATION), is, is, 0, nullptr, DI_NORMAL);
        if (f->band.spec.text) {
            RECT tr{ ix + is + S(6), r.top, r.right - S(2), r.bottom };
            SetTextColor(dc, GetSysColor(COLOR_BTNTEXT));
            DrawTextW(dc, it.text.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
    }
    if (f->band.items.empty()) {
        SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        DrawTextW(dc, L"(Empty)", -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    }
    SelectObject(dc, of);
    BitBlt(wdc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, ob);
    DeleteObject(bmp);
    DeleteDC(dc);
}

void FloatRemember(FloatWin* f)
{
    if (f->opening) return;
    RECT wr, bar;
    GetWindowRect(f->hwnd, &wr);
    GetWindowRect(g_tb, &bar);
    RECT both;
    bool overBar = IntersectRect(&both, &wr, &bar) != 0;
    RECT cr;
    GetClientRect(f->hwnd, &cr);
    std::string folder = f->band.spec.folder;
    Toolbars::Edit(folder, [&](Toolbars::Spec& sp) {
        if (overBar) { sp.floating = false; return; }
        sp.fx = wr.left; sp.fy = wr.top;
        sp.fw = MulDiv(cr.right, 96, g_dpi); sp.fh = MulDiv(cr.bottom, 96, g_dpi);
    });
    if (overBar) ReloadBands();
}

void FloatMenu(FloatWin* f, POINT screen);

LRESULT CALLBACK FloatProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    FloatWin* f = FloatOf(hwnd);
    if (!f) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        FloatPaint(f, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: InvalidateRect(hwnd, nullptr, FALSE); [[fallthrough]];
    case WM_MOVE:
        // remembered a moment after it settles (window managers under Wine move it without
        // the size-move loop)
        if (!f->inSizeMove) SetTimer(hwnd, 1, 700, nullptr);
        return 0;
    case WM_TIMER:
        if (wp == 1) { KillTimer(hwnd, 1); FloatRemember(f); }
        return 0;
    case WM_ENTERSIZEMOVE: f->inSizeMove = true; return 0;
    case WM_EXITSIZEMOVE: f->inSizeMove = false; KillTimer(hwnd, 1); FloatRemember(f); return 0;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;   // like the taskbar: the focus stays where it was
    case WM_MOUSEMOVE: {
        POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int hot = -1;
        for (size_t i = 0; i < f->band.items.size(); ++i) if (PtInRect(&f->band.items[i].rc, p)) hot = (int)i;
        if (hot != f->hot) { f->hot = hot; InvalidateRect(hwnd, nullptr, FALSE); }
        TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE: f->hot = -1; f->pressed = false; InvalidateRect(hwnd, nullptr, FALSE); return 0;
    case WM_LBUTTONDOWN: if (f->hot >= 0) { f->pressed = true; SetCapture(hwnd); InvalidateRect(hwnd, nullptr, FALSE); } return 0;
    case WM_LBUTTONUP:
        if (f->pressed) {
            f->pressed = false;
            ReleaseCapture();
            POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            InvalidateRect(hwnd, nullptr, FALSE);
            if (f->hot >= 0 && PtInRect(&f->band.items[f->hot].rc, p)) {
                const BandButton& bb = f->band.items[f->hot];
                if (bb.folder) {
                    RECT r = bb.rc;
                    MapWindowPoints(hwnd, nullptr, (POINT*)&r, 2);
                    Menus::Show(FolderContents(bb.path), r.left, r.bottom, false);
                } else if (bb.action) {
                    bb.action();
                }
            }
        }
        return 0;
    case WM_RBUTTONUP: {
        POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ClientToScreen(hwnd, &p);
        FloatMenu(f, p);
        return 0;
    }
    case WM_DROPFILES: {
        HDROP d = (HDROP)wp;
        auto files = DroppedFiles(d);
        DragFinish(d);
        Band b = f->band;
        b.items.clear();   // DropInto only needs the folder
        if (DropInto(b, files)) ReloadBands();
        return 0;
    }
    case WM_CLOSE: {
        std::string folder = f->band.spec.folder;
        Toolbars::Toggle(folder);
        ReloadBands();
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void OpenFloat(const Toolbars::Spec& sp)
{
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.lpfnWndProc = FloatProc;
        wc.hInstance = g_hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"XPShell_FloatBar";
        RegisterClassExW(&wc);
        reg = true;
    }
    FloatWin* f = new FloatWin();
    f->band = MakeBand(sp);
    g_floats.push_back(f);
    int n = std::max<int>(1, (int)f->band.items.size()), cw, ch;
    if (sp.text) {
        int tw = S(80);
        for (auto& it : f->band.items) tw = std::max(tw, std::min(TextWidth(it.text), S(200)));
        cw = tw + S(40); ch = n * S(24) + S(8);
    } else {
        int cols = std::min(n, 6);
        cw = cols * S(28) + S(8); ch = ((n + cols - 1) / cols) * S(28) + S(8);
    }
    if (sp.fw > 0 && sp.fh > 0) { cw = MulDiv(sp.fw, g_dpi, 96); ch = MulDiv(sp.fh, g_dpi, 96); }
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME, ex = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_ACCEPTFILES;
    RECT wr{ 0, 0, cw, ch };
    AdjustWindowRectEx(&wr, style, FALSE, ex);
    f->hwnd = CreateWindowExW(ex, L"XPShell_FloatBar", f->band.title.c_str(), style, sp.fx, sp.fy,
                              wr.right - wr.left, wr.bottom - wr.top, nullptr, nullptr, g_hInst, nullptr);
    ShowWindow(f->hwnd, SW_SHOWNOACTIVATE);
    HWND h = f->hwnd;
    SetTimer(h, 2, 1000, [](HWND hw, UINT, UINT_PTR id, DWORD) {
        KillTimer(hw, id);
        if (FloatWin* fw = FloatOf(hw)) fw->opening = false;
    });
}

// Keeps a window per floating toolbar: new ones open, gone ones close, others stay put.
void SyncFloats()
{
    auto specs = Toolbars::Load();
    for (size_t i = 0; i < g_floats.size();) {
        FloatWin* f = g_floats[i];
        auto it = std::find_if(specs.begin(), specs.end(), [&](const Toolbars::Spec& sp) {
            return sp.floating && sp.folder == f->band.spec.folder && sp.text == f->band.spec.text;
        });
        if (it == specs.end()) {
            g_floats.erase(g_floats.begin() + i);
            DestroyWindow(f->hwnd);
            FreeBand(f->band);
            delete f;
        } else {
            f->band.spec = *it;
            ++i;
        }
    }
    for (auto& sp : specs) {
        if (!sp.floating) continue;
        if (std::none_of(g_floats.begin(), g_floats.end(), [&](FloatWin* f) { return f->band.spec.folder == sp.folder; }))
            OpenFloat(sp);
    }
}

void RefillFloats()
{
    for (auto* f : g_floats) {
        FreeBand(f->band);
        FillBand(f->band);
        f->hot = -1;
        InvalidateRect(f->hwnd, nullptr, FALSE);
    }
}

int TextWidth(const std::wstring& t)
{
    HDC dc = GetDC(nullptr);
    HGDIOBJ of = SelectObject(dc, Theme::Ui());
    SIZE sz{};
    GetTextExtentPoint32W(dc, t.c_str(), (int)t.size(), &sz);
    SelectObject(dc, of);
    ReleaseDC(nullptr, dc);
    return sz.cx;
}

int GripW() { return g_locked ? 0 : S(8); }
int TitleW(const Band& b) { return b.spec.title ? TextWidth(b.title) + S(10) : 0; }
int ButtonW(const Band& b, const BandButton& it) { return b.spec.text ? S(28) + std::min(TextWidth(it.text) + S(2), S(100)) : S(24); }
int BandW(const Band& b)
{
    int nat = GripW() + TitleW(b) + S(4);
    for (auto& it : b.items) nat += ButtonW(b, it);
    return b.spec.width > 0 ? std::max(GripW() + S(24), MulDiv(b.spec.width, g_dpi, 96)) : nat;
}

// The space one group of toolbars wants along the bar (the right group sits by the tray).
int GroupLength(bool right, int barLen, int w, int rowH);

// Lays one group of toolbars out from `area`'s start; returns the space they take along the bar.
int LayoutBands(RECT area, int rowH, bool right = false)
{
    if (!Vert()) {
        int x = area.left, end = right ? area.right : area.left + (area.right - area.left) / 2;
        for (auto& b : g_bands) {
            if (b.spec.right != right) continue;
            int bw = std::min(BandW(b), std::max(0, end - x));
            b.rc = RECT{ x, 0, x + bw, rowH };
            b.grip = GripW() ? RECT{ x, S(4), x + S(4), rowH - S(4) } : RECT{};
            int ix = x + GripW();
            b.rcTitle = b.spec.title ? RECT{ ix, 0, ix + TitleW(b), rowH } : RECT{};
            ix = b.spec.title ? b.rcTitle.right : ix;
            int limit = x + bw - S(2);
            b.shown = 0;
            b.rcChevron = RECT{};
            for (size_t i = 0; i < b.items.size(); ++i) {
                int w = ButtonW(b, b.items[i]);
                bool last = i + 1 == b.items.size();
                if (ix + w > limit - (last ? 0 : S(14))) {
                    b.rcChevron = RECT{ limit - S(14), S(4), limit, rowH - S(4) };
                    for (size_t k = i; k < b.items.size(); ++k) b.items[k].rc = RECT{};
                    break;
                }
                int y = (rowH - S(24)) / 2;
                b.items[i].rc = RECT{ ix, y, ix + w, y + S(24) };
                ix += w;
                ++b.shown;
            }
            x += bw;
        }
        return x - area.left;
    }
    int w = area.right - area.left, y = area.top, end = right ? area.bottom : area.top + (area.bottom - area.top) / 2;
    for (auto& b : g_bands) {
        if (b.spec.right != right) continue;
        int top = y;
        b.grip = GripW() ? RECT{ S(4), y + S(2), w - S(4), y + S(6) } : RECT{};
        y += GripW();
        b.rcTitle = b.spec.title ? RECT{ S(4), y, w - S(4), y + S(18) } : RECT{};
        if (b.spec.title) y += S(18);
        int x = S(2);
        b.shown = 0;
        b.rcChevron = RECT{};
        for (auto& it : b.items) {
            int bw = b.spec.text ? w - S(4) : ButtonW(b, it);
            if (x + bw > w - S(2) && x > S(2)) { x = S(2); y += S(24); }
            if (y + S(24) > end) { it.rc = RECT{}; b.rcChevron = RECT{ w - S(18), end - S(20), w - S(4), end - S(2) }; continue; }
            it.rc = RECT{ x, y, x + bw, y + S(24) };
            x += bw;
            ++b.shown;
        }
        if (!b.items.empty()) y += S(24);
        y += S(4);
        b.rc = RECT{ 0, top, w, y };
    }
    return y - area.top;
}

int GroupLength(bool right, int barLen, int w, int rowH)
{
    (void)rowH;
    int total = 0;
    for (auto& b : g_bands) {
        if (b.spec.right != right) continue;
        if (!Vert()) { total += BandW(b); continue; }
        // a vertical bar: rows of buttons across its width
        int x = 0, rows = b.items.empty() ? 0 : 1;
        for (auto& it : b.items) {
            int bw = b.spec.text ? w - S(4) : ButtonW(b, it);
            if (x + bw > w - S(4) && x > 0) { ++rows; x = 0; }
            x += bw;
        }
        total += GripW() + (b.spec.title ? S(18) : 0) + rows * S(24) + S(4);
    }
    return std::min(total, barLen / 4);
}

void PaintBands(HDC dc)
{
    for (size_t bi = 0; bi < g_bands.size(); ++bi) {
        Band& b = g_bands[bi];
        if (b.grip.right > b.grip.left) Gripper(dc, b.grip, !Vert());
        if (b.spec.title) Skin::BarLabel(dc, b.rcTitle, b.title, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS);
        for (size_t i = 0; i < b.items.size(); ++i) {
            const BandButton& it = b.items[i];
            if (it.rc.right <= it.rc.left) continue;
            bool hot = (int)bi == g_hotBand && (int)i == g_hotItem;
            if (hot) {
                // a flat button lights up under the pointer
                RECT r = it.rc;
                if (g_pressedBand) DrawEdge(dc, &r, BDR_SUNKENOUTER, BF_RECT);
                else DrawEdge(dc, &r, BDR_RAISEDINNER, BF_RECT);
            }
            int is = S(16), off = hot && g_pressedBand ? 1 : 0;
            int ix = b.spec.text ? it.rc.left + S(4) : (it.rc.left + it.rc.right - is) / 2;
            HICON ic = it.icon ? it.icon : LoadIconW(nullptr, IDI_APPLICATION);
            DrawIconEx(dc, ix + off, (it.rc.top + it.rc.bottom - is) / 2 + off, ic, is, is, 0, nullptr, DI_NORMAL);
            if (b.spec.text) {
                RECT tr{ ix + is + S(4), it.rc.top, it.rc.right - S(2), it.rc.bottom };
                Skin::BarLabel(dc, tr, it.text, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
            }
        }
        if (b.rcChevron.right > b.rcChevron.left)
            Skin::BarLabel(dc, b.rcChevron, L"\x00BB", DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    }
}

bool BandAt(POINT p, int& band, int& item)
{
    for (size_t bi = 0; bi < g_bands.size(); ++bi) {
        const Band& b = g_bands[bi];
        if (!PtInRect(&b.rc, p)) continue;
        band = (int)bi;
        item = -1;
        if (PtInRect(&b.rcChevron, p)) item = -2;
        for (size_t i = 0; i < b.items.size(); ++i) if (PtInRect(&b.items[i].rc, p)) item = (int)i;
        return true;
    }
    return false;
}

// Shows Menus::Items as a Win32 popup menu (the bar's own menus are system menus).
void TrackItems(const std::vector<Menus::Item>& items, POINT screen)
{
    std::vector<std::function<void()>> actions;
    std::function<HMENU(const std::vector<Menus::Item>&)> build = [&](const std::vector<Menus::Item>& its) {
        HMENU h = CreatePopupMenu();
        for (auto& it : its) {
            if (it.separator) { AppendMenuW(h, MF_SEPARATOR, 0, nullptr); continue; }
            UINT fl = MF_STRING | (it.disabled ? MF_GRAYED : 0) | (it.check ? MF_CHECKED : 0);
            if (it.submenu && !it.disabled) AppendMenuW(h, MF_POPUP | (fl & ~MF_STRING), (UINT_PTR)build(it.submenu()), it.text.c_str());
            else { actions.push_back(it.action); AppendMenuW(h, fl, actions.size(), it.text.c_str()); }
        }
        return h;
    };
    HMENU m = build(items);
    SetForegroundWindow(g_tb);
    UINT cmd = Taskbar::TrackMenu(m, screen);
    DestroyMenu(m);
    PostMessageW(g_tb, WM_NULL, 0, 0);
    if (cmd >= 1 && cmd <= actions.size() && actions[cmd - 1]) actions[cmd - 1]();
}

void ReloadBands();

Menus::Item MI(const std::wstring& text, std::function<void()> act, int check = 0)
{
    Menus::Item m;
    m.text = text;
    m.action = std::move(act);
    m.check = check;
    return m;
}

std::vector<Menus::Item> ToolbarsItems()
{
    std::vector<Menus::Item> v;
    for (const char* f : { ":links", ":desktop", ":quicklaunch" }) {
        std::string folder = f;
        v.push_back(MI(Wd(Toolbars::BuiltinTitle(f)), [folder] { Toolbars::Toggle(folder); ReloadBands(); }, Toolbars::Has(f) ? 1 : 0));
    }
    for (auto& sp : Toolbars::Load()) {
        if (Toolbars::BuiltinTitle(sp.folder)) continue;
        std::string folder = sp.folder;
        std::wstring name = Wd(folder.substr(folder.find_last_of("\\/") + 1));
        v.push_back(MI(name, [folder] { Toolbars::Toggle(folder); ReloadBands(); }, 1));
    }
    Menus::Item sep;
    sep.separator = true;
    v.push_back(sep);
    v.push_back(MI(L"New Toolbar...", [] {
        BROWSEINFOW bi{};
        bi.hwndOwner = g_tb;
        bi.lpszTitle = L"Choose a folder:";
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
        if (!pidl) return;
        wchar_t path[MAX_PATH];
        if (SHGetPathFromIDListW(pidl, path) && !Toolbars::Has(Nw(path))) { Toolbars::Toggle(Nw(path)); ReloadBands(); }
        CoTaskMemFree(pidl);
    }));
    return v;
}

void BandMenu(int bi, POINT screen)
{
    Band& b = g_bands[bi];
    std::string folder = b.spec.folder;
    auto edit = [folder](std::function<void(Toolbars::Spec&)> f) {
        auto v = Toolbars::Load();
        for (auto& sp : v) if (sp.folder == folder) f(sp);
        Toolbars::Save(v);
        ReloadBands();
    };
    std::wstring dir = b.dir;
    Menus::Item tb;
    tb.text = L"Toolbars";
    tb.submenu = ToolbarsItems;
    Menus::Item sep;
    sep.separator = true;
    TrackItems({ MI(L"Show Text", [edit] { edit([](Toolbars::Spec& sp) { sp.text = !sp.text; sp.width = 0; }); }, b.spec.text ? 1 : 0),
                 MI(L"Show Title", [edit] { edit([](Toolbars::Spec& sp) { sp.title = !sp.title; }); }, b.spec.title ? 1 : 0),
                 sep, MI(L"Open Folder", [dir] { Platform::Launch(dir, L"", g_tb); }), sep, tb,
                 MI(L"Close Toolbar", [folder] { Toolbars::Toggle(folder); ReloadBands(); }) },
               screen);
}

bool OnSizeEdge(POINT p, const RECT& rc)
{
    int t = S(4);
    switch (g_edge) {
    case TOP: return p.y >= rc.bottom - t;
    case LEFT: return p.x >= rc.right - t;
    case RIGHT: return p.x < t;
    default: return p.y < t;
    }
}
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
    POINT pos{ bar.left + g_rcStart.left + (g_rcStart.right - g_rcStart.left - w) / 2,
               bar.top + g_rcStart.top + (g_rcStart.bottom - g_rcStart.top - h) / 2 };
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
    int w = rc.right, h = rc.bottom;
    bool vert = Vert();
    int rowH = RowH();

    HDC dc = GetDC(g_tb);
    HGDIOBJ of = SelectObject(dc, Theme::Ui());
    SIZE sz{};
    GetTextExtentPoint32W(dc, g_clock.c_str(), (int)g_clock.size(), &sz);
    SelectObject(dc, of);
    ReleaseDC(g_tb, dc);

    int sw = Skin::StartButtonWidth(rowH);
    if (!sw) sw = S(100);
    g_rcStart = vert ? RECT{ 0, 0, std::min(sw, w), rowH } : RECT{ 0, 0, sw, h };
    g_clockW  = sz.cx + S(22);
    if (!vert) {
        g_rcTray = { w - g_clockW - S(4) - Tray::Width(), 0, w, h };
        g_rcClock = { w - g_clockW, 0, w, h };
        Tray::Layout(g_rcTray.left + S(8), h);
    } else {
        int clockH = S(22);
        int iconsH = Tray::LayoutGrid(RECT{ 0, h, w, h + 1000 });   // measure, then place
        g_rcTray = { 0, h - clockH - iconsH - S(4), w, h };
        g_rcClock = { 0, h - clockH, w, h };
        Tray::LayoutGrid(RECT{ 0, g_rcTray.top, w, h - clockH });
    }
    int top = S(3), bottom = S(2), gap = S(3), maxW = S(160), minW = S(28);
    bool themed = Skin::TaskMetrics(top, bottom, gap, maxW, minW);
    int grip = g_locked ? 0 : S(8);
    UpdateOrb();

    g_btn.clear();
    int n = (int)g_tasks.size();
    if (!vert) {
        int left = g_rcStart.right + (themed ? S(2) : S(6));
        left += LayoutBands(RECT{ left, 0, g_rcTray.left, h }, rowH);
        int rw = GroupLength(true, w, w, rowH);
        int rx = g_rcTray.left - S(2) - rw;
        LayoutBands(RECT{ rx, 0, rx + rw, h }, rowH, true);
        g_tasksGrip = grip ? RECT{ left, 0, left + grip, h } : RECT{};
        g_rcTasks = { left + grip, top, rw ? rx - S(4) : g_rcTray.left - S(6), h - bottom };
        if (!n) return;
        int rows = std::max(1, h / rowH), per = (n + rows - 1) / rows;
        int avail = g_rcTasks.right - g_rcTasks.left;
        int bw = std::max(minW, std::min(maxW, (avail - (per - 1) * gap) / per)), bh = rowH - top - bottom;
        for (int i = 0; i < n; ++i) {
            int x = g_rcTasks.left + (i % per) * (bw + gap), y = (i / per) * rowH + top;
            g_btn.push_back(RECT{ x, y, x + bw, y + bh });
        }
    } else {
        int y = g_rcStart.bottom + S(4);
        y += LayoutBands(RECT{ 0, y, w, g_rcTray.top }, rowH) + grip;
        int rh = GroupLength(true, h, w, rowH);
        int ry = g_rcTray.top - S(2) - rh;
        LayoutBands(RECT{ 0, ry, w, ry + rh }, rowH, true);
        g_tasksGrip = RECT{};
        g_rcTasks = { S(2), y, w - S(2), (rh ? ry : g_rcTray.top) - S(4) };
        int bh = rowH - top - bottom;
        for (int i = 0; i < n; ++i) g_btn.push_back(RECT{ S(2), y + i * (bh + S(2)), w - S(2), y + i * (bh + S(2)) + bh });
    }
}

bool Fits(const RECT& r) { return r.right <= g_rcTasks.right && r.bottom <= g_rcTasks.bottom + S(2); }

int HitTest(POINT pt)
{
    if (PtInRect(&g_rcStart, pt)) return HIT_START;
    for (auto& b : g_bands) if (PtInRect(&b.rc, pt)) return HIT_BAND;
    if (PtInRect(&g_rcTray, pt)) return HIT_TRAY;
    for (size_t i = 0; i < g_btn.size(); ++i)
        if (PtInRect(&g_btn[i], pt) && Fits(g_btn[i])) return (int)i;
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
    if (!Fits(r)) return;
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
        Oriented(dc, r, [](HDC d, RECT q) { Skin::Tray(d, q); });
        Tray::Paint(dc);
        Skin::Clock(dc, g_rcClock, g_clock);
        return;
    }
    Oriented(dc, r, [](HDC d, RECT q) {
        Theme::Gradient3(d, q, RGB(0x2B, 0xA7, 0xF2), RGB(0x13, 0x91, 0xEB), RGB(0x0E, 0x76, 0xDA), 45);
        Theme::VLine(d, q.left, q.top, q.bottom, RGB(0x0F, 0x46, 0xAE));
        Theme::VLine(d, q.left + 1, q.top, q.bottom, RGB(0x6C, 0xC6, 0xF8));
        Theme::HLine(d, q.left, q.right, q.top, RGB(0x7F, 0xD2, 0xFA));
    });
    Tray::Paint(dc);
    HGDIOBJ of = SelectObject(dc, Theme::Ui());
    RECT tr = g_rcClock;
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

    Oriented(dc, rc, [](HDC d, RECT q) {
        if (Skin::Gtk()) { Skin::Bar(d, q); return; }
        // Luna-style blue bar: bright top edge, deep blue body.
        Theme::Gradient3(d, q, RGB(0x3D, 0x8C, 0xF5), RGB(0x24, 0x5E, 0xDC), RGB(0x1B, 0x48, 0xC0), 30);
        Theme::HLine(d, q.left, q.right, q.top, RGB(0x0E, 0x3A, 0x9E));
        Theme::HLine(d, q.left, q.right, q.top + 1, RGB(0x6A, 0xA8, 0xFA));
    });
    if (!g_locked) {
        if (Vert()) Gripper(dc, RECT{ S(4), g_rcTasks.top - S(7), rc.right - S(4), g_rcTasks.top - S(3) }, false);
        else Gripper(dc, RECT{ g_rcTasks.left - S(7), S(4), g_rcTasks.left - S(3), rc.bottom - S(4) }, true);
    }

    PaintStart(dc);
    PaintBands(dc);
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
    UINT cmd = Taskbar::TrackMenu(m, screen);
    PostMessageW(g_tb, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (!cmd) return;
    if (cmd == SC_RESTORE || cmd == SC_MAXIMIZE) SetForegroundWindow(h);
    PostMessageW(h, WM_SYSCOMMAND, cmd, 0);
}

void BarMenu(POINT screen)
{
    enum { ID_TASKMGR = 1, ID_DESKTOP, ID_RUN, ID_EXIT, ID_TRAY, ID_LOCK, ID_START = 600, ID_THEME = 1000 };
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
    InsertMenuW(m, 0, MF_BYPOSITION | MF_POPUP, (UINT_PTR)build(ToolbarsItems()), L"&Toolbars");
    InsertMenuW(m, 1, MF_BYPOSITION | MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (g_locked ? MF_CHECKED : 0), ID_LOCK, L"&Lock the Taskbar");
    if (!g_cfg.shellMode) {
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, ID_EXIT, L"E&xit xpshell");
    }
    SetForegroundWindow(g_tb);
    UINT cmd = Taskbar::TrackMenu(m, screen);
    PostMessageW(g_tb, WM_NULL, 0, 0);
    DestroyMenu(m);
    switch (cmd) {
    case ID_TASKMGR: Platform::Launch(L"taskmgr.exe", L"", g_tb); break;
    case ID_DESKTOP: Taskbar::ShowDesktopToggle(); break;
    case ID_RUN:     Platform::ShowRunDialog(g_tb); break;
    case ID_TRAY:    Tray::ShowCustomizeMenu(screen); break;
    case ID_EXIT:    DestroyWindow(g_tb); break;
    case ID_LOCK:    g_locked = !g_locked; SaveGeometry(); Layout(); InvalidateRect(g_tb, nullptr, FALSE); break;
    default:
        if (cmd >= ID_START && cmd - ID_START < actions.size()) {
            if (actions[cmd - ID_START]) actions[cmd - ID_START]();
        } else if (cmd >= ID_THEME && cmd - ID_THEME < themes.size()) {
            const auto& e = themes[cmd - ID_THEME];
            std::string err;
            if (Skin::Load(e.dir.empty() ? e.name : e.dir, err)) {
                XpTheme::SetSetting("Theme", e.name);
                g_cfg.themeArg.clear();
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
        SetTimer(hwnd, TIMER_BANDS, 3000, nullptr);
        DragAcceptFiles(hwnd, TRUE);
        PostMessageW(hwnd, WM_XP_REFRESHTASKS + 100, 0, 0);   // the floating toolbars, once the bar is up
        return 0;
    case WM_XP_REFRESHTASKS + 100:
        SyncFloats();
        return 0;

    case WM_TIMER:
        if (wp == TIMER_POLL) {
            SetTimer(hwnd, TIMER_POLL, 300, nullptr);
            Poll();
        } else if (wp == TIMER_BANDS) {
            // rescan the toolbars when one of their folders changed
            std::wstring sig;
            for (auto& b : g_bands) sig += FolderSig(b.dir);
            if (sig != g_bandSig) ReloadBands();
            static std::wstring floatSig;
            std::wstring fs;
            for (auto* f : g_floats) fs += FolderSig(f->band.dir);
            if (fs != floatSig) { if (!floatSig.empty()) RefillFloats(); floatSig = fs; }
        } else if (wp == TIMER_CLOCK) {
            std::wstring c = ClockText();
            if (c != g_clock) { g_clock = c; Layout(); InvalidateRect(hwnd, nullptr, FALSE); }
        } else if (!SessionWatch::OnTimer(wp)) {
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

    case WM_DROPFILES: {
        // files dropped from Explorer onto a toolbar
        HDROP d = (HDROP)wp;
        POINT p;
        DragQueryPoint(d, &p);
        auto files = DroppedFiles(d);
        DragFinish(d);
        int bi = -1, it = -1;
        if (BandAt(p, bi, it) && DropInto(g_bands[bi], files)) ReloadBands();
        return 0;
    }

    case WM_SETCURSOR:
        if (!g_locked && LOWORD(lp) == HTCLIENT) {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(hwnd, &p);
            RECT rc;
            GetClientRect(hwnd, &rc);
            if (OnSizeEdge(p, rc)) { SetCursor(LoadCursorW(nullptr, Vert() ? IDC_SIZEWE : IDC_SIZENS)); return TRUE; }
        }
        break;

    case WM_LBUTTONUP:
        if (g_moveBand >= 0) {
            std::string folder = g_bands[g_moveBand].spec.folder;
            int index = g_moveBand;
            g_moveBand = -1;
            ReleaseCapture();
            if (g_floatHint) {
                POINT sp;
                GetCursorPos(&sp);
                Toolbars::Edit(folder, [&](Toolbars::Spec& s2) {
                    s2.floating = true; s2.fx = sp.x - S(30); s2.fy = sp.y - S(12); s2.fw = s2.fh = 0;
                });
            } else {
                (void)index;
                std::vector<Toolbars::Spec> docked;
                for (auto& b : g_bands) docked.push_back(b.spec);
                Toolbars::SaveDocked(docked);
            }
            g_floatHint = false;
            ReloadBands();
            return 0;
        }
        if (g_dragBand >= 0) {
            auto v = Toolbars::Load();
            for (auto& sp : v) if (sp.folder == g_bands[g_dragBand].spec.folder) sp.width = g_bands[g_dragBand].spec.width;
            Toolbars::Save(v);
            g_dragBand = -1;
            ReleaseCapture();
            return 0;
        }
        if (g_pressedBand) {
            g_pressedBand = false;
            POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            int bi = -1, it = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
            if (BandAt(p, bi, it) && it >= 0 && bi == g_hotBand && it == g_hotItem) {
                const BandButton& bb = g_bands[bi].items[it];
                if (bb.folder) {
                    RECT r = bb.rc;
                    MapWindowPoints(hwnd, nullptr, (POINT*)&r, 2);
                    ShowFolderMenu(bb.path, r);
                } else if (bb.action) {
                    bb.action();
                }
            }
            return 0;
        }
        if (g_drag != DRAG_NONE) {
            g_drag = DRAG_NONE;
            ReleaseCapture();
            SaveGeometry();
        }
        return 0;

    case WM_MOUSEMOVE: {
        if (g_moveBand >= 0) {
            // past another toolbar's middle: they change places; well off the bar: it will float
            POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) }, sp;
            GetCursorPos(&sp);
            RECT bar;
            GetWindowRect(hwnd, &bar);
            InflateRect(&bar, S(48), S(48));
            bool offBar = !PtInRect(&bar, sp);
            g_floatHint = offBar;
            SetCursor(LoadCursorW(nullptr, offBar ? IDC_CROSS : IDC_SIZEALL));
            if (offBar) return 0;
            {
                // over the far side of the task buttons: it goes to the toolbars by the clock (or
                // back to the ones after the Start button)
                int a = Vert() ? p.y : p.x, lo = Vert() ? g_rcTasks.top : g_rcTasks.left;
                int len = Vert() ? g_rcTasks.bottom - g_rcTasks.top : g_rcTasks.right - g_rcTasks.left;
                bool& r = g_bands[g_moveBand].spec.right;
                bool want = r;
                if (len > 0 && a >= lo + len * 2 / 3) want = true;
                else if (len > 0 && a <= lo + len / 3 && a >= lo - S(4)) want = false;
                if (want != r) {
                    r = want;
                    Band moving = std::move(g_bands[g_moveBand]);
                    g_bands.erase(g_bands.begin() + g_moveBand);
                    size_t at = 0;
                    while (at < g_bands.size() && !g_bands[at].spec.right) ++at;
                    g_bands.insert(g_bands.begin() + at, std::move(moving));
                    g_moveBand = (int)at;
                    Layout();
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
            for (size_t i = 0; i < g_bands.size(); ++i) {
                if ((int)i == g_moveBand || g_bands[i].spec.right != g_bands[g_moveBand].spec.right) continue;
                const RECT& r = g_bands[i].rc;
                int a = Vert() ? p.y : p.x, lo = Vert() ? r.top : r.left, hi = Vert() ? r.bottom : r.right;
                if (a < lo || a >= hi) continue;
                bool past = (int)i < g_moveBand ? a < (lo + hi) / 2 : a >= (lo + hi) / 2;
                if (!past) continue;
                Band moving = std::move(g_bands[g_moveBand]);
                g_bands.erase(g_bands.begin() + g_moveBand);
                g_bands.insert(g_bands.begin() + i, std::move(moving));
                g_moveBand = (int)i;
                Layout();
                InvalidateRect(hwnd, nullptr, FALSE);
                break;
            }
            return 0;
        }
        if (g_dragBand >= 0) {
            Band& b = g_bands[g_dragBand];
            int nw = std::max<int>(GripW() + S(24), GET_X_LPARAM(lp) - b.rc.left);
            b.spec.width = MulDiv(nw, 96, g_dpi);
            Layout();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        {
            POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            int bi = -1, it = -1;
            BandAt(p, bi, it);
            if (it < 0) bi = -1;
            if (bi != g_hotBand || it != g_hotItem) { g_hotBand = bi; g_hotItem = it; InvalidateRect(hwnd, nullptr, FALSE); }
        }
        if (g_drag != DRAG_NONE) {
            // moving: to the edge the pointer is nearest (the screen cut by its diagonals);
            // resizing: whole rows for a horizontal bar, pixels for a vertical one
            POINT p;
            GetCursorPos(&p);
            RECT m = Platform::PrimaryMonitorRect();
            if (g_drag == DRAG_MOVE) {
                double fx = (double)(p.x - m.left) / (m.right - m.left), fy = (double)(p.y - m.top) / (m.bottom - m.top);
                double d[4] = { 1 - fy, fy, fx, 1 - fx };
                int best = 0;
                for (int k = 1; k < 4; ++k) if (d[k] < d[best]) best = k;
                if (best != g_edge) { g_edge = (Edge)best; Taskbar::Reposition(); InvalidateRect(hwnd, nullptr, FALSE); }
            } else {
                int t = g_edge == TOP ? p.y - m.top : g_edge == LEFT ? p.x - m.left : g_edge == RIGHT ? m.right - p.x : m.bottom - p.y;
                if (Vert()) {
                    int vw = std::clamp((int)(t * 96 / g_dpi), 48, (int)((m.right - m.left) / 2 * 96 / g_dpi));
                    if (vw != g_vwidth) { g_vwidth = vw; Taskbar::Reposition(); InvalidateRect(hwnd, nullptr, FALSE); }
                } else {
                    int rows = std::clamp((t + RowH() / 2) / RowH(), 1, std::max(1, (int)(m.bottom - m.top) / 2 / RowH()));
                    if (rows != g_rows) { g_rows = rows; Taskbar::Reposition(); InvalidateRect(hwnd, nullptr, FALSE); }
                }
            }
            return 0;
        }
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
        g_hotBand = g_hotItem = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_LBUTTONDOWN: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int hit = HitTest(pt);
        if (!g_locked) {
            // a toolbar's grip or title moves it; its far end resizes it
            if (Vert())
                for (size_t bi = 0; bi < g_bands.size(); ++bi) {
                    const Band& b = g_bands[bi];
                    RECT hit{ 0, b.grip.top - S(2), 10000, b.grip.bottom + S(2) };
                    if ((b.grip.bottom > b.grip.top && PtInRect(&hit, pt)) || (b.spec.title && PtInRect(&b.rcTitle, pt))) {
                        g_moveBand = (int)bi;
                        g_floatHint = false;
                        SetCapture(hwnd);
                        return 0;
                    }
                }
            for (size_t bi = 0; bi < g_bands.size() && Vert() == false; ++bi) {
                const Band& b = g_bands[bi];
                RECT hit{ b.grip.left - S(2), 0, b.grip.right + S(2), 10000 };
                bool onGrip = (b.grip.right > b.grip.left && PtInRect(&hit, pt)) || (b.spec.title && PtInRect(&b.rcTitle, pt));
                if (onGrip) {
                    g_moveBand = (int)bi;
                    g_floatHint = false;
                    SetCapture(hwnd);
                    SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                    return 0;
                }
            }
            for (size_t bi = 0; bi < g_bands.size() && !Vert(); ++bi) {
                const RECT& r = g_bands[bi].rc;
                if (g_bands[bi].spec.right) continue;
                if (pt.x >= r.right - S(4) && pt.x < r.right + S(3)) { g_dragBand = (int)bi; SetCapture(hwnd); return 0; }
            }
        }
        {
            int bi = -1, it = -1;
            if (BandAt(pt, bi, it)) {
                StartMenu::Hide();
                if (it >= 0) { g_pressedBand = true; InvalidateRect(hwnd, nullptr, FALSE); return 0; }
                if (it == -2) {
                    // the chevron: the buttons that did not fit
                    std::vector<Menus::Item> m;
                    Band& b = g_bands[bi];
                    for (size_t k = b.shown; k < b.items.size(); ++k) {
                        Menus::Item mi;
                        mi.text = b.items[k].text;
                        mi.iconPath = b.items[k].path;
                        mi.action = b.items[k].action;
                        if (b.items[k].folder) {
                            std::wstring sub = b.items[k].path;
                            mi.action = nullptr;
                            mi.submenu = [sub] { return FolderContents(sub); };
                        }
                        m.push_back(mi);
                    }
                    RECT r = b.rcChevron;
                    MapWindowPoints(hwnd, nullptr, (POINT*)&r, 2);
                    POINT sp = Taskbar::MenuAnchor(POINT{ r.left, r.top });
                    Menus::Show(std::move(m), sp.x, sp.y, g_edge == BOTTOM);
                    return 0;
                }
            }
        }
        if (!g_locked) {
            // an unlocked bar: drag its inner edge to resize it, or an empty spot to move it
            RECT rc;
            GetClientRect(hwnd, &rc);
            bool edge = OnSizeEdge(pt, rc);
            if (edge || hit == HIT_NONE) {
                StartMenu::Hide();
                g_drag = edge ? DRAG_SIZE : DRAG_MOVE;
                SetCapture(hwnd);
                if (!edge) SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                return 0;
            }
        }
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
        int bi = -1, it = -1;
        bool band = BandAt(pt, bi, it);
        ClientToScreen(hwnd, &pt);
        if (band) BandMenu(bi, pt);
        else if (hit >= 0) TaskMenu(hit, pt);
        else BarMenu(pt);
        return 0;
    }

    case WM_XP_TOGGLESTART: StartMenu::Toggle(); return 0;
    case WM_XP_RUN:         StartMenu::Hide(); Platform::ShowRunDialog(hwnd); return 0;
    case WM_XP_SHOWDESKTOP: Taskbar::ShowDesktopToggle(); return 0;
    case WM_XP_MYCOMPUTER:  Platform::LaunchCsidl(CSIDL_DRIVES, hwnd); return 0;
    case WM_XP_EMOJI:       EmojiPicker::Toggle(); return 0;

    case WM_XP_APPBAR:
        if (wp == ABN_POSCHANGED) Taskbar::Reposition();
        return 0;

    case WM_WTSSESSION_CHANGE:
        SessionWatch::OnChange(wp);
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

void ShowFolderMenu(const std::wstring& dir, RECT b)
{
    POINT p = Taskbar::MenuAnchor(POINT{ b.left, b.top });
    switch (g_edge) {
    case TOP: Menus::Show(FolderContents(dir), b.left, p.y, false); break;
    case LEFT: Menus::Show(FolderContents(dir), p.x, b.top, false); break;
    case RIGHT: Menus::Show(FolderContents(dir), p.x - S(200), b.top, false); break;
    default: Menus::Show(FolderContents(dir), b.left, p.y, true); break;
    }
}

void ReloadBands()
{
    LoadBands();
    g_hotBand = g_hotItem = -1;
    if (g_tb) { Layout(); InvalidateRect(g_tb, nullptr, FALSE); }
    SyncFloats();
}

void FloatMenu(FloatWin* f, POINT screen)
{
    std::string folder = f->band.spec.folder;
    std::wstring dir = f->band.dir;
    Menus::Item sep;
    sep.separator = true;
    TrackItems({ MI(L"Show Text", [folder] {
                     Toolbars::Edit(folder, [](Toolbars::Spec& sp) { sp.text = !sp.text; sp.fw = sp.fh = 0; });
                     ReloadBands();
                 }, f->band.spec.text ? 1 : 0),
                 sep, MI(L"Open Folder", [dir] { Platform::Launch(dir, L"", g_tb); }),
                 MI(L"Dock to Taskbar", [folder] { Toolbars::Edit(folder, [](Toolbars::Spec& sp) { sp.floating = false; }); ReloadBands(); }),
                 sep, MI(L"Close Toolbar", [folder] { Toolbars::Toggle(folder); ReloadBands(); }) },
               screen);
}

} // namespace

namespace Taskbar {

HWND Window() { return g_tb; }
int  Height() { return RowH(); }
int  Edge() { return g_edge; }

POINT MenuAnchor(POINT p)
{
    RECT b = BarRect();
    switch (g_edge) {
    case TOP: p.y = b.bottom; break;
    case LEFT: p.x = b.right; break;
    case RIGHT: p.x = b.left; break;
    default: p.y = b.top; break;
    }
    return p;
}

UINT TrackMenu(HMENU m, POINT screen)
{
    RECT bar = BarRect();
    if (g_tb) GetWindowRect(g_tb, &bar);
    TPMPARAMS tp{ sizeof(tp), bar };
    UINT align;
    switch (g_edge) {
    case TOP: align = TPM_TOPALIGN | TPM_VERTICAL; break;
    case LEFT: align = TPM_LEFTALIGN | TPM_HORIZONTAL; break;
    case RIGHT: align = TPM_RIGHTALIGN | TPM_HORIZONTAL; break;
    default: align = TPM_BOTTOMALIGN | TPM_VERTICAL; break;
    }
    POINT p = MenuAnchor(screen);
    return TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | align, p.x, p.y, g_tb, &tp);
}

void PlaceMenu(int mw, int mh, int& x, int& y)
{
    RECT sb = StartButtonScreenRect(), b = BarRect(), m = Platform::PrimaryMonitorRect();
    switch (g_edge) {
    case TOP: x = sb.left; y = b.bottom; break;
    case LEFT: x = b.right; y = sb.top; break;
    case RIGHT: x = b.left - mw; y = sb.top; break;
    default: x = sb.left; y = sb.top - mh; break;
    }
    if (!g_tb) { x = m.left; y = m.bottom - mh; }
    x = std::clamp<int>(x, m.left, std::max<int>(m.left, m.right - mw));
    y = std::clamp<int>(y, m.top, std::max<int>(m.top, m.bottom - mh));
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

    LoadGeometry();
    LoadBands();
    RECT br = BarRect();
    HWND h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, L"xpshell taskbar",
                             WS_POPUP | WS_CLIPCHILDREN,
                             br.left, br.top, br.right - br.left, br.bottom - br.top,
                             nullptr, nullptr, g_hInst, nullptr);
    if (!h) return false;

    // Explorer still running on Windows (launcher mode): reserve space through the AppBar API.
    if (!g_cfg.shellMode && !g_cfg.underWine) AppBarRegister();

    using RegFn = BOOL (WINAPI*)(HWND);
    if (auto f = (RegFn)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "RegisterShellHookWindow"))
        if (f(h)) g_shellHookMsg = RegisterWindowMessageW(L"SHELLHOOK");

    SessionWatch::Start(h);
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
    RECT bar = BarRect();
    int t = Vert() ? bar.right - bar.left : bar.bottom - bar.top;

    if (g_appBar) {
        static const UINT edges[] = { ABE_BOTTOM, ABE_TOP, ABE_LEFT, ABE_RIGHT };
        APPBARDATA abd{ sizeof(abd) };
        abd.hWnd = g_tb;
        abd.uEdge = edges[g_edge];
        abd.rc = mon;
        SHAppBarMessage(ABM_QUERYPOS, &abd);
        switch (g_edge) {
        case TOP: abd.rc.bottom = abd.rc.top + t; break;
        case LEFT: abd.rc.right = abd.rc.left + t; break;
        case RIGHT: abd.rc.left = abd.rc.right - t; break;
        default: abd.rc.top = abd.rc.bottom - t; break;
        }
        SHAppBarMessage(ABM_SETPOS, &abd);
        bar = abd.rc;
    } else {
        RECT work = mon;
        switch (g_edge) {
        case TOP: work.top = bar.bottom; break;
        case LEFT: work.left = bar.right; break;
        case RIGHT: work.right = bar.left; break;
        default: work.bottom = bar.top; break;
        }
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
