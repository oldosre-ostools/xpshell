#include "msskin.h"
#include "skindraw.h"
#include "msskin_retro.h"
#include <algorithm>
#include <cmath>

namespace MsSkin {

namespace {

using namespace SkinDraw;

std::shared_ptr<Mss::Style> g_st;
double g_k = 1.0;
IRect g_picture;

using Mss::Gen;
const Mss::Style& St() { return *g_st; }
Gen G() { return g_st->gen; }
bool Xp() { return G() == Gen::XP; }
bool Glassy() { return G() == Gen::Vista || G() == Gen::Seven; }
bool Flat() { return G() == Gen::Ten; }

int K(double v) { return (int)std::lround(v * g_k); }
IRect Inset(IRect r, int l, int t, int rr, int b) { return IRect{ r.l + l, r.t + t, r.r - rr, r.b - b }; }

bool Draw(const Surface& s, IRect r, const char* cls, int part, int state, int alpha = 255)
{
    return St().Draw(s, r, cls, part, state, g_k, alpha);
}

RGBA Accent()
{
    RGBA a;
    if (platAccentColor(a)) { a.a = 255; return a; }
    return Flat() ? Rgb(0, 120, 215) : Rgb(116, 184, 252);   // Windows 10 blue; Windows 7 "Sky"
}

// Vista and 7 drew the taskbar and Start menu on the compositor's blurred glass. xpshell's
// windows are opaque, so the glass is its tint over a dark base: the style's own fill hint
// mixed with the accent colour, lighter at the top.
RGBA GlassBase()
{
    return St().ColorOr("TaskBar", 1, 0, Mss::TMT_FILLCOLORHINT, Rgb(48, 51, 66));
}

void Glass(const Surface& s, IRect r, double strength = 1.0)
{
    RGBA base = GlassBase(), acc = Accent();
    RGBA top = mix(base, acc, 0.42 * strength), mid = mix(base, acc, 0.30 * strength), bot = mix(shade(base, 0.8), acc, 0.22 * strength);
    top = shade(top, 1.18);
    drawGradient(s, r, GRAD_VERTICAL, { top, mid, bot });
    // a faint sheen across the upper half
    IRect hi{ r.l, r.t, r.r, r.t + r.h() / 2 };
    drawGradient(s, hi, GRAD_VERTICAL, { Rgb(255, 255, 255, 34), Rgb(255, 255, 255, 6) });
}

// ---- pixel shapes for the parts explorer.exe drew itself ----------------------------------


Text Make(RGBA c, Mss::Font f = UiFont())
{
    Text t;
    t.color = c;
    t.font = f;
    return t;
}

int XpButtonState(int state)
{
    if (state & Pressed) return 3;
    if (state & Hover) return 2;
    return 1;
}

} // namespace

// ---- setup -------------------------------------------------------------------------------

void Set(std::shared_ptr<Mss::Style> st, double scale) { g_st = std::move(st); g_k = scale; }
void SetRetro(const Rb::ThemeData* t) { Retro::Set(t, g_k); }
bool BoldTitle() { return Retro::On() || (g_st && g_st->gen == Mss::Gen::XP); }
bool Active() { return (bool)g_st || Retro::On(); }
Mss::Gen Gen() { return g_st ? g_st->gen : Mss::Gen::Vista; }
const Mss::Style& Style() { return *g_st; }
void SetScale(double scale) { g_k = scale; Retro::SetScale(scale); }

Mss::Font UiFont()
{
    if (Retro::On()) return Retro::UiFont();
    Mss::Font f;
    if (g_st && Xp()) { f.family = "Tahoma"; f.pt = 8; }
    else { f.family = "Segoe UI"; f.pt = 9; }
    return f;
}

// ---- taskbar --------------------------------------------------------------------------------

int BarHeight() { return Retro::On() ? Retro::BarHeight() : 0; }
bool TaskMetrics(int& top, int& bottom, int& gap, int& maxW, int& minW)
{
    return Retro::On() && Retro::TaskMetrics(top, bottom, gap, maxW, minW);
}
bool FloatingStart(int& w, int& h) { return Retro::On() && Retro::FloatingStart(w, h); }
void PaintFloatingStart(const Surface& s, IRect r, int state) { if (Retro::On()) Retro::PaintFloatingStart(s, r, state); }

int StartChrome() { return Retro::On() ? Retro::StartChrome() : 0; }

int StartWidth(int barH)
{
    if (Retro::On()) return Retro::StartWidth(barH);
    if (Xp()) return 0;
    if (Glassy()) return barH + K(14);
    return K(48);
}

void Bar(const Surface& s, IRect r)
{
    if (Retro::On()) return Retro::Bar(s, r);
    if (Xp()) { if (!Draw(s, r, "TaskBar", 1, 0)) ::fill(s, r, St().ColorOr("TaskBar", 1, 0, Mss::TMT_FILLCOLORHINT, Rgb(36, 94, 220))); return; }
    if (G() == Gen::Vista) { VistaBar(s, r); return; }
    if (Glassy()) { Glass(s, r); Draw(s, r, "TaskBar", 1, 0); return; }
    ::fill(s, r, Rgb(32, 32, 32));
}

const char* StartLabel() { if (Retro::On()) return Retro::StartLabel(); return Xp() ? "start" : ""; }

IRect StartButton(const Surface& s, IRect r, int state, int labelW)
{
    if (Retro::On()) return Retro::StartButton(s, r, state, labelW);
    if (Xp()) {
        int st = (state & (Pressed | Checked)) ? 3 : (state & Hover) ? 2 : 1;
        Draw(s, r, "Start::Button", 1, st);
        int m[4];
        if (!St().Margins("Start::Button", 1, st, Mss::TMT_CONTENTMARGINS, m)) { m[0] = 10; m[1] = 24; m[2] = 2; m[3] = 4; }
        IRect c = Inset(r, K(m[0]), K(m[2]), K(std::min(m[1], 12)), K(m[3]));
        double fs = std::min<double>(c.h() - K(2), K(18));
        Flag(s, c.l, c.t + (c.h() - fs) / 2, fs, true, RGBA{}, 0.25);
        IRect t = c;
        t.l += (int)fs + K(5);
        if (state & (Pressed | Checked)) { t.l += 1; t.t += 1; t.b += 1; }
        return t;
    }
    if (Glassy()) {
        int d = std::min(r.h() - K(2), r.w());
        IRect o{ r.l + (r.w() - d) / 2, r.t + (r.h() - d) / 2, 0, 0 };
        o.r = o.l + d; o.b = o.t + d;
        Orb(s, o, state & Hover, state & (Pressed | Checked));
        return IRect{};
    }
    // Windows 8-11: a flat square with the logo; hot and pressed are the task-button overlays.
    if (state & (Pressed | Checked)) { if (!Draw(s, r, "TaskBand2", 5, 3)) ::fill(s, r, Rgb(255, 255, 255, 22)); }
    else if (state & Hover) { if (!Draw(s, r, "TaskBand2", 5, 2)) ::fill(s, r, Rgb(255, 255, 255, 30)); }
    double fs = K(15);
    RGBA logo = (state & Hover) ? Accent() : Rgb(255, 255, 255);
    if (state & Hover) logo = mix(logo, Rgb(255, 255, 255), 0.35);
    Flag(s, r.l + (r.w() - fs) / 2, r.t + (r.h() - fs) / 2, fs, false, logo, 0);
    return IRect{};
}

Text StartText()
{
    if (Retro::On()) return Retro::StartText();
    Text t = Make(Rgb(255, 255, 255));
    if (!Xp()) return t;
    t.color = St().ColorOr("Start::Button", 1, 1, Mss::TMT_TEXTCOLOR, Rgb(255, 255, 255));
    if (!St().FontOf("Start::Button", 1, 1, t.font)) { t.font.family = "Franklin Gothic Medium"; t.font.pt = 14; t.font.italic = true; }
    t.font.bold = true;   // Franklin Gothic Medium is heavier than the fallbacks most systems have
    RGBA sh;
    if (St().Color("Start::Button", 1, 1, Mss::TMT_TEXTSHADOWCOLOR, sh)) {
        t.shadow = true;
        t.shadowColor = sh;
        const Mss::Value* off = St().Get("Start::Button", 1, 1, Mss::TMT_TEXTSHADOWOFFSET);
        t.dx = std::max(1, K(off && off->v.size() >= 2 ? off->v[0] * 0.5 : 1));
        t.dy = std::max(1, K(off && off->v.size() >= 2 ? off->v[1] * 0.5 : 1));
    }
    return t;
}

IRect TaskButton(const Surface& s, IRect r, int state, bool attention)
{
    if (Retro::On()) return Retro::TaskButton(s, r, state, attention);
    bool act = state & Checked, hot = state & Hover, down = state & Pressed;
    const char* cls = "TaskBand::Toolbar";
    int part = 1, st;
    if (G() == Gen::Seven) {
        cls = "TaskBand2"; part = 5;
        st = attention && !act ? 7 : act ? (down ? 6 : hot ? 5 : 4) : (down ? 3 : hot ? 2 : 1);
        Draw(s, r, cls, part, st);
    } else if (Flat()) {
        cls = "TaskBand2"; part = 5;
        if (attention && !act) Draw(s, r, cls, part, 4);
        if (act) {
            if (!Draw(s, r, cls, part, 2)) ::fill(s, r, Rgb(255, 255, 255, 30));
            if (hot) Draw(s, r, cls, part, 2);
            ::fill(s, IRect{ r.l + K(2), r.b - K(2), r.r - K(2), r.b }, Accent());
        } else if (down) Draw(s, r, cls, part, 3);
        else if (hot) Draw(s, r, cls, part, 2);
        else ::fill(s, IRect{ r.l + K(6), r.b - K(2), r.r - K(6), r.b }, Rgb(160, 160, 160, 200));   // running, not focused
        st = 1;
    } else {
        // XP and Vista: a toolbar button (normal, hot, pressed, -, checked, hot checked)
        st = act ? (hot ? 6 : 5) : down ? 3 : hot ? 2 : 1;
        if (attention && !act && St().HasClass("TaskBand")) Draw(s, r, "TaskBand", 2, 0);
        else Draw(s, r, cls, part, st);
    }
    int m[4];
    if (!St().Margins(cls, part, st, Mss::TMT_CONTENTMARGINS, m)) m[0] = m[1] = m[2] = m[3] = 0;
    IRect c = Inset(r, K(std::max(m[0], 4)), K(m[2]), K(std::max(m[1], 4)), K(m[3]));
    if (act && Xp()) { c.l += 1; c.t += 1; c.b += 1; }
    return c;
}

Text TaskText(int state)
{
    if (Retro::On()) return Retro::TaskText(state);
    Text t = Make(Rgb(255, 255, 255));
    const char* cls = G() == Gen::Seven || Flat() ? "TaskBand2" : "TaskBand::Toolbar";
    t.color = St().ColorOr(cls, G() == Gen::Seven || Flat() ? 5 : 1, 1, Mss::TMT_TEXTCOLOR, t.color);
    if (Xp()) {
        St().FontOf("TaskBand::Toolbar", 0, 0, t.font);
        t.shadow = false;
    } else if (Glassy()) {
        t.shadow = true;   // Aero's glow behind light text on glass, approximated by a dark offset copy
        t.shadowColor = Rgb(0, 0, 0, 110);
    }
    (void)state;
    return t;
}

void Tray(const Surface& s, IRect r)
{
    if (Retro::On()) return Retro::Tray(s, r);
    if (Flat()) return;
    Draw(s, r, "TrayNotifyHoriz::TrayNotify", 1, 0);
}

Text ClockText()
{
    if (Retro::On()) return Retro::ClockText();
    Text t = Make(Rgb(255, 255, 255));
    t.color = St().ColorOr("TrayNotify::Clock", 1, 1, Mss::TMT_TEXTCOLOR, t.color);
    if (Xp()) St().FontOf("TrayNotify::Clock", 0, 0, t.font);
    if (Glassy()) { t.shadow = true; t.shadowColor = Rgb(0, 0, 0, 110); }
    return t;
}

void Chevron(const Surface& s, IRect r, bool expanded, int state)
{
    if (Retro::On()) return Retro::Chevron(s, r, expanded, state);
    const char* cls = expanded ? "TrayNotifyHorizOpen::Button" : "TrayNotifyHoriz::Button";
    int st = XpButtonState(state);
    bool own = St().HasClass(cls);
    if (own && Draw(s, r, cls, 1, st)) return;
    if (state & Hover) ::fill(s, r, Rgb(255, 255, 255, 30));
    Chevrons(s, r, !expanded, Rgb(255, 255, 255), g_k);
}

// ---- Start panel -------------------------------------------------------------------------------

int PanelHeaderHeight() { if (Retro::On()) return Retro::PanelHeaderHeight(); return Xp() ? K(60) : Glassy() ? K(56) : K(48); }

void PanelBackground(const Surface& s, IRect all)
{
    if (Retro::On()) return Retro::PanelBackground(s, all);
    if (Xp()) { ::fill(s, all, St().ColorOr("StartPanel", 8, 0, Mss::TMT_FILLCOLORHINT, Rgb(37, 119, 223))); return; }
    if (Glassy()) {
        Glass(s, all, 1.1);
        outlineRect(s, all, premul(Rgb(0, 0, 0, 140)));
        outlineRect(s, Inset(all, 1, 1, 1, 1), premul(Rgb(255, 255, 255, 60)));
        return;
    }
    ::fill(s, all, Rgb(43, 43, 43));
    outlineRect(s, all, premul(Rgb(70, 70, 70)));
}

IRect PanelPicture() { return Retro::On() ? IRect{} : g_picture; }
bool FrameTitles() { return !Retro::On() && Glassy(); }

IRect PanelHeader(const Surface& s, IRect r)
{
    if (Retro::On()) return Retro::PanelHeader(s, r);
    g_picture = IRect{};
    if (Xp()) {
        Draw(s, r, "StartPanel", 1, 0);
        return Inset(r, K(14), 0, K(10), 0);
    }
    if (Glassy()) {
        // Vista and 7 have no header bar: the user's picture frame floats on the glass.
        int d = std::min(r.h() - K(6), K(48));
        IRect f{ r.r - K(12) - d, r.t + (r.h() - d) / 2, r.r - K(12), r.t + (r.h() - d) / 2 + d };
        if (!Draw(s, f, "StartPanel", 10, 0)) {
            ::fill(s, f, Rgb(255, 255, 255, 40));
            outlineRect(s, f, premul(Rgb(255, 255, 255, 120)));
        }
        int m[4];
        if (!St().Margins("StartPanel", 10, 0, Mss::TMT_SIZINGMARGINS, m)) m[0] = m[1] = m[2] = m[3] = 6;
        int in = std::max(K(5), K(std::min({ m[0], m[1], m[2], m[3] }) * 0.6));
        g_picture = Inset(f, in, in, in, in);
        return IRect{ r.l + K(14), r.t, f.l - K(8), r.b };
    }
    ::fill(s, r, Rgb(31, 31, 31));
    return Inset(r, K(16), 0, K(10), 0);
}

Text HeaderText()
{
    if (Retro::On()) return Retro::HeaderText();
    Text t = Make(Rgb(255, 255, 255));
    if (Xp()) {
        t.color = St().ColorOr("StartPanel", 1, 0, Mss::TMT_TEXTCOLOR, t.color);
        if (!St().FontOf("StartPanel", 1, 0, t.font)) { t.font.family = "Franklin Gothic Medium"; t.font.pt = 14; }
        t.font.bold = true;
        RGBA sh;
        if (St().Color("StartPanel", 1, 0, Mss::TMT_TEXTSHADOWCOLOR, sh)) { t.shadow = true; t.shadowColor = sh; t.dx = t.dy = std::max(1, K(1)); }
    } else {
        t.font.pt = 12;
        if (Glassy()) { t.shadow = true; t.shadowColor = Rgb(0, 0, 0, 120); }
    }
    return t;
}

void PanelColumns(const Surface& s, IRect left, IRect right)
{
    if (Retro::On()) return Retro::PanelColumns(s, left, right);
    if (Xp()) {
        Draw(s, left, "StartPanel", 4, 0);
        Draw(s, right, "StartPanel", 6, 0);
        return;
    }
    if (G() == Gen::Vista) {
        IRect l = Inset(left, K(4), K(2), K(2), K(2));
        if (!Draw(s, l, "StartPanel", 4, 0)) ::fill(s, l, Rgb(255, 255, 255));
        Draw(s, Inset(right, 0, K(2), K(4), K(2)), "StartPanel", 6, 0);
        return;
    }
    if (G() == Gen::Seven) {
        IRect l = Inset(left, K(4), K(2), K(2), K(2));
        if (!Draw(s, l, "StartPanelPriv", 6, 0)) ::fill(s, l, Rgb(255, 255, 255));
        return;
    }
    ::fill(s, right, Rgb(36, 36, 36));
}

void PanelItem(const Surface& s, IRect r, bool hot, bool right)
{
    if (Retro::On()) return Retro::PanelItem(s, r, hot, right);
    if (!hot) return;
    if (Xp()) { ::fill(s, r, St().Sys("Highlight", Rgb(49, 106, 197))); return; }
    if (Glassy()) {
        if (!right) {
            if (!Draw(s, r, "StartMenu::ListView", 1, 2) && !Draw(s, r, "Explorer::ListView", 1, 2))
                ::fill(s, r, mix(Rgb(255, 255, 255), Accent(), 0.3));
        } else if (!Draw(s, r, "StartMenu::Toolbar", 1, 2)) {
            ::fill(s, r, Rgb(255, 255, 255, 50));
            outlineRect(s, r, premul(Rgb(255, 255, 255, 90)));
        }
        return;
    }
    ::fill(s, r, Rgb(255, 255, 255, 26));
}

Text PanelText(bool hot, bool right)
{
    if (Retro::On()) return Retro::PanelText(hot, right);
    if (Xp()) {
        if (hot) return Make(St().Sys("HilightText", Rgb(255, 255, 255)));
        return Make(St().ColorOr("StartPanel", right ? 6 : 4, 0, Mss::TMT_TEXTCOLOR, right ? Rgb(10, 36, 106) : Rgb(0, 0, 0)));
    }
    if (Glassy()) {
        if (right) { Text t = Make(Rgb(255, 255, 255)); t.shadow = true; t.shadowColor = Rgb(0, 0, 0, 110); return t; }
        return Make(St().ColorOr(G() == Gen::Vista ? "StartPanel" : "StartPanelPriv", G() == Gen::Vista ? 4 : 6, 0,
                                 Mss::TMT_TEXTCOLOR, Rgb(0, 0, 0)));
    }
    return Make(Rgb(255, 255, 255));
}

void PanelSeparator(const Surface& s, int x1, int x2, int y, bool right)
{
    if (Retro::On()) return Retro::PanelSeparator(s, x1, x2, y, right);
    if (Xp() || G() == Gen::Vista) {
        int w, h;
        St().ImageSize("StartPanel", right ? 7 : 5, 0, w, h);
        if (h > 0) {
            int hh = std::max(1, K(h));
            const Image* im = St().StateImage("StartPanel", right ? 7 : 5, 0);
            if (im) { drawScaled(s, *im, IRect{ x1, y - hh / 2, x2, y - hh / 2 + hh }); return; }
        }
    }
    if (Flat()) { ::fill(s, IRect{ x1, y, x2, y + 1 }, Rgb(70, 70, 70)); return; }
    if (right || G() == Gen::Vista) {
        ::fill(s, IRect{ x1, y, x2, y + 1 }, Rgb(0, 0, 0, 60));
        ::fill(s, IRect{ x1, y + 1, x2, y + 2 }, Rgb(255, 255, 255, 50));
    } else {
        ::fill(s, IRect{ x1, y, x2, y + 1 }, Rgb(214, 229, 245));
    }
}

void PanelFooter(const Surface& s, IRect r)
{
    if (Retro::On()) return Retro::PanelFooter(s, r);
    if (Xp()) { Draw(s, r, "StartPanel", 8, 0); return; }
    if (Flat()) ::fill(s, Inset(r, 1, 0, 1, 1), Rgb(31, 31, 31));
}

void PanelFooterButton(const Surface& s, IRect r, bool hot)
{
    if (Retro::On()) return Retro::PanelFooterButton(s, r, hot);
    if (Xp()) {
        // The log-off buttons' art is the frame behind each icon.
        int w, h;
        St().ImageSize("StartPanel", 9, hot ? 2 : 1, w, h);
        if (w > 0 && h > 0) {
            int iw = K(w), ih = K(h);
            IRect f{ r.l + K(2), r.t + (r.h() - ih) / 2, r.l + K(2) + iw, r.t + (r.h() - ih) / 2 + ih };
            if (hot) Draw(s, f, "StartPanel", 9, 2);
        }
        if (hot) ::fill(s, r, Rgb(255, 255, 255, 36));
        return;
    }
    if (!hot) return;
    if (Glassy()) {
        if (!Draw(s, r, "StartMenu::Toolbar", 1, 2)) { ::fill(s, r, Rgb(255, 255, 255, 50)); outlineRect(s, r, premul(Rgb(255, 255, 255, 90))); }
        return;
    }
    ::fill(s, r, Rgb(255, 255, 255, 26));
}

Text FooterText(bool hot)
{
    if (Retro::On()) return Retro::FooterText(hot);
    Text t = Make(Rgb(255, 255, 255));
    if (Xp()) t.color = St().ColorOr("StartPanel", 8, 0, Mss::TMT_TEXTCOLOR, t.color);
    if (Glassy()) { t.shadow = true; t.shadowColor = Rgb(0, 0, 0, 110); }
    (void)hot;
    return t;
}

bool AllPrograms(const Surface& s, IRect r, bool hot, IRect& arrow)
{
    if (Retro::On()) return Retro::AllPrograms(s, r, hot, arrow);
    arrow = IRect{};
    if (Xp()) {
        if (hot) ::fill(s, r, St().Sys("Highlight", Rgb(49, 106, 197)));
        else Draw(s, r, "StartPanel", 2, 0);
    } else {
        PanelItem(s, r, hot, false);
    }
    if (!Xp() && G() != Gen::Vista) return false;
    int w, h;
    St().ImageSize("StartPanel", 3, hot ? 2 : 1, w, h);
    if (w <= 0) return false;
    int aw = K(w), ah = K(h);
    arrow = IRect{ r.r - K(8) - aw, r.t + (r.h() - ah) / 2, r.r - K(8), r.t + (r.h() - ah) / 2 + ah };
    Draw(s, arrow, "StartPanel", 3, hot ? 2 : 1);
    return true;
}

// ---- menus ---------------------------------------------------------------------------------

void MenuBackground(const Surface& s, IRect r)
{
    if (Retro::On()) return Retro::MenuBackground(s, r);
    if (Xp()) {
        ::fill(s, r, St().Sys("Menu", Rgb(255, 255, 255)));
        outlineRect(s, r, premul(St().Sys("BtnShadow", Rgb(172, 168, 153))));
        return;
    }
    if (!Draw(s, r, "Menu", 9, 0)) ::fill(s, r, Rgb(240, 240, 240));
    if (!Draw(s, r, "Menu", 10, 0)) outlineRect(s, r, premul(Rgb(151, 151, 151)));
    // the icon gutter of Vista and 7
    int w, h;
    St().ImageSize("Menu", 13, 0, w, h);
    if (w > 0 && !Flat()) {
        int x = r.l + MenuInset() + K(25);
        Draw(s, IRect{ x, r.t + MenuInset(), x + std::max(1, K(w)), r.b - MenuInset() }, "Menu", 13, 0);
    }
}

int MenuInset() { if (Retro::On()) return Retro::MenuInset(); return Xp() ? K(3) : K(3); }

void MenuItem(const Surface& s, IRect r, bool hot, bool disabled)
{
    if (Retro::On()) return Retro::MenuItem(s, r, hot, disabled);
    if (!hot) return;
    if (Xp()) { if (!disabled) ::fill(s, r, St().Sys("MenuHilight", St().Sys("Highlight", Rgb(49, 106, 197)))); return; }
    if (!Draw(s, r, "Menu", 14, disabled ? 4 : 2)) ::fill(s, r, mix(Rgb(255, 255, 255), Accent(), 0.25));
}

Text MenuText(bool hot, bool disabled)
{
    if (Retro::On()) return Retro::MenuText(hot, disabled);
    if (Xp()) {
        if (disabled) return Make(St().Sys("GrayText", Rgb(172, 168, 153)));
        return Make(hot ? St().Sys("HilightText", Rgb(255, 255, 255)) : St().Sys("MenuText", Rgb(0, 0, 0)));
    }
    int st = disabled ? (hot ? 4 : 3) : hot ? 2 : 1;
    return Make(St().ColorOr("Menu", 14, st, Mss::TMT_TEXTCOLOR, disabled ? Rgb(109, 109, 109) : Rgb(0, 0, 0)));
}

void MenuSeparator(const Surface& s, IRect r)
{
    if (Retro::On()) return Retro::MenuSeparator(s, r);
    int y = r.t + r.h() / 2;
    if (Xp()) { ::fill(s, IRect{ r.l + K(2), y, r.r - K(2), y + 1 }, St().Sys("BtnShadow", Rgb(172, 168, 153))); return; }
    int w, h;
    St().ImageSize("Menu", 15, 0, w, h);
    if (h > 0) {
        int hh = std::max(1, K(h)), x = Flat() ? r.l + K(4) : r.l + K(26);
        Draw(s, IRect{ x, y - hh / 2, r.r - K(2), y - hh / 2 + hh }, "Menu", 15, 0);
        return;
    }
    ::fill(s, IRect{ r.l + K(26), y, r.r - K(2), y + 1 }, Rgb(215, 215, 215));
}

void MenuScroll(const Surface& s, IRect r, bool up, bool enabled, bool hot)
{
    if (Retro::On()) return Retro::MenuScroll(s, r, up, enabled, hot);
    if (hot && enabled) MenuItem(s, r, true, false);
    Text t = MenuText(false, !enabled);
    Triangle(s, r.l + r.w() / 2.0, r.t + r.h() / 2.0, K(5), up, t.color);
}

// ---- tooltip --------------------------------------------------------------------------------

void Tooltip(const Surface& s, IRect r)
{
    if (Retro::On()) return Retro::Tooltip(s, r);
    if (Xp() || !Draw(s, r, "Tooltip", 1, 0)) {
        ::fill(s, r, St().Sys("InfoBk", Rgb(255, 255, 225)));
        outlineRect(s, r, premul(Rgb(0, 0, 0)));
    }
}

Text TipText()
{
    if (Retro::On()) return Retro::TipText();
    if (Xp()) return Make(St().Sys("InfoText", Rgb(0, 0, 0)));
    return Make(St().ColorOr("Tooltip", 1, 0, Mss::TMT_TEXTCOLOR, Rgb(87, 87, 87)));
}

// ---- dialogs ----------------------------------------------------------------------------------

void DialogBackground(const Surface& s, IRect r)
{
    if (Retro::On()) return Retro::DialogBackground(s, r);
    if (Xp()) { ::fill(s, r, St().Sys("Btnface", Rgb(236, 233, 216))); return; }
    ::fill(s, r, St().ColorOr("TaskDialog", 1, 0, Mss::TMT_FILLCOLOR, Rgb(255, 255, 255)));
}

void DialogFrame(const Surface& s, IRect r)
{
    if (Retro::On()) return Retro::DialogFrame(s, r);
    int b = K(3);
    if (Xp()) {
        // XP's window frame pieces: left, right and bottom edges of an active window.
        bool l = Draw(s, IRect{ r.l, r.t, r.l + b, r.b }, "Window", 7, 1);
        Draw(s, IRect{ r.r - b, r.t, r.r, r.b }, "Window", 8, 1);
        Draw(s, IRect{ r.l, r.b - b, r.r, r.b }, "Window", 9, 1);
        if (!l) outlineRect(s, r, premul(Rgb(0, 84, 227)), b);
        return;
    }
    if (Glassy()) {
        Image ring;
        ring.alloc(r.w(), r.h());
        Surface rs = surfaceOf(ring, r.l, r.t);
        Glass(rs, r);
        for (IRect e : { IRect{ r.l, r.t, r.l + b, r.b }, IRect{ r.r - b, r.t, r.r, r.b }, IRect{ r.l, r.b - b, r.r, r.b }, IRect{ r.l, r.t, r.r, r.t + b } }) {
            Surface es = s.clipped(e);
            blit(es, ring, r.l, r.t);
        }
        outlineRect(s, r, premul(Rgb(0, 0, 0, 150)));
        return;
    }
    outlineRect(s, r, premul(Accent()));
}

int DialogTitleHeight()
{
    if (Retro::On()) return Retro::DialogTitleHeight();
    if (Xp()) {
        int w, h;
        St().ImageSize("Window", 1, 1, w, h);
        return std::max(K(22), K(h > 0 ? h : 25) - K(3));
    }
    return K(26);
}

void DialogTitle(const Surface& s, IRect r)
{
    if (Retro::On()) return Retro::DialogTitle(s, r);
    if (Xp()) {
        IRect full{ r.l - K(3), r.t - K(3), r.r + K(3), r.b };
        if (!Draw(s, full, "Window", 1, 1)) ::fill(s, full, St().Sys("ActiveCaption", Rgb(0, 84, 227)));
        return;
    }
    if (Glassy()) { Glass(s, IRect{ r.l - K(3), r.t - K(3), r.r + K(3), r.b }); return; }
    ::fill(s, r, Rgb(255, 255, 255));
}

Text DialogTitleText()
{
    if (Retro::On()) return Retro::DialogTitleText();
    if (Xp()) {
        Text t = Make(St().ColorOr("Window", 1, 1, Mss::TMT_TEXTCOLOR, Rgb(255, 255, 255)));
        t.font.family = "Trebuchet MS";
        t.font.pt = 10;
        t.font.bold = true;
        RGBA sh;
        if (St().Color("Window", 1, 1, Mss::TMT_TEXTSHADOWCOLOR, sh)) { t.shadow = true; t.shadowColor = sh; }
        return t;
    }
    if (Glassy()) { Text t = Make(Rgb(0, 0, 0)); return t; }
    return Make(Rgb(0, 0, 0));
}

Text DialogText()
{
    if (Retro::On()) return Retro::DialogText();
    if (Xp()) return Make(St().Sys("BtnText", Rgb(0, 0, 0)));
    return Make(Rgb(0, 0, 0));
}

IRect Button(const Surface& s, IRect r, int state, bool isDefault)
{
    if (Retro::On()) return Retro::Button(s, r, state, isDefault);
    int st = (state & Pressed) ? 3 : (state & Hover) ? 2 : (state & Disabled) ? 4 : isDefault ? 5 : 1;
    if (!Draw(s, r, "Button", 1, st)) {
        ::fill(s, r, Rgb(225, 225, 225));
        outlineRect(s, r, premul(isDefault ? Accent() : Rgb(173, 173, 173)));
    }
    int m[4];
    if (!St().Margins("Button", 1, st, Mss::TMT_CONTENTMARGINS, m)) m[0] = m[1] = m[2] = m[3] = 3;
    return Inset(r, K(m[0]), K(m[2]), K(m[1]), K(m[3]));
}

Text ButtonText(int state)
{
    if (Retro::On()) return Retro::ButtonText(state);
    int st = (state & Disabled) ? 4 : 1;
    return Make(St().ColorOr("Button", 1, st, Mss::TMT_TEXTCOLOR, Rgb(0, 0, 0)));
}

void Entry(const Surface& s, IRect r)
{
    if (Retro::On()) return Retro::Entry(s, r);
    if (Draw(s, r, "Edit", 1, 1)) return;
    ::fill(s, r, Rgb(255, 255, 255));
    outlineRect(s, r, premul(St().ColorOr("Edit", 1, 1, Mss::TMT_BORDERCOLOR, Xp() ? Rgb(127, 157, 185) : Rgb(171, 173, 179))));
}

} // namespace MsSkin
