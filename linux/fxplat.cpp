// FauxDWM's platform hooks (common/fx/fxcore.h) for Linux: files, images via
// gdk-pixbuf, text via Pango. Drawing targets are FauxDWM Surfaces, whose pixels
// (premultiplied 0xAARRGGBB) are exactly cairo's ARGB32 format.
#include <unistd.h>
#include "../common/theme.h"
#include "xp.h"
#include <dirent.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <sys/stat.h>

bool platReadFile(const std::string& p, std::string& out)
{
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;
    char b[65536];
    size_t n;
    out.clear();
    while ((n = fread(b, 1, sizeof b, f)) > 0) out.append(b, n);
    fclose(f);
    return true;
}
bool platWriteFile(const std::string& p, const std::string& data)
{
    FILE* f = fopen(p.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    return fclose(f) == 0 && ok;
}
bool platIsDir(const std::string& p) { struct stat s; return !stat(p.c_str(), &s) && S_ISDIR(s.st_mode); }
bool platIsFile(const std::string& p) { struct stat s; return !stat(p.c_str(), &s) && S_ISREG(s.st_mode); }

std::vector<std::string> platListDir(const std::string& dir)
{
    std::vector<std::string> v;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) v.push_back(e->d_name);
        closedir(d);
    }
    return v;
}

static bool FromPixbuf(GdkPixbuf* pb, Image& out)
{
    if (!pb) return false;
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb);
    int rs = gdk_pixbuf_get_rowstride(pb);
    const guchar* px = gdk_pixbuf_read_pixels(pb);
    out.alloc(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const guchar* p = px + y * rs + x * n;
            out.px[(size_t)y * w + x] = premul(RGBA{ p[0], p[1], p[2], (uint8_t)(n == 4 ? p[3] : 255) });
        }
    g_object_unref(pb);
    return true;
}

bool platLoadImage(const std::string& path, Image& out) { return FromPixbuf(gdk_pixbuf_new_from_file(path.c_str(), nullptr), out); }

bool platDecodeImage(const void* data, size_t size, Image& out)
{
    GdkPixbufLoader* l = gdk_pixbuf_loader_new();
    bool ok = gdk_pixbuf_loader_write(l, (const guchar*)data, size, nullptr) && gdk_pixbuf_loader_close(l, nullptr);
    GdkPixbuf* pb = ok ? gdk_pixbuf_loader_get_pixbuf(l) : nullptr;
    if (pb) g_object_ref(pb);
    g_object_unref(l);
    return FromPixbuf(pb, out);
}

bool platAccentColor(RGBA&) { return false; }

// Title text: the desktop's UI font, bold for titles, at the theme's scale.
static PangoFontDescription* TitleFont(const FontSpec& f, int dpi)
{
    PangoFontDescription* d = pango_font_description_from_string("Tahoma, DejaVu Sans, Sans");
    double px = (f.tiny ? 10.0 : 12.0) * f.scale * dpi / 96.0;
    pango_font_description_set_absolute_size(d, px * PANGO_SCALE);
    pango_font_description_set_weight(d, f.bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    return d;
}

static PangoLayout* MakeLayout(cairo_t* cr, const std::wstring& s, const FontSpec& f, int dpi)
{
    PangoLayout* l = pango_cairo_create_layout(cr);
    PangoFontDescription* d = TitleFont(f, dpi);
    pango_layout_set_font_description(l, d);
    pango_font_description_free(d);
    std::string u;
    for (wchar_t c : s) {   // wchar_t is UTF-32 on Linux
        char buf[8];
        int n = g_unichar_to_utf8((gunichar)c, buf);
        u.append(buf, n);
    }
    pango_layout_set_text(l, u.c_str(), -1);
    return l;
}

static cairo_t* ScratchCr()
{
    static cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    static cairo_t* cr = cairo_create(s);
    return cr;
}

int platTextHeight(const FontSpec& f, int dpi)
{
    PangoLayout* l = MakeLayout(ScratchCr(), L"Ag", f, dpi);
    int w, h;
    pango_layout_get_pixel_size(l, &w, &h);
    g_object_unref(l);
    return h;
}

int platTextWidth(const std::wstring& s, const FontSpec& f, int dpi)
{
    PangoLayout* l = MakeLayout(ScratchCr(), s, f, dpi);
    int w, h;
    pango_layout_get_pixel_size(l, &w, &h);
    g_object_unref(l);
    return w;
}

void platDrawText(Surface& s, const std::wstring& text, const FontSpec& f, int dpi, IRect box, RGBA color, bool rtl)
{
    IRect clip = isect(box, s.clip);
    if (clip.empty() || text.empty()) return;
    // Wrap the Surface's own pixels: buffer origin is (ox, oy), and clip lies inside the buffer.
    int bw = s.clip.r - s.ox, bh = s.clip.b - s.oy;
    cairo_surface_t* cs = cairo_image_surface_create_for_data((unsigned char*)s.px, CAIRO_FORMAT_ARGB32, std::max(bw, s.stride),
                                                              bh, s.stride * 4);
    cairo_t* cr = cairo_create(cs);
    cairo_translate(cr, -s.ox, -s.oy);
    cairo_rectangle(cr, clip.l, clip.t, clip.w(), clip.h());
    cairo_clip(cr);
    PangoLayout* l = MakeLayout(cr, text, f, dpi);
    pango_layout_set_width(l, box.w() * PANGO_SCALE);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    pango_layout_set_alignment(l, rtl ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
    int tw, th;
    pango_layout_get_pixel_size(l, &tw, &th);
    cairo_set_source_rgba(cr, color.r / 255.0, color.g / 255.0, color.b / 255.0, color.a / 255.0);
    cairo_move_to(cr, box.l, box.t + (box.h() - th) / 2);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
    cairo_destroy(cr);
    cairo_surface_flush(cs);
    cairo_surface_destroy(cs);
}

void platDrawIcon(Surface&, void*, IRect, int) {}   // xpshell passes no window icon to the engines

std::vector<std::string> platThemeDirs()
{
    std::vector<std::string> v;
    const char* home = getenv("HOME");
    std::string h = home ? home : "";
    v.push_back(Apps::ConfigDir() + "/themes");
    v.push_back(h + "/.themes");
    const char* xdh = getenv("XDG_DATA_HOME");
    v.push_back((xdh && *xdh ? std::string(xdh) : h + "/.local/share") + "/themes");
    const char* xdd = getenv("XDG_DATA_DIRS");
    std::string dirs = xdd && *xdd ? xdd : "/usr/local/share:/usr/share";
    size_t s = 0;
    while (s <= dirs.size()) {
        size_t e = dirs.find(':', s);
        if (e == std::string::npos) e = dirs.size();
        if (e > s) v.push_back(dirs.substr(s, e - s) + "/themes");
        s = e + 1;
    }
    return v;
}

// Open-Shell start menu skins: the user's, the installed ones (share/xpshell/startmenu-skins),
// and those beside the program (a build tree, or an unpacked archive).
std::vector<std::string> platSkinDirs()
{
    std::vector<std::string> v;
    const char* home = getenv("HOME");
    std::string h = home ? home : "";
    v.push_back(Apps::ConfigDir() + "/startmenu-skins");
    const char* xdh = getenv("XDG_DATA_HOME");
    v.push_back((xdh && *xdh ? std::string(xdh) : h + "/.local/share") + "/xpshell/startmenu-skins");
    const char* xdd = getenv("XDG_DATA_DIRS");
    std::string dirs = xdd && *xdd ? xdd : "/usr/local/share:/usr/share";
    size_t s = 0;
    while (s <= dirs.size()) {
        size_t e = dirs.find(':', s);
        if (e == std::string::npos) e = dirs.size();
        if (e > s) v.push_back(dirs.substr(s, e - s) + "/xpshell/startmenu-skins");
        s = e + 1;
    }
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n > 0) {
        exe[n] = 0;
        std::string d = exe;
        d = d.substr(0, d.rfind('/'));
        v.push_back(d + "/startmenu-skins");
        v.push_back(d + "/../share/xpshell/startmenu-skins");
    }
    return v;
}

std::string platConfigDir() { return Apps::ConfigDir(); }
