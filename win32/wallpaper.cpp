// The Windows/Wine wallpaper: read from and written to Windows' own settings (the desktop
// wallpaper, HKCU\Control Panel\Desktop WallpaperStyle/TileWallpaper, and the desktop colour),
// so xpshell, Explorer and Wine's desktop agree. The Desktop Background dialog is laid out like
// the Desktop tab of XP's Display Properties.
#include "shell.h"
#include "../common/theme.h"
#include <wincodec.h>
#include <commdlg.h>
#include <algorithm>
#include <cmath>

HWND g_modelessDlg = nullptr;   // main.cpp passes its keys through IsDialogMessage

namespace {

std::wstring RegString(HKEY root, const wchar_t* key, const wchar_t* name)
{
    wchar_t buf[512] = {};
    DWORD n = sizeof(buf);
    if (RegGetValueW(root, key, name, RRF_RT_REG_SZ, nullptr, buf, &n) != ERROR_SUCCESS) return L"";
    return buf;
}

void SetRegString(HKEY root, const wchar_t* key, const wchar_t* name, const std::wstring& v)
{
    HKEY k;
    if (RegCreateKeyExW(root, key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
}

// A picture decoded at its own size (premultiplied BGRA), kept for the last path asked for.
struct Picture { std::wstring path; HBITMAP bmp = nullptr; int w = 0, h = 0; };
Picture g_pic;

bool LoadPicture(const std::wstring& path, Picture& pic)
{
    if (pic.bmp && pic.path == path) return true;
    if (pic.bmp) DeleteObject(pic.bmp);
    pic = Picture();
    pic.path = path;
    IWICImagingFactory* f = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, (void**)&f)))
        return false;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    UINT iw = 0, ih = 0;
    if (SUCCEEDED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&iw, &ih)) && iw && ih &&
        SUCCEEDED(f->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                   WICBitmapPaletteTypeCustom))) {
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = (LONG)iw;
        bi.bmiHeader.biHeight = -(LONG)ih;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HBITMAP b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (b && SUCCEEDED(conv->CopyPixels(nullptr, iw * 4, iw * ih * 4, (BYTE*)bits))) {
            pic.bmp = b;
            pic.w = (int)iw;
            pic.h = (int)ih;
        } else if (b) {
            DeleteObject(b);
        }
    }
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (dec) dec->Release();
    f->Release();
    return pic.bmp != nullptr;
}

// xpshell's sky and hill, for a desktop with no wallpaper at all.
void PaintDefault(HDC dc, RECT r)
{
    int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    uint32_t* bits = nullptr;
    HBITMAP b = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0);
    if (!b) return;
    auto mix = [](int a, int c, double t) { return (int)(a + (c - a) * t); };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            double fx = (double)x / w;
            double hill = h * (0.60 + 0.07 * std::sin(fx * 3.1 + 0.4) - 0.05 * std::cos(fx * 7.3));
            int rr, gg, bb;
            if (y < hill) { double t = y / hill; rr = mix(0x1F, 0x9C, t); gg = mix(0x5B, 0xC8, t); bb = mix(0xC6, 0xF2, t); }
            else { double t = (y - hill) / (h - hill + 1); rr = mix(0x5F, 0x2C, t); gg = mix(0xA8, 0x68, t); bb = mix(0x2E, 0x14, t); }
            bits[y * w + x] = (uint32_t)((rr << 16) | (gg << 8) | bb);
        }
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, b);
    BitBlt(dc, r.left, r.top, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteDC(mem);
    DeleteObject(b);
}

} // namespace

namespace Wallpaper {

Spec Current()
{
    Spec s;
    wchar_t path[MAX_PATH] = L"";
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0);
    s.path = path;
    const wchar_t* desk = L"Control Panel\\Desktop";
    int style = _wtoi(RegString(HKEY_CURRENT_USER, desk, L"WallpaperStyle").c_str());
    bool tile = RegString(HKEY_CURRENT_USER, desk, L"TileWallpaper") == L"1";
    s.mode = tile ? Wall::TILE : style == 2 ? Wall::STRETCH : style == 6 ? Wall::FIT : style == 10 ? Wall::FILL
           : style == 22 ? Wall::SPAN : Wall::CENTER;
    s.color = GetSysColor(COLOR_DESKTOP);
    s.none = XpTheme::Setting("Wallpaper") == "none";
    if (s.none) s.path.clear();
    return s;
}

void Apply(const Spec& s)
{
    const wchar_t* desk = L"Control Panel\\Desktop";
    static const wchar_t* styles[] = { L"10", L"6", L"2", L"0", L"0", L"22" };
    SetRegString(HKEY_CURRENT_USER, desk, L"WallpaperStyle", styles[s.mode < Wall::MODE_COUNT ? s.mode : 0]);
    SetRegString(HKEY_CURRENT_USER, desk, L"TileWallpaper", s.mode == Wall::TILE ? L"1" : L"0");
    if (s.color != GetSysColor(COLOR_DESKTOP)) {
        int idx = COLOR_DESKTOP;
        COLORREF c = s.color;
        SetSysColors(1, &idx, &c);
        wchar_t rgb[32];
        swprintf(rgb, 32, L"%d %d %d", GetRValue(c), GetGValue(c), GetBValue(c));
        SetRegString(HKEY_CURRENT_USER, L"Control Panel\\Colors", L"Background", rgb);
    }
    XpTheme::SetSetting("Wallpaper", s.none ? "none" : "");
    std::wstring p = s.none ? L"" : s.path;
    SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, (void*)p.c_str(), SPIF_UPDATEINIFILE | SPIF_SENDWININICHANGE);
    Desktop::ReloadWallpaper();
}

void Render(HDC dc, RECT r, int scrW, int scrH, const Spec& s)
{
    HBRUSH br = CreateSolidBrush(s.color);
    FillRect(dc, &r, br);
    DeleteObject(br);
    if (s.none) return;
    if (s.path.empty() || !LoadPicture(s.path, g_pic)) { PaintDefault(dc, r); return; }
    int w = r.right - r.left;
    double k = scrW > 0 ? (double)w / scrW : 1.0;
    // a single monitor here, so Span is Fill
    Wall::Place p = Wall::Position(s.mode == Wall::SPAN ? Wall::FILL : s.mode, g_pic.w, g_pic.h, scrW, scrH);
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, g_pic.bmp);
    int saved = SaveDC(dc);
    IntersectClipRect(dc, r.left, r.top, r.right, r.bottom);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    auto put = [&](int x, int y, int dw, int dh) {
        // pictures with transparency show the colour behind them
        if (dw == g_pic.w && dh == g_pic.h) AlphaBlend(dc, x, y, dw, dh, mem, 0, 0, g_pic.w, g_pic.h, bf);
        else StretchBlt(dc, x, y, dw, dh, mem, 0, 0, g_pic.w, g_pic.h, SRCCOPY);
    };
    if (p.tile) {
        int tw = std::max(1, (int)std::lround(g_pic.w * k)), th = std::max(1, (int)std::lround(g_pic.h * k));
        for (int y = r.top; y < r.bottom; y += th)
            for (int x = r.left; x < r.right; x += tw) put(x, y, tw, th);
    } else {
        put(r.left + (int)std::lround(p.x * k), r.top + (int)std::lround(p.y * k),
            std::max(1, (int)std::lround(p.w * k)), std::max(1, (int)std::lround(p.h * k)));
    }
    RestoreDC(dc, saved);
    SelectObject(mem, old);
    DeleteDC(mem);
}

} // namespace Wallpaper

// ---- the Desktop Background dialog -----------------------------------------------------------

namespace {

enum { IDC_PREVIEW = 100, IDC_LIST, IDC_BROWSE, IDC_POSITION, IDC_COLOR, IDC_OK = IDOK, IDC_CANCEL = IDCANCEL, IDC_APPLY = 105 };

struct BgDlg {
    HWND hwnd = nullptr, list = nullptr, position = nullptr, apply = nullptr, preview = nullptr;
    std::vector<std::wstring> values;   // per list row: L"" for (None), else a picture
    Wallpaper::Spec spec;
    COLORREF custom[16] = {};
};
BgDlg* g_dlg = nullptr;

std::wstring Pretty(const std::wstring& path)
{
    std::wstring n = path.substr(path.find_last_of(L"\\/") + 1);
    size_t dot = n.rfind(L'.');
    if (dot != std::wstring::npos && dot > 0) n = n.substr(0, dot);
    return n;
}

bool IsPicture(const std::wstring& n)
{
    std::wstring l = n;
    for (auto& c : l) c = towlower(c);
    for (const wchar_t* e : { L".jpg", L".jpeg", L".png", L".bmp", L".gif", L".tif", L".tiff", L".jfif", L".dib" })
        if (l.size() > wcslen(e) && l.compare(l.size() - wcslen(e), wcslen(e), e) == 0) return true;
    return false;
}

void Scan(const std::wstring& dir, int depth, std::vector<std::wstring>& out)
{
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.cFileName[0] == L'.') continue;
        std::wstring p = dir + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth > 0) Scan(p, depth - 1, out); }
        else if (IsPicture(fd.cFileName)) out.push_back(p);
    } while (FindNextFileW(f, &fd));
    FindClose(f);
}

int AddRow(BgDlg* d, const std::wstring& label, const std::wstring& value)
{
    int i = (int)SendMessageW(d->list, LB_ADDSTRING, 0, (LPARAM)label.c_str());
    d->values.insert(d->values.begin() + i, value);
    return i;
}

void SelectValue(BgDlg* d, const std::wstring& v)
{
    int i = -1;
    for (size_t k = 0; k < d->values.size(); ++k)
        if (!lstrcmpiW(d->values[k].c_str(), v.c_str())) { i = (int)k; break; }
    if (i < 0) i = AddRow(d, Pretty(v), v);
    SendMessageW(d->list, LB_SETCURSEL, i, 0);
}

void Changed(BgDlg* d)
{
    int i = (int)SendMessageW(d->list, LB_GETCURSEL, 0, 0);
    std::wstring v = i >= 0 && i < (int)d->values.size() ? d->values[i] : L"";
    d->spec.none = v.empty();
    d->spec.path = v;
    d->spec.mode = (Wall::Mode)std::max(0, (int)SendMessageW(d->position, CB_GETCURSEL, 0, 0));
    EnableWindow(d->position, !d->spec.none);
    EnableWindow(d->apply, TRUE);
    InvalidateRect(d->preview, nullptr, FALSE);
    InvalidateRect(GetDlgItem(d->hwnd, IDC_COLOR), nullptr, FALSE);
}

void DrawPreview(BgDlg* d, DRAWITEMSTRUCT* di)
{
    RECT rc = di->rcItem;
    HDC dc = di->hDC;
    HBRUSH face = GetSysColorBrush(COLOR_BTNFACE);
    FillRect(dc, &rc, face);
    RECT scr = Platform::PrimaryMonitorRect();
    int sw0 = scr.right - scr.left, sh0 = scr.bottom - scr.top;
    double aspect = sh0 > 0 ? (double)sw0 / sh0 : 4.0 / 3.0;
    int H = rc.bottom - rc.top, W = rc.right - rc.left;
    int sh = (int)(H * 0.70), sw = (int)(sh * aspect);
    if (sw > W * 0.86) { sw = (int)(W * 0.86); sh = (int)(sw / aspect); }
    int bz = S(9), x0 = rc.left + (W - sw) / 2, y0 = rc.top + S(6) + bz;
    HBRUSH bezel = CreateSolidBrush(RGB(0xCC, 0xCC, 0xC7)), stand = CreateSolidBrush(RGB(0xB8, 0xB8, 0xB3));
    RECT b{ x0 - bz, y0 - bz, x0 + sw + bz, y0 + sh + bz + S(6) };
    FillRect(dc, &b, bezel);
    FrameRect(dc, &b, GetSysColorBrush(COLOR_BTNSHADOW));
    RECT neck{ rc.left + W / 2 - S(18), b.bottom, rc.left + W / 2 + S(18), b.bottom + S(10) };
    RECT foot{ rc.left + W / 2 - S(40), neck.bottom, rc.left + W / 2 + S(40), neck.bottom + S(6) };
    FillRect(dc, &neck, stand);
    FillRect(dc, &foot, stand);
    DeleteObject(bezel);
    DeleteObject(stand);
    Wallpaper::Render(dc, RECT{ x0, y0, x0 + sw, y0 + sh }, sw0, sh0, d->spec);
}

void Save(BgDlg* d)
{
    Wallpaper::Apply(d->spec);
    EnableWindow(d->apply, FALSE);
}

LRESULT CALLBACK DlgProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    BgDlg* d = g_dlg;
    switch (msg) {
    case WM_COMMAND:
        if (!d) break;
        switch (LOWORD(wp)) {
        case IDC_LIST: if (HIWORD(wp) == LBN_SELCHANGE) Changed(d); return 0;
        case IDC_POSITION: if (HIWORD(wp) == CBN_SELCHANGE) Changed(d); return 0;
        case IDC_BROWSE: {
            wchar_t file[MAX_PATH] = L"";
            OPENFILENAMEW of{};
            of.lStructSize = sizeof(of);
            of.hwndOwner = hwnd;
            of.lpstrFilter = L"Background Files (*.bmp;*.gif;*.jpg;*.jpeg;*.dib;*.png)\0*.bmp;*.gif;*.jpg;*.jpeg;*.dib;*.png\0All Files (*.*)\0*.*\0";
            of.lpstrFile = file;
            of.nMaxFile = MAX_PATH;
            std::wstring pics = Platform::FolderPath(CSIDL_MYPICTURES);
            of.lpstrInitialDir = pics.c_str();
            of.lpstrTitle = L"Browse";
            of.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER;
            if (GetOpenFileNameW(&of)) { SelectValue(d, file); Changed(d); }
            return 0;
        }
        case IDC_COLOR: {
            CHOOSECOLORW cc{};
            cc.lStructSize = sizeof(cc);
            cc.hwndOwner = hwnd;
            cc.rgbResult = d->spec.color;
            cc.lpCustColors = d->custom;
            cc.Flags = CC_RGBINIT | CC_FULLOPEN;
            if (ChooseColorW(&cc)) { d->spec.color = cc.rgbResult; Changed(d); }
            return 0;
        }
        case IDC_APPLY: Save(d); return 0;
        case IDC_OK: if (IsWindowEnabled(d->apply)) Save(d); DestroyWindow(hwnd); return 0;
        case IDC_CANCEL: DestroyWindow(hwnd); return 0;
        }
        break;
    case WM_DRAWITEM: {
        auto* di = (DRAWITEMSTRUCT*)lp;
        if (!d) break;
        if (di->CtlID == IDC_PREVIEW) { DrawPreview(d, di); return TRUE; }
        if (di->CtlID == IDC_COLOR) {
            // a push button with the colour as its face
            UINT st = DFCS_BUTTONPUSH | ((di->itemState & ODS_SELECTED) ? DFCS_PUSHED : 0);
            DrawFrameControl(di->hDC, &di->rcItem, DFC_BUTTON, st);
            RECT sw = di->rcItem;
            InflateRect(&sw, -S(5), -S(5));
            HBRUSH b = CreateSolidBrush(d->spec.color);
            FillRect(di->hDC, &sw, b);
            DeleteObject(b);
            FrameRect(di->hDC, &sw, (HBRUSH)GetStockObject(BLACK_BRUSH));
            if (di->itemState & ODS_FOCUS) { RECT f = di->rcItem; InflateRect(&f, -S(3), -S(3)); DrawFocusRect(di->hDC, &f); }
            return TRUE;
        }
        break;
    }
    case WM_CLOSE: DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
        if (g_modelessDlg == hwnd) g_modelessDlg = nullptr;
        delete g_dlg;
        g_dlg = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

namespace Wallpaper {

void ShowDialog(HWND owner)
{
    if (g_dlg) { SetForegroundWindow(g_dlg->hwnd); return; }
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DlgProc;
        wc.hInstance = g_hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.hIcon = Platform::LoadShellIcon(35, 32);
        wc.lpszClassName = L"XPShell_Background";
        RegisterClassExW(&wc);
        reg = true;
    }
    g_dlg = new BgDlg();
    BgDlg* d = g_dlg;
    d->spec = Current();
    RECT wr{ 0, 0, S(400), S(470) };
    DWORD style = WS_CAPTION | WS_SYSMENU | WS_POPUP | WS_CLIPCHILDREN;
    AdjustWindowRectEx(&wr, style, FALSE, WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT);
    RECT m = Platform::PrimaryMonitorRect();
    int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    d->hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, L"XPShell_Background", L"Desktop Background", style,
                              m.left + (m.right - m.left - ww) / 2, m.top + (m.bottom - m.top - wh) / 2, ww, wh,
                              owner, nullptr, g_hInst, nullptr);
    HWND h = d->hwnd;
    HFONT font = Theme::Ui();
    auto ctl = [&](const wchar_t* cls, const wchar_t* text, DWORD st, int x, int y, int w, int hh, int id) {
        HWND c = CreateWindowExW(!lstrcmpW(cls, L"LISTBOX") ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | st,
                                 S(x), S(y), S(w), S(hh), h, (HMENU)(INT_PTR)id, g_hInst, nullptr);
        SendMessageW(c, WM_SETFONT, (WPARAM)font, FALSE);
        return c;
    };
    d->preview = ctl(L"STATIC", L"", SS_OWNERDRAW, 10, 10, 380, 200, IDC_PREVIEW);
    ctl(L"STATIC", L"&Background:", 0, 10, 220, 200, 16, -1);
    d->list = ctl(L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 10, 238, 270, 180, IDC_LIST);
    ctl(L"BUTTON", L"B&rowse...", WS_TABSTOP | BS_PUSHBUTTON, 290, 238, 100, 26, IDC_BROWSE);
    ctl(L"STATIC", L"&Position:", 0, 290, 276, 100, 16, -1);
    d->position = ctl(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 290, 294, 100, 200, IDC_POSITION);
    ctl(L"STATIC", L"&Color:", 0, 290, 330, 100, 16, -1);
    ctl(L"BUTTON", L"", WS_TABSTOP | BS_OWNERDRAW, 290, 348, 60, 26, IDC_COLOR);
    ctl(L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, 152, 432, 75, 26, IDC_OK);
    ctl(L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON, 233, 432, 75, 26, IDC_CANCEL);
    d->apply = ctl(L"BUTTON", L"&Apply", WS_TABSTOP | BS_PUSHBUTTON, 315, 432, 75, 26, IDC_APPLY);
    for (int i = 0; i < Wall::MODE_COUNT; ++i) {
        const char* l = Wall::Label((Wall::Mode)i);
        std::wstring wl(l, l + strlen(l));
        SendMessageW(d->position, CB_ADDSTRING, 0, (LPARAM)wl.c_str());
    }
    SendMessageW(d->position, CB_SETCURSEL, d->spec.mode, 0);

    // (None), the Windows wallpapers, the user's pictures, and the current one
    std::vector<std::wstring> pics;
    wchar_t win[MAX_PATH];
    GetWindowsDirectoryW(win, MAX_PATH);
    Scan(std::wstring(win) + L"\\Web\\Wallpaper", 2, pics);
    Scan(win, 0, pics);   // XP and Wine keep a few .bmp backgrounds in the Windows folder
    std::wstring mine = Platform::FolderPath(CSIDL_MYPICTURES);
    if (!mine.empty()) Scan(mine, 0, pics);
    AddRow(d, L"(None)", L"");
    for (auto& p : pics) AddRow(d, Pretty(p), p);
    SelectValue(d, d->spec.none ? L"" : d->spec.path);
    EnableWindow(d->position, !d->spec.none);
    EnableWindow(d->apply, FALSE);

    g_modelessDlg = h;
    ShowWindow(h, SW_SHOW);
    SetForegroundWindow(h);
    SetFocus(d->list);
}

} // namespace Wallpaper
