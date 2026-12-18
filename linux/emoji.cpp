// The emoji picker (Win+. or Win+;), like Windows 10's emoji panel: type to search, pick a
// category, choose a skin tone; the emoji is typed into the window that had the focus.
//
// The panel holds the keyboard while it is open (an override-redirect window with a grab), so
// the window manager's focus never leaves the application. Typing uses XTest: each code point
// is mapped for a moment onto a spare keycode as its Unicode keysym, then pressed.
#include "xp.h"
#include "skin.h"
#include "../common/emoji.h"
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>
#include <map>
#include <unistd.h>

namespace {

const int kCols = 8;

class Picker : public XWin {
public:
    std::string query;
    int tab = 1;                 // index into Emoji::Tabs()
    std::vector<int> shown;      // emoji indices in the grid
    int hot = -1, sel = 0;       // hovered and keyboard-selected cells
    int hotTab = -1, hotTone = -1;
    int scroll = 0;              // first visible row

    int Cell() const { return S(40); }
    int M() const { return S(8); }
    Rect SearchR() const { return Rect{ M(), M(), w - 2 * M(), S(28) }; }
    Rect TabsR() const { return Rect{ M(), M() + S(34), w - 2 * M(), S(32) }; }
    Rect GridR() const { int t = M() + S(70); return Rect{ M(), t, kCols * Cell(), h - t - S(36) }; }
    Rect FooterR() const { return Rect{ M(), h - S(32), w - 2 * M(), S(26) }; }
    int Rows() const { return std::max(1, GridR().h / Cell()); }
    int TotalRows() const { return ((int)shown.size() + kCols - 1) / kCols; }
    Rect TabR(int i) const
    {
        Rect t = TabsR();
        int n = (int)Emoji::Tabs().size(), tw = t.w / n;
        return Rect{ t.x + i * tw, t.y, tw, t.h };
    }
    Rect ToneR(int i) const   // 0: no tone, 1..5
    {
        Rect f = FooterR();
        int d = S(20);
        return Rect{ f.right() - (6 - i) * (d + S(4)), f.y + (f.h - d) / 2, d, d };
    }
    Rect CellR(int i) const
    {
        Rect g = GridR();
        int row = i / kCols - scroll, col = i % kCols;
        return Rect{ g.x + col * Cell(), g.y + row * Cell(), Cell(), Cell() };
    }

    void Refill()
    {
        shown = query.empty() ? Emoji::InGroup(Emoji::Tabs()[tab].group) : Emoji::Search(query);
        sel = 0;
        scroll = 0;
        hot = -1;
    }

    void EnsureVisible()
    {
        int row = sel / kCols;
        if (row < scroll) scroll = row;
        if (row >= scroll + Rows()) scroll = row - Rows() + 1;
    }

    void paint(cairo_t* cr) override;
    void onEvent(XEvent& ev) override;
    void Pick(int i);
    void Close();
};

Picker* g_picker = nullptr;

// Rendered emoji, by text and size: pango and the colour font are slow enough to keep them.
cairo_surface_t* Glyph(const std::string& text, int px)
{
    static std::map<std::string, cairo_surface_t*> cache;
    std::string key = text + "@" + std::to_string(px);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    int box = px * 3 / 2;
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, box, box);
    cairo_t* cr = cairo_create(s);
    PangoLayout* l = pango_cairo_create_layout(cr);
    PangoFontDescription* fd = pango_font_description_from_string("Noto Color Emoji, Segoe UI Emoji, Twemoji, emoji");
    pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
    pango_layout_set_font_description(l, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(l, text.c_str(), -1);
    int tw, th;
    pango_layout_get_pixel_size(l, &tw, &th);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_move_to(cr, (box - tw) / 2.0, (box - th) / 2.0);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
    cairo_destroy(cr);
    cache[key] = s;
    return s;
}

void DrawGlyph(cairo_t* cr, const std::string& text, const Rect& r, int px)
{
    cairo_surface_t* g = Glyph(text, px);
    int box = cairo_image_surface_get_width(g);
    cairo_set_source_surface(cr, g, r.x + (r.w - box) / 2, r.y + (r.h - box) / 2);
    cairo_paint(cr);
}

void Picker::paint(cairo_t* cr)
{
    Rect all{ 0, 0, w, h };
    bool gtk = Skin::Gtk();
    if (gtk) Skin::MenuBackground(cr, all);
    else {
        Draw::Fill(cr, all, C(0xFFFFFF));
        cairo_set_source_rgb(cr, 0xAC / 255.0, 0xA8 / 255.0, 0x99 / 255.0);
        cairo_rectangle(cr, 0.5, 0.5, w - 1, h - 1);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
    }
    Rgb fg = gtk ? Skin::MenuText(false, false) : C(0x000000), dim = gtk ? Skin::MenuText(false, true) : C(0x808080);

    // search box
    Rect sr = SearchR();
    if (gtk) Skin::Entry(cr, sr);
    else {
        Draw::Fill(cr, sr, C(0xFFFFFF));
        cairo_set_source_rgb(cr, 0x7F / 255.0, 0x9D / 255.0, 0xB9 / 255.0);
        cairo_rectangle(cr, sr.x + 0.5, sr.y + 0.5, sr.w - 1, sr.h - 1);
        cairo_stroke(cr);
    }
    Rect tr{ sr.x + S(8), sr.y, sr.w - S(16), sr.h };
    if (query.empty()) Draw::Text(cr, "Type to search for an emoji", tr, S(12), C(0x808080));
    else {
        Draw::Text(cr, query, tr, S(12), C(0x000000));
        int cx = tr.x + Draw::TextWidth(cr, query, S(12)) + 1;
        Draw::VLine(cr, cx, tr.y + S(6), tr.bottom() - S(6), C(0x000000));
    }

    // category tabs (dimmed while searching)
    for (int i = 0; i < (int)Emoji::Tabs().size(); ++i) {
        Rect r = TabR(i);
        bool on = query.empty() && i == tab;
        if (i == hotTab || on) Skin::Gtk() ? Skin::MenuItem(cr, Rect{ r.x + 1, r.y, r.w - 2, r.h }, true, false)
                                           : Draw::Fill(cr, Rect{ r.x + 1, r.y, r.w - 2, r.h }, on ? C(0xC1D2EE) : C(0xE8EEF8));
        if (on) Draw::Fill(cr, Rect{ r.x + S(4), r.bottom() - S(3), r.w - S(8), S(3) }, C(0x316AC5));
        DrawGlyph(cr, Emoji::Tabs()[i].symbol, r, S(18));
    }

    // the grid
    Rect g = GridR();
    cairo_save(cr);
    cairo_rectangle(cr, g.x, g.y, g.w + S(8), g.h);
    cairo_clip(cr);
    int tone = Emoji::Tone();
    for (int i = scroll * kCols; i < (int)shown.size() && i < (scroll + Rows() + 1) * kCols; ++i) {
        Rect r = CellR(i);
        if (i == hot || i == sel) {
            Rect hr{ r.x + 1, r.y + 1, r.w - 2, r.h - 2 };
            if (gtk) Skin::MenuItem(cr, hr, true, false);
            else Draw::RoundFill(cr, hr, S(3), i == sel ? C(0xC1D2EE) : C(0xE8EEF8), C(0x316AC5));
        }
        DrawGlyph(cr, Emoji::Text(shown[i], tone), r, S(24));
    }
    cairo_restore(cr);
    if (shown.empty()) {
        std::string msg = query.empty() ? "Emoji you use will show up here." : "No emoji found";
        Draw::Text(cr, msg, g, S(12), dim, Draw::Center);
    }
    // scroll bar
    if (TotalRows() > Rows()) {
        int th = std::max(S(20), g.h * Rows() / TotalRows());
        int ty = g.y + (g.h - th) * scroll / std::max(1, TotalRows() - Rows());
        Draw::RoundFill(cr, Rect{ g.right() + S(2), ty, S(4), th }, S(2), dim, dim);
    }

    // footer: the selected emoji's name, then the skin tones
    Rect f = FooterR();
    int cur = hot >= 0 ? hot : sel;
    if (cur >= 0 && cur < (int)shown.size())
        Draw::Text(cr, Emoji::Name(shown[cur]), Rect{ f.x, f.y, ToneR(0).x - f.x - S(6), f.h }, S(11), fg);
    static const uint32_t tones[6] = { 0xFFCC22, 0xF7DECE, 0xF3D2A2, 0xD5AB88, 0xAF7E57, 0x7C533E };
    for (int i = 0; i < 6; ++i) {
        Rect r = ToneR(i);
        Draw::RoundFill(cr, r, r.w / 2.0, C(tones[i]), i == tone ? C(0x316AC5) : C(0x808080));
        if (i == tone || i == hotTone) {
            cairo_set_source_rgb(cr, 0x31 / 255.0, 0x6A / 255.0, 0xC5 / 255.0);
            cairo_set_line_width(cr, i == tone ? 2 : 1);
            cairo_arc(cr, r.x + r.w / 2.0, r.y + r.h / 2.0, r.w / 2.0 + S(2), 0, 2 * M_PI);
            cairo_stroke(cr);
        }
    }
}

// Types the text into whatever window has the keyboard focus.
void TypeText(const std::string& text)
{
    std::vector<unsigned> cps = Emoji::CodePoints(text);
    int minKc, maxKc, per;
    XDisplayKeycodes(dpy, &minKc, &maxKc);
    KeySym* map = XGetKeyboardMapping(dpy, (KeyCode)minKc, maxKc - minKc + 1, &per);
    std::vector<int> spare;   // keycodes with nothing on them, from the top
    for (int kc = maxKc; kc >= minKc && spare.size() < cps.size(); --kc) {
        bool empty = true;
        for (int j = 0; j < per; ++j) if (map[(kc - minKc) * per + j] != NoSymbol) { empty = false; break; }
        if (empty) spare.push_back(kc);
    }
    XFree(map);
    if (spare.size() < cps.size()) return;
    for (size_t i = 0; i < cps.size(); ++i) {
        KeySym ks = cps[i] < 0x100 ? cps[i] : 0x1000000 | cps[i];
        KeySym syms[2] = { ks, ks };
        XChangeKeyboardMapping(dpy, spare[i], 2, syms, 1);
    }
    XSync(dpy, False);
    usleep(40000);   // let clients see the new mapping before the keys arrive
    for (size_t i = 0; i < cps.size(); ++i) {
        XTestFakeKeyEvent(dpy, spare[i], True, CurrentTime);
        XTestFakeKeyEvent(dpy, spare[i], False, CurrentTime);
    }
    XSync(dpy, False);
    // put the keycodes back once the keys have been read
    Timers::Add(400, [spare] {
        KeySym none[1] = { NoSymbol };
        for (int kc : spare) XChangeKeyboardMapping(dpy, kc, 1, none, 1);
        XSync(dpy, False);
    });
}

void Picker::Close()
{
    XUngrabKeyboard(dpy, CurrentTime);
    XUngrabPointer(dpy, CurrentTime);
    g_picker = nullptr;
    delete this;   // XWin's destructor destroys the window
    XSync(dpy, False);
}

void Picker::Pick(int i)
{
    if (i < 0 || i >= (int)shown.size()) return;
    int e = shown[i];
    std::string text = Emoji::Text(e, Emoji::Toned(e) ? Emoji::Tone() : 0);
    Emoji::Used(e);
    Close();
    TypeText(text);
}

void Picker::onEvent(XEvent& ev)
{
    switch (ev.type) {
    case MotionNotify: {
        int x = ev.xmotion.x, y = ev.xmotion.y;
        int h0 = hot, t0 = hotTab, o0 = hotTone;
        hot = hotTab = hotTone = -1;
        Rect g = GridR();
        if (g.contains(x, y)) {
            int i = (scroll + (y - g.y) / Cell()) * kCols + (x - g.x) / Cell();
            if (i < (int)shown.size()) hot = i;
        }
        for (int i = 0; i < (int)Emoji::Tabs().size(); ++i) if (TabR(i).contains(x, y)) hotTab = i;
        for (int i = 0; i < 6; ++i) if (ToneR(i).contains(x, y)) hotTone = i;
        if (h0 != hot || t0 != hotTab || o0 != hotTone) redraw();
        break;
    }
    case ButtonPress: {
        int x = ev.xbutton.x, y = ev.xbutton.y;
        if (ev.xbutton.button == 4 || ev.xbutton.button == 5) {
            int d = ev.xbutton.button == 4 ? -1 : 1;
            scroll = std::clamp(scroll + d, 0, std::max(0, TotalRows() - Rows()));
            redraw();
            break;
        }
        if (x < 0 || y < 0 || x >= w || y >= h) { Close(); return; }   // a click elsewhere
        if (hot >= 0) { Pick(hot); return; }
        if (hotTab >= 0) { tab = hotTab; query.clear(); Refill(); redraw(); }
        if (hotTone >= 0) { Emoji::SetTone(hotTone); redraw(); }
        break;
    }
    case KeyPress: {
        char buf[32] = {};
        KeySym ks;
        int n = XLookupString(&ev.xkey, buf, sizeof buf - 1, &ks, nullptr);
        int count = (int)shown.size();
        switch (ks) {
        case XK_Escape: Close(); return;
        case XK_Return: case XK_KP_Enter: Pick(sel); return;
        case XK_Left: if (sel > 0) --sel; break;
        case XK_Right: if (sel + 1 < count) ++sel; break;
        case XK_Up: if (sel >= kCols) sel -= kCols; break;
        case XK_Down: if (sel + kCols < count) sel += kCols; else if (count) sel = count - 1; break;
        case XK_Tab: case XK_ISO_Left_Tab: {
            int nt = (int)Emoji::Tabs().size();
            tab = (tab + ((ev.xkey.state & ShiftMask) ? nt - 1 : 1)) % nt;
            query.clear();
            Refill();
            break;
        }
        case XK_BackSpace:
            if (!query.empty()) {
                // remove the last UTF-8 character
                size_t k = query.size() - 1;
                while (k > 0 && (query[k] & 0xC0) == 0x80) --k;
                query.erase(k);
                Refill();
            }
            break;
        case XK_Super_L: case XK_Super_R: return;
        default:
            if (n > 0 && (unsigned char)buf[0] >= 0x20 && !(ev.xkey.state & (ControlMask | Mod1Mask))) {
                query += std::string(buf, n);
                Refill();
            }
        }
        EnsureVisible();
        hot = -1;
        redraw();
        break;
    }
    }
}

} // namespace

namespace EmojiPicker {

void Toggle()
{
    if (g_picker) { g_picker->Close(); return; }
    Picker* p = new Picker();
    g_picker = p;
    if (Emoji::InGroup(Emoji::RECENT).empty()) p->tab = 1;
    else p->tab = 0;
    p->Refill();
    int pw = S(8) * 2 + kCols * S(40) + S(8), ph = S(400);
    // near the pointer, like the panel opening by the caret, kept on screen
    Window rr, cr;
    int px = 0, py = 0, wx, wy;
    unsigned mask;
    XQueryPointer(dpy, root, &rr, &cr, &px, &py, &wx, &wy, &mask);
    Rect scr = X::ScreenRect();
    int x = std::clamp(px - pw / 2, scr.x, scr.right() - pw), y = py + S(16);
    if (y + ph > scr.bottom()) y = std::max(scr.y, py - ph - S(16));
    p->create(x, y, pw, ph, true, ButtonPressMask | PointerMotionMask | KeyPressMask);
    p->show();
    XRaiseWindow(dpy, p->win);
    for (int i = 0; i < 20; ++i) {
        if (XGrabPointer(dpy, p->win, True, ButtonPressMask | PointerMotionMask, GrabModeAsync, GrabModeAsync,
                         None, None, CurrentTime) == GrabSuccess) break;
        usleep(5000);
    }
    XGrabKeyboard(dpy, p->win, True, GrabModeAsync, GrabModeAsync, CurrentTime);
    p->redraw();
}

bool IsOpen() { return g_picker != nullptr; }

} // namespace EmojiPicker
