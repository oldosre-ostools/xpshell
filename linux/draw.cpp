#include "xp.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <dirent.h>
#include <sys/stat.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#ifdef HAVE_RSVG
#include <librsvg/rsvg.h>
#endif

namespace Draw {

static void Src(cairo_t* cr, Rgb c) { cairo_set_source_rgb(cr, c.r, c.g, c.b); }

void Fill(cairo_t* cr, const Rect& r, Rgb c)
{
    Src(cr, c);
    cairo_rectangle(cr, r.x, r.y, r.w, r.h);
    cairo_fill(cr);
}

void Gradient(cairo_t* cr, const Rect& r, Rgb top, Rgb bottom)
{
    Gradient3(cr, r, top, top, bottom, 0);
}

void Gradient3(cairo_t* cr, const Rect& r, Rgb top, Rgb mid, Rgb bottom, double midAt)
{
    cairo_pattern_t* p = cairo_pattern_create_linear(0, r.y, 0, r.y + r.h);
    cairo_pattern_add_color_stop_rgb(p, 0, top.r, top.g, top.b);
    cairo_pattern_add_color_stop_rgb(p, midAt, mid.r, mid.g, mid.b);
    cairo_pattern_add_color_stop_rgb(p, 1, bottom.r, bottom.g, bottom.b);
    cairo_set_source(cr, p);
    cairo_rectangle(cr, r.x, r.y, r.w, r.h);
    cairo_fill(cr);
    cairo_pattern_destroy(p);
}

void RoundPath(cairo_t* cr, double x, double y, double w, double h, double r)
{
    r = std::min(r, std::min(w, h) / 2);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

void RoundFill(cairo_t* cr, const Rect& r, double radius, Rgb fill, Rgb border)
{
    RoundPath(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1, radius);
    Src(cr, fill);
    cairo_fill_preserve(cr);
    Src(cr, border);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

void HLine(cairo_t* cr, int x1, int x2, int y, Rgb c) { Fill(cr, Rect{ x1, y, x2 - x1, 1 }, c); }
void VLine(cairo_t* cr, int x, int y1, int y2, Rgb c) { Fill(cr, Rect{ x, y1, 1, y2 - y1 }, c); }

static PangoLayout* Layout(cairo_t* cr, const std::string& s, int px, bool bold, bool italic)
{
    PangoLayout* l = pango_cairo_create_layout(cr);
    // Tahoma when installed (it is on Windows and in Wine), then common Linux fallbacks.
    PangoFontDescription* fd = pango_font_description_from_string("Tahoma, Verdana, DejaVu Sans, Sans");
    pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
    pango_font_description_set_weight(fd, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    pango_font_description_set_style(fd, italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
    pango_layout_set_font_description(l, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(l, s.c_str(), -1);
    return l;
}

int TextWidth(cairo_t* cr, const std::string& s, int px, bool bold)
{
    PangoLayout* l = Layout(cr, s, px, bold, false);
    int w, h;
    pango_layout_get_pixel_size(l, &w, &h);
    g_object_unref(l);
    return w;
}

void Text(cairo_t* cr, const std::string& s, const Rect& r, int px, Rgb c, Align a, bool bold, bool italic, int maxLines)
{
    if (r.w <= 0) return;
    PangoLayout* l = Layout(cr, s, px, bold, italic);
    pango_layout_set_width(l, r.w * PANGO_SCALE);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    if (maxLines > 1) {
        pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_height(l, -maxLines);
    }
    pango_layout_set_alignment(l, a == Center ? PANGO_ALIGN_CENTER : a == Right ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
    int tw, th;
    pango_layout_get_pixel_size(l, &tw, &th);
    double y = maxLines > 1 ? r.y : r.y + (r.h - th) / 2.0;
    Src(cr, c);
    cairo_move_to(cr, r.x, std::floor(y));
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
}

void ShadowText(cairo_t* cr, const std::string& s, const Rect& r, int px, Rgb c, Rgb shadow, Align a, bool bold,
                bool italic, int maxLines)
{
    Rect sh = r;
    sh.x += 1; sh.y += 1;
    Text(cr, s, sh, px, shadow, a, bold, italic, maxLines);
    Text(cr, s, r, px, c, a, bold, italic, maxLines);
}

void Icon(cairo_t* cr, cairo_surface_t* icon, int x, int y, int size)
{
    if (!icon) return;
    int iw = cairo_image_surface_get_width(icon), ih = cairo_image_surface_get_height(icon);
    if (iw <= 0 || ih <= 0) return;
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, (double)size / iw, (double)size / ih);
    cairo_set_source_surface(cr, icon, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
    cairo_paint(cr);
    cairo_restore(cr);
}

static void Tile(cairo_t* cr, const Rect& r, Rgb top, Rgb bottom, Rgb border)
{
    cairo_save(cr);
    RoundPath(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1, S(3));
    cairo_clip_preserve(cr);
    cairo_pattern_t* p = cairo_pattern_create_linear(0, r.y, 0, r.y + r.h);
    cairo_pattern_add_color_stop_rgb(p, 0, top.r, top.g, top.b);
    cairo_pattern_add_color_stop_rgb(p, 1, bottom.r, bottom.g, bottom.b);
    cairo_set_source(cr, p);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(p);
    cairo_reset_clip(cr);
    Src(cr, border);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    cairo_restore(cr);
}

static void WhitePen(cairo_t* cr, double w)
{
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_set_line_width(cr, w);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
}

void PowerIcon(cairo_t* cr, const Rect& r)
{
    Tile(cr, r, C(0xF07A58), C(0xC32B10), C(0x8E1E08));
    double cx = r.x + r.w / 2.0, cy = r.y + r.h / 2.0 + r.h * 0.04, rad = r.w * 0.27;
    WhitePen(cr, std::max(2.0, r.w / 11.0));
    cairo_arc(cr, cx, cy, rad, -M_PI / 2 + 0.6, 3 * M_PI / 2 - 0.6);
    cairo_stroke(cr);
    cairo_move_to(cr, cx, cy - rad - r.h * 0.08);
    cairo_line_to(cr, cx, cy - r.h * 0.02);
    cairo_stroke(cr);
}

void LogOffIcon(cairo_t* cr, const Rect& r)
{
    Tile(cr, r, C(0xFBD35C), C(0xE08A10), C(0xA05A00));
    double x = r.x, y = r.y, w = r.w;
    WhitePen(cr, std::max(2.0, w / 11.0));
    cairo_move_to(cr, x + w * 0.42, y + w * 0.25);
    cairo_line_to(cr, x + w * 0.25, y + w * 0.25);
    cairo_line_to(cr, x + w * 0.25, y + w * 0.75);
    cairo_line_to(cr, x + w * 0.42, y + w * 0.75);
    cairo_move_to(cr, x + w * 0.40, y + w * 0.5);
    cairo_line_to(cr, x + w * 0.78, y + w * 0.5);
    cairo_move_to(cr, x + w * 0.64, y + w * 0.36);
    cairo_line_to(cr, x + w * 0.78, y + w * 0.5);
    cairo_line_to(cr, x + w * 0.64, y + w * 0.64);
    cairo_stroke(cr);
}

void RestartIcon(cairo_t* cr, const Rect& r)
{
    Tile(cr, r, C(0x7FD36A), C(0x2E8B2E), C(0x1E5E1E));
    double cx = r.x + r.w / 2.0, cy = r.y + r.h / 2.0, rad = r.w * 0.26;
    WhitePen(cr, std::max(2.0, r.w / 11.0));
    cairo_arc(cr, cx, cy, rad, -M_PI / 2, M_PI * 1.2);
    cairo_stroke(cr);
    cairo_move_to(cr, cx - r.w * 0.02, cy - rad - r.w * 0.12);
    cairo_line_to(cr, cx + r.w * 0.12, cy - rad);
    cairo_line_to(cr, cx - r.w * 0.02, cy - rad + r.w * 0.12);
    cairo_stroke(cr);
}

void StandByIcon(cairo_t* cr, const Rect& r)
{
    Tile(cr, r, C(0xFFE27A), C(0xE0B010), C(0xA07800));
    double cx = r.x + r.w / 2.0, cy = r.y + r.h / 2.0, rad = r.w * 0.24;
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_arc(cr, cx, cy, rad, 0, 2 * M_PI);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.88, 0.69, 0.06);
    cairo_arc(cr, cx + rad * 0.55, cy - rad * 0.35, rad, 0, 2 * M_PI);
    cairo_fill(cr);
}

// ---- freedesktop icon themes ----------------------------------------------------

namespace {
struct Found { std::string path; int size; };
std::map<std::string, Found> g_index;     // icon name -> best file
bool g_indexed = false;
std::map<std::string, cairo_surface_t*> g_cache;

int SizeFromPath(const std::string& p)
{
    // .../48x48/apps/foo.png -> 48 ; scalable -> 256 ; pixmaps -> 48
    if (p.find("/scalable/") != std::string::npos) return 256;
    size_t pos = p.find('x');
    while (pos != std::string::npos) {
        size_t a = pos, b = pos + 1;
        while (a > 0 && isdigit((unsigned char)p[a - 1])) --a;
        while (b < p.size() && isdigit((unsigned char)p[b])) ++b;
        if (a < pos && b > pos + 1 && p[a - 1] == '/') return atoi(p.c_str() + a);
        pos = p.find('x', pos + 1);
    }
    return 48;
}

void Scan(const std::string& dir, int themeRank, int depth)
{
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        std::string full = dir + "/" + n;
        struct stat st;
        if (stat(full.c_str(), &st)) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < 4) Scan(full, themeRank, depth + 1);
            continue;
        }
        size_t dot = n.rfind('.');
        if (dot == std::string::npos) continue;
        std::string ext = n.substr(dot);
#ifdef HAVE_RSVG
        if (ext != ".png" && ext != ".svg") continue;
#else
        if (ext != ".png") continue;
#endif
        std::string name = n.substr(0, dot);
        int size = SizeFromPath(full) + themeRank * 10000;   // earlier themes win
        auto it = g_index.find(name);
        // Prefer: better theme, then size closest to 48 from above.
        auto score = [](int s) { int px = s % 10000; int rank = s / 10000; return rank * 100000 + (px >= 48 ? px - 48 : 1000 + 48 - px); };
        if (it == g_index.end() || score(size) < score(it->second.size)) g_index[name] = Found{ full, size };
    }
    closedir(d);
}

std::vector<std::string> DataDirs()
{
    std::vector<std::string> v;
    const char* home = getenv("HOME");
    const char* xdh = getenv("XDG_DATA_HOME");
    v.push_back(xdh && *xdh ? xdh : std::string(home ? home : "") + "/.local/share");
    const char* xdd = getenv("XDG_DATA_DIRS");
    std::string dirs = xdd && *xdd ? xdd : "/usr/local/share:/usr/share";
    size_t s = 0;
    while (s <= dirs.size()) {
        size_t e = dirs.find(':', s);
        if (e == std::string::npos) e = dirs.size();
        if (e > s) v.push_back(dirs.substr(s, e - s));
        s = e + 1;
    }
    return v;
}

void BuildIndex()
{
    g_indexed = true;
    const char* themeEnv = getenv("XPSHELL_ICON_THEME");
    std::vector<std::string> themes;
    if (themeEnv && *themeEnv) themes.push_back(themeEnv);
    for (auto t : { "Adwaita", "mate", "elementary-xfce", "Papirus", "breeze", "gnome", "Humanity", "hicolor" })
        themes.push_back(t);
    auto dirs = DataDirs();
    int rank = 0;
    for (auto& t : themes) {
        for (auto& d : dirs) Scan(d + "/icons/" + t, rank, 0);
        ++rank;
    }
    for (auto& d : dirs) Scan(d + "/pixmaps", rank, 3);
}

cairo_surface_t* LoadFile(const std::string& path, int size)
{
    if (path.size() > 4 && path.compare(path.size() - 4, 4, ".png") == 0) {
        cairo_surface_t* s = cairo_image_surface_create_from_png(path.c_str());
        if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) return s;
        cairo_surface_destroy(s);
        return nullptr;
    }
#ifdef HAVE_RSVG
    if (path.size() > 4 && path.compare(path.size() - 4, 4, ".svg") == 0) {
        RsvgHandle* h = rsvg_handle_new_from_file(path.c_str(), nullptr);
        if (!h) return nullptr;
        cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
        cairo_t* cr = cairo_create(s);
        RsvgRectangle vp{ 0, 0, (double)size, (double)size };
        rsvg_handle_render_document(h, cr, &vp, nullptr);
        cairo_destroy(cr);
        g_object_unref(h);
        return s;
    }
#endif
    (void)size;
    return nullptr;
}
} // namespace

cairo_surface_t* LoadImage(const std::string& path)
{
    GdkPixbuf* pb = gdk_pixbuf_new_from_file(path.c_str(), nullptr);
    if (!pb) return nullptr;
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
    int n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
    const guchar* px = gdk_pixbuf_read_pixels(pb);
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    unsigned char* d = cairo_image_surface_get_data(s);
    int stride = cairo_image_surface_get_stride(s);
    for (int y = 0; y < h; ++y) {
        uint32_t* row = (uint32_t*)(d + y * stride);
        const guchar* p = px + y * rs;
        for (int x = 0; x < w; ++x, p += n) {
            uint32_t a = n == 4 ? p[3] : 255;
            row[x] = (a << 24) | ((p[0] * a / 255) << 16) | ((p[1] * a / 255) << 8) | (p[2] * a / 255);
        }
    }
    cairo_surface_mark_dirty(s);
    g_object_unref(pb);
    return s;
}

cairo_surface_t* ThemeIcon(const std::string& nameOrPath, int size)
{
    if (nameOrPath.empty()) return nullptr;
    std::string key = nameOrPath + "@" + std::to_string(size);
    auto c = g_cache.find(key);
    if (c != g_cache.end()) return c->second;

    cairo_surface_t* s = nullptr;
    if (nameOrPath[0] == '/') s = LoadFile(nameOrPath, size);
    else {
        if (!g_indexed) BuildIndex();
        std::string name = nameOrPath;
        for (auto ext : { ".png", ".svg", ".xpm" })
            if (name.size() > 4 && name.compare(name.size() - 4, 4, ext) == 0) name.resize(name.size() - 4);
        auto it = g_index.find(name);
        if (it != g_index.end()) s = LoadFile(it->second.path, size);
    }
    g_cache[key] = s;
    return s;
}

} // namespace Draw
