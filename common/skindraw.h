// Drawing helpers shared by the visual-style skin (msskin.cpp) and the RetroBar skin
// (rbskin.cpp): parts that no theme file supplies, drawn into an fx Surface.
#pragma once
#include "fx/fxthemes.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>

namespace SkinDraw {

inline RGBA Rgb(int r, int g, int b, int a = 255) { return RGBA{ (uint8_t)r, (uint8_t)g, (uint8_t)b, (uint8_t)a }; }

inline void Disc(const Surface& s, double cx, double cy, double rad, RGBA in, RGBA out, double lightY)
{
    IRect b{ (int)std::floor(cx - rad - 1), (int)std::floor(cy - rad - 1), (int)std::ceil(cx + rad + 1), (int)std::ceil(cy + rad + 1) };
    b = isect(b, s.clip);
    for (int y = b.t; y < b.b; ++y)
        for (int x = b.l; x < b.r; ++x) {
            double dx = x + 0.5 - cx, dy = y + 0.5 - cy, d = std::sqrt(dx * dx + dy * dy);
            double cov = std::clamp(rad - d + 0.5, 0.0, 1.0);
            if (cov <= 0) continue;
            double t = std::clamp(std::sqrt(dx * dx + (dy - lightY * rad) * (dy - lightY * rad)) / (rad * 1.6), 0.0, 1.0);
            RGBA c = mix(in, out, t);
            c.a = (uint8_t)std::lround(c.a * cov);
            uint32_t* p = s.at(x, y);
            *p = over(*p, premul(c));
        }
}

// The four-pane Windows flag; `tilt` skews the panes like the XP and Vista flags.
inline void Flag(const Surface& s, double x, double y, double size, bool colour, RGBA mono, double tilt)
{
    RGBA cols[4] = { Rgb(242, 80, 34), Rgb(127, 186, 0), Rgb(0, 164, 239), Rgb(255, 185, 0) };
    double g = std::max(1.0, size * 0.08), q = (size - g) / 2;
    for (int i = 0; i < 4; ++i) {
        double px = x + (i % 2) * (q + g), py = y + (i / 2) * (q + g);
        RGBA c = colour ? cols[i] : mono;
        for (int yy = (int)std::floor(py); yy < (int)std::ceil(py + q); ++yy)
            for (int xx = (int)std::floor(px - tilt * q); xx < (int)std::ceil(px + q + tilt * q); ++xx) {
                if (!s.clip.has(xx, yy)) continue;
                double sh = tilt * ((yy + 0.5 - py) / q - 0.5) * q * 0.6;   // lean
                double lx = xx + 0.5 - (px + sh), ly = yy + 0.5 - py;
                double cx = std::clamp(std::min(lx, q - lx) + 0.5, 0.0, 1.0), cy = std::clamp(std::min(ly, q - ly) + 0.5, 0.0, 1.0);
                double cov = cx * cy;
                if (cov <= 0) continue;
                RGBA cc = c;
                cc.a = (uint8_t)std::lround(c.a * cov);
                uint32_t* p = s.at(xx, yy);
                *p = over(*p, premul(cc));
            }
    }
}

// Vertical gradient with explicit stop offsets (0..1), like a XAML LinearGradientBrush.
struct Stop { double at; RGBA c; };
inline void VGrad(const Surface& s, IRect r, std::initializer_list<Stop> stops)
{
    std::vector<Stop> v(stops);
    IRect c = isect(r, s.clip);
    for (int y = c.t; y < c.b; ++y) {
        double t = r.h() > 1 ? (y - r.t + 0.5) / r.h() : 0;
        RGBA col = v.back().c;
        for (size_t i = 0; i + 1 < v.size(); ++i)
            if (t <= v[i + 1].at) {
                double span = v[i + 1].at - v[i].at;
                col = span <= 0 ? v[i + 1].c : mix(v[i].c, v[i + 1].c, std::clamp((t - v[i].at) / span, 0.0, 1.0));
                break;
            }
        ::fill(s, IRect{ c.l, y, c.r, y + 1 }, col);
    }
}

// The Vista taskbar. Its glass is near black whatever the window colour; with the blur
// gone (xpshell's bar is opaque) it looks like Vista's own opaque "maximized window" bar.
// Colours after RetroBar's "Windows Vista Aero" theme (TaskbarMaximizedBackground and its
// four edge lines), which recreates that bar closely.
inline void VistaBar(const Surface& s, IRect r)
{
    RGBA a, tint{ 0, 0, 0, 0 };
    if (platAccentColor(a)) tint = RGBA{ a.r, a.g, a.b, 40 };   // a hint of the colorization, when Windows has one
    IRect body{ r.l, r.t + 2, r.r, r.b - 2 };
    VGrad(s, body, { { 0.0, Rgb(0x8B, 0x8C, 0x8C) }, { 0.15, Rgb(0x82, 0x83, 0x83) }, { 0.45, Rgb(0x4D, 0x4F, 0x4F) },
                     { 0.50, Rgb(0x46, 0x46, 0x48) }, { 0.50, Rgb(0x1B, 0x1D, 0x1F) }, { 0.80, Rgb(0x18, 0x1A, 0x1B) },
                     { 1.0, Rgb(0x18, 0x19, 0x1B) } });
    if (tint.a) ::fill(s, body, tint);
    ::fill(s, IRect{ r.l, r.t, r.r, r.t + 1 }, Rgb(0x54, 0x54, 0x54));
    ::fill(s, IRect{ r.l, r.t + 1, r.r, r.t + 2 }, Rgb(0xB4, 0xB5, 0xB5));
    ::fill(s, IRect{ r.l, r.b - 2, r.r, r.b - 1 }, Rgb(0x17, 0x19, 0x1A));
    ::fill(s, IRect{ r.l, r.b - 1, r.r, r.b }, Rgb(0x13, 0x14, 0x15));
}

// The Vista and 7 Start orb: a dark rim, a blue glass sphere lit from below, a gloss cap
// and the flag (compare RetroBar's startvistabutton art for the three states).
inline void Orb(const Surface& s, IRect r, bool hot, bool down)
{
    double rad = std::min(r.w(), r.h()) / 2.0 - 0.5;
    double cx = r.l + r.w() / 2.0, cy = r.t + r.h() / 2.0;
    Disc(s, cx, cy, rad, Rgb(16, 22, 30), Rgb(4, 6, 10), 0);
    RGBA in = down ? Rgb(60, 150, 185) : hot ? Rgb(140, 230, 255) : Rgb(95, 190, 235);
    RGBA out = down ? Rgb(6, 30, 70) : hot ? Rgb(24, 84, 150) : Rgb(12, 50, 108);
    Disc(s, cx, cy, rad - std::max(1.2, rad * 0.09), in, out, 0.75);
    Disc(s, cx, cy - rad * 0.40, rad * 0.66, Rgb(255, 255, 255, down ? 90 : 150), Rgb(255, 255, 255, 16), -0.5);
    double fs = rad * 1.08;
    Flag(s, cx - fs / 2, cy - fs / 2 - rad * 0.02, fs, true, RGBA{}, 0.35);
}

inline void Triangle(const Surface& s, double cx, double cy, double a, bool up, RGBA c)
{
    for (int i = 0; i < (int)std::ceil(a); ++i) {
        double half = (up ? i : (a - 1 - i)) + 0.5;
        int y = (int)std::lround(cy - a / 2 + i);
        ::fill(s, IRect{ (int)std::lround(cx - half), y, (int)std::lround(cx + half), y + 1 }, c);
    }
}

inline void Chevrons(const Surface& s, IRect r, bool left, RGBA c, double k)
{
    double cx = r.l + r.w() / 2.0, cy = r.t + r.h() / 2.0, a = std::max(2.0, std::min(r.w(), r.h()) * 0.2);
    double d = left ? -1 : 1, w = std::max(1.2, k * 1.4);
    uint32_t pm = premul(c);
    for (double off : { -a * 0.9, a * 0.9 }) {
        aaLine(s, cx + off - d * a * 0.5, cy - a, cx + off + d * a * 0.5, cy, w, pm);
        aaLine(s, cx + off + d * a * 0.5, cy, cx + off - d * a * 0.5, cy + a, w, pm);
    }
}

} // namespace SkinDraw
