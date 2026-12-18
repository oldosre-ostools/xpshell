// MsSkin's parts for the RetroBar themes (common/retrobar.h).
//
// The taskbar, tray, task buttons, Start button and tray toggle are RetroBar's own templates.
// RetroBar has no Start menu, menus or dialogs, so those follow the theme's family:
//   classic     Windows 95 to Vista Classic: 3D bevels in the theme's button colours,
//               navy selection, the title-bar gradient of the era
//   xp          XP Blue, Olive Green, Silver, Royale, Royale Noir, Embedded, Zune: the
//               taskbar's own gradient for the Start menu's header and footer and for title
//               bars, white lists, XP's flat menus
//   watercolor  the Whistler beta theme: light faces and soft blue selection
//   vista       Vista Aero and Basic, and Longhorn: glass, white lists, Vista's menus
#include "msskin_retro.h"
#include "skindraw.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace MsSkin {
namespace Retro {

namespace {

using namespace SkinDraw;

const Rb::Theme* g_t = nullptr;
double g_k = 1.0;

enum Fam { Classic, Xp, Water, Glass };
Fam g_fam = Classic;
bool g_longhorn = false;

struct Pal {
    RGBA face, hi, light, shadow, dark, fg;
    RGBA sel, selText;
    RGBA title1, title2;
    RGBA base;                 // the taskbar's middle colour
    RGBA bar[12];              // the taskbar sampled top to bottom
    RGBA backdrop;             // what glass is drawn over
} P;

int K(double v) { return (int)std::lround(v * g_k); }
IRect Inset(IRect r, int l, int t, int rr, int b) { return IRect{ r.l + l, r.t + t, r.r - rr, r.b - b }; }
RGBA C(uint32_t c) { return Rb::Col(c); }

RGBA Opaque(uint32_t c, RGBA fallback)
{
    RGBA x = C(c);
    return x.a < 128 ? fallback : RGBA{ x.r, x.g, x.b, 255 };
}

Text Make(RGBA c, bool bold = false)
{
    Text t;
    t.color = c;
    t.font = UiFont();
    t.font.bold = bold;
    return t;
}

// Antialiased rounded rectangle with a vertical gradient fill and an optional border.
void Round(const Surface& s, IRect r, double rad, RGBA top, RGBA bottom, RGBA border, int bw = 1)
{
    IRect c = isect(r, s.clip);
    double l = r.l, t = r.t, rr = r.r, b = r.b;
    auto cov = [&](double x, double y, double inset) {
        double L = l + inset, T = t + inset, R = rr - inset, B = b - inset, rd = std::max(0.0, rad - inset);
        double cx = std::clamp(std::min(x - L, R - x) + 0.5, 0.0, 1.0), cy = std::clamp(std::min(y - T, B - y) + 0.5, 0.0, 1.0);
        double v = cx * cy;
        if (v <= 0 || rd <= 0.5) return v;
        double ox = x < L + rd ? L + rd : x > R - rd ? R - rd : x, oy = y < T + rd ? T + rd : y > B - rd ? B - rd : y;
        if (ox == x || oy == y) return v;
        return std::min(v, std::clamp(rd - std::hypot(x - ox, y - oy) + 0.5, 0.0, 1.0));
    };
    for (int y = c.t; y < c.b; ++y) {
        double f = r.h() > 1 ? (y - r.t) / double(r.h() - 1) : 0;
        RGBA fillc = mix(top, bottom, f);
        for (int x = c.l; x < c.r; ++x) {
            double px = x + 0.5, py = y + 0.5;
            double outer = cov(px, py, 0);
            if (outer <= 0) continue;
            double inner = border.a ? cov(px, py, bw) : outer;
            uint32_t* p = s.at(x, y);
            if (inner > 0) { RGBA q = fillc; q.a = (uint8_t)std::lround(q.a * inner); *p = over(*p, premul(q)); }
            if (border.a && outer - inner > 0) { RGBA q = border; q.a = (uint8_t)std::lround(q.a * (outer - inner)); *p = over(*p, premul(q)); }
        }
    }
}

// Windows' classic raised or sunken edge, two pixels deep.
void Bevel(const Surface& s, IRect r, bool raised, bool thick = true)
{
    RGBA tl1 = raised ? P.light : P.shadow, br1 = raised ? P.dark : P.hi;
    RGBA tl2 = raised ? P.hi : P.dark, br2 = raised ? P.shadow : P.light;
    auto edge = [&](IRect q, RGBA tl, RGBA br) {
        ::fill(s, IRect{ q.l, q.t, q.r, q.t + 1 }, tl);
        ::fill(s, IRect{ q.l, q.t, q.l + 1, q.b }, tl);
        ::fill(s, IRect{ q.l, q.b - 1, q.r, q.b }, br);
        ::fill(s, IRect{ q.r - 1, q.t, q.r, q.b }, br);
    };
    edge(r, tl1, br1);
    if (thick) edge(Inset(r, 1, 1, 1, 1), tl2, br2);
}

void BarGradient(const Surface& s, IRect r)
{
    IRect c = isect(r, s.clip);
    for (int y = c.t; y < c.b; ++y) {
        double t = r.h() > 1 ? (y - r.t) / double(r.h() - 1) * 11.0 : 0;
        int i = std::min(10, (int)t);
        ::fill(s, IRect{ c.l, y, c.r, y + 1 }, mix(P.bar[i], P.bar[i + 1], t - i));
    }
}

void GlassFill(const Surface& s, IRect r)
{
    RGBA b = P.base;
    drawGradient(s, r, GRAD_VERTICAL, { shade(b, 1.35), b, shade(b, 0.75) });
    drawGradient(s, IRect{ r.l, r.t, r.r, r.t + r.h() / 2 }, GRAD_VERTICAL, { Rgb(255, 255, 255, 40), Rgb(255, 255, 255, 8) });
}

bool LightGlass()
{
    return g_fam == Glass && (P.base.r * 299 + P.base.g * 587 + P.base.b * 114) / 1000 > 140;
}

void SampleBar()
{
    Image im;
    int h = 30;
    im.alloc(4, h);
    for (auto& p : im.px) p = premul(P.backdrop);
    Surface s = surfaceOf(im);
    Rb::Paint(s, *g_t, Rb::BAR, IRect{ 0, 0, 4, h }, 1.0);
    for (int i = 0; i < 12; ++i) {
        uint32_t px = im.px[(size_t)std::min(h - 1, (int)((i + 0.5) * h / 12)) * 4 + 2];
        RGBA c{ (uint8_t)(px >> 16), (uint8_t)(px >> 8), (uint8_t)px, 255 };
        P.bar[i] = c;
    }
    P.base = P.bar[6];
}

} // namespace

// ---- setup -----------------------------------------------------------------------------

bool On() { return g_t != nullptr; }

void SetScale(double scale) { g_k = scale; }

void Set(const Rb::Theme* t, double scale)
{
    g_t = t;
    g_k = scale;
    if (!t) return;
    std::string fam = t->family;
    g_fam = fam == "classic" ? Classic : fam == "xp" ? Xp : fam == "watercolor" ? Water : Glass;
    g_longhorn = fam == "longhorn";
    const uint32_t* c = t->classic;
    P.face = Opaque(c[0], Rgb(212, 208, 200));
    P.hi = Opaque(c[1], Rgb(255, 255, 255));
    P.light = Opaque(c[2], P.face);
    P.shadow = Opaque(c[3], Rgb(128, 128, 128));
    P.dark = Opaque(c[4], Rgb(64, 64, 64));
    P.fg = Opaque(c[6], Rgb(0, 0, 0));
    RGBA acc;
    P.backdrop = platAccentColor(acc) ? RGBA{ acc.r, acc.g, acc.b, 255 } : Rgb(64, 110, 170);
    if (!t->transparent) P.backdrop = Rgb(0, 0, 0);
    SampleBar();
    P.selText = Rgb(255, 255, 255);
    switch (g_fam) {
    case Classic: {
        P.sel = Opaque(c[5], Rgb(10, 36, 106));
        bool nine = std::string(t->name).find("95") != std::string::npos;
        P.title1 = nine ? Rgb(0, 0, 128) : Rgb(10, 36, 106);
        P.title2 = nine ? Rgb(16, 132, 208) : Rgb(166, 202, 240);
        break;
    }
    case Xp:
        P.sel = Opaque(c[7], mix(P.base, Rgb(255, 255, 255), 0.15));
        P.face = Rgb(236, 233, 216);
        P.hi = Rgb(255, 255, 255);
        P.shadow = Rgb(172, 168, 153);
        P.dark = Rgb(113, 111, 100);
        P.light = P.face;
        break;
    case Water:
        P.sel = Rgb(168, 210, 255);
        P.selText = Rgb(0, 0, 0);
        P.title1 = Rgb(108, 140, 179);
        P.title2 = Rgb(168, 210, 255);
        P.dark = Rgb(129, 129, 129);
        break;
    case Glass:
        P.sel = Rgb(51, 153, 255);
        P.face = Rgb(240, 240, 240);
        P.shadow = Rgb(160, 160, 160);
        P.dark = Rgb(105, 105, 105);
        P.hi = Rgb(255, 255, 255);
        P.light = Rgb(227, 227, 227);
        // the Start menu's glass: the bar's colour lifted toward the window colour, as Vista's
        // translucent menu shows the desktop through it
        P.base = g_longhorn ? mix(P.backdrop, P.base, 0.5) : mix(P.base, Rgb(64, 110, 170), 0.35);
        break;
    }
}

Mss::Font UiFont()
{
    Mss::Font f;
    f.family = g_t->font;
    f.pt = g_t->fontPx * 0.75;
    return f;
}

// ---- taskbar -----------------------------------------------------------------------------

int StartWidth(int barH)
{
    (void)barH;
    if (g_t->startW > 0) return K(g_t->startW);
    return -1;   // sized to "Start" in the theme's font, like Windows'
}

int StartChrome()
{
    // padding, two bevels, inner padding, the flag and the gaps around the label
    double icon = g_t->icon >= 0 ? (g_t->iconW > 0 ? g_t->iconW : 16) + g_t->iconMargin[0] + g_t->iconMargin[2] : 0;
    return K(g_t->startPad[0] + g_t->startPad[2] + 4 + 4 + icon + g_t->labelMargin[0] + g_t->labelMargin[2] + 4);
}

void Bar(const Surface& s, IRect r)
{
    if (g_t->transparent) ::fill(s, r, P.backdrop);
    Rb::Paint(s, *g_t, Rb::BAR, r, g_k);
}

const char* StartLabel() { return g_t->labelShown ? g_t->label : ""; }

IRect StartButton(const Surface& s, IRect r, int state, int labelW)
{
    Rb::Part p = (state & (Pressed | Checked)) ? Rb::START_DOWN : (state & Hover) ? Rb::START_HOT : Rb::START;
    // the button's content is RetroBar's: the flag then the label, which some templates size to
    int cw = 0, ch = 0;
    if (g_t->labelShown) {
        const Image* im = g_t->icon >= 0 ? Rb::Bitmap(g_t->icon) : nullptr;
        double iw = g_t->icon < 0 ? 0 : g_t->iconW > 0 ? g_t->iconW : im ? im->w : 16;
        double ih = g_t->icon < 0 ? 0 : g_t->iconH > 0 ? g_t->iconH : im ? im->h : 16;
        cw = K(iw + (g_t->icon >= 0 ? g_t->iconMargin[0] + g_t->iconMargin[2] : 0) + g_t->labelMargin[0] + g_t->labelMargin[2]) + labelW;
        ch = std::max(K(ih), K(g_t->labelPx * 1.3));
    }
    IRect content = Rb::Paint(s, *g_t, p, r, g_k, cw, ch);
    if (!g_t->labelShown) return IRect{};
    if (g_t->icon >= 0) {
        const Image* im = Rb::Bitmap(g_t->icon);
        double iw = g_t->iconW > 0 ? g_t->iconW : im ? im->w : 16, ih = g_t->iconH > 0 ? g_t->iconH : im ? im->h : 16;
        int w = K(iw), h = K(ih);
        int x = content.l + K(g_t->iconMargin[0]);
        int y = content.t + (content.h() - h) / 2 + K(g_t->iconMargin[1] - g_t->iconMargin[3]) / 2;
        Rb::DrawBitmap(s, g_t->icon, IRect{ x, y, x + w, y + h });
        content.l = x + w + K(g_t->iconMargin[2]);
    }
    content.l += K(g_t->labelMargin[0]);
    content.t += K(g_t->labelMargin[1]);
    content.b -= K(g_t->labelMargin[3]);
    return content;
}

int BarHeight() { return K(g_t->barH); }

bool TaskMetrics(int& top, int& bottom, int& gap, int& maxW, int& minW)
{
    // RetroBar's task buttons fill the bar's height (their templates carry their own
    // padding); TaskButtonMargin spaces them.
    top = 0;
    bottom = 0;
    gap = K(g_t->btnMargin[0] + g_t->btnMargin[2]);
    maxW = K(g_t->taskW);
    minW = K(g_t->taskMinW);
    return true;
}

bool FloatingStart(int& w, int& h)
{
    if (!g_t->floating || g_t->floatImg < 0 || g_t->startW <= 0 || g_t->startH <= 0) return false;
    w = K(g_t->startW);
    h = K(g_t->startH);
    return true;
}

void PaintFloatingStart(const Surface& s, IRect r, int state)
{
    int i = (state & (Pressed | Checked)) ? 2 : (state & Hover) ? 1 : 0;
    Rb::DrawBitmap(s, g_t->floatImg, r, 0, i / 3.0, 1, 1 / 3.0);
}

Text StartText()
{
    Text t = Make(C(g_t->itemFg), g_t->labelBold != 0);
    std::string f = g_t->labelFont;
    t.font.family = f == "Franklin Gothic" ? "Franklin Gothic Medium" : f;
    t.font.pt = g_t->labelPx * 0.75;
    t.font.italic = g_t->labelItalic != 0;
    if (g_fam == Xp) t.font.bold = true;   // as with the XP styles: fallbacks are lighter than Franklin Gothic
    const Rb::Shadow& sh = g_t->labelShadow;
    if (sh.c >> 24) {
        t.shadow = true;
        t.shadowColor = C(sh.c);
        t.dx = std::max(1, K(std::max(1.0f, sh.dx)));
        t.dy = std::max(1, K(std::max(1.0f, sh.dy)));
    }
    return t;
}

IRect TaskButton(const Surface& s, IRect r, int state, bool attention)
{
    bool act = state & Checked, hot = state & Hover, down = state & Pressed;
    Rb::Part p = attention && !act ? Rb::FLASH : act ? (hot ? Rb::ACT_HOT : Rb::ACT) : down ? Rb::BTN_DOWN : hot ? Rb::BTN_HOT : Rb::BTN;
    IRect c = Rb::Paint(s, *g_t, p, r, g_k);
    if (c.w() <= 0 || c.h() <= 0) c = Inset(r, K(4), K(2), K(4), K(2));
    return c;
}

Text TaskText(int state)
{
    bool act = state & Checked;
    uint32_t c = act ? g_t->fgAct : (state & Pressed) ? g_t->fgDown : (state & Hover) ? g_t->fgHot : g_t->fg;
    return Make(C(c), act && g_t->actBold);
}

void Tray(const Surface& s, IRect r) { Rb::Paint(s, *g_t, Rb::TRAY, r, g_k); }

Text ClockText()
{
    Text t = Make(C(g_t->clockFg));
    const Rb::Shadow& sh = g_t->clockShadow;
    if ((sh.c >> 24) && (sh.dx != 0 || sh.dy != 0)) {
        t.shadow = true;
        t.shadowColor = C(sh.c);
        t.dx = K(sh.dx);
        t.dy = K(sh.dy);
    }
    return t;
}

void Chevron(const Surface& s, IRect r, bool expanded, int state)
{
    Rb::Part p = expanded ? Rb::TOGGLE_DOWN : (state & Hover) ? Rb::TOGGLE_HOT : Rb::TOGGLE;
    if (Rb::Has(*g_t, p)) { Rb::Paint(s, *g_t, p, r, g_k); return; }
    if (state & Hover) ::fill(s, r, Rgb(255, 255, 255, 40));
    Chevrons(s, r, !expanded, C(g_t->toggleFg), g_k);
}

// ---- Start panel ----------------------------------------------------------------------

int PanelHeaderHeight() { return g_fam == Classic ? K(44) : g_fam == Glass ? K(52) : K(56); }

void PanelBackground(const Surface& s, IRect all)
{
    switch (g_fam) {
    case Classic: ::fill(s, all, P.face); Bevel(s, all, true); break;
    case Xp: ::fill(s, all, mix(P.base, Rgb(255, 255, 255), 0.82)); outlineRect(s, all, premul(shade(P.base, 0.6))); break;
    case Water: ::fill(s, all, P.face); outlineRect(s, all, premul(P.dark)); break;
    case Glass:
        GlassFill(s, all);
        outlineRect(s, all, premul(Rgb(0, 0, 0, 150)));
        outlineRect(s, Inset(all, 1, 1, 1, 1), premul(Rgb(255, 255, 255, 60)));
        break;
    }
}

IRect PanelHeader(const Surface& s, IRect r)
{
    switch (g_fam) {
    case Classic: drawGradient(s, Inset(r, K(3), K(3), K(3), 0), GRAD_HORIZONTAL, { P.title1, P.title2 }); return Inset(r, K(12), K(3), K(8), 0);
    case Xp: BarGradient(s, r); break;
    case Water: drawGradient(s, r, GRAD_HORIZONTAL, { P.title1, P.title2 }); break;
    case Glass: break;
    }
    return Inset(r, K(14), 0, K(10), 0);
}

Text HeaderText()
{
    Text t = Make(Rgb(255, 255, 255), true);
    if (g_fam != Classic) t.font.pt = 12;
    if (LightGlass()) { t.color = Rgb(0, 0, 0); return t; }
    if (g_fam == Xp || g_fam == Glass) { t.shadow = true; t.shadowColor = Rgb(0, 0, 0, 140); }
    return t;
}

void PanelColumns(const Surface& s, IRect left, IRect right)
{
    switch (g_fam) {
    case Classic:
        ::fill(s, IRect{ left.r - 1, left.t + K(4), left.r, left.b - K(4) }, P.shadow);
        ::fill(s, IRect{ left.r, left.t + K(4), left.r + 1, left.b - K(4) }, P.hi);
        break;
    case Xp:
        ::fill(s, left, Rgb(255, 255, 255));
        ::fill(s, right, mix(P.base, Rgb(255, 255, 255), 0.82));
        ::fill(s, IRect{ left.r - 1, left.t, left.r, left.b }, mix(P.base, Rgb(255, 255, 255), 0.5));
        break;
    case Water: ::fill(s, left, Rgb(255, 255, 255)); break;
    case Glass: ::fill(s, Inset(left, K(4), K(2), K(2), K(2)), Rgb(255, 255, 255)); break;
    }
}

void PanelItem(const Surface& s, IRect r, bool hot, bool right)
{
    if (!hot) return;
    switch (g_fam) {
    case Classic: case Xp: ::fill(s, r, P.sel); break;
    case Water: Round(s, r, 0, P.sel, P.sel, Rgb(145, 177, 214)); break;
    case Glass:
        if (right) Round(s, r, K(3), Rgb(255, 255, 255, 60), Rgb(255, 255, 255, 30), Rgb(255, 255, 255, 110));
        else Round(s, r, K(3), Rgb(241, 247, 254), Rgb(213, 231, 252), Rgb(125, 162, 206));
        break;
    }
}

Text PanelText(bool hot, bool right)
{
    switch (g_fam) {
    case Classic: return Make(hot ? P.selText : P.fg);
    case Xp: return Make(hot ? P.selText : right ? shade(P.base, 0.45) : Rgb(0, 0, 0));
    case Water: return Make(Rgb(0, 0, 0));
    case Glass: {
        if (!right || LightGlass()) return Make(Rgb(0, 0, 0));
        Text t = Make(Rgb(255, 255, 255));
        t.shadow = true;
        t.shadowColor = Rgb(0, 0, 0, 120);
        return t;
    }
    }
    return Make(Rgb(0, 0, 0));
}

void PanelSeparator(const Surface& s, int x1, int x2, int y, bool right)
{
    if (g_fam == Classic || g_fam == Water) {
        ::fill(s, IRect{ x1, y, x2, y + 1 }, P.shadow);
        ::fill(s, IRect{ x1, y + 1, x2, y + 2 }, P.hi);
    } else if (g_fam == Xp) {
        ::fill(s, IRect{ x1, y, x2, y + 1 }, mix(P.base, Rgb(255, 255, 255), right ? 0.55 : 0.75));
    } else if (right) {
        ::fill(s, IRect{ x1, y, x2, y + 1 }, Rgb(0, 0, 0, 60));
        ::fill(s, IRect{ x1, y + 1, x2, y + 2 }, Rgb(255, 255, 255, 50));
    } else {
        ::fill(s, IRect{ x1, y, x2, y + 1 }, Rgb(214, 229, 245));
    }
}

void PanelFooter(const Surface& s, IRect r)
{
    switch (g_fam) {
    case Classic: PanelSeparator(s, r.l + K(6), r.r - K(6), r.t + K(1), false); break;
    case Xp: BarGradient(s, Inset(r, 1, 0, 1, 1)); break;
    case Water: PanelSeparator(s, r.l + K(4), r.r - K(4), r.t + K(1), false); break;
    case Glass: break;
    }
}

void PanelFooterButton(const Surface& s, IRect r, bool hot)
{
    if (!hot) return;
    switch (g_fam) {
    case Classic: ::fill(s, r, P.sel); break;
    case Xp: ::fill(s, r, Rgb(255, 255, 255, 46)); break;
    case Water: Round(s, r, 0, P.sel, P.sel, Rgb(145, 177, 214)); break;
    case Glass: Round(s, r, K(3), Rgb(255, 255, 255, 60), Rgb(255, 255, 255, 30), Rgb(255, 255, 255, 110)); break;
    }
}

Text FooterText(bool hot)
{
    switch (g_fam) {
    case Classic: return Make(hot ? P.selText : P.fg);
    case Water: return Make(Rgb(0, 0, 0));
    default: {
        if (LightGlass()) return Make(Rgb(0, 0, 0));
        Text t = Make(Rgb(255, 255, 255));
        t.shadow = true;
        t.shadowColor = Rgb(0, 0, 0, 120);
        return t;
    }
    }
}

bool AllPrograms(const Surface& s, IRect r, bool hot, IRect& arrow)
{
    arrow = IRect{};
    PanelItem(s, r, hot, false);
    return false;
}

// ---- menus ---------------------------------------------------------------------------------

void MenuBackground(const Surface& s, IRect r)
{
    switch (g_fam) {
    case Classic: ::fill(s, r, P.face); Bevel(s, r, true); break;
    case Xp: ::fill(s, r, Rgb(255, 255, 255)); outlineRect(s, r, premul(Rgb(172, 168, 153))); break;
    case Water: ::fill(s, r, Rgb(252, 252, 250)); outlineRect(s, r, premul(P.dark)); break;
    case Glass: {
        ::fill(s, r, Rgb(240, 240, 240));
        outlineRect(s, r, premul(Rgb(151, 151, 151)));
        int x = r.l + MenuInset() + K(25);
        ::fill(s, IRect{ x, r.t + MenuInset(), x + 1, r.b - MenuInset() }, Rgb(226, 227, 227));
        ::fill(s, IRect{ x + 1, r.t + MenuInset(), x + 2, r.b - MenuInset() }, Rgb(255, 255, 255));
        break;
    }
    }
}

int MenuInset() { return K(3); }

void MenuItem(const Surface& s, IRect r, bool hot, bool disabled)
{
    if (!hot) return;
    switch (g_fam) {
    case Classic: case Xp: if (!disabled) ::fill(s, r, P.sel); break;
    case Water: Round(s, r, 0, P.sel, P.sel, Rgb(145, 177, 214)); break;
    case Glass: Round(s, r, K(3), Rgb(241, 247, 254), Rgb(213, 231, 252), Rgb(168, 202, 236)); break;
    }
}

Text MenuText(bool hot, bool disabled)
{
    if (disabled) return Make(g_fam == Glass ? Rgb(109, 109, 109) : P.shadow);
    if (hot && (g_fam == Classic || g_fam == Xp)) {
        // a light selection (Zune's grey, say) needs dark text
        int lum = (P.sel.r * 299 + P.sel.g * 587 + P.sel.b * 114) / 1000;
        return Make(lum > 150 ? Rgb(0, 0, 0) : P.selText);
    }
    return Make(g_fam == Classic ? P.fg : Rgb(0, 0, 0));
}

void MenuSeparator(const Surface& s, IRect r)
{
    int y = r.t + r.h() / 2;
    switch (g_fam) {
    case Classic: case Water:
        ::fill(s, IRect{ r.l + K(1), y - 1, r.r - K(1), y }, P.shadow);
        ::fill(s, IRect{ r.l + K(1), y, r.r - K(1), y + 1 }, P.hi);
        break;
    case Xp: ::fill(s, IRect{ r.l + K(2), y, r.r - K(2), y + 1 }, Rgb(172, 168, 153)); break;
    case Glass:
        ::fill(s, IRect{ r.l + K(26), y - 1, r.r - K(2), y }, Rgb(226, 227, 227));
        ::fill(s, IRect{ r.l + K(26), y, r.r - K(2), y + 1 }, Rgb(255, 255, 255));
        break;
    }
}

void MenuScroll(const Surface& s, IRect r, bool up, bool enabled, bool hot)
{
    if (hot && enabled) MenuItem(s, r, true, false);
    Triangle(s, r.l + r.w() / 2.0, r.t + r.h() / 2.0, K(5), up, MenuText(hot && enabled, !enabled).color);
}

// ---- tooltip ----------------------------------------------------------------------------

void Tooltip(const Surface& s, IRect r)
{
    if (g_fam == Glass) { Round(s, r, K(2), Rgb(255, 255, 255), Rgb(228, 229, 240), Rgb(118, 118, 118)); return; }
    ::fill(s, r, C(g_t->tipBg));
    outlineRect(s, r, premul(Rgb(0, 0, 0)));
}

Text TipText() { return Make(C(g_t->tipFg)); }

// ---- dialogs -----------------------------------------------------------------------------

void DialogBackground(const Surface& s, IRect r)
{
    ::fill(s, r, g_fam == Glass ? Rgb(255, 255, 255) : P.face);
}

void DialogFrame(const Surface& s, IRect r)
{
    int b = K(3);
    auto ring = [&](auto paint) {
        for (IRect e : { IRect{ r.l, r.t, r.l + b, r.b }, IRect{ r.r - b, r.t, r.r, r.b }, IRect{ r.l, r.b - b, r.r, r.b }, IRect{ r.l, r.t, r.r, r.t + b } })
            paint(s.clipped(e));
    };
    switch (g_fam) {
    case Classic: Bevel(s, r, true); break;
    case Xp: ring([&](const Surface& es) { ::fill(es, r, P.bar[5]); }); outlineRect(s, r, premul(shade(P.base, 0.55))); break;
    case Water: outlineRect(s, r, premul(P.dark)); break;
    case Glass:
        ring([&](const Surface& es) { drawGradient(es, r, GRAD_VERTICAL, { Rgb(199, 216, 238), Rgb(169, 196, 230) }); });
        outlineRect(s, r, premul(Rgb(80, 96, 120)));
        break;
    }
}

int DialogTitleHeight() { return g_fam == Classic || g_fam == Water ? K(20) : K(26); }

void DialogTitle(const Surface& s, IRect r)
{
    IRect full{ r.l - K(3), r.t - K(3), r.r + K(3), r.b };
    switch (g_fam) {
    case Classic: drawGradient(s, r, GRAD_HORIZONTAL, { P.title1, P.title2 }); break;
    case Xp: BarGradient(s, full); break;
    case Water: drawGradient(s, r, GRAD_HORIZONTAL, { P.title1, P.title2 }); break;
    case Glass: drawGradient(s, full, GRAD_VERTICAL, { Rgb(199, 216, 238), Rgb(169, 196, 230) }); break;
    }
}

Text DialogTitleText()
{
    if (g_fam == Glass) return Make(Rgb(0, 0, 0));
    Text t = Make(Rgb(255, 255, 255), true);
    if (g_fam == Xp) { t.shadow = true; t.shadowColor = Rgb(0, 0, 0, 120); }
    return t;
}

Text DialogText() { return Make(g_fam == Classic ? P.fg : Rgb(0, 0, 0)); }

IRect Button(const Surface& s, IRect r, int state, bool isDefault)
{
    bool hot = state & Hover, down = state & Pressed;
    switch (g_fam) {
    case Classic: {
        ::fill(s, r, P.face);
        IRect b = r;
        if (isDefault) { outlineRect(s, b, premul(P.dark)); b = Inset(b, 1, 1, 1, 1); }
        Bevel(s, b, !down);
        break;
    }
    case Xp:
        Round(s, r, K(3), Rgb(255, 255, 255), Rgb(236, 235, 230), Rgb(0, 60, 116));
        if (hot || isDefault) {
            RGBA in = hot ? Rgb(248, 179, 48, 200) : Rgb(105, 130, 238, 200);
            outlineRect(s, Inset(r, 1, 1, 1, 1), premul(in), std::max(1, K(2)));
        }
        break;
    case Water:
        Round(s, r, 0, hot ? Rgb(217, 233, 251) : P.face, hot ? Rgb(217, 233, 251) : P.face, hot ? Rgb(187, 197, 217) : P.dark);
        break;
    case Glass:
        if (hot) Round(s, r, K(3), Rgb(234, 246, 253), Rgb(190, 230, 253), Rgb(60, 127, 177));
        else Round(s, r, K(3), Rgb(242, 242, 242), Rgb(207, 207, 207), isDefault ? Rgb(60, 127, 177) : Rgb(112, 112, 112));
        break;
    }
    return Inset(r, K(3), K(2), K(3), K(2));
}

Text ButtonText(int state) { return Make((state & Disabled) ? P.shadow : g_fam == Classic ? P.fg : Rgb(0, 0, 0)); }

void Entry(const Surface& s, IRect r)
{
    ::fill(s, r, Rgb(255, 255, 255));
    if (g_fam == Classic) { Bevel(s, r, false); return; }
    outlineRect(s, r, premul(g_fam == Xp ? Rgb(127, 157, 185) : Rgb(171, 173, 179)));
}

} // namespace Retro
} // namespace MsSkin
