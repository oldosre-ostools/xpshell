// XP-style popup menus (white, blue highlight, 16px icons, cascading submenus).
// Menus taller than the screen scroll: mouse wheel, hover on the arrow bands, or keyboard.
#include "skin.h"
#include "../common/openshell.h"
#include <X11/extensions/shape.h>
#include <X11/keysym.h>
#include <algorithm>
#include <cmath>
#include <unistd.h>

namespace {

class Menu;
std::vector<Menu*> g_stack;      // open menus, root first
Window g_grab = 0;

// ---- Open-Shell skins (the classic Start menu and its cascades) ----------------------------

double OsK() { return S(1000) / 1000.0; }

PangoLayout* OsLayout(cairo_t* cr, const std::string& text, const Os::Font& f)
{
    PangoLayout* l = pango_cairo_create_layout(cr);
    PangoFontDescription* d = pango_font_description_new();
    pango_font_description_set_family(d, f.family.empty() ? "Sans" : f.family.c_str());
    pango_font_description_set_absolute_size(d, (f.pt > 0 ? f.pt : 9) * 96.0 / 72.0 * OsK() * PANGO_SCALE);
    if (f.bold) pango_font_description_set_weight(d, PANGO_WEIGHT_BOLD);
    if (f.italic) pango_font_description_set_style(d, PANGO_STYLE_ITALIC);
    pango_layout_set_font_description(l, d);
    pango_font_description_free(d);
    pango_layout_set_text(l, text.c_str(), -1);
    return l;
}

void OsMeasure(const std::string& text, const Os::Font& f, int& w, int& h)
{
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    cairo_t* cr = cairo_create(s);
    PangoLayout* l = OsLayout(cr, text.empty() ? " " : text, f);
    pango_layout_get_pixel_size(l, &w, &h);
    if (text.empty()) w = 0;
    g_object_unref(l);
    cairo_destroy(cr);
    cairo_surface_destroy(s);
}

// Text in a box, vertically centred; align 0 left, 1 centre, 2 right. vertical: bottom to top.
void OsText(cairo_t* cr, const std::string& text, IRect r, const Os::Font& f, RGBA c, int align = 0,
            bool vertical = false, int glow = 0, RGBA glowColor = RGBA{})
{
    if (r.empty() || text.empty()) return;
    cairo_save(cr);
    cairo_rectangle(cr, r.l, r.t, r.w(), r.h());
    cairo_clip(cr);
    PangoLayout* l = OsLayout(cr, text, f);
    int bw = vertical ? r.h() : r.w(), bh = vertical ? r.w() : r.h();
    pango_layout_set_width(l, bw * PANGO_SCALE);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    pango_layout_set_alignment(l, align == 1 ? PANGO_ALIGN_CENTER : align == 2 ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
    int tw, th;
    pango_layout_get_pixel_size(l, &tw, &th);
    if (vertical) {
        cairo_translate(cr, r.l, r.b);
        cairo_rotate(cr, -M_PI / 2);
    } else {
        cairo_translate(cr, r.l, r.t);
    }
    double y = (bh - th) / 2.0;
    if (glow > 0) {
        cairo_set_source_rgba(cr, glowColor.r / 255.0, glowColor.g / 255.0, glowColor.b / 255.0, 0.35);
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy) {
                if (!dx && !dy) continue;
                cairo_move_to(cr, dx, y + dy);
                pango_cairo_show_layout(cr, l);
            }
    }
    cairo_set_source_rgb(cr, c.r / 255.0, c.g / 255.0, c.b / 255.0);
    cairo_move_to(cr, 0, y);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
    cairo_restore(cr);
}

int ThemeTextWidth(const std::string& text, bool bold, int px = S(11))
{
    static cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    cairo_t* cr = cairo_create(s);
    int w = Draw::TextWidth(cr, text, px, bold);
    cairo_destroy(cr);
    return w + S(4);
}

// The user's picture: ~/.face, or the AccountsService icon.
cairo_surface_t* UserPicture()
{
    static cairo_surface_t* pic = nullptr;
    static bool tried = false;
    if (tried) return pic;
    tried = true;
    const char* home = getenv("HOME");
    const char* user = getenv("USER");
    std::vector<std::string> paths;
    if (home) { paths.push_back(std::string(home) + "/.face"); paths.push_back(std::string(home) + "/.face.icon"); }
    if (user) paths.push_back(std::string("/var/lib/AccountsService/icons/") + user);
    for (auto& p : paths)
        if (access(p.c_str(), R_OK) == 0 && (pic = Draw::LoadImage(p))) break;
    return pic;
}

int ItemH()   { return S(22); }
int SepH()    { return S(9); }
int ArrowH()  { return S(16); }
int Pad()     { return Skin::Gtk() ? Skin::MenuInset() : S(3); }
int Side()    { return Skin::Gtk() ? Skin::MenuInset() : S(2); }

class Menu : public XWin {
public:
    std::vector<MenuItem> items;
    std::vector<Rect> rects;     // content coordinates (before scrolling)
    int hot = -1;
    int childFor = -1;
    int timer = 0;
    int level = 0;

    // Scrolling
    int contentH = 0;            // all items
    int scroll = 0;              // pixels of content scrolled off the top
    bool scrollable = false;
    int arrowHot = 0;            // -1 top band, +1 bottom band
    int scrollTimer = 0;

    // Painted with an Open-Shell skin: the classic Start menu (main) or one of its cascades.
    std::shared_ptr<const Os::Skin> os;
    bool osMain = false;
    std::string caption;
    Os::MainLayout L;
    bool shaped = false;

    Os::Kind KindOf(size_t i) const
    {
        const MenuItem& it = items[i];
        if (!osMain) return it.separator ? Os::SUB_SEP : Os::SUB;
        bool second = os->twoColumns && it.column;
        return it.separator ? (second ? Os::MAIN2_SEP : Os::MAIN_SEP) : (second ? Os::MAIN2 : Os::MAIN);
    }

    int ViewTop() const
    {
        if (os) return scrollable ? ArrowH() : 0;
        return scrollable ? ArrowH() + (Skin::Gtk() ? Pad() : 0) : Pad();
    }
    int ViewH() const { return h - 2 * ViewTop(); }
    int MaxScroll() const { return std::max(0, contentH - ViewH()); }

    void Open(std::vector<MenuItem> its, int x, int y, bool upward, int lvl)
    {
        items = std::move(its);
        level = lvl;
        if (items.empty()) { MenuItem e; e.text = "(Empty)"; e.disabled = true; items.push_back(e); }
        if (os) { OpenSkinned(x, y, upward); return; }

        cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        cairo_t* cr = cairo_create(s);
        int tw = S(120);
        for (auto& it : items) if (!it.separator) tw = std::max(tw, Draw::TextWidth(cr, it.text, S(11), it.bold));
        cairo_destroy(cr);
        cairo_surface_destroy(s);

        int width = 2 * Side() + S(2) + S(16) + S(10) + tw + S(28);
        contentH = 0;
        rects.clear();
        for (auto& it : items) {
            int ih = it.separator ? SepH() : ItemH();
            rects.push_back(Rect{ Side(), contentH, width - 2 * Side(), ih });
            contentH += ih;
        }

        Rect scrn = X::ScreenRect();
        int height = contentH + 2 * Pad();
        if (height > scrn.h) {
            // Too tall for the screen: fill its height and scroll inside.
            scrollable = true;
            height = scrn.h;
        }
        if (upward) y -= height;
        if (x + width > scrn.right()) x = std::max(scrn.x, scrn.right() - width);
        if (y + height > scrn.bottom()) y = scrn.bottom() - height;
        if (y < scrn.y) y = scrn.y;

        create(x, y, width, height, true,
               ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask | KeyPressMask);
        show();
    }

    void OpenSkinned(int x, int y, bool upward)
    {
        double k = OsK();
        std::vector<Os::ItemSpec> specs;
        for (size_t i = 0; i < items.size(); ++i) {
            Os::ItemSpec sp;
            sp.separator = items[i].separator;
            sp.submenu = (bool)items[i].submenu;
            sp.column = items[i].column;
            if (os->painter) {
                // the desktop theme's menu text, measured as ordinary menus measure it
                Skin::MenuTextSize(items[i].text, items[i].bold, sp.textW, sp.textH);
                sp.textW += S(4);
            } else {
                Os::Font f = os->items[KindOf(i)].font;
                if (items[i].bold) f.bold = true;
                OsMeasure(items[i].text, f, sp.textW, sp.textH);
            }
            specs.push_back(sp);
        }
        int width, height;
        rects.clear();
        if (osMain) {
            int cw = 0, ch = 0;
            if (os->painter) cw = ThemeTextWidth(caption, true, S(13)), ch = S(16);
            else OsMeasure(caption, os->captionFont, cw, ch);
            L = Os::LayoutMain(*os, specs, cw, ch, k);
            width = L.w;
            height = L.h;
            for (const IRect& r : L.items) rects.push_back(Rect{ r.l, r.t, r.w(), r.h() });
        } else {
            std::vector<IRect> rr;
            Os::LayoutSub(*os, specs, k, width, height, rr);
            for (const IRect& r : rr) rects.push_back(Rect{ r.l, r.t, r.w(), r.h() });
        }
        contentH = height;
        Rect scrn = X::ScreenRect();
        if (height > scrn.h) { scrollable = true; height = scrn.h; }
        if (osMain) ::Panel::PlaceMenu(width, height, x, y);   // beside the Start button, wherever the bar is
        else if (upward) y -= height;
        if (x + width > scrn.right()) x = std::max(scrn.x, scrn.right() - width);
        if (y + height > scrn.bottom()) y = scrn.bottom() - height;
        if (y < scrn.y) y = scrn.y;
        create(x, y, width, height, true,
               ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask | KeyPressMask);
        show();
    }

    void PaintSkinned(cairo_t* cr)
    {
        double k = OsK();
        Image im;
        im.alloc(w, h);
        Surface s = surfaceOf(im);
        if (osMain) Os::PaintMainBackground(s, *os, L, k, caption);
        else Os::PaintSubBackground(s, *os, IRect{ 0, 0, w, h }, k);
        Surface view = s;
        view.clip = IRect{ 0, ViewTop(), w, h - ViewTop() };
        for (size_t i = 0; i < items.size(); ++i) {
            Rect r = ItemRect((int)i);
            IRect ir{ r.x, r.y, r.right(), r.bottom() };
            if (items[i].separator) Os::PaintSeparator(view, *os, KindOf(i), ir, k);
            else Os::PaintItem(view, *os, KindOf(i), ir, (int)i == hot, items[i].disabled, (bool)items[i].submenu, k);
        }
        if (osMain) Os::PaintUserFrame(s, *os, L, k);
        bool holes = Os::Flatten(im, *os, osMain);
        if (holes && !shaped) {
            // the skin's rounded corners: cut the window to the painted pixels
            std::vector<XRectangle> rr;
            for (int yy = 0; yy < h; ++yy)
                for (int xx = 0; xx < w;) {
                    while (xx < w && !(im.px[(size_t)yy * w + xx] >> 24)) ++xx;
                    int x0 = xx;
                    while (xx < w && (im.px[(size_t)yy * w + xx] >> 24)) ++xx;
                    if (xx > x0) rr.push_back(XRectangle{ (short)x0, (short)yy, (unsigned short)(xx - x0), 1 });
                }
            XShapeCombineRectangles(dpy, win, ShapeBounding, 0, 0, rr.data(), (int)rr.size(), ShapeSet, Unsorted);
        }
        shaped = true;
        cairo_surface_t* img = cairo_image_surface_create_for_data((unsigned char*)im.px.data(), CAIRO_FORMAT_ARGB32, w, h, w * 4);
        cairo_set_source_surface(cr, img, 0, 0);
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
        cairo_surface_destroy(img);

        cairo_save(cr);
        cairo_rectangle(cr, 0, ViewTop(), w, h - 2 * ViewTop());
        cairo_clip(cr);
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].separator) continue;
            Rect r = ItemRect((int)i);
            if (r.bottom() < ViewTop() || r.y > h - ViewTop()) continue;
            Os::Kind kind = KindOf(i);
            IRect icon, text;
            Os::ItemParts(*os, kind, IRect{ r.x, r.y, r.right(), r.bottom() }, true, k, icon, text);
            bool hl = (int)i == hot && !items[i].disabled;
            RGBA fg = Os::TextColor(*os, kind, hl, items[i].disabled);
            if (!icon.empty()) {
                std::string name = items[i].icon.empty() && items[i].submenu ? "folder" : items[i].icon;
                if (auto ic = Draw::ThemeIcon(name, icon.w())) Draw::Icon(cr, ic, icon.l, icon.t, icon.w());
                else if (items[i].check) {
                    double cx = icon.l + icon.w() / 2.0, cy = icon.t + icon.h() / 2.0;
                    cairo_set_source_rgb(cr, fg.r / 255.0, fg.g / 255.0, fg.b / 255.0);
                    cairo_arc(cr, cx, cy, S(3), 0, 2 * M_PI);
                    cairo_fill(cr);
                }
            }
            if (items[i].submenu)
                text.r = std::min(text.r, r.right() - (int)std::lround((os->items[kind].arrowPad[0] + os->items[kind].arrowPad[1] + os->items[kind].arrowW) * k));
            if (os->painter) {
                Rect tr{ text.l, text.t, text.w(), text.h() };
                if (Skin::Gtk()) Skin::MenuItemText(cr, tr, items[i].text, hl, items[i].disabled, items[i].bold);
                else Draw::Text(cr, items[i].text, tr, S(11), Rgb{ fg.r / 255.0, fg.g / 255.0, fg.b / 255.0 }, Draw::Left, items[i].bold);
                continue;
            }
            Os::Font f = os->items[kind].font;
            if (items[i].bold) f.bold = true;
            OsText(cr, items[i].text, text, f, fg, 0, false, os->items[kind].glow, RGBA{ 255, 255, 255, 255 });
        }
        cairo_restore(cr);
        if (osMain) {
            if (!L.captionText.empty() && !os->painter)   // a theme skin's title bar draws its own caption
                OsText(cr, caption, L.captionText, os->captionFont, os->captionColor, 0, true, os->captionGlowSize, os->captionGlow);
            if (!L.userImage.empty())
            {
                cairo_surface_t* pic = UserPicture();
                for (const char* n : { "avatar-default", "user-info", "system-users", "stock_person" })
                    if (!pic) pic = Draw::ThemeIcon(n, L.userImage.w());
                if (pic) Draw::Icon(cr, pic, L.userImage.l, L.userImage.t, L.userImage.w());
            }
            if (!L.userName.empty()) {
                const char* u = getenv("USER");
                OsText(cr, u ? u : "", L.userName, os->userFont, os->userColor, os->userNameAlign, false,
                       os->userGlowSize, os->userGlow);
            }
        }
        if (scrollable) {
            PaintArrow(cr, 0, true, scroll > 0, arrowHot < 0);
            PaintArrow(cr, h - ArrowH(), false, scroll < MaxScroll(), arrowHot > 0);
        }
    }

    ~Menu() override
    {
        if (timer) Timers::Cancel(timer);
        if (scrollTimer) Timers::Cancel(scrollTimer);
    }

    // Screen-space (window) rectangle of item i, or h<=0 if scrolled out of view.
    Rect ItemRect(int i) const
    {
        Rect r = rects[i];
        r.y += ViewTop() - scroll;
        return r;
    }

    void PaintArrow(cairo_t* cr, int y0, bool up, bool enabled, bool hl)
    {
        Rect band{ 1, y0, w - 2, ArrowH() };
        if (Skin::Gtk() && !os) {
            band = Rect{ Side(), up ? Pad() : h - Pad() - ArrowH(), w - 2 * Side(), ArrowH() };
            Skin::MenuScroll(cr, band, up, enabled, hl);
            return;
        }
        Draw::Fill(cr, band, hl && enabled ? C(0xC1D2EE) : C(0xF1EFE2));
        double cx = w / 2.0, cy = y0 + ArrowH() / 2.0, a = S(4);
        cairo_set_source_rgb(cr, enabled ? 0 : 0.65, enabled ? 0 : 0.65, enabled ? 0 : 0.65);
        cairo_move_to(cr, cx - a, cy + (up ? a / 2 : -a / 2));
        cairo_line_to(cr, cx + a, cy + (up ? a / 2 : -a / 2));
        cairo_line_to(cr, cx, cy + (up ? -a / 2 : a / 2));
        cairo_close_path(cr);
        cairo_fill(cr);
    }

    void paint(cairo_t* cr) override
    {
        if (os) { PaintSkinned(cr); return; }
        bool gtk = Skin::Gtk();
        if (gtk) Skin::MenuBackground(cr, Rect{ 0, 0, w, h });
        else Draw::Fill(cr, Rect{ 0, 0, w, h }, C(0xFFFFFF));

        cairo_save(cr);
        cairo_rectangle(cr, 0, ViewTop(), w, ViewH());
        cairo_clip(cr);
        for (size_t i = 0; i < items.size(); ++i) {
            Rect r = ItemRect((int)i);
            if (r.bottom() < ViewTop() || r.y > ViewTop() + ViewH()) continue;
            auto& it = items[i];
            if (it.separator) {
                if (gtk) Skin::MenuSeparator(cr, r);
                else Draw::HLine(cr, r.x + S(2), r.right() - S(2), r.y + r.h / 2, C(0xC5C2B8));
                continue;
            }
            bool hl = (int)i == hot && !it.disabled;
            if (gtk) Skin::MenuItem(cr, r, hl, it.disabled);
            else if (hl) Draw::Fill(cr, r, C(0x316AC5));
            Rgb fg = gtk ? Skin::MenuText(hl, it.disabled) : it.disabled ? C(0xA0A0A0) : hl ? C(0xFFFFFF) : C(0x000000);
            if (auto ic = Draw::ThemeIcon(it.icon.empty() && it.submenu ? "folder" : it.icon, S(16)))
                Draw::Icon(cr, ic, r.x + S(4), r.y + (r.h - S(16)) / 2, S(16));
            else if (it.check) {
                double cx = r.x + S(12), cy = r.y + r.h / 2.0;
                cairo_set_source_rgb(cr, fg.r, fg.g, fg.b);
                if (it.check == 2) { cairo_arc(cr, cx, cy, S(3), 0, 2 * M_PI); cairo_fill(cr); }
                else {
                    cairo_set_line_width(cr, std::max(1.5, S(2) * 0.9));
                    cairo_move_to(cr, cx - S(4), cy);
                    cairo_line_to(cr, cx - S(1), cy + S(3));
                    cairo_line_to(cr, cx + S(4), cy - S(4));
                    cairo_stroke(cr);
                }
            }
            Rect tr{ r.x + S(28), r.y, r.w - S(28) - S(20), r.h };
            if (gtk) Skin::MenuItemText(cr, tr, it.text, hl, it.disabled, it.bold);
            else Draw::Text(cr, it.text, tr, S(11), fg, Draw::Left, it.bold);
            if (it.submenu) {
                double cx = r.right() - S(10), cy = r.y + r.h / 2.0;
                cairo_set_source_rgb(cr, fg.r, fg.g, fg.b);
                cairo_move_to(cr, cx - S(2), cy - S(4));
                cairo_line_to(cr, cx + S(2), cy);
                cairo_line_to(cr, cx - S(2), cy + S(4));
                cairo_close_path(cr);
                cairo_fill(cr);
            }
        }
        cairo_restore(cr);

        if (scrollable) {
            PaintArrow(cr, 0, true, scroll > 0, arrowHot < 0);
            PaintArrow(cr, h - ArrowH(), false, scroll < MaxScroll(), arrowHot > 0);
        }
        if (!gtk) {
            cairo_set_source_rgb(cr, 0.54, 0.53, 0.48);
            cairo_set_line_width(cr, 1);
            cairo_rectangle(cr, 0.5, 0.5, w - 1, h - 1);
            cairo_stroke(cr);
        }
    }

    // -2: top arrow band, -3: bottom arrow band, -1: nothing, else item index.
    int HitTest(int x, int y)
    {
        if (x < 0 || y < 0 || x >= w || y >= h) return -1;
        if (scrollable && y < ViewTop()) return -2;
        if (scrollable && y >= h - ViewTop()) return -3;
        for (size_t i = 0; i < rects.size(); ++i)
            if (ItemRect((int)i).contains(x, y) && !items[i].separator) return (int)i;
        return -1;
    }

    void ScrollTo(int px)
    {
        px = std::max(0, std::min(MaxScroll(), px));
        if (px == scroll) return;
        scroll = px;
        // Like XP, a cascade attached to a moving row closes.
        if (childFor >= 0) CloseChildren();
        redraw();
    }

    void EnsureVisible(int i)
    {
        if (!scrollable || i < 0) return;
        int top = rects[i].y, bottom = rects[i].bottom();
        if (top < scroll) ScrollTo(top);
        else if (bottom > scroll + ViewH()) ScrollTo(bottom - ViewH());
    }

    void SetArrowHot(int dir)
    {
        if (dir == arrowHot) return;
        arrowHot = dir;
        if (scrollTimer) { Timers::Cancel(scrollTimer); scrollTimer = 0; }
        if (dir) scrollTimer = Timers::Add(40, [this] { ScrollTo(scroll + arrowHot * S(6)); }, true);
        redraw();
    }

    void CloseChildren();
    void OpenChild(int i);
    void Activate(int i);
    void SetHot(int i)
    {
        if (i == hot) return;
        hot = i;
        EnsureVisible(i);
        redraw();
        if (timer) { Timers::Cancel(timer); timer = 0; }
        if (i >= 0 && items[i].submenu && !items[i].disabled) {
            if (childFor != i) timer = Timers::Add(250, [this, i] { timer = 0; OpenChild(i); });
        } else if (childFor >= 0) {
            timer = Timers::Add(400, [this] { timer = 0; if (hot < 0 || !items[hot].submenu) CloseChildren(); });
        }
    }

    bool ownsPoint(int rx, int ry);

    // Two-column Start menu: the arrow keys move across to the first row of the other column.
    void JumpColumn(int col)
    {
        for (size_t i = 0; i < items.size(); ++i)
            if (items[i].column == col && !items[i].separator && !items[i].disabled) { SetHot((int)i); return; }
    }

    void onEvent(XEvent& ev) override
    {
        switch (ev.type) {
        case Expose: if (ev.xexpose.count == 0) redraw(); break;
        case MotionNotify: {
            int k = HitTest(ev.xmotion.x, ev.xmotion.y);
            SetArrowHot(k == -2 ? -1 : k == -3 ? 1 : 0);
            if (k >= -1) SetHot(k);
            break;
        }
        case LeaveNotify:
            SetArrowHot(0);
            if (childFor < 0) SetHot(-1);
            break;
        case ButtonPress:
            if (ev.xbutton.button == 4 || ev.xbutton.button == 5) {
                // Wheel: three rows per notch. Over a menu that fits, it does nothing.
                if (scrollable) ScrollTo(scroll + (ev.xbutton.button == 5 ? 1 : -1) * 3 * ItemH());
                int k = HitTest(ev.xbutton.x, ev.xbutton.y);
                if (k >= 0) { hot = -1; SetHot(k); }
                break;
            }
            if (HitTest(ev.xbutton.x, ev.xbutton.y) == -1 && !ownsPoint(ev.xbutton.x_root, ev.xbutton.y_root))
                Popups::CloseAll();
            break;
        case ButtonRelease: {
            if (ev.xbutton.button != 1 && ev.xbutton.button != 3) break;
            int i = HitTest(ev.xbutton.x, ev.xbutton.y);
            if (i >= 0) Activate(i);
            break;
        }
        }
    }
};

bool Menu::ownsPoint(int rx, int ry)
{
    for (Menu* m : g_stack) {
        XWindowAttributes a;
        if (!XGetWindowAttributes(dpy, m->win, &a)) continue;
        if (rx >= a.x && ry >= a.y && rx < a.x + a.width && ry < a.y + a.height) return true;
    }
    if (XWin* sm = StartMenu::Window()) {
        XWindowAttributes a;
        if (StartMenu::IsVisible() && XGetWindowAttributes(dpy, sm->win, &a) &&
            rx >= a.x && ry >= a.y && rx < a.x + a.width && ry < a.y + a.height)
            return true;
    }
    return false;
}

void CloseFrom(int level)
{
    while ((int)g_stack.size() > level) {
        Menu* m = g_stack.back();
        g_stack.pop_back();
        delete m;
    }
    if (!g_stack.empty()) g_stack.back()->childFor = -1;
}

void Menu::CloseChildren() { CloseFrom(level + 1); childFor = -1; }

void Menu::OpenChild(int i)
{
    CloseChildren();
    if (i < 0 || !items[i].submenu) return;
    EnsureVisible(i);
    XWindowAttributes a;
    XGetWindowAttributes(dpy, win, &a);
    int x = a.x + w - S(3), y = a.y + ItemRect(i).y - Pad();
    if (os) {
        Rect r = ItemRect(i);
        x = a.x + r.right() + (int)std::lround(os->subOffset * OsK());
        y = a.y + r.y - Os::MenuInset(*os, false, OsK());
    }
    auto sub = items[i].submenu();
    childFor = i;
    Menu* m = new Menu();
    m->os = os;
    g_stack.push_back(m);
    m->Open(std::move(sub), x, y, false, level + 1);
    Rect scrn = X::ScreenRect();
    if (x + m->w > scrn.right()) {
        XWindowAttributes ma;
        XGetWindowAttributes(dpy, m->win, &ma);
        int left = os ? a.x + ItemRect(i).x - m->w : a.x - m->w + S(3);
        XMoveWindow(dpy, m->win, std::max(0, left), ma.y);
    }
}

void Menu::Activate(int i)
{
    auto& it = items[i];
    if (it.disabled) return;
    if (it.submenu) { if (timer) { Timers::Cancel(timer); timer = 0; } OpenChild(i); return; }
    auto action = it.action;
    Popups::CloseAll();     // deletes this menu
    if (action) action();
}

} // namespace

namespace Popups {

void Grab(Window w)
{
    g_grab = w;
    for (int i = 0; i < 20; ++i) {   // another client may hold a grab for a moment
        int p = XGrabPointer(dpy, w, True, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                             GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
        if (p == GrabSuccess) break;
        usleep(5000);
    }
    XGrabKeyboard(dpy, w, True, GrabModeAsync, GrabModeAsync, CurrentTime);
}

void ShowMenu(std::vector<MenuItem> items, int x, int y, bool upward, XWin* parentPopup)
{
    if (!parentPopup) CloseAll();
    else CloseFrom(0);
    Menu* m = new Menu();
    g_stack.push_back(m);
    m->Open(std::move(items), x, y, upward, 0);
    if (!parentPopup) Grab(m->win);
}

bool AnyOpen() { return !g_stack.empty() || StartMenu::IsVisible(); }

void ShowStart(std::vector<MenuItem> items, int x, int y, const std::string& caption, std::shared_ptr<const Os::Skin> skin)
{
    CloseAll();
    Menu* m = new Menu();
    m->os = skin;
    m->osMain = true;
    m->caption = caption;
    g_stack.push_back(m);
    m->Open(std::move(items), x, y, true, 0);
    Grab(m->win);
    ::Panel::Invalidate();
}

bool StartOpen() { return !g_stack.empty() && g_stack[0]->osMain; }

void CloseAll()
{
    CloseFrom(0);
    if (StartMenu::IsVisible()) StartMenu::Hide();
    if (g_grab) {
        XUngrabPointer(dpy, CurrentTime);
        XUngrabKeyboard(dpy, CurrentTime);
        g_grab = 0;
    }
    Panel::Invalidate();
    XFlush(dpy);
}

// Keyboard navigation for the deepest open menu. Returns true if handled.
bool HandleKey(XKeyEvent& ev)
{
    if (g_stack.empty()) return false;
    Menu* m = g_stack.back();
    KeySym ks = XLookupKeysym(&ev, 0);
    auto step = [&](int d) {
        int n = (int)m->items.size(), i = m->hot;
        for (int k = 0; k < n; ++k) {
            i = (i + d + n) % n;
            if (!m->items[i].separator && !m->items[i].disabled) { m->SetHot(i); return; }
        }
    };
    switch (ks) {
    case XK_Escape:
        if (g_stack.size() > 1) CloseFrom((int)g_stack.size() - 1);
        else CloseAll();
        return true;
    case XK_Down: step(1); return true;
    case XK_Up: step(-1); return true;
    case XK_Page_Down: m->ScrollTo(m->scroll + m->ViewH()); return true;
    case XK_Page_Up: m->ScrollTo(m->scroll - m->ViewH()); return true;
    case XK_Home: m->hot = -1; step(1); return true;
    case XK_End: m->hot = 0; step(-1); return true;
    case XK_Right:
        if (m->hot >= 0 && m->items[m->hot].submenu) m->OpenChild(m->hot);
        else if (m->osMain && m->os->twoColumns) m->JumpColumn(1);
        return true;
    case XK_Left:
        if (g_stack.size() > 1) CloseFrom((int)g_stack.size() - 1);
        else if (m->osMain && m->os->twoColumns) m->JumpColumn(0);
        return true;
    case XK_Return: case XK_KP_Enter: if (m->hot >= 0) m->Activate(m->hot); return true;
    }
    return true;
}

} // namespace Popups
