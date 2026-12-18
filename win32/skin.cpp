#include "skin.h"
#include "../common/msskin.h"
#include <map>
#include <tuple>

namespace {

XpTheme::Theme g_theme;
bool g_gtk = false;
bool g_mss = false;

COLORREF R(RGBA c) { return RGB(c.r, c.g, c.b); }

// ---- the palette, resolved once per theme ----------------------------------------

struct Pal {
    COLORREF face, text, hi, shadow, dark, light, base, baseText, sel, selText;
    COLORREF panelBg, panelFg, menuBg, menuFg, disabled;
} P;

void Resolve()
{
    const auto& t = g_theme;
    P.face = R(t.Face());
    P.text = R(t.Text());
    P.hi = R(t.Hilight());
    P.shadow = R(t.Shadow());
    P.dark = R(t.Dark());
    P.light = R(mix(t.Face(), t.Hilight(), 0.5));
    P.base = R(t.pal.base);
    P.baseText = R(t.pal.text);
    P.sel = R(t.pal.sel);
    P.selText = R(t.pal.selfg);
    P.panelBg = R(t.PanelBg());
    P.panelFg = R(t.PanelFg());
    P.menuBg = R(t.MenuBg());
    P.menuFg = R(t.MenuFg());
    P.disabled = R(mix(t.MenuFg(), t.MenuBg(), 0.5));
}

void Fill(HDC dc, const RECT& r, COLORREF c) { Theme::Fill(dc, r, c); }

// Classic 3D edge (two pixels), as Windows 95-2000 and GTK "outset"/"inset" draw it.
void Bevel(HDC dc, RECT r, bool raised)
{
    COLORREF tl1 = raised ? P.hi : P.shadow, br1 = raised ? P.dark : P.hi;
    COLORREF tl2 = raised ? P.light : P.dark, br2 = raised ? P.shadow : P.light;
    for (int k = 0; k < 2; ++k) {
        COLORREF tl = k ? tl2 : tl1, br = k ? br2 : br1;
        Theme::HLine(dc, r.left, r.right - 1, r.top, tl);
        Theme::VLine(dc, r.left, r.top, r.bottom - 1, tl);
        Theme::HLine(dc, r.left, r.right, r.bottom - 1, br);
        Theme::VLine(dc, r.right - 1, r.top, r.bottom, br);
        InflateRect(&r, -1, -1);
    }
}

void ThinBorder(HDC dc, const RECT& r, COLORREF c)
{
    HBRUSH b = CreateSolidBrush(c);
    FrameRect(dc, &r, b);
    DeleteObject(b);
}

// Button face in the theme's style; returns the content box.
RECT ButtonFace(HDC dc, RECT r, int state, COLORREF face)
{
    bool down = state & (Skin::Pressed | Skin::Checked);
    if (g_theme.bevel) {
        if ((state & Skin::Checked) && !(state & Skin::Pressed)) {
            // Windows 9x shows a pressed toggle with a dithered face.
            Fill(dc, r, face);
            for (int y = r.top + 2; y < r.bottom - 2; ++y)
                for (int x = r.left + 2 + ((y - r.top) & 1); x < r.right - 2; x += 2) SetPixelV(dc, x, y, P.hi);
        } else {
            Fill(dc, r, face);
        }
        Bevel(dc, r, !down);
        InflateRect(&r, -3, -3);
        if (down) OffsetRect(&r, 1, 1);
    } else {
        COLORREF f = down ? RGB(GetRValue(face) * 88 / 100, GetGValue(face) * 88 / 100, GetBValue(face) * 88 / 100)
                          : (state & Skin::Hover) ? R(shade(g_theme.Face(), 1.06)) : face;
        Theme::RoundFill(dc, r, S(3), f, P.shadow);
        InflateRect(&r, -S(3), -S(2));
    }
    return r;
}

void Text(HDC dc, const std::wstring& s, RECT r, COLORREF c, UINT fmt, bool bold = false)
{
    HGDIOBJ of = SelectObject(dc, bold ? Theme::UiBold() : Theme::Ui());
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, fmt | DT_NOPREFIX);
    SelectObject(dc, of);
}

// ---- title strips from the window-border engine ------------------------------------

struct Strip { HBITMAP bmp = nullptr; int w = 0, h = 0; };
std::map<std::tuple<int, bool, std::wstring>, Strip> g_strips;

const Strip* GetStrip(int w, bool active, const std::wstring& title)
{
    auto key = std::make_tuple(w, active, title);
    auto it = g_strips.find(key);
    if (it != g_strips.end()) return it->second.bmp ? &it->second : nullptr;
    Strip s;
    Image im;
    int caption = GetSystemMetrics(SM_CYCAPTION);
    if (XpTheme::TitleStrip(g_theme, w, g_dpi, caption, active, title, im)) {
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = im.w;
        bi.bmiHeader.biHeight = -im.h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        s.bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (s.bmp) {
            memcpy(bits, im.px.data(), im.px.size() * 4);   // premultiplied BGRA either way
            s.w = im.w;
            s.h = im.h;
        }
    }
    g_strips[key] = s;
    return s.bmp ? &g_strips[key] : nullptr;
}

bool DrawStrip(HDC dc, int x, int y, int w, bool active, const std::wstring& title)
{
    const Strip* s = GetStrip(w, active, title);
    if (!s) return false;
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, s->bmp);
    BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    AlphaBlend(dc, x, y, s->w, s->h, mem, 0, 0, s->w, s->h, bf);
    SelectObject(mem, old);
    DeleteDC(mem);
    return true;
}

void FlushStrips()
{
    for (auto& kv : g_strips) if (kv.second.bmp) DeleteObject(kv.second.bmp);
    g_strips.clear();
}


// ---- Windows visual styles: parts painted by MsSkin straight into a DIB ------------------

IRect IR(const RECT& r) { return IRect{ r.left, r.top, r.right, r.bottom }; }
RECT RR(const IRect& r) { return RECT{ r.l, r.t, r.r, r.b }; }

template <class F> void Paint(HDC dc, const RECT& r, F f)
{
    int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp) return;
    memset(bits, 0, (size_t)w * h * 4);
    Surface s;
    s.px = (uint32_t*)bits;   // premultiplied BGRA, the layout fx uses
    s.stride = w;
    s.ox = r.left;
    s.oy = r.top;
    s.clip = IR(r);
    f(s, IR(r));
    GdiFlush();
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, bmp);
    BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    AlphaBlend(dc, r.left, r.top, w, h, mem, 0, 0, w, h, bf);
    SelectObject(mem, old);
    DeleteDC(mem);
    DeleteObject(bmp);
}

std::map<std::tuple<std::string, int, bool, bool>, HFONT> g_fonts;

HFONT MFont(const Mss::Font& f, bool bold)
{
    int px = -MulDiv((int)std::lround(f.pt * 10), g_dpi, 720);
    auto key = std::make_tuple(f.family, px, f.bold || bold, f.italic);
    auto it = g_fonts.find(key);
    if (it != g_fonts.end()) return it->second;
    std::wstring fam(f.family.begin(), f.family.end());
    HFONT h = CreateFontW(px, 0, 0, 0, f.bold || bold ? FW_BOLD : FW_NORMAL, f.italic, 0, 0, DEFAULT_CHARSET,
                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, fam.c_str());
    g_fonts[key] = h;
    return h;
}

void FlushFonts()
{
    for (auto& kv : g_fonts) DeleteObject(kv.second);
    g_fonts.clear();
}

// GDI text has no alpha: a translucent shadow becomes its colour over the glass it sits on.
COLORREF Solid(RGBA c) { return c.a >= 250 ? R(c) : R(mix(RGBA{ 40, 44, 56, 255 }, c, c.a / 255.0)); }

void MText(HDC dc, const MsSkin::Text& t, const std::wstring& s, RECT r, UINT fmt, bool bold = false)
{
    if (s.empty() || r.right <= r.left) return;
    HGDIOBJ of = SelectObject(dc, MFont(t.font, bold));
    SetBkMode(dc, TRANSPARENT);
    fmt |= DT_NOPREFIX;
    if (t.shadow) {
        RECT sr = r;
        OffsetRect(&sr, t.dx, t.dy);
        SetTextColor(dc, Solid(t.shadowColor));
        DrawTextW(dc, s.c_str(), (int)s.size(), &sr, fmt);
    }
    SetTextColor(dc, R(t.color));
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, fmt);
    SelectObject(dc, of);
}

constexpr UINT kLine = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS;

int StartLabelWidth()
{
    MsSkin::Text t = MsSkin::StartText();
    std::string l = MsSkin::StartLabel();
    std::wstring wl(l.begin(), l.end());
    HDC dc = GetDC(nullptr);
    HGDIOBJ of = SelectObject(dc, MFont(t.font, false));
    SIZE sz{};
    GetTextExtentPoint32W(dc, wl.c_str(), (int)wl.size(), &sz);
    SelectObject(dc, of);
    ReleaseDC(nullptr, dc);
    return sz.cx;
}

} // namespace

namespace Skin {

COLORREF Ref(RGBA c) { return R(c); }
bool Gtk() { return g_gtk; }
bool Msstyles() { return g_mss; }
int BarHeight() { return g_mss ? MsSkin::BarHeight() : 0; }
bool TaskMetrics(int& top, int& bottom, int& gap, int& maxW, int& minW) { return g_mss && MsSkin::TaskMetrics(top, bottom, gap, maxW, minW); }
bool FloatingStart(int& w, int& h) { return g_mss && MsSkin::FloatingStart(w, h); }
void PaintFloatingStart(void* bits, int w, int h, int state)
{
    Surface s;
    s.px = (uint32_t*)bits;
    s.stride = w;
    s.ox = 0;
    s.oy = 0;
    s.clip = IRect{ 0, 0, w, h };
    MsSkin::PaintFloatingStart(s, IRect{ 0, 0, w, h }, state);
}
int StartButtonWidth(int barH)
{
    if (!g_mss) return 0;
    int w = MsSkin::StartWidth(barH);
    return w >= 0 ? w : MsSkin::StartChrome() + StartLabelWidth();
}
const XpTheme::Theme& Theme() { return g_theme; }

bool Load(const std::string& spec, std::string& err)
{
    XpTheme::Theme t;
    if (!XpTheme::Load(spec, t, err)) return false;
    FlushStrips();
    FlushFonts();
    g_theme = std::move(t);
    g_gtk = !g_theme.Luna();
    g_mss = (bool)g_theme.mss || g_theme.retro;
    MsSkin::Set(g_theme.mss, g_dpi / 96.0);
    MsSkin::SetRetro(g_theme.retro);
    if (g_gtk) Resolve();
    return true;
}

// ---- taskbar ------------------------------------------------------------------------

void Bar(HDC dc, const RECT& r)
{
    if (g_mss) { Paint(dc, r, [](const Surface& s, IRect b) { MsSkin::Bar(s, b); }); return; }
    Fill(dc, r, P.panelBg);
    // Classic taskbars have a raised top edge; flat ones a hairline.
    Theme::HLine(dc, r.left, r.right, r.top, g_theme.bevel ? P.light : P.shadow);
    if (g_theme.bevel) Theme::HLine(dc, r.left, r.right, r.top + 1, P.hi);
}

void StartButton(HDC dc, const RECT& r0, int state)
{
    if (g_mss) {
        IRect tr;
        int lw = StartLabelWidth();
        Paint(dc, r0, [&](const Surface& s, IRect b) { tr = MsSkin::StartButton(s, b, state, lw); });
        std::string l = MsSkin::StartLabel();
        if (!tr.empty() && !l.empty()) MText(dc, MsSkin::StartText(), std::wstring(l.begin(), l.end()), RR(tr), DT_SINGLELINE | DT_VCENTER);
        return;
    }
    RECT r = r0;
    InflateRect(&r, -S(2), -S(3));
    RECT c = ButtonFace(dc, r, state & Checked ? Pressed : state, P.face);
    Text(dc, L"Start", c, P.text, DT_SINGLELINE | DT_VCENTER | DT_CENTER, true);
}

void TaskButton(HDC dc, const RECT& r, int state, bool attention, HICON icon, const std::wstring& title)
{
    if (g_mss) {
        IRect c;
        Paint(dc, r, [&](const Surface& s, IRect b) { c = MsSkin::TaskButton(s, b, state, attention); });
        int is = std::min(S(16), (int)(r.bottom - r.top) - S(4));
        if (icon) DrawIconEx(dc, c.l + S(2), c.t + (c.h() - is) / 2, icon, is, is, 0, nullptr, DI_NORMAL);
        RECT tr = RR(c);
        tr.left += S(2) + is + S(5);
        MText(dc, MsSkin::TaskText(state), title, tr, kLine);
        return;
    }
    COLORREF face = attention && !(state & Checked) ? P.sel : P.face;
    RECT c = ButtonFace(dc, r, state, face);
    int is = S(16);
    if (icon) DrawIconEx(dc, c.left + S(2), (c.top + c.bottom - is) / 2, icon, is, is, 0, nullptr, DI_NORMAL);
    RECT tr = c;
    tr.left += S(2) + is + S(4);
    COLORREF fg = attention && !(state & Checked) ? P.selText : P.text;
    Text(dc, title, tr, fg, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS, (state & Checked) != 0);
}

void Tray(HDC dc, const RECT& r0)
{
    if (g_mss) { Paint(dc, r0, [](const Surface& s, IRect b) { MsSkin::Tray(s, b); }); return; }
    RECT r = r0;
    InflateRect(&r, 0, -S(3));
    r.right -= S(2);
    Fill(dc, r, P.panelBg);
    if (g_theme.bevel) {
        // The notification area is a sunken well (one pixel each way on Windows 9x).
        Theme::HLine(dc, r.left, r.right, r.top, P.shadow);
        Theme::VLine(dc, r.left, r.top, r.bottom, P.shadow);
        Theme::HLine(dc, r.left, r.right, r.bottom - 1, P.hi);
        Theme::VLine(dc, r.right - 1, r.top, r.bottom, P.hi);
    } else {
        ThinBorder(dc, r, P.shadow);
    }
}

void Clock(HDC dc, const RECT& r, const std::wstring& text)
{
    if (g_mss) { MText(dc, MsSkin::ClockText(), text, r, DT_SINGLELINE | DT_VCENTER | DT_CENTER); return; }
    Text(dc, text, r, P.panelFg, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
}

// Text on the bar itself (toolbar titles and buttons): the clock's colours without its frame.
void BarLabel(HDC dc, const RECT& r, const std::wstring& text, UINT fmt)
{
    if (g_mss) { MText(dc, MsSkin::ClockText(), text, r, fmt); return; }
    if (!Gtk()) {
        HGDIOBJ of = SelectObject(dc, Theme::Ui());
        Theme::ShadowText(dc, text, r, fmt, RGB(255, 255, 255), RGB(0x0B, 0x50, 0xA8));
        SelectObject(dc, of);
        return;
    }
    Text(dc, text, r, P.panelFg, fmt);
}

void Chevron(HDC dc, const RECT& r0, bool expanded)
{
    if (g_mss) { Paint(dc, r0, [&](const Surface& s, IRect b) { MsSkin::Chevron(s, b, expanded, Normal); }); return; }
    RECT r = r0;
    ButtonFace(dc, r, Normal, P.face);
    HPEN pen = CreatePen(PS_SOLID, std::max(1, S(2) - 1), P.text);
    HGDIOBJ op = SelectObject(dc, pen);
    int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, a = std::max<int>(2, (r.right - r.left) / 6);
    int d = expanded ? 1 : -1;
    for (int off : { -a, a - 1 }) {
        MoveToEx(dc, cx + off - d * a / 2 - d, cy - a, nullptr);
        LineTo(dc, cx + off + d * a / 2, cy);
        LineTo(dc, cx + off - d * a / 2 - d, cy + a + 1);
    }
    SelectObject(dc, op);
    DeleteObject(pen);
}

// ---- Start panel ----------------------------------------------------------------------

int PanelHeaderHeight()
{
    if (g_mss) return MsSkin::PanelHeaderHeight();
    if (const Strip* s = GetStrip(S(380), true, L" ")) return s->h + S(6);
    return S(34);
}

void PanelBackground(HDC dc, const RECT& all)
{
    if (g_mss) { Paint(dc, all, [](const Surface& s, IRect b) { MsSkin::PanelBackground(s, b); }); return; }
    Fill(dc, all, P.face);
    if (g_theme.bevel) Bevel(dc, all, true);
    else ThinBorder(dc, all, P.shadow);
}

void PanelHeader(HDC dc, const RECT& r, const std::wstring& user)
{
    if (g_mss) {
        IRect tr;
        Paint(dc, r, [&](const Surface& s, IRect b) { tr = MsSkin::PanelHeader(s, b); });
        MText(dc, MsSkin::HeaderText(), user, RR(tr), kLine);
        return;
    }
    // The header is the theme's active title bar, titled with the user's name.
    if (DrawStrip(dc, r.left + S(3), r.top + S(3), (r.right - r.left) - S(6), true, user)) return;
    RECT h{ r.left + S(3), r.top + S(3), r.right - S(3), r.bottom - S(3) };
    Fill(dc, h, P.sel);
    RECT tr = h;
    tr.left += S(8);
    Text(dc, user, tr, P.selText, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS, true);
}

void PanelColumns(HDC dc, const RECT& left, const RECT& right)
{
    if (g_mss) {
        RECT all{ std::min(left.left, right.left), std::min(left.top, right.top), std::max(left.right, right.right), std::max(left.bottom, right.bottom) };
        Paint(dc, all, [&](const Surface& s, IRect) { MsSkin::PanelColumns(s, IR(left), IR(right)); });
        return;
    }
    Fill(dc, left, P.base);
    if (g_theme.bevel) {
        RECT l = left;
        Theme::HLine(dc, l.left, l.right, l.top, P.shadow);
        Theme::VLine(dc, l.left, l.top, l.bottom, P.shadow);
    }
    Fill(dc, right, P.face);
}

void PanelItem(HDC dc, const RECT& r, bool hot, bool rightColumn)
{
    if (g_mss) { if (hot) Paint(dc, r, [&](const Surface& s, IRect b) { MsSkin::PanelItem(s, b, hot, rightColumn); }); return; }
    if (hot) Fill(dc, r, P.sel);
}

COLORREF PanelText(bool hot, bool rightColumn)
{
    if (g_mss) return R(MsSkin::PanelText(hot, rightColumn).color);
    return hot ? P.selText : rightColumn ? P.text : P.baseText;
}

void PanelFooter(HDC dc, const RECT& r)
{
    if (g_mss) { Paint(dc, r, [](const Surface& s, IRect b) { MsSkin::PanelFooter(s, b); }); return; }
    PanelSeparator(dc, r.left + S(6), r.right - S(6), r.top + S(1));
}

bool PanelAllPrograms(HDC dc, const RECT& r, bool hot, const std::wstring& text)
{
    if (!g_mss) return false;
    IRect arrow;
    bool drawn = false;
    Paint(dc, r, [&](const Surface& s, IRect b) { drawn = MsSkin::AllPrograms(s, b, hot, arrow); });
    MsSkin::Text t = MsSkin::PanelText(hot, false);
    int ax = drawn ? arrow.l : r.right - S(24);
    MText(dc, t, text, RECT{ r.left, r.top, ax - S(6), r.bottom }, kLine | DT_RIGHT, true);
    if (!drawn) MText(dc, t, L"\u25B6", RECT{ ax, r.top, ax + S(14), r.bottom }, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    return true;
}

void PanelSeparator(HDC dc, int x1, int x2, int y, bool rightColumn)
{
    if (g_mss) {
        Paint(dc, RECT{ x1, y - S(4), x2, y + S(5) }, [&](const Surface& s, IRect) { MsSkin::PanelSeparator(s, x1, x2, y, rightColumn); });
        return;
    }
    Theme::HLine(dc, x1, x2, y, P.shadow);
    if (g_theme.bevel) Theme::HLine(dc, x1, x2, y + 1, P.hi);
}

void PanelFooterButton(HDC dc, const RECT& r, bool hot)
{
    if (g_mss) { Paint(dc, r, [&](const Surface& s, IRect b) { MsSkin::PanelFooterButton(s, b, hot); }); return; }
    if (hot) ButtonFace(dc, r, Hover, P.face);
}

COLORREF PanelFooterText() { return g_mss ? R(MsSkin::FooterText(false).color) : P.text; }

// ---- menus ---------------------------------------------------------------------------

void MenuBackground(HDC dc, const RECT& r)
{
    if (g_mss) { Paint(dc, r, [](const Surface& s, IRect b) { MsSkin::MenuBackground(s, b); }); return; }
    Fill(dc, r, P.menuBg);
    if (g_theme.bevel) Bevel(dc, r, true);
    else ThinBorder(dc, r, P.shadow);
}

int MenuInset() { return g_mss ? MsSkin::MenuInset() : g_theme.bevel ? S(3) : S(2); }

void MenuItem(HDC dc, const RECT& r, bool hot)
{
    if (g_mss) { if (hot) Paint(dc, r, [&](const Surface& s, IRect b) { MsSkin::MenuItem(s, b, hot, false); }); return; }
    if (hot) Fill(dc, r, P.sel);
}

COLORREF MenuText(bool hot, bool disabled)
{
    if (g_mss) return R(MsSkin::MenuText(hot, disabled).color);
    return disabled ? P.disabled : hot ? P.selText : P.menuFg;
}

void MenuSeparator(HDC dc, const RECT& r)
{
    if (g_mss) { Paint(dc, r, [](const Surface& s, IRect b) { MsSkin::MenuSeparator(s, b); }); return; }
    int y = (r.top + r.bottom) / 2;
    Theme::HLine(dc, r.left + S(2), r.right - S(2), y, P.shadow);
    if (g_theme.bevel) Theme::HLine(dc, r.left + S(2), r.right - S(2), y + 1, P.hi);
}

void MenuScroll(HDC dc, const RECT& r, bool up, bool enabled, bool hot)
{
    if (g_mss) { Paint(dc, r, [&](const Surface& s, IRect b) { MsSkin::MenuScroll(s, b, up, enabled, hot); }); return; }
    Fill(dc, r, hot && enabled ? R(shade(g_theme.MenuBg(), 0.92)) : P.menuBg);
    int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, a = S(4);
    POINT tri[3] = { { cx - a, cy + (up ? a / 2 : -a / 2) }, { cx + a, cy + (up ? a / 2 : -a / 2) },
                     { cx, cy + (up ? -a / 2 : a / 2) } };
    HBRUSH b = CreateSolidBrush(enabled ? P.menuFg : P.disabled);
    HGDIOBJ obr = SelectObject(dc, b), opn = SelectObject(dc, GetStockObject(NULL_PEN));
    Polygon(dc, tri, 3);
    SelectObject(dc, obr);
    SelectObject(dc, opn);
    DeleteObject(b);
}

// ---- dialog box ---------------------------------------------------------------------------

void DialogBackground(HDC dc, const RECT& r)
{
    if (g_mss) {
        Paint(dc, r, [](const Surface& s, IRect b) { MsSkin::DialogBackground(s, b); MsSkin::DialogFrame(s, b); });
        return;
    }
    Fill(dc, r, P.face);
    if (g_theme.bevel) Bevel(dc, r, true);
    else ThinBorder(dc, r, P.shadow);
}

int DialogTitleHeight()
{
    if (g_mss && (!g_theme.frame || !MsSkin::FrameTitles())) return MsSkin::DialogTitleHeight();
    if (const Strip* s = GetStrip(S(300), true, L" ")) return s->h;
    return S(24);
}

void DialogTitle(HDC dc, const RECT& r, const std::wstring& title)
{
    if (g_mss && (!g_theme.frame || !MsSkin::FrameTitles())) {
        Paint(dc, RECT{ r.left - S(3), r.top - S(3), r.right + S(3), r.bottom }, [&](const Surface& s, IRect) { MsSkin::DialogTitle(s, IR(r)); });
        RECT tr = r;
        tr.left += S(6);
        MText(dc, MsSkin::DialogTitleText(), title, tr, kLine, MsSkin::BoldTitle());
        return;
    }
    if (DrawStrip(dc, r.left, r.top, r.right - r.left, true, title)) return;
    Fill(dc, r, P.sel);
    RECT tr = r;
    tr.left += S(6);
    Text(dc, title, tr, P.selText, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS, true);
}

COLORREF DialogText() { return g_mss ? R(MsSkin::DialogText().color) : P.text; }

void Button(HDC dc, const RECT& r, const std::wstring& label, bool hot, bool isDefault)
{
    if (g_mss) {
        IRect c;
        Paint(dc, r, [&](const Surface& s, IRect b) { c = MsSkin::Button(s, b, hot ? Hover : Normal, isDefault); });
        MText(dc, MsSkin::ButtonText(hot ? Hover : Normal), label, RR(c), DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        return;
    }
    RECT box = r;
    if (isDefault && g_theme.bevel) {
        ThinBorder(dc, box, P.dark);   // the default button's extra black frame
        InflateRect(&box, -1, -1);
    }
    RECT c = ButtonFace(dc, box, hot ? Hover : Normal, P.face);
    Text(dc, label, c, P.text, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
}

// ---- the classic Start menu in the desktop theme ---------------------------------------------

namespace {

// GDI on an Os surface (the menu's premultiplied image), limited to `r`: the pixels go into a
// DIB, `f` draws there in the surface's coordinates, and they come back opaque.
template <class F> void OnSurface(const Surface& s, IRect r, F f)
{
    IRect c = isect(s.clip, r);
    if (c.empty()) return;
    int w = c.w(), h = c.h();
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    uint32_t* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0);
    if (!bmp) return;
    for (int y = 0; y < h; ++y) memcpy(bits + (size_t)y * w, s.at(c.l, c.t + y), (size_t)w * 4);
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ old = SelectObject(dc, bmp);
    SetViewportOrgEx(dc, -c.l, -c.t, nullptr);
    SetBkMode(dc, TRANSPARENT);
    f(dc);
    GdiFlush();
    for (int y = 0; y < h; ++y) {
        uint32_t* d = s.at(c.l, c.t + y);
        for (int x = 0; x < w; ++x) d[x] = bits[(size_t)y * w + x] | 0xff000000u;
    }
    SelectObject(dc, old);
    DeleteDC(dc);
    DeleteObject(bmp);
}

RECT RC(IRect r) { return RECT{ r.l, r.t, r.r, r.b }; }

struct ThemePainter : Os::Painter {
    void Background(const Surface& s, IRect r) override
    {
        OnSurface(s, r, [&](HDC dc) {
            if (Gtk()) { MenuBackground(dc, RC(r)); return; }
            RECT a = RC(r);   // Luna: white with XP's grey menu border
            HBRUSH w = CreateSolidBrush(RGB(255, 255, 255));
            FillRect(dc, &a, w);
            DeleteObject(w);
            HBRUSH b = CreateSolidBrush(RGB(0xAC, 0xA8, 0x99));
            FrameRect(dc, &a, b);
            DeleteObject(b);
        });
    }

    // The theme's title bar turned on its side, title running bottom to top (the Windows 9x /
    // 2000 banner): drawn into its own DIB lying down, then turned.
    void Caption(const Surface& s, IRect strip, const std::string& text) override
    {
        int len = strip.h(), across = strip.w();
        if (len <= 0 || across <= 0) return;
        Image bar;
        bar.alloc(len, across);
        Surface bs = surfaceOf(bar);
        int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
        std::wstring title(n > 0 ? n - 1 : 0, 0);
        if (n > 1) MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, &title[0], n);
        OnSurface(bs, IRect{ 0, 0, len, across }, [&](HDC dc) {
            RECT r{ 0, 0, len, across };
            if (Gtk()) { DialogTitle(dc, r, title); return; }
            Theme::Gradient(dc, r, RGB(0x3D, 0x95, 0xFF), RGB(0x00, 0x46, 0xC8));   // Luna's title bar
            HGDIOBJ of = SelectObject(dc, Theme::UiBold());
            SetTextColor(dc, RGB(255, 255, 255));
            RECT tr{ S(8), 0, len - S(8), across };
            DrawTextW(dc, title.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(dc, of);
        });
        // turn it: bar (u, v) lands on (strip.l + v, strip.b - 1 - u)
        for (int y = strip.t; y < strip.b; ++y) {
            if (y < s.clip.t || y >= s.clip.b) continue;
            int u = strip.b - 1 - y;
            for (int x = strip.l; x < strip.r; ++x) {
                if (x < s.clip.l || x >= s.clip.r) continue;
                *s.at(x, y) = bar.px[(size_t)(x - strip.l) * len + u];
            }
        }
    }

    void Selection(const Surface& s, IRect r, bool disabled) override
    {
        if (disabled && !Gtk()) return;
        OnSurface(s, r, [&](HDC dc) { MenuItem(dc, RC(r), true); });
    }

    void Separator(const Surface& s, IRect r) override
    {
        OnSurface(s, r, [&](HDC dc) { MenuSeparator(dc, RC(r)); });
    }

    RGBA Text(bool hot, bool disabled) override
    {
        COLORREF c = MenuText(hot, disabled);
        return RGBA{ GetRValue(c), GetGValue(c), GetBValue(c), 255 };
    }

    int Inset() override { return Gtk() ? MenuInset() : S(3); }
    int CaptionWidth() override { return Gtk() ? DialogTitleHeight() : S(26); }
};

} // namespace

std::shared_ptr<Os::Painter> MenuPainter() { return std::make_shared<ThemePainter>(); }

} // namespace Skin
