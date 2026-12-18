// Wallpaper positions shared by both builds: names, and where the picture goes on a monitor.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <string>

namespace Wall {

// The positions Windows offers (XP: Center, Tile, Stretch; 7 and later add Fit and Fill,
// 8 adds Span). Span stretches one picture over all monitors, filling the whole desktop.
enum Mode { FILL, FIT, STRETCH, CENTER, TILE, SPAN, MODE_COUNT };

inline const char* Name(Mode m)
{
    static const char* n[] = { "fill", "fit", "stretch", "center", "tile", "span" };
    return n[m < MODE_COUNT ? m : FILL];
}

inline const char* Label(Mode m)
{
    static const char* n[] = { "Fill", "Fit", "Stretch", "Center", "Tile", "Span" };
    return n[m < MODE_COUNT ? m : FILL];
}

inline Mode Parse(const std::string& s, Mode def = FILL)
{
    for (int i = 0; i < MODE_COUNT; ++i)
        if (s == Name((Mode)i)) return (Mode)i;
    return def;
}

// "#RRGGBB" (or "RRGGBB") to 0xRRGGBB; def when it isn't one.
inline uint32_t ParseColor(const std::string& s, uint32_t def)
{
    std::string h = !s.empty() && s[0] == '#' ? s.substr(1) : s;
    if (h.size() == 12) h = h.substr(0, 2) + h.substr(4, 2) + h.substr(8, 2);   // GTK's #RRRRGGGGBBBB
    if (h.size() != 6 || h.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return def;
    return (uint32_t)strtoul(h.c_str(), nullptr, 16);
}

inline std::string ColorString(uint32_t c)
{
    char b[8];
    snprintf(b, sizeof b, "#%06X", (unsigned)(c & 0xFFFFFF));
    return b;
}

struct Place { double x, y, w, h; bool tile; };

// Where an iw x ih picture goes in a monitor of mw x mh (relative to the monitor's corner).
inline Place Position(Mode m, double iw, double ih, double mw, double mh)
{
    switch (m) {
    case TILE: return { 0, 0, iw, ih, true };
    case CENTER: return { std::floor((mw - iw) / 2), std::floor((mh - ih) / 2), iw, ih, false };
    case STRETCH: return { 0, 0, mw, mh, false };
    case FIT: {
        double s = std::min(mw / iw, mh / ih);
        return { (mw - iw * s) / 2, (mh - ih * s) / 2, iw * s, ih * s, false };
    }
    default: {
        double s = std::max(mw / iw, mh / ih);
        return { (mw - iw * s) / 2, (mh - ih * s) / 2, iw * s, ih * s, false };
    }
    }
}

} // namespace Wall
