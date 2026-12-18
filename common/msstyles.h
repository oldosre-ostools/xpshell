// Windows visual styles (.msstyles) for xpshell's own parts.
//
// FauxDWM's engine (common/fx/fxmsstyles.h, vendored unchanged) draws title bars from the
// DWMWindow class. This reader covers the rest of a visual style, so the taskbar, Start
// menu, menus, tooltips and dialogs can use the style's own art. Two layouts exist:
//
//   Windows XP       TEXTFILE resources: THEMES_INI lists the colour schemes, and each
//                    scheme is an INI file ([Class.Part(State)] sections of named
//                    properties). Images are BITMAP resources named after their path:
//                    "Blue\StartButton.bmp" is BLUE_STARTBUTTON_BMP.
//   Vista and later  CMAP holds the class names, VARIANT/NORMAL the property records
//                    (a 32-byte header {name, type, class, part, state, short, reserved,
//                    size} and `size` bytes of data padded to 8; when `short` is set it is
//                    the value itself, e.g. the IMAGE resource id, and no data follows).
//                    Images are PNG files in IMAGE resources.
//
// Both become one property store keyed by class, part, state and TMT property id, so the
// drawing code does not care which generation a style came from.
#pragma once
#include "fx/fxthemes.h"
#include <map>
#include <tuple>
#include <memory>
#include <string>
#include <vector>

namespace Mss {

enum class Gen { XP, Vista, Seven, Ten };   // Ten: Windows 8, 10 and 11

// TMT property ids (vssym32.h).
enum : int {
    TMT_FONT = 210,
    TMT_TRANSPARENT = 2201, TMT_BORDERONLY = 2203,
    TMT_IMAGECOUNT = 2401, TMT_BORDERSIZE = 2403, TMT_WIDTH = 2416, TMT_HEIGHT = 2417,
    TMT_IMAGEFILE = 3001, TMT_IMAGEFILE1 = 3002, TMT_IMAGEFILE2, TMT_IMAGEFILE3, TMT_IMAGEFILE4, TMT_IMAGEFILE5,
    TMT_GLYPHIMAGEFILE = 3008, TMT_IMAGEFILE6 = 3009, TMT_IMAGEFILE7 = 3010,
    TMT_TEXTSHADOWOFFSET = 3402, TMT_MINSIZE = 3403,
    TMT_SIZINGMARGINS = 3601, TMT_CONTENTMARGINS = 3602,
    TMT_BORDERCOLOR = 3801, TMT_FILLCOLOR = 3802, TMT_TEXTCOLOR = 3803, TMT_TRANSPARENTCOLOR = 3809,
    TMT_GRADIENTCOLOR1 = 3810, TMT_TEXTSHADOWCOLOR = 3818,
    TMT_FILLCOLORHINT = 3821, TMT_BORDERCOLORHINT = 3822, TMT_ACCENTCOLORHINT = 3823,
    TMT_BGTYPE = 4001, TMT_SIZINGTYPE = 4004, TMT_HALIGN = 4005, TMT_VALIGN = 4007,
    TMT_IMAGELAYOUT = 4011, TMT_TEXTSHADOWTYPE = 4010,
};
enum { BT_IMAGEFILE = 0, BT_BORDERFILL = 1, BT_NONE = 2 };
enum { ST_TRUESIZE = 0, ST_STRETCH = 1, ST_TILE = 2 };

struct Value {
    std::vector<int> v;     // numbers; a colour is {r, g, b}; margins are {left, right, top, bottom}
    std::string s;          // text: an XP image path or font, a Vista string
    int image = 0;          // Vista+: IMAGE resource id
};

struct Font { std::string family; double pt = 9; bool bold = false, italic = false; };

class Style {
public:
    // `scheme` picks an XP colour scheme by its INI name ("NormalColor", "Metallic"...);
    // empty means the style's first one. Vista and later styles have only one.
    bool Open(const std::string& file, const std::string& scheme, std::string& err);

    // XP colour schemes of a file as {id, display name}; empty for later styles or on error.
    static std::vector<std::pair<std::string, std::string>> Schemes(const std::string& file);

    Gen gen = Gen::Vista;
    std::string file, scheme;

    bool HasClass(const char* cls) const;

    // Looks a property up the way uxtheme does: the state, then the part, then the class,
    // then the same steps for the base class of an "App::Class" name.
    const Value* Get(const char* cls, int part, int state, int prop) const;
    int  Int(const char* cls, int part, int state, int prop, int def) const;
    bool Color(const char* cls, int part, int state, int prop, RGBA& out) const;
    RGBA ColorOr(const char* cls, int part, int state, int prop, RGBA def) const;
    bool Margins(const char* cls, int part, int state, int prop, int m[4]) const;
    bool FontOf(const char* cls, int part, int state, Font& out) const;   // XP only: fonts live in the INI

    // The image for one state of a part, already cut out of its strip (null if none).
    const Image* StateImage(const char* cls, int part, int state, int dpi = 96) const;

    // Draws the part's background into r: its image (nine-slice, tiled or true size), or
    // its border-and-fill. Returns false when the part has nothing to draw.
    bool Draw(const Surface& s, IRect r, const char* cls, int part, int state, double scale = 1.0, int alpha = 255) const;

    // Native size of a state's image (0x0 if none).
    void ImageSize(const char* cls, int part, int state, int& w, int& h) const;

    // XP [SysMetrics] colours (Menu, Highlight, InfoBk...); def when absent.
    RGBA Sys(const char* name, RGBA def) const;

private:
    struct Key {
        int part, state, prop;
        bool operator<(const Key& o) const { return std::tie(part, state, prop) < std::tie(o.part, o.state, o.prop); }
    };
    using Props = std::map<Key, Value>;
    std::map<std::string, Props> classes_;   // lower-case class name ("taskband::toolbar")
    std::map<std::string, RGBA> sys_;        // lower-case SysMetrics name
    PeResources pe_;

    mutable std::map<std::string, Image> images_;   // decoded resources
    mutable std::map<std::string, Image> frames_;   // cut-out states

    const Value* Find(const std::string& cls, int part, int state, int prop) const;
    const Image* Resource(const Value& v, bool transparent, RGBA key) const;
    bool OpenXp(const std::string& scheme, std::string& err);
    bool OpenVista(std::string& err);
    void AddXpSection(const std::string& name, const std::vector<std::pair<std::string, std::string>>& kv);
};

// Reads an XP BITMAP resource (a DIB without its file header) into premultiplied pixels.
// 24-bit and palette images are opaque except for `key` when `transparent` is set;
// 32-bit images use their alpha channel when it is not all zero.
bool DecodeDib(const uint8_t* p, size_t n, bool transparent, RGBA key, Image& out);

// Every .msstyles file directly inside dir (file names only).
std::vector<std::string> StylesIn(const std::string& dir);

} // namespace Mss
