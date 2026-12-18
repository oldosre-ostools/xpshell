// XP-style tooltip: pale yellow box, thin black border, Tahoma 8pt.
#include "skin.h"
#include <algorithm>

namespace {
class Tip : public XWin {
public:
    std::vector<std::string> lines;
    void paint(cairo_t* cr) override
    {
        if (Skin::Gtk()) {
            Skin::Tooltip(cr, Rect{ 0, 0, w, h });
            int y = S(2);
            for (auto& l : lines) { Skin::TooltipText(cr, Rect{ S(4), y, w - S(8), S(15) }, l); y += S(15); }
            return;
        }
        Draw::Fill(cr, Rect{ 0, 0, w, h }, C(0xFFFFE1));
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_set_line_width(cr, 1);
        cairo_rectangle(cr, 0.5, 0.5, w - 1, h - 1);
        cairo_stroke(cr);
        int y = S(2);
        for (auto& l : lines) {
            Draw::Text(cr, l, Rect{ S(4), y, w - S(8), S(15) }, S(11), C(0x000000));
            y += S(15);
        }
    }
};
Tip* g_tip = nullptr;
}

namespace Tooltip {

void Show(const std::string& text, int x, int bottomY)
{
    if (text.empty()) { Hide(); return; }
    if (!g_tip) {
        g_tip = new Tip();
        g_tip->create(0, 0, 10, 10, true, 0);
    }
    g_tip->lines.clear();
    size_t s = 0;
    while (s <= text.size() && g_tip->lines.size() < 8) {
        size_t e = text.find('\n', s);
        if (e == std::string::npos) e = text.size();
        g_tip->lines.push_back(text.substr(s, e - s));
        s = e + 1;
    }
    cairo_surface_t* sc = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    cairo_t* cr = cairo_create(sc);
    int tw = 0;
    for (auto& l : g_tip->lines) tw = std::max(tw, Skin::Gtk() ? Skin::TextWidth(l) + S(6) : Draw::TextWidth(cr, l, S(11)));
    cairo_destroy(cr);
    cairo_surface_destroy(sc);
    int w = std::min(tw + S(10), S(400)), h = (int)g_tip->lines.size() * S(15) + S(5);
    Rect scrn = X::ScreenRect();
    x = std::max(scrn.x, std::min(x - w / 2, scrn.right() - w));
    g_tip->moveResize(x, bottomY - h, w, h);
    g_tip->show();
}

void Hide() { if (g_tip) g_tip->hide(); }

}
