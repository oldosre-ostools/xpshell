#include "retrobar.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <tuple>

namespace Rb {

namespace {
#include "retrobar_data.inc"

constexpr int kNodeCount = (int)(sizeof(kNodes) / sizeof(kNodes[0]));
constexpr int kImageCount = (int)(sizeof(kImages) / sizeof(kImages[0]));

RGBA Lerp(uint32_t a, uint32_t b, double t)
{
    RGBA x = Col(a), y = Col(b);
    auto L = [&](uint8_t p, uint8_t q) { return (uint8_t)std::lround(p + (q - p) * t); };
    return RGBA{ L(x.r, y.r), L(x.g, y.g), L(x.b, y.b), L(x.a, y.a) };
}

RGBA StopsAt(const Brush& b, double t)
{
    if (b.n <= 0) return RGBA{ 0, 0, 0, 0 };
    const Stop* st = &kStops[b.s0];
    if (t <= st[0].at) return Col(st[0].c);
    for (int i = 0; i + 1 < b.n; ++i)
        if (t <= st[i + 1].at) {
            double span = st[i + 1].at - st[i].at;
            return span <= 0 ? Col(st[i + 1].c) : Lerp(st[i].c, st[i + 1].c, (t - st[i].at) / span);
        }
    return Col(st[b.n - 1].c);
}

struct Box {
    double l, t, r, b;
    double w() const { return r - l; }
    double h() const { return b - t; }
};

RGBA Unpremul(uint32_t p)
{
    uint8_t a = p >> 24;
    if (!a) return RGBA{ 0, 0, 0, 0 };
    auto u = [&](int v) { return (uint8_t)std::min(255, v * 255 / a); };
    return RGBA{ u((p >> 16) & 255), u((p >> 8) & 255), u(p & 255), a };
}

// ---- bitmaps --------------------------------------------------------------------------

std::map<int, Image> g_bitmaps;
std::map<std::tuple<int, int, int, int, int, int, int>, Image> g_scaled;

const Image* Scaled(int img, double vx, double vy, double vw, double vh, int w, int h)
{
    if (w <= 0 || h <= 0) return nullptr;
    auto key = std::make_tuple(img, (int)std::lround(vx * 10000), (int)std::lround(vy * 10000), (int)std::lround(vw * 10000),
                               (int)std::lround(vh * 10000), w, h);
    auto it = g_scaled.find(key);
    if (it != g_scaled.end()) return &it->second;
    const Image* src = Bitmap(img);
    if (!src) return nullptr;
    int sx = (int)std::lround(vx * src->w), sy = (int)std::lround(vy * src->h);
    int sw = std::max(1, (int)std::lround(vw * src->w)), sh = std::max(1, (int)std::lround(vh * src->h));
    sw = std::min(sw, src->w - sx);
    sh = std::min(sh, src->h - sy);
    if (sw <= 0 || sh <= 0) return nullptr;
    Image crop;
    crop.alloc(sw, sh);
    for (int y = 0; y < sh; ++y) memcpy(&crop.px[(size_t)y * sw], &src->px[(size_t)(sy + y) * src->w + sx], (size_t)sw * 4);
    Image& out = g_scaled[key];
    out.alloc(w, h);
    Surface s = surfaceOf(out);
    drawScaled(s, crop, IRect{ 0, 0, w, h });
    return &out;
}

// The colour of brush `b` at pixel centre (x, y), mapped onto `bounds` as WPF maps brushes
// onto an element: relative points span the bounds, absolute ones are DIPs from its corner.
RGBA BrushAt(const Brush& b, double x, double y, const Box& bounds, double k)
{
    switch (b.kind) {
    case 1: return Col(b.c);
    case 2: {
        double u, v;
        if (b.a[4] != 0) { u = (x - bounds.l) / k; v = (y - bounds.t) / k; }
        else { u = (x - bounds.l) / std::max(1.0, bounds.w()); v = (y - bounds.t) / std::max(1.0, bounds.h()); }
        double dx = b.a[2] - b.a[0], dy = b.a[3] - b.a[1], len = dx * dx + dy * dy;
        double t = len > 0 ? ((u - b.a[0]) * dx + (v - b.a[1]) * dy) / len : 0;
        RGBA c = StopsAt(b, std::clamp(t, 0.0, 1.0));
        c.a = (uint8_t)std::lround(c.a * b.a[5]);
        return c;
    }
    case 3: {
        double u = (x - bounds.l) / std::max(1.0, bounds.w()), v = (y - bounds.t) / std::max(1.0, bounds.h());
        double rx = std::max(1e-6, (double)b.a[4]), ry = std::max(1e-6, (double)b.a[5]);
        double px = (u - b.a[2]) / rx, py = (v - b.a[3]) / ry, ox = (b.a[0] - b.a[2]) / rx, oy = (b.a[1] - b.a[3]) / ry;
        double dx = px - ox, dy = py - oy, A = dx * dx + dy * dy, t = 0;
        if (A > 1e-12) {
            double B = 2 * (ox * dx + oy * dy), C = ox * ox + oy * oy - 1, disc = B * B - 4 * A * C;
            double sol = disc >= 0 ? (-B + std::sqrt(disc)) / (2 * A) : 0;
            t = sol > 1e-9 ? 1.0 / sol : 1.0;
        }
        RGBA c = StopsAt(b, std::clamp(t, 0.0, 1.0));
        c.a = (uint8_t)std::lround(c.a * b.a[6]);
        return c;
    }
    case 4: {
        int ix = (int)std::floor(x / std::max(1.0, std::round(k))), iy = (int)std::floor(y / std::max(1.0, std::round(k)));
        bool on = ((ix + iy) & 1) == (b.a[0] != 0 ? 0 : 1);
        return on ? Col(b.c) : RGBA{ 0, 0, 0, 0 };
    }
    case 5: {
        int w = (int)std::lround(bounds.w()), h = (int)std::lround(bounds.h());
        const Image* im = Scaled((int)b.a[0], b.a[1], b.a[2], b.a[3], b.a[4], w, h);
        if (!im) return RGBA{ 0, 0, 0, 0 };
        int ix = (int)std::floor(x - bounds.l), iy = (int)std::floor(y - bounds.t);
        if (ix < 0 || iy < 0 || ix >= im->w || iy >= im->h) return RGBA{ 0, 0, 0, 0 };
        return Unpremul(im->px[(size_t)iy * im->w + ix]);
    }
    default: return RGBA{ 0, 0, 0, 0 };
    }
}

// Coverage of a pixel centre by a rounded rectangle (radii TL TR BR BL), antialiased.
double RoundCov(double x, double y, const Box& r, const double rad[4])
{
    double cx = std::clamp(std::min(x - r.l, r.r - x) + 0.5, 0.0, 1.0);
    double cy = std::clamp(std::min(y - r.t, r.b - y) + 0.5, 0.0, 1.0);
    double c = cx * cy;
    if (c <= 0) return 0;
    struct { double ox, oy; int i; } corners[4] = {
        { r.l + rad[0], r.t + rad[0], 0 }, { r.r - rad[1], r.t + rad[1], 1 },
        { r.r - rad[2], r.b - rad[2], 2 }, { r.l + rad[3], r.b - rad[3], 3 } };
    for (auto& k : corners) {
        double R = rad[k.i];
        if (R <= 0.5) continue;
        bool in = (k.i == 0 && x < k.ox && y < k.oy) || (k.i == 1 && x > k.ox && y < k.oy) ||
                  (k.i == 2 && x > k.ox && y > k.oy) || (k.i == 3 && x < k.ox && y > k.oy);
        if (!in) continue;
        double d = std::hypot(x - k.ox, y - k.oy);
        c = std::min(c, std::clamp(R - d + 0.5, 0.0, 1.0));
    }
    return c;
}

void Blend(const Surface& s, int x, int y, RGBA c, double cov)
{
    if (cov <= 0 || c.a == 0 || !s.clip.has(x, y)) return;
    c.a = (uint8_t)std::lround(c.a * std::min(1.0, cov));
    uint32_t* p = s.at(x, y);
    *p = over(*p, premul(c));
}

// Fills `outer` minus `inner` (both rounded; inner may be empty) with brush b.
void FillRegion(const Surface& s, const Brush& b, const Box& outer, const double ro[4], const Box* inner, const double ri[4],
                const Box& bounds, double k)
{
    if (b.kind == 0 || outer.w() <= 0 || outer.h() <= 0) return;
    int x0 = std::max((int)std::floor(outer.l), s.clip.l), x1 = std::min((int)std::ceil(outer.r), s.clip.r);
    int y0 = std::max((int)std::floor(outer.t), s.clip.t), y1 = std::min((int)std::ceil(outer.b), s.clip.b);
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            double px = x + 0.5, py = y + 0.5;
            double c = RoundCov(px, py, outer, ro);
            if (c <= 0) continue;
            if (inner && inner->w() > 0 && inner->h() > 0) c *= 1.0 - RoundCov(px, py, *inner, ri);
            if (c <= 0) continue;
            Blend(s, x, y, BrushAt(b, px, py, bounds, k), c);
        }
}

// A filled polygon (even-odd, 4x4 samples per pixel).
void FillPolygon(const Surface& s, const Brush& b, const std::vector<std::pair<double, double>>& pts, const Box& bounds, double k)
{
    if (pts.size() < 3 || b.kind == 0) return;
    double minx = 1e9, miny = 1e9, maxx = -1e9, maxy = -1e9;
    for (auto& p : pts) { minx = std::min(minx, p.first); maxx = std::max(maxx, p.first); miny = std::min(miny, p.second); maxy = std::max(maxy, p.second); }
    auto inside = [&](double x, double y) {
        bool in = false;
        for (size_t i = 0, j = pts.size() - 1; i < pts.size(); j = i++) {
            double xi = pts[i].first, yi = pts[i].second, xj = pts[j].first, yj = pts[j].second;
            if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) in = !in;
        }
        return in;
    };
    int x0 = std::max((int)std::floor(minx), s.clip.l), x1 = std::min((int)std::ceil(maxx), s.clip.r);
    int y0 = std::max((int)std::floor(miny), s.clip.t), y1 = std::min((int)std::ceil(maxy), s.clip.b);
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            int hits = 0;
            for (int sy = 0; sy < 4; ++sy)
                for (int sx = 0; sx < 4; ++sx) hits += inside(x + (sx + 0.5) / 4, y + (sy + 0.5) / 4);
            if (hits) Blend(s, x, y, BrushAt(b, x + 0.5, y + 0.5, bounds, k), hits / 16.0);
        }
}

double Px(float v, double k) { return v == 0 ? 0 : (v > 0 ? std::max(1.0, std::round(v * k)) : std::min(-1.0, std::round(v * k))); }

struct Size { double w, h; };

Box Shrink(const Box& b, const float m[4], double k) { return Box{ b.l + Px(m[0], k), b.t + Px(m[1], k), b.r - Px(m[2], k), b.b - Px(m[3], k) }; }
double Hz(const float m[4], double k) { return Px(m[0], k) + Px(m[2], k); }
double Vt(const float m[4], double k) { return Px(m[1], k) + Px(m[3], k); }

// ---- layout: WPF's measure (desired size) and arrange (alignment in the slot) ------------

struct Ctx { double k; Size content; Box contentBox; bool gotContent; };

Size Measure(int i, Ctx& c);

Size MeasureChildren(int i, Ctx& c)
{
    const Node& n = kNodes[i];
    Size d{ 0, 0 };
    for (int ch = i + 1; ch <= i + n.count && ch < kNodeCount; ch += 1 + kNodes[ch].count) {
        Size m = Measure(ch, c);
        if (n.orient == 1) { d.w += m.w; d.h = std::max(d.h, m.h); }
        else if (n.orient == 2) { d.h += m.h; d.w = std::max(d.w, m.w); }
        else { d.w = std::max(d.w, m.w); d.h = std::max(d.h, m.h); }
    }
    return d;
}

// Desired size including the element's margin.
Size Measure(int i, Ctx& c)
{
    const Node& n = kNodes[i];
    double k = c.k;
    Size d{ 0, 0 };
    if (n.hidden && n.kind != 1) return d;
    switch (n.kind) {
    case 0: {
        Size ch = MeasureChildren(i, c);
        d = Size{ ch.w + Hz(n.thick, k) + Hz(n.padding, k), ch.h + Vt(n.thick, k) + Vt(n.padding, k) };
        break;
    }
    case 1: d = n.hidden ? Size{ 0, 0 } : c.content; break;
    case 2: {
        Size ch = MeasureChildren(i, c);
        d = Size{ ch.w + Hz(n.padding, k), ch.h + Vt(n.padding, k) };
        break;
    }
    case 4: {
        const Image* im = Bitmap(n.image);
        if (im) d = Size{ im->w * k, im->h * k };
        if (n.width > 0 && n.height <= 0 && im) d = Size{ n.width * k, n.width * k * im->h / std::max(1, im->w) };
        if (n.height > 0 && n.width <= 0 && im) d = Size{ n.height * k * im->w / std::max(1, im->h), n.height * k };
        break;
    }
    case 5: {
        for (int p = 0; p < n.pn; ++p) {
            d.w = std::max(d.w, (double)kPath[(n.p0 + p) * 2] * k);
            d.h = std::max(d.h, (double)kPath[(n.p0 + p) * 2 + 1] * k);
        }
        break;
    }
    default: break;
    }
    if (n.width > 0) d.w = n.width * k;
    if (n.height > 0) d.h = n.height * k;
    return Size{ d.w + Hz(n.margin, k), d.h + Vt(n.margin, k) };
}

void PaintNode(const Surface& s, int i, Box slot, Ctx& c);

void ArrangeChildren(const Surface& s, int i, Box area, Ctx& c)
{
    const Node& n = kNodes[i];
    double x = area.l, y = area.t;
    for (int ch = i + 1; ch <= i + n.count && ch < kNodeCount; ch += 1 + kNodes[ch].count) {
        if (n.orient == 1) {
            Size m = Measure(ch, c);
            PaintNode(s, ch, Box{ x, area.t, x + m.w, area.b }, c);
            x += m.w;
        } else if (n.orient == 2) {
            Size m = Measure(ch, c);
            PaintNode(s, ch, Box{ area.l, y, area.r, y + m.h }, c);
            y += m.h;
        } else {
            PaintNode(s, ch, area, c);
        }
    }
}

// Places node i in its slot (margin, size, alignment), then draws it and its children.
void PaintNode(const Surface& s, int i, Box slot, Ctx& c)
{
    const Node& n = kNodes[i];
    double k = c.k;
    Box b = Shrink(slot, n.margin, k);
    Size want = Measure(i, c);
    want.w -= Hz(n.margin, k);
    want.h -= Vt(n.margin, k);
    // Stretch fills the slot unless a size is set; other alignments use the desired size.
    bool fixW = n.width > 0 || n.halign != 0, fixH = n.height > 0 || n.valign != 0;
    if (fixW && want.w < b.w()) {
        double w = want.w;
        if (n.halign == 1) b.r = b.l + w;
        else if (n.halign == 3) b.l = b.r - w;
        else { double m = (b.l + b.r) / 2; b.l = m - w / 2; b.r = m + w / 2; }
    }
    if (fixH && want.h < b.h()) {
        double h = want.h;
        if (n.valign == 1) b.b = b.t + h;
        else if (n.valign == 3) b.t = b.b - h;
        else { double m = (b.t + b.b) / 2; b.t = m - h / 2; b.b = m + h / 2; }
    }
    if (n.kind == 1) {
        if (!c.gotContent) { c.contentBox = b; c.gotContent = true; }
        return;
    }
    if (n.hidden) return;
    switch (n.kind) {
    case 0: {
        double th[4] = { Px(n.thick[0], k), Px(n.thick[1], k), Px(n.thick[2], k), Px(n.thick[3], k) };
        double ro[4] = { n.radius[0] * k, n.radius[1] * k, n.radius[2] * k, n.radius[3] * k };
        Box in{ b.l + th[0], b.t + th[1], b.r - th[2], b.b - th[3] };
        double ri[4];
        for (int q = 0; q < 4; ++q) ri[q] = std::max(0.0, ro[q] - std::max(th[q], th[(q + 1) % 4]) * 0.5);
        bool any = th[0] + th[1] + th[2] + th[3] > 0;
        if (n.bg) FillRegion(s, kBrushes[n.bg], any ? in : b, any ? ri : ro, nullptr, nullptr, any ? in : b, k);
        if (n.border && any) FillRegion(s, kBrushes[n.border], b, ro, &in, ri, b, k);
        ArrangeChildren(s, i, Shrink(in, n.padding, k), c);
        break;
    }
    case 2:
        ArrangeChildren(s, i, Shrink(b, n.padding, k), c);
        break;
    case 3: {
        double z[4] = { 0, 0, 0, 0 };
        if (n.bg) FillRegion(s, kBrushes[n.bg], b, z, nullptr, nullptr, b, k);
        break;
    }
    case 4: {
        const Image* im = Bitmap(n.image);
        if (!im) break;
        double w = b.w(), h = b.h();
        if (n.stretch == 0) { w = im->w * k; h = im->h * k; }
        else if (n.stretch == 2) { double f = std::min(w / im->w, h / im->h); w = im->w * f; h = im->h * f; }
        int x = (int)std::lround(b.l + (b.w() - w) / 2), y = (int)std::lround(b.t + (b.h() - h) / 2);
        DrawBitmap(s, n.image, IRect{ x, y, x + (int)std::lround(w), y + (int)std::lround(h) });
        break;
    }
    case 5: {
        if (!n.bg) break;
        Size sz = Measure(i, c);
        sz.w -= Hz(n.margin, k);
        std::vector<std::pair<double, double>> pts;
        for (int p = 0; p < n.pn; ++p) {
            double px = kPath[(n.p0 + p) * 2] * k, py = kPath[(n.p0 + p) * 2 + 1] * k;
            if (n.flip) px = sz.w - px;
            pts.push_back({ std::round(b.l) + px, std::round(b.t) + py });
        }
        FillPolygon(s, kBrushes[n.bg], pts, b, k);
        break;
    }
    default: break;
    }
}

} // namespace

const std::vector<const Theme*>& Themes()
{
    static std::vector<const Theme*> v = [] {
        std::vector<const Theme*> out;
        for (const ThemeData& t : kThemes) out.push_back(&t);
        return out;
    }();
    return v;
}

const Theme* Find(const std::string& name)
{
    for (const Theme* t : Themes())
        if (lower(t->name) == lower(name)) return t;
    return nullptr;
}

const Image* Bitmap(int index)
{
    if (index < 0 || index >= kImageCount || !kImages[index].data) return nullptr;
    auto it = g_bitmaps.find(index);
    if (it != g_bitmaps.end()) return it->second.ok() ? &it->second : nullptr;
    Image& im = g_bitmaps[index];
    platDecodeImage(kImages[index].data, kImages[index].size, im);
    return im.ok() ? &im : nullptr;
}

void DrawBitmap(const Surface& s, int index, IRect r, double vx, double vy, double vw, double vh)
{
    const Image* im = Scaled(index, vx, vy, vw, vh, r.w(), r.h());
    if (im) blit(s, *im, r.l, r.t);
}

bool Has(const Theme& t, Part p) { return t.roots[p] >= 0 && t.roots[p] < kNodeCount; }

IRect Paint(const Surface& s, const Theme& t, Part p, IRect r, double k, int contentW, int contentH)
{
    if (!Has(t, p)) return r;
    Ctx c{ k, Size{ (double)contentW, (double)contentH }, Box{ (double)r.l, (double)r.t, (double)r.r, (double)r.b }, false };
    PaintNode(s, t.roots[p], Box{ (double)r.l, (double)r.t, (double)r.r, (double)r.b }, c);
    return IRect{ (int)std::lround(c.contentBox.l), (int)std::lround(c.contentBox.t), (int)std::lround(c.contentBox.r),
                  (int)std::lround(c.contentBox.b) };
}

} // namespace Rb
