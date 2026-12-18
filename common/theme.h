// Theme loading shared by the Windows/Wine and Linux builds.
//
// Themes are read with FauxDWM's loader (common/fx, vendored unchanged), so xpshell
// accepts exactly the theme folders FauxDWM does: GTK2/GTK3 themes (their colours),
// xfwm4, Metacity and Openbox window-border themes, and metathemes that point at them.
// Windows visual styles (.msstyles of XP, Vista, 7 and 8-11) are read by common/msstyles.h
// for everything but the title bars. "Luna" is xpshell's built-in XP look and needs no folder.
#pragma once
#include "fx/fxthemes.h"
#include "msstyles.h"
#include "retrobar.h"
#include <string>
#include <vector>

// Supplied by each platform (next to its plat* functions).
std::vector<std::string> platThemeDirs();   // folders that hold theme folders, most specific first
std::string platConfigDir();                // where xpshell keeps settings.ini

namespace XpTheme {

struct Theme {
    std::string name = "Luna";       // shown to the user
    std::string dir;                 // theme folder; empty for Luna
    std::unique_ptr<Engine> frame;   // window-border engine for title-bar areas, may be null
    std::string frameKind;           // "xfwm4", "metacity", "openbox", "flat", ...
    GtkPalette pal;                  // the GTK colours (always filled, defaults if the theme has none)
    std::string gtk3Css;             // the gtk.css GTK3 itself should load, if the theme has one
    bool bevel = false;              // classic raised/sunken edges (Chicago95, Redmond and the like)
    std::shared_ptr<Mss::Style> mss; // a Windows visual style, when the theme is one
    const Rb::Theme* retro = nullptr; // a RetroBar taskbar style (dir is "retrobar:<name>")

    bool Luna() const { return dir.empty(); }
    RGBA Color(std::initializer_list<const char*> names, RGBA def) const { return pal.pick(names, def); }

    // Derived colours every skin uses.
    RGBA Face() const { return pal.bg; }
    RGBA Text() const { return pal.fg; }
    RGBA Hilight() const { return Color({ "border_bright", "bg_bright" }, shade(pal.bg, 1.35)); }
    RGBA Shadow() const { return Color({ "border_shade", "bg_shade" }, shade(pal.bg, 0.66)); }
    RGBA Dark() const { return Color({ "border_dark", "bg_dark" }, shade(pal.bg, 0.2)); }
    RGBA PanelBg() const { return Color({ "panel_bg_color", "panel_bg" }, pal.bg); }
    RGBA PanelFg() const { return Color({ "panel_fg_color", "panel_fg" }, pal.fg); }
    RGBA MenuBg() const { return Color({ "menu_bg_color", "theme_bg_color" }, pal.bg); }
    RGBA MenuFg() const { return Color({ "menu_fg_color", "theme_fg_color" }, pal.fg); }
    RGBA TipBg() const { return Color({ "tooltip_bg_color", "theme_tooltip_bg_color", "tooltip_bg" }, RGBA{ 0xff, 0xff, 0xe1, 255 }); }
    RGBA TipFg() const { return Color({ "tooltip_fg_color", "theme_tooltip_fg_color", "tooltip_fg" }, RGBA{ 0, 0, 0, 255 }); }
};

// `dir` is a folder, or for a Windows visual style "<file.msstyles>#<colour scheme>".
struct Entry { std::string name, dir; };

std::vector<Entry> Available();                                  // themes found in platThemeDirs(), plus Luna
bool Load(const std::string& spec, Theme& out, std::string& err); // "Luna", a theme name, a folder or .msstyles path

// Renders the theme's title bar (active or inactive), `width` pixels wide, with `title`
// drawn by the engine. `captionH` is the native caption height the engine sizes itself
// against, as in FauxDWM (pixmap themes then pick their crisp size near it).
// Returns false when the theme has no window-border engine.
bool TitleStrip(const Theme& t, int width, int dpi, int captionH, bool active, const std::wstring& title, Image& out);

// settings.ini in platConfigDir(): "Key=value" lines.
std::string Setting(const std::string& key, const std::string& def = "");
void SetSetting(const std::string& key, const std::string& value);

} // namespace XpTheme
