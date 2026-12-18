// Taskbar styles from RetroBar (https://github.com/dremin/RetroBar, Apache License 2.0).
//
// tools/retrobar_gen.py turns RetroBar's XAML themes into tables (retrobar_data.inc): WPF
// brushes, and for each part and state a tree of Border-like nodes with margins, padding,
// border thickness, corner radius, border brush and background. Paint() lays such a tree out
// in a rectangle and draws it the way WPF would, so xpshell's taskbar, tray, task buttons,
// Start button and tray toggle match RetroBar's. Everything else (Start menu, menus, dialogs)
// is styled from the same colours in rbskin.cpp.
#pragma once
#include "fx/fxthemes.h"
#include <string>
#include <vector>

namespace Rb {

struct Stop { float at; uint32_t c; };      // c is 0xAARRGGBB, straight alpha
struct Brush {
    int kind;                               // 0 none, 1 solid, 2 linear, 3 radial, 4 checkerboard, 5 image
    float a[7];                             // linear: x0 y0 x1 y1 absolute opacity; radial: ox oy cx cy rx ry opacity;
                                            // checker: alt; image: index, viewbox x y w h (relative), stretch
    int s0, n;                              // gradient stops in kStops
    uint32_t c;                             // solid / checker colour
};
struct Node {
    int kind;                               // 0 Border, 1 ContentPresenter, 2 Grid / StackPanel, 3 Rectangle, 4 Image, 5 Path
    float margin[4], padding[4], thick[4], radius[4];   // left top right bottom; radius: TL TR BR BL
    int border, bg;                         // brush indices
    float width, height;
    int valign, halign;                     // 0 stretch, 1 start, 2 centre, 3 end
    int hidden;
    int count;                              // descendants, in pre-order after this node
    int image;                              // Image: bitmap index
    int stretch;                            // 0 none, 1 fill, 2 uniform, 3 uniform to fill
    int orient;                             // panels: 0 children overlap (Grid), 1 horizontal, 2 vertical StackPanel
    int flip;                               // mirrored (ScaleX = -1)
    int p0, pn;                             // Path: polygon points in kPath
};
struct ImageFile { const char* name; const unsigned char* data; size_t size; };

enum Part { BAR, TRAY, BTN, BTN_HOT, BTN_DOWN, ACT, ACT_HOT, FLASH, START, START_HOT, START_DOWN,
            TOGGLE, TOGGLE_HOT, TOGGLE_DOWN /* expanded */, PART_COUNT };

struct Shadow { uint32_t c; float dx, dy; };

struct ThemeData {
    const char* name;
    const char* family;                     // classic, watercolor, xp, longhorn, vista
    int roots[PART_COUNT];                  // node index or -1
    const char* font;
    float fontPx, barH, btnMargin[4];
    float taskW, taskMinW;                  // task button width and minimum width
    int floating;                           // the Start button pokes out above the bar (Vista's orb)
    int floatImg;                           // its whole picture, three states stacked
    uint32_t fg, fgHot, fgDown, fgAct, fgFlash;
    int actBold;
    uint32_t clockFg;
    float clockMargin[4];
    Shadow clockShadow;
    float trayMargin[4];
    float startW, startH, startMargin[4], startPad[4];
    uint32_t itemFg;
    const char* label;
    const char* labelFont;
    float labelPx;
    int labelItalic, labelBold;
    float labelMargin[4];
    Shadow labelShadow;
    int labelShown;
    int icon;                               // Start button flag bitmap, or -1
    float iconMargin[4];
    float iconW, iconH;
    uint32_t toggleFg;
    float toggleMargin[4];
    uint32_t tipBg, tipFg;
    int transparent;                        // glass: drawn over a backdrop colour
    uint32_t classic[8];                    // ButtonFace Highlight Light Shadow DarkShadow FlashingFace Foreground InputLanguageBackground
};

using Theme = ThemeData;

const std::vector<const Theme*>& Themes();
const Theme* Find(const std::string& name);

inline RGBA Col(uint32_t c) { return RGBA{ (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c, (uint8_t)(c >> 24) }; }

// Draws part `p` of theme `t` in r at scale k, laying its template out as WPF would; returns
// the box its content (ContentPresenter) goes in, or r when the theme has no such part.
// `content` is the content's own size in pixels, for templates that size to it.
IRect Paint(const Surface& s, const Theme& t, Part p, IRect r, double k, int contentW = 0, int contentH = 0);
bool Has(const Theme& t, Part p);

// One of RetroBar's bitmaps, decoded (premultiplied); null if missing.
const Image* Bitmap(int index);

// Draws a bitmap (or the part of it in the relative viewbox) into r, scaled.
void DrawBitmap(const Surface& s, int index, IRect r, double vx = 0, double vy = 0, double vw = 1, double vh = 1);

} // namespace Rb
