// The emoji picker (Win+. or Win+;) for Windows and Wine, like Windows 10's emoji panel: type to
// search, pick a category, choose a skin tone; the emoji is typed into the window that had the
// focus, with SendInput's Unicode keystrokes. xpshell's keyboard hook takes the Windows key, so
// this panel stands in for the system's one.
//
// Emoji are drawn with Direct2D and DirectWrite's colour fonts (Segoe UI Emoji) when they are
// there, else in plain GDI (monochrome glyphs).
#include "shell.h"
#include "skin.h"
#include "../common/emoji.h"
#include <d2d1.h>
#include <dwrite.h>
#include <algorithm>
#include <map>

namespace {

const int kCols = 8;
HWND g_pick = nullptr;
HWND g_target = nullptr;          // the window to type into
std::wstring g_query;
int g_tab = 1, g_hot = -1, g_sel = 0, g_hotTab = -1, g_hotTone = -1, g_scroll = 0;
std::vector<int> g_shown;

ID2D1Factory* g_d2d = nullptr;
IDWriteFactory* g_dw = nullptr;
ID2D1DCRenderTarget* g_rt = nullptr;
bool g_d2dTried = false;

std::wstring W(const char* s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, 0);
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    return w;
}

std::string U(const std::wstring& w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, 0);
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    return s;
}

int Cell() { return S(40); }
int M() { return S(8); }
int Wd() { return 2 * M() + kCols * Cell() + S(8); }
int Ht() { return S(400); }
RECT SearchR() { return RECT{ M(), M(), Wd() - M(), M() + S(28) }; }
RECT TabR(int i)
{
    int n = (int)Emoji::Tabs().size(), tw = (Wd() - 2 * M()) / n, y = M() + S(34);
    return RECT{ M() + i * tw, y, M() + (i + 1) * tw, y + S(32) };
}
RECT GridR() { int t = M() + S(70); return RECT{ M(), t, M() + kCols * Cell(), Ht() - S(36) }; }
RECT FooterR() { return RECT{ M(), Ht() - S(32), Wd() - M(), Ht() - S(6) }; }
RECT ToneR(int i)
{
    RECT f = FooterR();
    int d = S(20), x = f.right - (6 - i) * (d + S(4)), y = (f.top + f.bottom - d) / 2;
    return RECT{ x, y, x + d, y + d };
}
int Rows() { RECT g = GridR(); return std::max(1, (int)(g.bottom - g.top) / Cell()); }
int TotalRows() { return ((int)g_shown.size() + kCols - 1) / kCols; }
RECT CellR(int i)
{
    RECT g = GridR();
    int row = i / kCols - g_scroll, col = i % kCols;
    return RECT{ g.left + col * Cell(), g.top + row * Cell(), g.left + (col + 1) * Cell(), g.top + (row + 1) * Cell() };
}

void Refill()
{
    g_shown = g_query.empty() ? Emoji::InGroup(Emoji::Tabs()[g_tab].group) : Emoji::Search(U(g_query));
    g_sel = 0;
    g_scroll = 0;
    g_hot = -1;
}

void EnsureVisible()
{
    int row = g_sel / kCols;
    if (row < g_scroll) g_scroll = row;
    if (row >= g_scroll + Rows()) g_scroll = row - Rows() + 1;
}

// ---- drawing emoji ------------------------------------------------------------------------

bool InitD2D()
{
    if (g_d2dTried) return g_rt != nullptr;
    g_d2dTried = true;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, (void**)&g_d2d))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&g_dw))) return false;
    D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
    return SUCCEEDED(g_d2d->CreateDCRenderTarget(&p, &g_rt));
}

struct Glyph { RECT r; std::wstring text; int px; };

// Draws the queued emoji over the DC in one Direct2D pass (or with GDI).
void DrawGlyphs(HDC dc, const RECT& bounds, const std::vector<Glyph>& glyphs)
{
    if (InitD2D() && SUCCEEDED(g_rt->BindDC(dc, &bounds))) {
        g_rt->BeginDraw();
        ID2D1SolidColorBrush* br = nullptr;
        g_rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0), &br);
        std::map<int, IDWriteTextFormat*> formats;
        for (auto& g : glyphs) {
            IDWriteTextFormat*& f = formats[g.px];
            if (!f) {
                g_dw->CreateTextFormat(L"Segoe UI Emoji", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                       DWRITE_FONT_STRETCH_NORMAL, (float)g.px, L"en-us", &f);
                if (f) {
                    f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                }
            }
            if (!f || !br) continue;
            D2D1_RECT_F rf = D2D1::RectF((float)(g.r.left - bounds.left), (float)(g.r.top - bounds.top),
                                         (float)(g.r.right - bounds.left), (float)(g.r.bottom - bounds.top));
            g_rt->DrawText(g.text.c_str(), (UINT32)g.text.size(), f, rf, br, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        }
        for (auto& kv : formats) if (kv.second) kv.second->Release();
        if (br) br->Release();
        if (SUCCEEDED(g_rt->EndDraw())) return;
    }
    // GDI: monochrome glyphs
    for (auto& g : glyphs) {
        HFONT f = CreateFontW(-g.px, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI Emoji");
        HGDIOBJ of = SelectObject(dc, f);
        SetTextColor(dc, RGB(0, 0, 0));
        RECT r = g.r;
        DrawTextW(dc, g.text.c_str(), (int)g.text.size(), &r, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
        SelectObject(dc, of);
        DeleteObject(f);
    }
}

void Circle(HDC dc, RECT r, COLORREF fill, COLORREF border, int width)
{
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, width, border);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    Ellipse(dc, r.left, r.top, r.right, r.bottom);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
}

void Paint(HDC wdc)
{
    int w = Wd(), h = Ht();
    HDC dc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, w, h);
    HGDIOBJ ob = SelectObject(dc, bmp);
    SetBkMode(dc, TRANSPARENT);
    RECT all{ 0, 0, w, h };
    bool themed = Skin::Gtk();
    if (themed) Skin::MenuBackground(dc, all);
    else { Theme::Fill(dc, all, RGB(255, 255, 255)); HBRUSH b = CreateSolidBrush(RGB(0xAC, 0xA8, 0x99)); FrameRect(dc, &all, b); DeleteObject(b); }
    COLORREF fg = themed ? Skin::MenuText(false, false) : RGB(0, 0, 0);

    // search box
    RECT sr = SearchR();
    Theme::Fill(dc, sr, RGB(255, 255, 255));
    HBRUSH bb = CreateSolidBrush(RGB(0x7F, 0x9D, 0xB9));
    FrameRect(dc, &sr, bb);
    DeleteObject(bb);
    RECT tr{ sr.left + S(8), sr.top, sr.right - S(8), sr.bottom };
    HGDIOBJ of = SelectObject(dc, Theme::Ui());
    if (g_query.empty()) {
        SetTextColor(dc, RGB(0x80, 0x80, 0x80));
        DrawTextW(dc, L"Type to search for an emoji", -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    } else {
        SetTextColor(dc, RGB(0, 0, 0));
        DrawTextW(dc, g_query.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        SIZE sz{};
        GetTextExtentPoint32W(dc, g_query.c_str(), (int)g_query.size(), &sz);
        Theme::VLine(dc, tr.left + sz.cx + 1, tr.top + S(6), tr.bottom - S(6), RGB(0, 0, 0));
    }

    std::vector<Glyph> glyphs;
    for (int i = 0; i < (int)Emoji::Tabs().size(); ++i) {
        RECT r = TabR(i);
        bool on = g_query.empty() && i == g_tab;
        RECT hr{ r.left + 1, r.top, r.right - 1, r.bottom };
        if (i == g_hotTab || on) {
            if (themed) Skin::MenuItem(dc, hr, true);
            else Theme::Fill(dc, hr, on ? RGB(0xC1, 0xD2, 0xEE) : RGB(0xE8, 0xEE, 0xF8));
        }
        if (on) Theme::Fill(dc, RECT{ r.left + S(4), r.bottom - S(3), r.right - S(4), r.bottom }, RGB(0x31, 0x6A, 0xC5));
        glyphs.push_back({ r, W(Emoji::Tabs()[i].symbol), S(18) });
    }

    RECT g = GridR();
    int tone = Emoji::Tone();
    for (int i = g_scroll * kCols; i < (int)g_shown.size() && i < (g_scroll + Rows()) * kCols; ++i) {
        RECT r = CellR(i);
        if (i == g_hot || i == g_sel) {
            RECT hr{ r.left + 1, r.top + 1, r.right - 1, r.bottom - 1 };
            if (themed) Skin::MenuItem(dc, hr, true);
            else Theme::RoundFill(dc, hr, S(3), i == g_sel ? RGB(0xC1, 0xD2, 0xEE) : RGB(0xE8, 0xEE, 0xF8), RGB(0x31, 0x6A, 0xC5));
        }
        glyphs.push_back({ r, W(Emoji::Text(g_shown[i], tone)), S(24) });
    }
    if (g_shown.empty()) {
        SetTextColor(dc, RGB(0x80, 0x80, 0x80));
        const wchar_t* msg = g_query.empty() ? L"Emoji you use will show up here." : L"No emoji found";
        DrawTextW(dc, msg, -1, &g, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
    }
    if (TotalRows() > Rows()) {
        int gh = g.bottom - g.top, th = std::max<int>(S(20), gh * Rows() / TotalRows());
        int ty = g.top + (gh - th) * g_scroll / std::max(1, TotalRows() - Rows());
        Theme::RoundFill(dc, RECT{ g.right + S(2), ty, g.right + S(6), ty + th }, S(2), RGB(0xA0, 0xA0, 0xA0), RGB(0xA0, 0xA0, 0xA0));
    }

    RECT f = FooterR();
    int cur = g_hot >= 0 ? g_hot : g_sel;
    if (cur >= 0 && cur < (int)g_shown.size()) {
        SetTextColor(dc, fg);
        RECT nr{ f.left, f.top, ToneR(0).left - S(6), f.bottom };
        DrawTextW(dc, W(Emoji::Name(g_shown[cur])).c_str(), -1, &nr, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    static const COLORREF tones[6] = { RGB(0xFF, 0xCC, 0x22), RGB(0xF7, 0xDE, 0xCE), RGB(0xF3, 0xD2, 0xA2),
                                       RGB(0xD5, 0xAB, 0x88), RGB(0xAF, 0x7E, 0x57), RGB(0x7C, 0x53, 0x3E) };
    for (int i = 0; i < 6; ++i) {
        RECT r = ToneR(i);
        if (i == tone || i == g_hotTone) {
            RECT o{ r.left - S(3), r.top - S(3), r.right + S(3), r.bottom + S(3) };
            Circle(dc, o, RGB(255, 255, 255), RGB(0x31, 0x6A, 0xC5), i == tone ? 2 : 1);
        }
        Circle(dc, r, tones[i], RGB(0x80, 0x80, 0x80), 1);
    }
    SelectObject(dc, of);
    DrawGlyphs(dc, all, glyphs);
    BitBlt(wdc, 0, 0, w, h, dc, 0, 0, SRCCOPY);
    SelectObject(dc, ob);
    DeleteObject(bmp);
    DeleteDC(dc);
}

// ---- picking ----------------------------------------------------------------------------

void TypeText(const std::string& text)
{
    std::wstring w = W(text.c_str());
    std::vector<INPUT> in;
    for (wchar_t c : w) {
        INPUT d{};
        d.type = INPUT_KEYBOARD;
        d.ki.wScan = c;
        d.ki.dwFlags = KEYEVENTF_UNICODE;
        in.push_back(d);
        d.ki.dwFlags |= KEYEVENTF_KEYUP;
        in.push_back(d);
    }
    if (!in.empty()) SendInput((UINT)in.size(), in.data(), sizeof(INPUT));
}

void Close()
{
    if (!g_pick) return;
    HWND h = g_pick;
    g_pick = nullptr;
    DestroyWindow(h);
}

void Pick(int i)
{
    if (i < 0 || i >= (int)g_shown.size()) return;
    int e = g_shown[i];
    std::string text = Emoji::Text(e, Emoji::Toned(e) ? Emoji::Tone() : 0);
    Emoji::Used(e);
    Close();
    if (g_target && IsWindow(g_target)) {
        SetForegroundWindow(g_target);
        Sleep(60);   // let the focus land before the keys
    }
    TypeText(text);
}

LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        Paint(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && g_pick == hwnd) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        return 0;
    case WM_CLOSE: Close(); return 0;
    case WM_MOUSEMOVE: {
        POINT p{ (short)LOWORD(lp), (short)HIWORD(lp) };
        int h0 = g_hot, t0 = g_hotTab, o0 = g_hotTone;
        g_hot = g_hotTab = g_hotTone = -1;
        RECT g = GridR();
        if (PtInRect(&g, p)) {
            int i = (g_scroll + (p.y - g.top) / Cell()) * kCols + (p.x - g.left) / Cell();
            if (i < (int)g_shown.size()) g_hot = i;
        }
        for (int i = 0; i < (int)Emoji::Tabs().size(); ++i) { RECT r = TabR(i); if (PtInRect(&r, p)) g_hotTab = i; }
        for (int i = 0; i < 6; ++i) { RECT r = ToneR(i); if (PtInRect(&r, p)) g_hotTone = i; }
        if (h0 != g_hot || t0 != g_hotTab || o0 != g_hotTone) InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONDOWN:
        if (g_hot >= 0) { Pick(g_hot); return 0; }
        if (g_hotTab >= 0) { g_tab = g_hotTab; g_query.clear(); Refill(); }
        if (g_hotTone >= 0) Emoji::SetTone(g_hotTone);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_MOUSEWHEEL: {
        int d = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1;
        g_scroll = std::clamp(g_scroll + d, 0, std::max(0, TotalRows() - Rows()));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN: {
        int count = (int)g_shown.size();
        switch (wp) {
        case VK_ESCAPE: Close(); if (g_target && IsWindow(g_target)) SetForegroundWindow(g_target); return 0;
        case VK_RETURN: Pick(g_sel); return 0;
        case VK_LEFT: if (g_sel > 0) --g_sel; break;
        case VK_RIGHT: if (g_sel + 1 < count) ++g_sel; break;
        case VK_UP: if (g_sel >= kCols) g_sel -= kCols; break;
        case VK_DOWN: if (g_sel + kCols < count) g_sel += kCols; else if (count) g_sel = count - 1; break;
        case VK_TAB: {
            int nt = (int)Emoji::Tabs().size();
            g_tab = (g_tab + ((GetKeyState(VK_SHIFT) & 0x8000) ? nt - 1 : 1)) % nt;
            g_query.clear();
            Refill();
            break;
        }
        case VK_BACK: if (!g_query.empty()) { g_query.pop_back(); Refill(); } break;
        default: return 0;
        }
        EnsureVisible();
        g_hot = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_CHAR:
        if (wp >= 0x20 && wp != 0x7F) {
            g_query += (wchar_t)wp;
            Refill();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

namespace EmojiPicker {

void Toggle()
{
    if (g_pick) { Close(); return; }
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = Proc;
        wc.hInstance = g_hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.style = CS_DROPSHADOW;
        wc.lpszClassName = L"XPShell_Emoji";
        RegisterClassExW(&wc);
        reg = true;
    }
    g_target = GetForegroundWindow();
    g_query.clear();
    g_tab = Emoji::InGroup(Emoji::RECENT).empty() ? 1 : 0;
    Refill();
    // under the text caret when the program has one, else by the pointer
    POINT at;
    GetCursorPos(&at);
    GUITHREADINFO gti{};
    gti.cbSize = sizeof(gti);
    if (g_target && GetGUIThreadInfo(GetWindowThreadProcessId(g_target, nullptr), &gti) && gti.hwndCaret) {
        POINT c{ gti.rcCaret.left, gti.rcCaret.bottom };
        ClientToScreen(gti.hwndCaret, &c);
        at = c;
    }
    RECT m = Platform::PrimaryMonitorRect();
    int w = Wd(), h = Ht();
    int x = std::clamp<int>(at.x - w / 2, m.left, m.right - w), y = at.y + S(16);
    if (y + h > m.bottom) y = std::max<int>(m.top, at.y - h - S(32));
    g_pick = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"XPShell_Emoji", L"Emoji", WS_POPUP,
                             x, y, w, h, nullptr, nullptr, g_hInst, nullptr);
    ShowWindow(g_pick, SW_SHOW);
    SetForegroundWindow(g_pick);
    SetFocus(g_pick);
}

} // namespace EmojiPicker
