// Theming for the Linux build.
//
// "Luna" is xpshell's built-in XP look; its drawing stays in each component.
// Any other theme is drawn by real GTK 3: xpshell's parts are described to GTK as the
// CSS nodes of the Xfce panel and Whisker Menu (which is what GTK themes such as
// Chicago95 style), so the theme's own CSS decides how they look. Title-bar areas use
// the theme's window-border art through FauxDWM's engines (common/theme.h).
// A Windows visual style (.msstyles) is drawn from its own art instead (common/msskin.h).
#pragma once
#include "../common/openshell.h"
#include "../common/theme.h"
#include "xp.h"

namespace Skin {

enum : int { Normal = 0, Hover = 1, Pressed = 2, Checked = 4, Disabled = 8 };

bool Load(const std::string& spec, std::string& err);   // "Luna", a theme name, or a folder
bool Gtk();                                             // false: built-in Luna look
bool Msstyles();                                        // a Windows visual style is active
int  StartButtonWidth(int barH);                        // 0: the usual width
int  BarHeight();                                       // 0: the usual height
bool TaskMetrics(int& top, int& bottom, int& gap, int& maxW, int& minW);   // false: the usual layout
bool FloatingStart(int& w, int& h);                     // a Start button bigger than the bar (Vista's orb)
void PaintFloatingStart(cairo_t* cr, const Rect& r, int state);
const XpTheme::Theme& Theme();

// Width of text in the theme's button font (for layout).
int  TextWidth(const std::string& text);

// Taskbar
void Bar(cairo_t* cr, const Rect& r);
void StartButton(cairo_t* cr, const Rect& r, int state);
void TaskButton(cairo_t* cr, const Rect& r, int state, bool attention, cairo_surface_t* icon, const std::string& title);
void Tray(cairo_t* cr, const Rect& r);
void Clock(cairo_t* cr, const Rect& r, const std::string& text);
void BarLabel(cairo_t* cr, const Rect& r, const std::string& text, Draw::Align a);   // text on the bar, clock colours
void Chevron(cairo_t* cr, const Rect& r, bool expanded, bool hot);

// Start panel
int  PanelHeaderHeight();
void PanelBackground(cairo_t* cr, const Rect& all);
void PanelHeader(cairo_t* cr, const Rect& r, const std::string& user);
void PanelColumns(cairo_t* cr, const Rect& left, const Rect& right);
void PanelItem(cairo_t* cr, const Rect& r, bool hot, bool rightColumn);
void PanelText(cairo_t* cr, const Rect& r, const std::string& text, bool hot, bool rightColumn, bool bold, Draw::Align a);
void PanelSeparator(cairo_t* cr, int x1, int x2, int y, bool rightColumn = false);
bool PanelAllPrograms(cairo_t* cr, const Rect& r, bool hot, const std::string& text);   // false: draw it yourself
void PanelFooter(cairo_t* cr, const Rect& r);
void PanelFooterButton(cairo_t* cr, const Rect& r, bool hot, const std::string& text, int textX);

// Menus
void MenuBackground(cairo_t* cr, const Rect& r);
int  MenuInset();                       // space between a menu's edge and its items
void MenuItem(cairo_t* cr, const Rect& r, bool hot, bool disabled);
Rgb  MenuText(bool hot, bool disabled);
void MenuItemText(cairo_t* cr, const Rect& r, const std::string& text, bool hot, bool disabled, bool bold);
void MenuSeparator(cairo_t* cr, const Rect& r);
void MenuScroll(cairo_t* cr, const Rect& r, bool up, bool enabled, bool hot);

// Tooltip
void Tooltip(cairo_t* cr, const Rect& r);
void TooltipText(cairo_t* cr, const Rect& r, const std::string& text);

// The classic Start menu's "Theme" skin: the menu parts above, painted for Open-Shell's layout.
std::shared_ptr<Os::Painter> MenuPainter();
void MenuTextSize(const std::string& text, bool bold, int& w, int& h);   // in the theme's menu font

// Dialogs (Turn Off / Log Off box, Run)
void DialogBackground(cairo_t* cr, const Rect& r);
void DialogFrame(cairo_t* cr, const Rect& r);           // raised border for borderless boxes
void DialogTitle(cairo_t* cr, const Rect& r, const std::string& title);   // title-bar strip
int  DialogTitleHeight();
void DialogText(cairo_t* cr, const Rect& r, const std::string& text, Draw::Align a = Draw::Left, int maxLines = 1);
void Button(cairo_t* cr, const Rect& r, const std::string& label, bool hot, bool isDefault);
void Entry(cairo_t* cr, const Rect& r);

} // namespace Skin
