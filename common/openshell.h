// Start menu skins from Open-Shell (https://github.com/Open-Shell/Open-Shell-Menu, MIT).
//
// An Open-Shell skin is a text description plus bitmaps. The text is a list of settings
// ("Main_bitmap=1", "Main_selection=#316AC5"...) in conditional sections ([TWO_COLUMNS AND
// NOT SMALL_ICONS]) switched by the skin's OPTIONs and by the menu style; variations replace
// settings. Skins come either as Open-Shell's compiled .skin files (PE resources: SKIN text
// and BITMAPs by number), or as a source folder (SkinDescription.txt, the .rc that numbers
// the bitmaps, and the .bmp files), which is how xpshell ships the ones it bundles.
//
// This reads the parts of a skin that the Classic and Classic-with-two-columns styles use,
// following Open-Shell's SkinManager.cpp: the main menu's background (caption strip and
// columns cut from one bitmap by slices), padding, fonts, text colours, selection bitmaps,
// arrows, separators, the user picture frame and name, and the sub-menus. Layout and drawing
// follow MenuContainer.cpp / MenuPaint.cpp. Text and icons are drawn by the platforms.
#pragma once
#include "theme.h"
#include <memory>
#include "fx/fxthemes.h"
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace Os {

struct Font { std::string family = "Segoe UI"; double pt = 9; bool bold = false, italic = false; };

// A skin bitmap or a plain colour.
struct Paintable {
    int bitmap = 0;          // id; 0: none
    bool isColor = false;
    RGBA color{ 0, 0, 0, 255 };
    bool any() const { return bitmap > 0 || isColor; }
};

enum Opacity { SOLID, REGION, ALPHA, GLASS, FULLALPHA, FULLGLASS };

struct ItemSkin {
    Font font;
    RGBA text[4];            // normal, selected, disabled, disabled + selected
    int glow = 0;
    int textPad[4] = { 1, 2, 8, 2 };   // left top right bottom
    int iconPad[4] = { 3, 3, 3, 3 };
    Paintable selection;
    int selX[6] = {}, selY[3] = {};
    Paintable arrow;         // bitmap: normal above selected
    int arrowW = 4, arrowH = 7;
    RGBA arrowColor[2];
    int arrowPad[2] = { 5, 7 };        // before, after
    Paintable separator;
    int sepX[3] = {}, sepH = 8;
};

enum Kind { MAIN, MAIN_SEP, MAIN2, MAIN2_SEP, SUB, SUB_SEP, KIND_COUNT };

// A skin drawn by the active desktop theme (GTK, .msstyles, RetroBar or Luna) instead of
// Open-Shell bitmaps: each platform paints these parts with its own theme code. Rectangles
// are in pixels; the surface is the menu's own image.
struct Painter {
    virtual ~Painter() {}
    virtual void Background(const Surface& s, IRect r) = 0;               // a whole menu, frame included
    virtual void Caption(const Surface& s, IRect strip, const std::string& text) = 0;   // title-bar strip, bottom to top
    virtual void Selection(const Surface& s, IRect r, bool disabled) = 0;
    virtual void Separator(const Surface& s, IRect r) = 0;
    virtual RGBA Text(bool hot, bool disabled) = 0;
    virtual int  Inset() = 0;                                            // the menu frame's thickness
    virtual int  CaptionWidth() = 0;                                     // the strip's width (a title bar's height)
};

struct Skin {
    std::string name, path;
    bool twoColumns = false;

    // main menu
    RGBA mainBg{ 212, 208, 200, 255 };
    Paintable mainBitmap;
    int mainX[9] = {}, mainY[6] = {};
    Opacity mainOpacity = SOLID;
    bool mainThinFrame = false;
    int mainPad[4] = {}, main2Pad[4] = {};
    int mainIcon = 1, main2Icon = 1;   // 0 none, 1 small (16), 2 large (32)
    Font captionFont{ "Segoe UI", 18, false, false };
    RGBA captionColor{ 255, 255, 255, 255 };
    RGBA captionGlow{ 255, 255, 255, 255 };
    int captionGlowSize = 0;
    int captionPad[4] = {};
    Paintable separatorV;    // between the two columns
    int separatorVW = 0, separatorVY[3] = {};

    // user picture and name
    int userImageSize = 0;
    Paintable userBitmap;    // the frame
    int userFrameX = 0, userFrameY = 0;   // negative: from the right / bottom; USER_CENTER*: centred
    int userImageOffset[2] = {};
    int userNamePos[4] = {};              // l t r b; negative r/b: from the right / bottom
    int userNameAlign = 0;                // 0 left, 1 center, 2 right (1x/2x variants map onto these)
    Font userFont{ "Segoe UI", 18, true, false };
    RGBA userColor{ 255, 255, 255, 255 };
    RGBA userGlow{ 0, 0, 0, 0 };
    int userGlowSize = 0;

    // sub-menus
    RGBA subBg{ 255, 255, 255, 255 };
    Paintable subBitmap;
    int subX[9] = {}, subY[3] = {};
    Opacity subOpacity = SOLID;
    bool subThinFrame = false;
    int subPad[4] = { 2, 2, 2, 2 };
    int subOffset = 0;

    ItemSkin items[KIND_COUNT];

    // bitmaps by id, decoded (premultiplied); mask and tint applied
    std::map<int, Image> bitmaps;
    const Image* Bitmap(int id) const;

    std::shared_ptr<Painter> painter;   // set: the desktop theme draws this skin (ThemeSkin)
};

struct Entry { std::string name, path; std::vector<std::string> variations; };

// Skins in the platform's skin folders (bundled ones and Open-Shell's own, when installed).
std::vector<Entry> Available();

// options: "NAME=1,NAME2=0" overriding the skin's defaults; variation: its label, or empty.
bool Load(const std::string& path, bool twoColumns, const std::string& variation, const std::string& options,
          Skin& out, std::string& err);

// The skin named "Theme": the classic menus drawn by the active desktop theme. options as for
// Load (CAPTION, SMALL_ICONS); k: the display scale.
void ThemeSkin(bool twoColumns, const std::string& options, std::shared_ptr<Painter> painter, double k, Skin& out);

// The skin (and variation) that goes with a desktop theme when the user hasn't picked one:
// Luna and XP's Luna styles → "Windows XP Luna" (Olive, Silver), Vista and 7 → "Windows Aero",
// Vista Basic → "Windows Basic", Longhorn → "Smoked Glass", 8 to 11 → "Windows 8", and
// "Theme" for everything else (GTK themes, Royale, Zune, the classic RetroBar styles...).
std::string MatchSkin(const XpTheme::Theme& t, std::string& variation);

// The skin to use now, from settings.ini: StartMenuSkin= names one, or is "auto" (or unset)
// to follow the desktop theme through MatchSkin; then the variation comes from the match too.
void Chosen(const XpTheme::Theme& t, std::string& name, std::string& variation, bool& automatic);

// ---- layout and painting ---------------------------------------------------------------------

struct ItemSpec {
    int textW = 0, textH = 0;   // measured by the platform in the kind's font
    bool icon = true, submenu = false, separator = false;
    int column = 0;             // main menu: 0 or 1
};

struct MainLayout {
    int w = 0, h = 0;
    int captionW = 0;           // the vertical caption strip (0: none)
    IRect content[2];
    std::vector<IRect> items;   // one per spec
    IRect captionText;          // where the rotated caption runs (bottom to top)
    IRect userFrame, userImage, userName;
};

// Sizes and places the main menu. captionW/H: the caption text's size (unrotated); 0: no caption.
MainLayout LayoutMain(const Skin& s, const std::vector<ItemSpec>& items, int captionTextW, int captionTextH, double k);
// Sub-menu: sizes and places its items.
void LayoutSub(const Skin& s, const std::vector<ItemSpec>& items, double k, int& w, int& h, std::vector<IRect>& rects);

void PaintMainBackground(const Surface& s, const Skin& sk, const MainLayout& L, double k, const std::string& caption = "");
void PaintSubBackground(const Surface& s, const Skin& sk, IRect r, double k);
// An item's selection and its sub-menu arrow; returns the box for its icon and text.
void PaintItem(const Surface& s, const Skin& sk, Kind kind, IRect r, bool selected, bool disabled, bool submenu, double k);
void PaintSeparator(const Surface& s, const Skin& sk, Kind kind, IRect r, double k);
void PaintUserFrame(const Surface& s, const Skin& sk, const MainLayout& L, double k);

// Where an item's icon and text go, its icon size in pixels, and its text colour.
void ItemParts(const Skin& sk, Kind kind, IRect r, bool hasIcon, double k, IRect& icon, IRect& text);
int  IconSize(const Skin& sk, Kind kind, double k);
RGBA TextColor(const Skin& sk, Kind kind, bool selected, bool disabled);
int  ItemHeight(const Skin& sk, Kind kind, int textH, double k);
int  MenuInset(const Skin& sk, bool main, double k);   // padding around a sub-menu's items (top)

// Readies a painted menu for a window without Windows' glass: pixels the skin leaves
// see-through for glass or alpha blending are laid over a frosted colour (the glass colour
// lightened) and made opaque, and only the nearly invisible ones stay transparent. Returns
// true when some pixels are transparent (rounded corners, shadows): the window then needs a
// shape, or per-pixel alpha.
bool Flatten(Image& im, const Skin& sk, bool main);

} // namespace Os
