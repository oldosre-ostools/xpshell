#include "skin.h"
#include "../common/msskin.h"
#include <gtk/gtk.h>
#include <algorithm>
#include <cmath>

namespace {

XpTheme::Theme g_theme;
bool g_gtk = false;                  // a GTK theme (or a visual style) is active
bool g_mss = false;                  // a Windows visual style is active
bool g_gtkReady = false;             // gtk_init done
GtkCssProvider* g_provider = nullptr;
GtkCssProvider* g_reset = nullptr;

// GTK's default theme stays underneath when GTK cannot find ours by name (a theme in
// xpshell's own folder, or a GTK2/border-only theme). Its popup decoration margins and
// shadows would show as black edges on xpshell's plain X windows, so they are cleared
// here, below the theme itself.
const char* kResetCss =
    "decoration { margin: 0; border-radius: 0; box-shadow: none; }\n"
    "window.popup, window.csd.popup { background-color: @theme_bg_color; }\n";

// GTK's own theme is above GTK_STYLE_PROVIDER_PRIORITY_THEME in practice, so xpshell's
// providers sit just above SETTINGS and well below the user's own gtk.css (USER).
constexpr guint kResetPriority = GTK_STYLE_PROVIDER_PRIORITY_SETTINGS + 1;
constexpr guint kThemePriority = GTK_STYLE_PROVIDER_PRIORITY_SETTINGS + 2;

// ---- GTK style contexts for xpshell's parts -------------------------------------
//
// Each part is a chain of CSS nodes, root first. GTK themes style the Xfce panel and
// Whisker Menu, so xpshell borrows their node names; a theme's own rules for those
// (Chicago95's .tasklist .toggle box, #whiskermenu-button, #clock-button...) then apply.

struct N {
    const char* obj;
    const char* name;
    std::vector<const char*> cls;
};
using Path = std::vector<N>;

const N kPanel{ "window", "XfcePanelWindow", { "xfce4-panel", "background", "horizontal" } };
const N kWhisker{ "window", "whiskermenu-window", { "background" } };
const N kPopup{ "window", nullptr, { "background", "popup", "csd" } };
const N kDialog{ "window", nullptr, { "background", "dialog", "csd" } };
const N kDecoration{ "decoration", nullptr, {} };

const Path pBar{ kPanel };
const Path pStart{ kPanel, { "button", "whiskermenu-button", { "toggle", "flat" } }, { "box", nullptr, {} } };
const Path pStartLabel{ kPanel, { "button", "whiskermenu-button", { "toggle", "flat" } }, { "box", nullptr, {} }, { "label", nullptr, {} } };
const Path pTask{ kPanel, { "widget", nullptr, { "tasklist" } }, { "button", nullptr, { "toggle" } }, { "box", nullptr, {} } };
const Path pTaskLabel{ kPanel, { "widget", nullptr, { "tasklist" } }, { "button", nullptr, { "toggle" } }, { "box", nullptr, {} }, { "label", nullptr, {} } };
const Path pTray{ kPanel, { "widget", "systray-1", {} }, { "box", nullptr, {} } };
const Path pClock{ kPanel, { "button", "clock-button", { "flat" } } };
const Path pClockLabel{ kPanel, { "button", "clock-button", { "flat" } }, { "label", nullptr, {} } };
const Path pChevron{ kPanel, { "button", nullptr, { "flat" } } };

const Path pStartMenu{ kWhisker };
const Path pStartList{ kWhisker, { "treeview", nullptr, { "view" } } };
const Path pStartButton{ kWhisker, { "button", nullptr, { "flat" } } };
const Path pStartButtonLabel{ kWhisker, { "button", nullptr, { "flat" } }, { "label", nullptr, {} } };
const Path pStartFooterButton{ kWhisker, { "button", nullptr, {} } };
const Path pStartFooterLabel{ kWhisker, { "button", nullptr, {} }, { "label", nullptr, {} } };
const Path pStartSeparator{ kWhisker, { "separator", nullptr, { "horizontal" } } };
const Path pHeaderbar{ kWhisker, { "headerbar", nullptr, { "titlebar" } } };
const Path pHeaderLabel{ kWhisker, { "headerbar", nullptr, { "titlebar" } }, { "label", nullptr, { "title" } } };

const Path pMenu{ kPopup, { "menu", nullptr, {} } };
const Path pPopupFrame{ kPopup, kDecoration };
const Path pStartFrame{ { "window", "whiskermenu-window", { "background", "csd" } }, kDecoration };
const Path pDialogFrame{ kDialog, kDecoration };
const Path pMenuItem{ kPopup, { "menu", nullptr, {} }, { "menuitem", nullptr, {} } };
const Path pMenuLabel{ kPopup, { "menu", nullptr, {} }, { "menuitem", nullptr, {} }, { "label", nullptr, {} } };
const Path pMenuSep{ kPopup, { "menu", nullptr, {} }, { "separator", nullptr, {} } };
const Path pMenuArrowTop{ kPopup, { "menu", nullptr, {} }, { "arrow", nullptr, { "top" } } };
const Path pMenuArrowBottom{ kPopup, { "menu", nullptr, {} }, { "arrow", nullptr, { "bottom" } } };

const Path pTooltip{ { "tooltip", nullptr, { "background" } } };
const Path pTooltipLabel{ { "tooltip", nullptr, { "background" } }, { "label", nullptr, {} } };

const Path pDialog{ kDialog };
const Path pDialogLabel{ kDialog, { "label", nullptr, {} } };
const Path pButton{ kDialog, { "button", nullptr, { "text-button" } } };
const Path pButtonDefault{ kDialog, { "button", nullptr, { "text-button", "default" } } };
const Path pButtonLabel{ kDialog, { "button", nullptr, { "text-button" } }, { "label", nullptr, {} } };
const Path pEntry{ kDialog, { "entry", nullptr, {} } };

std::map<std::string, GtkStyleContext*> g_ctx;

GtkStateFlags Flags(int state)
{
    int f = GTK_STATE_FLAG_NORMAL;
    if (state & Skin::Hover) f |= GTK_STATE_FLAG_PRELIGHT;
    if (state & Skin::Pressed) f |= GTK_STATE_FLAG_ACTIVE | GTK_STATE_FLAG_PRELIGHT;
    if (state & Skin::Checked) f |= GTK_STATE_FLAG_CHECKED;
    if (state & Skin::Disabled) f |= GTK_STATE_FLAG_INSENSITIVE;
    return (GtkStateFlags)f;
}

// Context for the first `n` nodes of `p`; the state applies to every node below the root,
// so ":checked box" style descendant rules match.
GtkStyleContext* Ctx(const Path& p, size_t n, GtkStateFlags st)
{
    std::string key = std::to_string((int)st);
    for (size_t i = 0; i < n; ++i) {
        key += std::string("/") + p[i].obj + "#" + (p[i].name ? p[i].name : "");
        for (auto c : p[i].cls) key += std::string(".") + c;
    }
    auto it = g_ctx.find(key);
    if (it != g_ctx.end()) return it->second;

    GtkStyleContext* parent = n > 1 ? Ctx(p, n - 1, st) : nullptr;
    GtkWidgetPath* wp = gtk_widget_path_new();
    for (size_t i = 0; i < n; ++i) {
        int pos = gtk_widget_path_append_type(wp, GTK_TYPE_WIDGET);
        gtk_widget_path_iter_set_object_name(wp, pos, p[i].obj);
        if (p[i].name) gtk_widget_path_iter_set_name(wp, pos, p[i].name);
        for (auto c : p[i].cls) gtk_widget_path_iter_add_class(wp, pos, c);
        if (i > 0) gtk_widget_path_iter_set_state(wp, pos, st);
    }
    GtkStyleContext* c = gtk_style_context_new();
    gtk_style_context_set_path(c, wp);
    if (parent) gtk_style_context_set_parent(c, parent);
    gtk_style_context_set_state(c, st);
    gtk_widget_path_unref(wp);
    g_ctx[key] = c;
    return c;
}
GtkStyleContext* Ctx(const Path& p, int state) { return Ctx(p, p.size(), Flags(state)); }

void FlushContexts()
{
    // Children hold references to parents; release in reverse creation-depth order is not
    // needed because GObject refcounting handles it.
    for (auto& kv : g_ctx) g_object_unref(kv.second);
    g_ctx.clear();
}

Rect Shrink(Rect r, const GtkBorder& b)
{
    r.x += b.left; r.y += b.top;
    r.w -= b.left + b.right; r.h -= b.top + b.bottom;
    return r;
}

// Draws nodes p[from..] nested inside r, each inside its parent's border and padding,
// and returns the content box of the last one.
Rect Chain(cairo_t* cr, const Path& p, size_t from, Rect r, int state, bool draw = true)
{
    GtkStateFlags st = Flags(state);
    for (size_t i = from; i < p.size(); ++i) {
        GtkStyleContext* c = Ctx(p, i + 1, st);
        GtkBorder m, b, pad;
        gtk_style_context_get_margin(c, st, &m);
        gtk_style_context_get_border(c, st, &b);
        gtk_style_context_get_padding(c, st, &pad);
        r = Shrink(r, m);
        if (draw && r.w > 0 && r.h > 0) {
            gtk_render_background(c, cr, r.x, r.y, r.w, r.h);
            gtk_render_frame(c, cr, r.x, r.y, r.w, r.h);
        }
        r = Shrink(Shrink(r, b), pad);
    }
    return r;
}

Rgb ColorOf(const Path& p, int state)
{
    GdkRGBA c;
    gtk_style_context_get_color(Ctx(p, state), Flags(state), &c);
    return Rgb{ c.red, c.green, c.blue };
}

// Text in the node's own font, colour and text-shadow.
void Text(cairo_t* cr, const Path& p, int state, const std::string& s, const Rect& r, Draw::Align a,
          bool bold = false, int maxLines = 1)
{
    if (r.w <= 0 || s.empty()) return;
    GtkStyleContext* c = Ctx(p, state);
    GtkStateFlags st = Flags(state);
    PangoFontDescription* fd = nullptr;
    gtk_style_context_get(c, st, GTK_STYLE_PROPERTY_FONT, &fd, nullptr);
    if (bold && fd) pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
    PangoLayout* l = pango_cairo_create_layout(cr);
    pango_cairo_context_set_resolution(pango_layout_get_context(l), 96.0 * g_scale);
    pango_layout_context_changed(l);
    if (fd) { pango_layout_set_font_description(l, fd); pango_font_description_free(fd); }
    pango_layout_set_text(l, s.c_str(), -1);
    pango_layout_set_width(l, r.w * PANGO_SCALE);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    if (maxLines > 1) {
        pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_height(l, -maxLines);
    }
    pango_layout_set_alignment(l, a == Draw::Center ? PANGO_ALIGN_CENTER : a == Draw::Right ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
    int tw, th;
    pango_layout_get_pixel_size(l, &tw, &th);
    double y = maxLines > 1 ? r.y : r.y + (r.h - th) / 2.0;
    cairo_save(cr);
    cairo_rectangle(cr, r.x, r.y, r.w, r.h);
    cairo_clip(cr);
    gtk_render_layout(c, cr, r.x, std::floor(y), l);
    cairo_restore(cr);
    g_object_unref(l);
}

// ---- title strips from the theme's window-border engine ---------------------------

struct StripKey { int w; bool active; std::string title; bool operator<(const StripKey& o) const {
    return std::tie(w, active, title) < std::tie(o.w, o.active, o.title); } };
std::map<StripKey, cairo_surface_t*> g_strips;

cairo_surface_t* Strip(int w, bool active, const std::string& title)
{
    StripKey k{ w, active, title };
    auto it = g_strips.find(k);
    if (it != g_strips.end()) return it->second;
    cairo_surface_t* s = nullptr;
    std::wstring wt;
    gunichar* u = g_utf8_to_ucs4(title.c_str(), -1, nullptr, nullptr, nullptr);
    for (gunichar* q = u; q && *q; ++q) wt += (wchar_t)*q;
    g_free(u);
    Image im;
    if (XpTheme::TitleStrip(g_theme, w, (int)std::lround(96 * g_scale), S(18), active, wt, im)) {
        s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, im.w, im.h);
        unsigned char* d = cairo_image_surface_get_data(s);
        int stride = cairo_image_surface_get_stride(s);
        for (int y = 0; y < im.h; ++y) memcpy(d + y * stride, &im.px[(size_t)y * im.w], im.w * 4);
        cairo_surface_mark_dirty(s);
    }
    g_strips[k] = s;
    return s;
}

void FlushStrips()
{
    for (auto& kv : g_strips) if (kv.second) cairo_surface_destroy(kv.second);
    g_strips.clear();
}

// ---- GTK2-only and border-only themes: CSS written from FauxDWM's palette -------------

std::string Hex(RGBA c)
{
    char b[16];
    snprintf(b, sizeof b, "#%02x%02x%02x", c.r, c.g, c.b);
    return b;
}

std::string PaletteCss(const XpTheme::Theme& t)
{
    std::string BG = Hex(t.Face()), FG = Hex(t.Text()), HI = Hex(t.Hilight()), SH = Hex(t.Shadow());
    std::string DK = Hex(t.Dark()), BASE = Hex(t.pal.base), TEXT = Hex(t.pal.text), SEL = Hex(t.pal.sel);
    std::string SELFG = Hex(t.pal.selfg), PBG = Hex(t.PanelBg()), PFG = Hex(t.PanelFg());
    std::string MBG = Hex(t.MenuBg()), MFG = Hex(t.MenuFg()), TBG = Hex(t.TipBg()), TFG = Hex(t.TipFg());
    std::string raised = "border-style: solid; border-width: 2px; border-color: " + HI + " " + DK + " " + DK + " " + HI + ";";
    std::string sunken = "border-style: solid; border-width: 2px; border-color: " + DK + " " + HI + " " + HI + " " + DK + ";";
    std::string flat = "border: 1px solid " + SH + "; border-radius: 3px;";
    bool bv = t.bevel;
    std::string css;
    css += "* { color: " + FG + "; background-image: none; box-shadow: none; text-shadow: none; }\n";
    css += "window.background, .background { background-color: " + BG + "; color: " + FG + "; }\n";
    css += ".xfce4-panel { background-color: " + PBG + "; color: " + PFG + "; border-top: 1px solid " + HI + "; }\n";
    css += "button { background-color: " + BG + "; color: " + FG + "; padding: 1px 4px; " + (bv ? raised : flat) + " }\n";
    css += "button:hover { background-color: " + Hex(shade(t.Face(), 1.06)) + "; }\n";
    css += "button:checked, button:active { " + (bv ? sunken : "background-color: " + Hex(shade(t.Face(), 0.88)) + ";") + " }\n";
    css += "button:checked label { font-weight: bold; }\n";
    css += "button.flat:not(#whiskermenu-button):not(:hover):not(:checked):not(:active) { border-color: transparent; background-color: transparent; }\n";
    css += "#systray-1 > box { border-style: solid; border-width: 1px; border-color: " + SH + " " + HI + " " + HI + " " + SH + "; }\n";
    css += "#clock-button { border-color: transparent; background-color: transparent; }\n";
    css += "window.popup decoration, window.dialog decoration, #whiskermenu-window decoration { " +
           (bv ? raised : "border: 1px solid " + SH + ";") + " }\n";
    css += "window.popup, window.background.popup { background-color: " + MBG + "; }\n";
    css += "menu { background-color: " + MBG + "; color: " + MFG + "; border: none; margin: 0; padding: 2px 0; }\n";
    css += "menuitem { padding: 2px 6px; } menuitem:hover { background-color: " + SEL + "; color: " + SELFG + "; }\n";
    css += "menuitem:disabled { color: " + Hex(mix(t.MenuFg(), t.MenuBg(), 0.5)) + "; }\n";
    css += "menu separator { min-height: 1px; margin: 3px 2px; background-color: " + SH + "; }\n";
    css += "menu arrow { background-color: " + MBG + "; color: " + MFG + "; }\n";
    css += "tooltip.background { background-color: " + TBG + "; color: " + TFG + "; border: 1px solid " + DK + "; }\n";
    css += "treeview.view { background-color: " + BASE + "; color: " + TEXT + "; }\n";
    css += "treeview.view:selected { background-color: " + SEL + "; color: " + SELFG + "; }\n";
    css += "headerbar { background-color: " + SEL + "; color: " + SELFG + "; }\n";
    css += "separator { min-height: 1px; background-color: " + SH + "; }\n";
    css += "entry { background-color: " + BASE + "; color: " + TEXT + "; " + (bv ? sunken : flat) + " }\n";
    return css;
}

bool EnsureGtk()
{
    if (g_gtkReady) return true;
    g_gtkReady = gtk_init_check(nullptr, nullptr);
    return g_gtkReady;
}


// ---- Windows visual styles: parts painted by MsSkin into an fx image ------------------------

IRect IR(const Rect& r) { return IRect{ r.x, r.y, r.right(), r.bottom() }; }
Rect RR(const IRect& r) { return Rect{ r.l, r.t, r.w(), r.h() }; }

template <class F> void Paint(cairo_t* cr, const Rect& r, F f)
{
    if (r.w <= 0 || r.h <= 0) return;
    Image im;
    im.alloc(r.w, r.h);
    Surface s = surfaceOf(im, r.x, r.y);
    f(s, IR(r));
    cairo_surface_t* cs = cairo_image_surface_create_for_data((unsigned char*)im.px.data(), CAIRO_FORMAT_ARGB32, im.w, im.h, im.w * 4);
    cairo_save(cr);
    cairo_set_source_surface(cr, cs, r.x, r.y);
    cairo_paint(cr);
    cairo_restore(cr);
    cairo_surface_destroy(cs);
}

PangoFontDescription* MFont(const Mss::Font& f, bool bold)
{
    std::string fam = f.family.empty() ? "Sans" : f.family;
    // fall back through look-alikes that Linux systems tend to have
    if (lower(fam) == "segoe ui") fam += ", Selawik, Noto Sans, DejaVu Sans, Sans";
    else if (lower(fam) == "tahoma") fam += ", Wine Tahoma, DejaVu Sans, Sans";
    else if (lower(fam).find("franklin") != std::string::npos) fam += ", Libre Franklin, DejaVu Sans, Sans";
    else if (lower(fam).find("trebuchet") != std::string::npos) fam += ", DejaVu Sans, Sans";
    PangoFontDescription* d = pango_font_description_from_string(fam.c_str());
    pango_font_description_set_absolute_size(d, f.pt * 96.0 / 72.0 * g_scale * PANGO_SCALE);
    pango_font_description_set_weight(d, f.bold || bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    if (f.italic) pango_font_description_set_style(d, PANGO_STYLE_ITALIC);
    return d;
}

void MText(cairo_t* cr, const MsSkin::Text& t, const std::string& s, const Rect& r, Draw::Align a,
           bool bold = false, int maxLines = 1)
{
    if (r.w <= 0 || s.empty()) return;
    PangoLayout* l = pango_cairo_create_layout(cr);
    PangoFontDescription* fd = MFont(t.font, bold);
    pango_layout_set_font_description(l, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(l, s.c_str(), -1);
    pango_layout_set_width(l, r.w * PANGO_SCALE);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    if (maxLines > 1) {
        pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_height(l, -maxLines);
    }
    pango_layout_set_alignment(l, a == Draw::Center ? PANGO_ALIGN_CENTER : a == Draw::Right ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
    int tw, th;
    pango_layout_get_pixel_size(l, &tw, &th);
    double y = std::floor(maxLines > 1 ? r.y : r.y + (r.h - th) / 2.0);
    cairo_save(cr);
    cairo_new_path(cr);
    cairo_rectangle(cr, r.x, r.y, r.w + (t.shadow ? t.dx : 0), r.h + (t.shadow ? t.dy : 0));
    cairo_clip(cr);
    if (t.shadow) {
        cairo_set_source_rgba(cr, t.shadowColor.r / 255.0, t.shadowColor.g / 255.0, t.shadowColor.b / 255.0, t.shadowColor.a / 255.0);
        cairo_move_to(cr, r.x + t.dx, y + t.dy);
        pango_cairo_show_layout(cr, l);
    }
    cairo_set_source_rgba(cr, t.color.r / 255.0, t.color.g / 255.0, t.color.b / 255.0, t.color.a / 255.0);
    cairo_move_to(cr, r.x, y);
    pango_cairo_show_layout(cr, l);
    cairo_restore(cr);
    g_object_unref(l);
}

int MTextWidth(const Mss::Font& f, const std::string& text, bool bold = false)
{
    static cairo_surface_t* sc = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    cairo_t* cr = cairo_create(sc);
    PangoLayout* l = pango_cairo_create_layout(cr);
    PangoFontDescription* fd = MFont(f, bold);
    pango_layout_set_font_description(l, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(l, text.c_str(), -1);
    int w, h;
    pango_layout_get_pixel_size(l, &w, &h);
    g_object_unref(l);
    cairo_destroy(cr);
    return w;
}

Rgb ToRgb(RGBA c) { return Rgb{ c.r / 255.0, c.g / 255.0, c.b / 255.0 }; }

} // namespace

namespace Skin {

bool Gtk() { return g_gtk; }
bool Msstyles() { return g_mss; }
int BarHeight() { return g_mss ? MsSkin::BarHeight() : 0; }
bool TaskMetrics(int& top, int& bottom, int& gap, int& maxW, int& minW) { return g_mss && MsSkin::TaskMetrics(top, bottom, gap, maxW, minW); }
bool FloatingStart(int& w, int& h) { return g_mss && MsSkin::FloatingStart(w, h); }
void PaintFloatingStart(cairo_t* cr, const Rect& r, int state)
{
    Paint(cr, r, [&](const Surface& s, IRect b) { MsSkin::PaintFloatingStart(s, b, state); });
}
int StartButtonWidth(int barH)
{
    if (!g_mss) return 0;
    int w = MsSkin::StartWidth(barH);
    if (w >= 0) return w;
    MsSkin::Text t = MsSkin::StartText();
    return MsSkin::StartChrome() + MTextWidth(t.font, MsSkin::StartLabel());
}
const XpTheme::Theme& Theme() { return g_theme; }

bool Load(const std::string& spec, std::string& err)
{
    XpTheme::Theme t;
    if (!XpTheme::Load(spec, t, err)) return false;
    if (!t.Luna() && !t.mss && !t.retro && !EnsureGtk()) { err = "GTK 3 could not start on this display."; return false; }

    FlushStrips();
    FlushContexts();
    g_theme = std::move(t);
    g_gtk = !g_theme.Luna();
    g_mss = (bool)g_theme.mss || g_theme.retro;
    MsSkin::Set(g_theme.mss, g_scale);
    MsSkin::SetRetro(g_theme.retro);
    if (!g_gtk || g_mss) return true;

    GdkScreen* screen = gdk_screen_get_default();
    if (!g_reset) {
        g_reset = gtk_css_provider_new();
        gtk_css_provider_load_from_data(g_reset, kResetCss, -1, nullptr);
        gtk_style_context_add_provider_for_screen(screen, GTK_STYLE_PROVIDER(g_reset), kResetPriority);
    }
    if (g_provider) {
        gtk_style_context_remove_provider_for_screen(screen, GTK_STYLE_PROVIDER(g_provider));
        g_object_unref(g_provider);
    }
    g_provider = gtk_css_provider_new();
    GError* e = nullptr;
    if (!g_theme.gtk3Css.empty()) {
        // Let GTK find the theme by name too, so its own fallbacks do not mix in Adwaita.
        g_object_set(gtk_settings_get_default(), "gtk-theme-name", g_theme.name.c_str(), nullptr);
        gtk_css_provider_load_from_path(g_provider, g_theme.gtk3Css.c_str(), &e);
    } else {
        std::string css = PaletteCss(g_theme);
        gtk_css_provider_load_from_data(g_provider, css.c_str(), -1, &e);
    }
    if (e) {
        fprintf(stderr, "xpshell: %s: %s\n", g_theme.name.c_str(), e->message);   // GTK keeps what parsed
        g_error_free(e);
    }
    gtk_style_context_add_provider_for_screen(screen, GTK_STYLE_PROVIDER(g_provider), kThemePriority);
    return true;
}

int TextWidth(const std::string& text)
{
    if (g_mss) return MTextWidth(MsSkin::UiFont(), text);
    static cairo_surface_t* sc = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    cairo_t* cr = cairo_create(sc);
    PangoFontDescription* fd = nullptr;
    gtk_style_context_get(Ctx(pStartFooterLabel, Normal), GTK_STATE_FLAG_NORMAL, GTK_STYLE_PROPERTY_FONT, &fd, nullptr);
    PangoLayout* l = pango_cairo_create_layout(cr);
    pango_cairo_context_set_resolution(pango_layout_get_context(l), 96.0 * g_scale);
    pango_layout_context_changed(l);
    if (fd) { pango_layout_set_font_description(l, fd); pango_font_description_free(fd); }
    pango_layout_set_text(l, text.c_str(), -1);
    int w, h;
    pango_layout_get_pixel_size(l, &w, &h);
    g_object_unref(l);
    cairo_destroy(cr);
    return w;
}

// Menu text in the theme's menu font: width and height (for the classic Start menu's layout).
void MenuTextSize(const std::string& text, bool bold, int& w, int& h)
{
    static cairo_surface_t* sc = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    cairo_t* cr = cairo_create(sc);
    if (!Gtk()) {
        w = Draw::TextWidth(cr, text, S(11), bold);
        h = S(15);
        cairo_destroy(cr);
        return;
    }
    if (g_mss) {
        w = MTextWidth(MsSkin::UiFont(), text, bold);
        h = S(15);
        cairo_destroy(cr);
        return;
    }
    PangoFontDescription* fd = nullptr;
    gtk_style_context_get(Ctx(pMenuLabel, Normal), GTK_STATE_FLAG_NORMAL, GTK_STYLE_PROPERTY_FONT, &fd, nullptr);
    PangoLayout* l = pango_cairo_create_layout(cr);
    pango_cairo_context_set_resolution(pango_layout_get_context(l), 96.0 * g_scale);
    pango_layout_context_changed(l);
    if (fd) {
        if (bold) pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
        pango_layout_set_font_description(l, fd);
        pango_font_description_free(fd);
    }
    pango_layout_set_text(l, text.empty() ? " " : text.c_str(), -1);
    pango_layout_get_pixel_size(l, &w, &h);
    if (text.empty()) w = 0;
    g_object_unref(l);
    cairo_destroy(cr);
}

// ---- taskbar --------------------------------------------------------------------

void Bar(cairo_t* cr, const Rect& r)
{
    if (g_mss) { Paint(cr, r, [](const Surface& s, IRect b) { MsSkin::Bar(s, b); }); return; }
    Chain(cr, pBar, 0, r, Normal);
}

void StartButton(cairo_t* cr, const Rect& r, int state)
{
    if (g_mss) {
        IRect tr;
        MsSkin::Text st = MsSkin::StartText();
        int lw = MTextWidth(st.font, MsSkin::StartLabel());
        Paint(cr, r, [&](const Surface& s, IRect b) { tr = MsSkin::StartButton(s, b, state, lw); });
        if (!tr.empty() && *MsSkin::StartLabel()) MText(cr, MsSkin::StartText(), MsSkin::StartLabel(), RR(tr), Draw::Left);
        return;
    }
    Rect c = Chain(cr, pStart, 1, r, state);
    int is = std::min(S(16), c.h);
    int x = c.x + S(2);
    if (auto icon = Draw::ThemeIcon("start-here", is)) { Draw::Icon(cr, icon, x, c.y + (c.h - is) / 2, is); x += is + S(4); }
    Text(cr, pStartLabel, state, "Start", Rect{ x, c.y, c.right() - x, c.h }, Draw::Left, true);
}

void TaskButton(cairo_t* cr, const Rect& r, int state, bool attention, cairo_surface_t* icon, const std::string& title)
{
    if (g_mss) {
        IRect c;
        Paint(cr, r, [&](const Surface& s, IRect b) { c = MsSkin::TaskButton(s, b, state, attention); });
        int is = std::min(S(16), r.h - S(4));
        Draw::Icon(cr, icon, c.l + S(2), c.t + (c.h() - is) / 2, is);
        int tx = c.l + S(2) + is + S(5);
        MText(cr, MsSkin::TaskText(state), title, Rect{ tx, c.t, c.r - tx, c.h() }, Draw::Left);
        return;
    }
    // A window wanting attention shows as GTK's "needs-attention" highlight: the selected colour.
    Rect c = Chain(cr, pTask, 2, r, state);
    if (attention && !(state & Checked)) {
        GdkRGBA sel;
        if (!gtk_style_context_lookup_color(Ctx(pTask, Normal), "theme_selected_bg_color", &sel) &&
            !gtk_style_context_lookup_color(Ctx(pTask, Normal), "selected_bg_color", &sel))
            sel = GdkRGBA{ 0.95, 0.62, 0.17, 1 };
        cairo_set_source_rgba(cr, sel.red, sel.green, sel.blue, 0.55);
        cairo_rectangle(cr, c.x, c.y, c.w, c.h);
        cairo_fill(cr);
    }
    int is = std::min(S(16), c.h);
    Draw::Icon(cr, icon, c.x + S(2), c.y + (c.h - is) / 2, is);
    int tx = c.x + S(2) + is + S(4);
    Text(cr, pTaskLabel, state, title, Rect{ tx, c.y, c.right() - tx, c.h }, Draw::Left);
}

void Tray(cairo_t* cr, const Rect& r)
{
    if (g_mss) { Paint(cr, r, [](const Surface& s, IRect b) { MsSkin::Tray(s, b); }); return; }
    Chain(cr, pTray, 1, r, Normal);
}

void Clock(cairo_t* cr, const Rect& r, const std::string& text)
{
    if (g_mss) { MText(cr, MsSkin::ClockText(), text, r, Draw::Center); return; }
    Rect c = Chain(cr, pClock, 1, r, Normal);
    Text(cr, pClockLabel, Normal, text, c.w > 0 ? c : r, Draw::Center);
}

// Text on the bar itself (toolbar titles and buttons): the clock's colours without its frame.
void BarLabel(cairo_t* cr, const Rect& r, const std::string& text, Draw::Align a)
{
    if (g_mss) { MText(cr, MsSkin::ClockText(), text, r, a); return; }
    if (!Gtk()) { Draw::ShadowText(cr, text, r, S(11), C(0xFFFFFF), C(0x0B50A8), a); return; }
    Text(cr, pClockLabel, Normal, text, r, a);
}

void Chevron(cairo_t* cr, const Rect& r, bool expanded, bool hot)
{
    if (g_mss) {
        Paint(cr, r, [&](const Surface& s, IRect b) { MsSkin::Chevron(s, b, expanded, hot ? Hover : Normal); });
        return;
    }
    Rect c = Chain(cr, pChevron, 1, r, hot ? Hover : Normal);
    Rgb fg = ColorOf(pChevron, hot ? Hover : Normal);
    double cx = c.x + c.w / 2.0, cy = c.y + c.h / 2.0, a = std::max(2.0, std::min(c.w, c.h) * 0.22);
    double d = expanded ? 1 : -1;
    cairo_new_path(cr);
    cairo_set_source_rgb(cr, fg.r, fg.g, fg.b);
    cairo_set_line_width(cr, std::max(1.2, g_scale * 1.4));
    for (double off : { -a * 0.9, a * 0.9 }) {
        cairo_move_to(cr, cx + off - d * a * 0.6, cy - a);
        cairo_line_to(cr, cx + off + d * a * 0.4, cy);
        cairo_line_to(cr, cx + off - d * a * 0.6, cy + a);
    }
    cairo_stroke(cr);
}

// ---- Start panel ---------------------------------------------------------------------

int PanelHeaderHeight()
{
    if (g_mss) return MsSkin::PanelHeaderHeight();
    if (cairo_surface_t* s = Strip(S(380), true, " ")) return cairo_image_surface_get_height(s) + S(6);
    return S(34);
}

void PanelBackground(cairo_t* cr, const Rect& all)
{
    if (g_mss) { Paint(cr, all, [](const Surface& s, IRect b) { MsSkin::PanelBackground(s, b); }); return; }
    Chain(cr, pStartMenu, 0, all, Normal);
    Chain(cr, pStartFrame, 1, all, Normal);   // the raised frame, drawn over the edges
}

void PanelHeader(cairo_t* cr, const Rect& r, const std::string& user)
{
    if (g_mss) {
        IRect tr;
        Paint(cr, r, [&](const Surface& s, IRect b) { tr = MsSkin::PanelHeader(s, b); });
        IRect pic = MsSkin::PanelPicture();
        if (!pic.empty()) {
            int is = std::min(pic.w(), pic.h());
            if (auto ic = Draw::ThemeIcon("avatar-default", is)) Draw::Icon(cr, ic, pic.l + (pic.w() - is) / 2, pic.t + (pic.h() - is) / 2, is);
            else if (auto ic2 = Draw::ThemeIcon("system-users", is)) Draw::Icon(cr, ic2, pic.l + (pic.w() - is) / 2, pic.t + (pic.h() - is) / 2, is);
        }
        MText(cr, MsSkin::HeaderText(), user, RR(tr), Draw::Left);
        return;
    }
    // XP's header shows who is logged on; with a GTK theme it becomes the theme's active title bar.
    if (cairo_surface_t* s = Strip(r.w - S(6), true, user)) {
        int sh = cairo_image_surface_get_height(s);
        cairo_set_source_surface(cr, s, r.x + S(3), r.y + (r.h - sh) / 2);
        cairo_paint(cr);
        return;
    }
    Rect c = Chain(cr, pHeaderbar, 1, r, Normal);
    Text(cr, pHeaderLabel, Normal, user, Rect{ c.x + S(8), c.y, c.w - S(16), c.h }, Draw::Left, true);
}

void PanelColumns(cairo_t* cr, const Rect& left, const Rect& right)
{
    if (g_mss) {
        int x0 = std::min(left.x, right.x), y0 = std::min(left.y, right.y);
        Rect all{ x0, y0, std::max(left.right(), right.right()) - x0, std::max(left.bottom(), right.bottom()) - y0 };
        Paint(cr, all, [&](const Surface& s, IRect) { MsSkin::PanelColumns(s, IR(left), IR(right)); });
        return;
    }
    Chain(cr, pStartList, 1, left, Normal);
    (void)right;   // the window background already is the right column
}

void PanelItem(cairo_t* cr, const Rect& r, bool hot, bool rightColumn)
{
    if (g_mss) { if (hot) Paint(cr, r, [&](const Surface& s, IRect b) { MsSkin::PanelItem(s, b, hot, rightColumn); }); return; }
    if (!hot) return;
    if (rightColumn) Chain(cr, pStartButton, 1, r, Hover);
    else {
        GtkStyleContext* c = Ctx(pStartList, 0);
        GtkStateFlags st = GTK_STATE_FLAG_SELECTED;
        gtk_style_context_save(c);
        gtk_style_context_set_state(c, st);
        gtk_style_context_add_class(c, "cell");
        gtk_render_background(c, cr, r.x, r.y, r.w, r.h);
        gtk_style_context_restore(c);
    }
}

void PanelText(cairo_t* cr, const Rect& r, const std::string& text, bool hot, bool rightColumn, bool bold, Draw::Align a)
{
    if (g_mss) { MText(cr, MsSkin::PanelText(hot, rightColumn), text, r, a, bold); return; }
    if (rightColumn) { Text(cr, pStartButtonLabel, hot ? Hover : Normal, text, r, a, bold); return; }
    // Tree view text: the selected colour when highlighted.
    GtkStyleContext* c = Ctx(pStartList, 0);
    gtk_style_context_save(c);
    if (hot) gtk_style_context_set_state(c, GTK_STATE_FLAG_SELECTED);
    GdkRGBA col;
    gtk_style_context_get_color(c, gtk_style_context_get_state(c), &col);
    gtk_style_context_restore(c);
    PangoFontDescription* fd = nullptr;
    gtk_style_context_get(Ctx(pStartList, 0), GTK_STATE_FLAG_NORMAL, GTK_STYLE_PROPERTY_FONT, &fd, nullptr);
    PangoLayout* l = pango_cairo_create_layout(cr);
    pango_cairo_context_set_resolution(pango_layout_get_context(l), 96.0 * g_scale);
    pango_layout_context_changed(l);
    if (fd) {
        if (bold) pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
        pango_layout_set_font_description(l, fd);
        pango_font_description_free(fd);
    }
    pango_layout_set_text(l, text.c_str(), -1);
    pango_layout_set_width(l, r.w * PANGO_SCALE);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    pango_layout_set_alignment(l, a == Draw::Right ? PANGO_ALIGN_RIGHT : a == Draw::Center ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT);
    int tw, th;
    pango_layout_get_pixel_size(l, &tw, &th);
    cairo_set_source_rgba(cr, col.red, col.green, col.blue, col.alpha);
    cairo_move_to(cr, r.x, r.y + (r.h - th) / 2);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
}

// A separator is as tall as its own min-height plus margins, centred on the line.
void Separator(cairo_t* cr, const Path& p, Rect band)
{
    GtkStyleContext* c = Ctx(p, Normal);
    gint minh = 1;
    gtk_style_context_get(c, GTK_STATE_FLAG_NORMAL, "min-height", &minh, nullptr);
    GtkBorder m, b;
    gtk_style_context_get_margin(c, GTK_STATE_FLAG_NORMAL, &m);
    gtk_style_context_get_border(c, GTK_STATE_FLAG_NORMAL, &b);
    int h = std::max(1, minh) + b.top + b.bottom + m.top + m.bottom;
    h = std::min(h, band.h);
    Chain(cr, p, p.size() - 1, Rect{ band.x, band.y + (band.h - h) / 2, band.w, h }, Normal);
}

void PanelSeparator(cairo_t* cr, int x1, int x2, int y, bool rightColumn)
{
    if (g_mss) {
        Paint(cr, Rect{ x1, y - S(4), x2 - x1, S(9) }, [&](const Surface& s, IRect) { MsSkin::PanelSeparator(s, x1, x2, y, rightColumn); });
        return;
    }
    Separator(cr, pStartSeparator, Rect{ x1, y - S(3), x2 - x1, S(7) });
}

void PanelFooter(cairo_t* cr, const Rect& r)
{
    if (g_mss) { Paint(cr, r, [](const Surface& s, IRect b) { MsSkin::PanelFooter(s, b); }); return; }
    PanelSeparator(cr, r.x + S(4), r.right() - S(4), r.y + S(1));
}

bool PanelAllPrograms(cairo_t* cr, const Rect& r, bool hot, const std::string& text)
{
    if (!g_mss) return false;
    IRect arrow;
    bool drawn = false;
    Paint(cr, r, [&](const Surface& s, IRect b) { drawn = MsSkin::AllPrograms(s, b, hot, arrow); });
    MsSkin::Text t = MsSkin::PanelText(hot, false);
    int ax = drawn ? arrow.l : r.right() - S(24);
    MText(cr, t, text, Rect{ r.x, r.y, ax - S(6) - r.x, r.h }, Draw::Right, true);
    if (!drawn) MText(cr, t, "\u25B6", Rect{ ax, r.y, S(14), r.h }, Draw::Center);
    return true;
}

void PanelFooterButton(cairo_t* cr, const Rect& r, bool hot, const std::string& text, int textX)
{
    if (g_mss) {
        Paint(cr, r, [&](const Surface& s, IRect b) { MsSkin::PanelFooterButton(s, b, hot); });
        MText(cr, MsSkin::FooterText(hot), text, Rect{ textX, r.y, r.right() - textX, r.h }, Draw::Left);
        return;
    }
    Rect c = Chain(cr, pStartFooterButton, 1, r, hot ? Hover : Normal);
    Text(cr, pStartFooterLabel, hot ? Hover : Normal, text, Rect{ textX, c.y, c.right() - textX, c.h }, Draw::Left);
}

// ---- menus -------------------------------------------------------------------------

// GTK 3 popups: the window's client-side "decoration" node draws the border (Chicago95's
// raised 3D frame lives there), and the menu fills the space inside it.
void MenuBackground(cairo_t* cr, const Rect& r)
{
    if (g_mss) { Paint(cr, r, [](const Surface& s, IRect b) { MsSkin::MenuBackground(s, b); }); return; }
    Rect inner = Chain(cr, pPopupFrame, 0, r, Normal);
    Chain(cr, pMenu, 1, inner, Normal);
}

int MenuInset()
{
    if (g_mss) return MsSkin::MenuInset();
    Rect r{ 0, 0, 1000, 1000 };
    Rect c = Chain(nullptr, pPopupFrame, 1, r, Normal, false);
    c = Chain(nullptr, pMenu, 1, c, Normal, false);
    return std::max(1, std::min(c.x, S(12)));
}

void MenuItem(cairo_t* cr, const Rect& r, bool hot, bool disabled)
{
    if (g_mss) { if (hot) Paint(cr, r, [&](const Surface& s, IRect b) { MsSkin::MenuItem(s, b, hot, disabled); }); return; }
    if (hot && !disabled) Chain(cr, pMenuItem, 2, r, Hover);
}

Rgb MenuText(bool hot, bool disabled)
{
    if (g_mss) return ToRgb(MsSkin::MenuText(hot, disabled).color);
    return ColorOf(pMenuLabel, disabled ? Disabled : hot ? Hover : Normal);
}

void MenuItemText(cairo_t* cr, const Rect& r, const std::string& text, bool hot, bool disabled, bool bold)
{
    if (g_mss) { MText(cr, MsSkin::MenuText(hot, disabled), text, r, Draw::Left, bold); return; }
    Text(cr, pMenuLabel, disabled ? Disabled : hot ? Hover : Normal, text, r, Draw::Left, bold);
}

void MenuSeparator(cairo_t* cr, const Rect& r)
{
    if (g_mss) { Paint(cr, r, [](const Surface& s, IRect b) { MsSkin::MenuSeparator(s, b); }); return; }
    Separator(cr, pMenuSep, r);
}

void MenuScroll(cairo_t* cr, const Rect& r, bool up, bool enabled, bool hot)
{
    if (g_mss) { Paint(cr, r, [&](const Surface& s, IRect b) { MsSkin::MenuScroll(s, b, up, enabled, hot); }); return; }
    const Path& p = up ? pMenuArrowTop : pMenuArrowBottom;
    int st = !enabled ? Disabled : hot ? Hover : Normal;
    Rect c = Chain(cr, p, 2, r, st);
    GtkStyleContext* ctx = Ctx(p, st);
    double size = std::min(c.h > 0 ? c.h : r.h, S(10));
    gtk_render_arrow(ctx, cr, up ? 0 : G_PI, r.x + (r.w - size) / 2.0, r.y + (r.h - size) / 2.0, size);
}

// ---- tooltip ---------------------------------------------------------------------------

void Tooltip(cairo_t* cr, const Rect& r)
{
    if (g_mss) { Paint(cr, r, [](const Surface& s, IRect b) { MsSkin::Tooltip(s, b); }); return; }
    Chain(cr, pTooltip, 0, r, Normal);
}

void TooltipText(cairo_t* cr, const Rect& r, const std::string& text)
{
    if (g_mss) { MText(cr, MsSkin::TipText(), text, r, Draw::Left); return; }
    Text(cr, pTooltipLabel, Normal, text, r, Draw::Left);
}

// ---- dialogs -----------------------------------------------------------------------------

void DialogBackground(cairo_t* cr, const Rect& r)
{
    if (g_mss) { Paint(cr, r, [](const Surface& s, IRect b) { MsSkin::DialogBackground(s, b); }); return; }
    Chain(cr, pDialog, 0, r, Normal);
}

void DialogFrame(cairo_t* cr, const Rect& r)
{
    if (g_mss) { Paint(cr, r, [](const Surface& s, IRect b) { MsSkin::DialogFrame(s, b); }); return; }
    Chain(cr, pDialogFrame, 1, r, Normal);
}

int DialogTitleHeight()
{
    if (g_mss && (!g_theme.frame || !MsSkin::FrameTitles())) return MsSkin::DialogTitleHeight();
    if (cairo_surface_t* s = Strip(S(300), true, " ")) return cairo_image_surface_get_height(s);
    return S(26);
}

void DialogTitle(cairo_t* cr, const Rect& r, const std::string& title)
{
    if (g_mss && !MsSkin::FrameTitles()) {
        Paint(cr, Rect{ r.x - S(3), r.y - S(3), r.w + S(6), r.h + S(3) }, [&](const Surface& s, IRect) { MsSkin::DialogTitle(s, IR(r)); });
        MText(cr, MsSkin::DialogTitleText(), title, Rect{ r.x + S(6), r.y, r.w - S(12), r.h }, Draw::Left, MsSkin::BoldTitle());
        return;
    }
    if (cairo_surface_t* s = Strip(r.w, true, title)) {
        cairo_set_source_surface(cr, s, r.x, r.y);
        cairo_paint(cr);
        return;
    }
    if (g_mss) {
        Paint(cr, Rect{ r.x - S(3), r.y - S(3), r.w + S(6), r.h + S(3) }, [&](const Surface& s, IRect) { MsSkin::DialogTitle(s, IR(r)); });
        MText(cr, MsSkin::DialogTitleText(), title, Rect{ r.x + S(6), r.y, r.w - S(12), r.h }, Draw::Left, true);
        return;
    }
    Rect c = Chain(cr, pHeaderbar, 1, r, Normal);
    Text(cr, pHeaderLabel, Normal, title, Rect{ c.x + S(6), c.y, c.w - S(12), c.h }, Draw::Left, true);
}

void DialogText(cairo_t* cr, const Rect& r, const std::string& text, Draw::Align a, int maxLines)
{
    if (g_mss) { MText(cr, MsSkin::DialogText(), text, r, a, false, maxLines); return; }
    Text(cr, pDialogLabel, Normal, text, r, a, false, maxLines);
}

void Button(cairo_t* cr, const Rect& r, const std::string& label, bool hot, bool isDefault)
{
    if (g_mss) {
        IRect c;
        Paint(cr, r, [&](const Surface& s, IRect b) { c = MsSkin::Button(s, b, hot ? Hover : Normal, isDefault); });
        MText(cr, MsSkin::ButtonText(hot ? Hover : Normal), label, RR(c), Draw::Center);
        return;
    }
    Rect c = Chain(cr, isDefault ? pButtonDefault : pButton, 1, r, hot ? Hover : Normal);
    Text(cr, pButtonLabel, hot ? Hover : Normal, label, c.w > 0 ? c : r, Draw::Center);
}

void Entry(cairo_t* cr, const Rect& r)
{
    if (g_mss) { Paint(cr, r, [](const Surface& s, IRect b) { MsSkin::Entry(s, b); }); return; }
    Chain(cr, pEntry, 1, r, Normal);
}

// ---- the classic Start menu in the desktop theme ---------------------------------------------

namespace {

// Cairo on an Os surface (the menu's premultiplied ARGB image), limited to `r`.
template <class F> void OnSurface(const Surface& s, IRect r, F f)
{
    IRect c = isect(s.clip, r);
    if (c.empty()) return;
    cairo_surface_t* cs = cairo_image_surface_create_for_data((unsigned char*)s.at(c.l, c.t), CAIRO_FORMAT_ARGB32,
                                                              c.w(), c.h(), s.stride * 4);
    cairo_t* cr = cairo_create(cs);
    cairo_translate(cr, -c.l, -c.t);
    f(cr);
    cairo_destroy(cr);
    cairo_surface_flush(cs);
    cairo_surface_destroy(cs);
}

Rect RR(IRect r) { return Rect{ r.l, r.t, r.w(), r.h() }; }

struct ThemePainter : Os::Painter {
    void Background(const Surface& s, IRect r) override
    {
        OnSurface(s, r, [&](cairo_t* cr) {
            if (Gtk()) { MenuBackground(cr, RR(r)); return; }
            Draw::Fill(cr, RR(r), C(0xFFFFFF));   // Luna: white with XP's grey menu border
            cairo_set_source_rgb(cr, 0xAC / 255.0, 0xA8 / 255.0, 0x99 / 255.0);
            cairo_set_line_width(cr, 1);
            cairo_rectangle(cr, r.l + 0.5, r.t + 0.5, r.w() - 1, r.h() - 1);
            cairo_stroke(cr);
        });
    }

    // The theme's title bar turned on its side, title running bottom to top: the
    // Windows 9x / 2000 banner, in whatever the desktop theme's windows look like.
    void Caption(const Surface& s, IRect strip, const std::string& text) override
    {
        OnSurface(s, strip, [&](cairo_t* cr) {
            cairo_rectangle(cr, strip.l, strip.t, strip.w(), strip.h());
            cairo_clip(cr);
            cairo_translate(cr, strip.l, strip.b);
            cairo_rotate(cr, -M_PI / 2);
            Rect bar{ 0, 0, strip.h(), strip.w() };   // along the strip, then across it
            if (Gtk()) { DialogTitle(cr, bar, text); return; }
            cairo_pattern_t* g = cairo_pattern_create_linear(0, 0, 0, bar.h);
            cairo_pattern_add_color_stop_rgb(g, 0.0, 0x3D / 255.0, 0x95 / 255.0, 0xFF / 255.0);
            cairo_pattern_add_color_stop_rgb(g, 0.35, 0x00 / 255.0, 0x58 / 255.0, 0xEE / 255.0);
            cairo_pattern_add_color_stop_rgb(g, 1.0, 0x00 / 255.0, 0x46 / 255.0, 0xC8 / 255.0);
            cairo_set_source(cr, g);
            cairo_paint(cr);
            cairo_pattern_destroy(g);
            Draw::Text(cr, text, Rect{ S(8), 0, bar.w - S(16), bar.h }, S(13), C(0xFFFFFF), Draw::Left, true);
        });
    }

    void Selection(const Surface& s, IRect r, bool disabled) override
    {
        OnSurface(s, r, [&](cairo_t* cr) {
            if (Gtk()) MenuItem(cr, RR(r), true, disabled);
            else if (!disabled) Draw::Fill(cr, RR(r), C(0x316AC5));
        });
    }

    void Separator(const Surface& s, IRect r) override
    {
        OnSurface(s, r, [&](cairo_t* cr) {
            if (Gtk()) MenuSeparator(cr, RR(r));
            else Draw::HLine(cr, r.l + S(2), r.r - S(2), r.t + r.h() / 2, C(0xC5C2B8));
        });
    }

    RGBA Text(bool hot, bool disabled) override
    {
        Rgb c = Gtk() ? MenuText(hot, disabled) : disabled ? C(0xA0A0A0) : hot ? C(0xFFFFFF) : C(0x000000);
        return RGBA{ (uint8_t)std::lround(c.r * 255), (uint8_t)std::lround(c.g * 255), (uint8_t)std::lround(c.b * 255), 255 };
    }

    int Inset() override { return Gtk() ? MenuInset() : S(3); }
    int CaptionWidth() override { return Gtk() ? DialogTitleHeight() : S(26); }
};

} // namespace

std::shared_ptr<Os::Painter> MenuPainter() { return std::make_shared<ThemePainter>(); }

} // namespace Skin
