#include "shell.h"

namespace {
    HFONT g_ui, g_uiBold, g_start, g_header;

    HFONT MakeFont(int px, int weight, bool italic, const wchar_t* face)
    {
        return CreateFontW(-S(px), 0, 0, 0, weight, italic, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, face);
    }

    TRIVERTEX Vtx(int x, int y, COLORREF c)
    {
        TRIVERTEX v;
        v.x = x; v.y = y;
        v.Red = (COLOR16)(GetRValue(c) << 8);
        v.Green = (COLOR16)(GetGValue(c) << 8);
        v.Blue = (COLOR16)(GetBValue(c) << 8);
        v.Alpha = 0;
        return v;
    }
}

namespace Theme {

void Init()
{
    // Tahoma ships with Windows and with Wine, so text metrics match on both.
    g_ui     = MakeFont(11, FW_NORMAL, false, L"Tahoma");
    g_uiBold = MakeFont(11, FW_BOLD, false, L"Tahoma");
    g_start  = MakeFont(18, FW_BOLD, true, L"Tahoma");
    g_header = MakeFont(14, FW_BOLD, false, L"Tahoma");
}

HFONT Ui()     { return g_ui; }
HFONT UiBold() { return g_uiBold; }
HFONT Start()  { return g_start; }
HFONT Header() { return g_header; }

void Gradient(HDC dc, const RECT& rc, COLORREF top, COLORREF bottom)
{
    if (rc.right <= rc.left || rc.bottom <= rc.top) return;
    TRIVERTEX v[2] = { Vtx(rc.left, rc.top, top), Vtx(rc.right, rc.bottom, bottom) };
    GRADIENT_RECT g{ 0, 1 };
    GradientFill(dc, v, 2, &g, 1, GRADIENT_FILL_RECT_V);
}

void Gradient3(HDC dc, const RECT& rc, COLORREF top, COLORREF mid, COLORREF bottom, int midPercent)
{
    RECT a = rc, b = rc;
    a.bottom = b.top = rc.top + (rc.bottom - rc.top) * midPercent / 100;
    Gradient(dc, a, top, mid);
    Gradient(dc, b, mid, bottom);
}

void Fill(HDC dc, const RECT& rc, COLORREF c)
{
    COLORREF old = SetBkColor(dc, c);
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &rc, nullptr, 0, nullptr);
    SetBkColor(dc, old);
}

void RoundFill(HDC dc, const RECT& rc, int radius, COLORREF fill, COLORREF border)
{
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, radius * 2, radius * 2);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(br); DeleteObject(pen);
}

void HLine(HDC dc, int x1, int x2, int y, COLORREF c) { RECT r{ x1, y, x2, y + 1 }; Fill(dc, r, c); }
void VLine(HDC dc, int x, int y1, int y2, COLORREF c) { RECT r{ x, y1, x + 1, y2 }; Fill(dc, r, c); }

void ShadowText(HDC dc, const std::wstring& s, RECT rc, UINT fmt, COLORREF fg, COLORREF shadow)
{
    int mode = SetBkMode(dc, TRANSPARENT);
    RECT sh = rc;
    OffsetRect(&sh, 1, 1);
    SetTextColor(dc, shadow);
    DrawTextW(dc, s.c_str(), (int)s.size(), &sh, fmt);
    SetTextColor(dc, fg);
    DrawTextW(dc, s.c_str(), (int)s.size(), &rc, fmt);
    SetBkMode(dc, mode);
}

static void Tile(HDC dc, const RECT& rc, COLORREF top, COLORREF bottom, COLORREF border)
{
    HRGN rgn = CreateRoundRectRgn(rc.left, rc.top, rc.right + 1, rc.bottom + 1, S(6), S(6));
    SelectClipRgn(dc, rgn);
    Gradient(dc, rc, top, bottom);
    SelectClipRgn(dc, nullptr);
    HBRUSH br = CreateSolidBrush(border);
    FrameRgn(dc, rgn, br, 1, 1);
    DeleteObject(br);
    DeleteObject(rgn);
}

void DrawPowerIcon(HDC dc, const RECT& rc)
{
    Tile(dc, rc, RGB(0xF0, 0x7A, 0x58), RGB(0xC3, 0x2B, 0x10), RGB(0x8E, 0x1E, 0x08));
    int cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2 + S(1);
    int r = (rc.right - rc.left) * 3 / 10;
    HPEN pen = CreatePen(PS_SOLID, std::max(2, S(2)), RGB(255, 255, 255));
    HGDIOBJ op = SelectObject(dc, pen);
    // Open ring with a gap at the top, plus the vertical bar.
    Arc(dc, cx - r, cy - r, cx + r, cy + r, cx + r / 2, cy - r, cx - r / 2, cy - r);
    MoveToEx(dc, cx, cy - r - S(2), nullptr);
    LineTo(dc, cx, cy);
    SelectObject(dc, op);
    DeleteObject(pen);
}

void DrawLogOffIcon(HDC dc, const RECT& rc)
{
    Tile(dc, rc, RGB(0xFB, 0xD3, 0x5C), RGB(0xE0, 0x8A, 0x10), RGB(0xA0, 0x5A, 0x00));
    int cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
    int w = (rc.right - rc.left) / 4;
    HPEN pen = CreatePen(PS_SOLID, std::max(2, S(2)), RGB(255, 255, 255));
    HGDIOBJ op = SelectObject(dc, pen);
    // Arrow pointing right, leaving a door frame.
    MoveToEx(dc, cx - w, cy, nullptr); LineTo(dc, cx + w, cy);
    MoveToEx(dc, cx + w / 3, cy - w * 2 / 3, nullptr); LineTo(dc, cx + w, cy);
    LineTo(dc, cx + w / 3, cy + w * 2 / 3);
    MoveToEx(dc, cx - w / 2, cy - w - S(2), nullptr); LineTo(dc, cx - w - S(3), cy - w - S(2));
    LineTo(dc, cx - w - S(3), cy + w + S(2)); LineTo(dc, cx - w / 2, cy + w + S(2));
    SelectObject(dc, op);
    DeleteObject(pen);
}

void DrawRestartIcon(HDC dc, const RECT& rc)
{
    Tile(dc, rc, RGB(0x7F, 0xD3, 0x6A), RGB(0x2E, 0x8B, 0x2E), RGB(0x1E, 0x5E, 0x1E));
    int cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
    int r = (rc.right - rc.left) * 26 / 100;
    HPEN pen = CreatePen(PS_SOLID, std::max(2, S(2)), RGB(255, 255, 255));
    HGDIOBJ op = SelectObject(dc, pen);
    Arc(dc, cx - r, cy - r, cx + r, cy + r, cx, cy - r, cx + r * 3 / 4, cy - r * 2 / 3);
    int a = (rc.right - rc.left) / 8;
    MoveToEx(dc, cx - S(1), cy - r - a, nullptr); LineTo(dc, cx + a, cy - r); LineTo(dc, cx - S(1), cy - r + a);
    SelectObject(dc, op);
    DeleteObject(pen);
}

void DrawStandByIcon(HDC dc, const RECT& rc)
{
    Tile(dc, rc, RGB(0xFF, 0xE2, 0x7A), RGB(0xE0, 0xB0, 0x10), RGB(0xA0, 0x78, 0x00));
    int cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
    int r = (rc.right - rc.left) * 24 / 100;
    HGDIOBJ op = SelectObject(dc, GetStockObject(NULL_PEN));
    HBRUSH w = CreateSolidBrush(RGB(255, 255, 255)), y = CreateSolidBrush(RGB(0xE0, 0xB0, 0x10));
    HGDIOBJ ob = SelectObject(dc, w);
    Ellipse(dc, cx - r, cy - r, cx + r, cy + r);
    SelectObject(dc, y);
    int ox = r * 55 / 100, oy = -r * 35 / 100;
    Ellipse(dc, cx + ox - r, cy + oy - r, cx + ox + r, cy + oy + r);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(w); DeleteObject(y);
}

} // namespace Theme
