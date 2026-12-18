// Theming for the Windows/Wine build.
//
// "Luna" is xpshell's built-in XP look; its drawing stays in each component.
// Any other theme comes from FauxDWM's loader (common/theme.h): the GTK palette
// colours every part (raised/sunken 3D edges for classic themes, thin borders for
// flat ones), and the theme's window-border engine draws title-bar areas. A Windows
// visual style (.msstyles of XP, Vista, 7 or 8-11) is drawn from its own art (common/msskin.h).
#pragma once
#include "../common/openshell.h"
#include "../common/theme.h"
#include "shell.h"

namespace Skin {

enum : int { Normal = 0, Hover = 1, Pressed = 2, Checked = 4, Disabled = 8 };

bool Load(const std::string& spec, std::string& err);   // "Luna", a theme name, or a folder (UTF-8)
bool Gtk();                                             // false: built-in Luna look
bool Msstyles();                                        // a Windows visual style is active
int  StartButtonWidth(int barH);                        // 0: the usual width
int  BarHeight();                                       // 0: the usual height
bool TaskMetrics(int& top, int& bottom, int& gap, int& maxW, int& minW);   // false: the usual layout
bool FloatingStart(int& w, int& h);                     // a Start button bigger than the bar (Vista's orb)
void PaintFloatingStart(void* bits, int w, int h, int state);   // into a top-down premultiplied 32-bit buffer
const XpTheme::Theme& Theme();
COLORREF Ref(RGBA c);

// Taskbar
void Bar(HDC dc, const RECT& r);
void StartButton(HDC dc, const RECT& r, int state);
void TaskButton(HDC dc, const RECT& r, int state, bool attention, HICON icon, const std::wstring& title);
void Tray(HDC dc, const RECT& r);
void Clock(HDC dc, const RECT& r, const std::wstring& text);
void BarLabel(HDC dc, const RECT& r, const std::wstring& text, UINT fmt);   // text on the bar, clock colours
void Chevron(HDC dc, const RECT& r, bool expanded);

// Start panel
int  PanelHeaderHeight();
void PanelBackground(HDC dc, const RECT& all);
void PanelHeader(HDC dc, const RECT& r, const std::wstring& user);
void PanelColumns(HDC dc, const RECT& left, const RECT& right);
void PanelItem(HDC dc, const RECT& r, bool hot, bool rightColumn = false);
COLORREF PanelText(bool hot, bool rightColumn);
void PanelSeparator(HDC dc, int x1, int x2, int y, bool rightColumn = false);
void PanelFooter(HDC dc, const RECT& r);                // the strip with Log Off / Turn Off
bool PanelAllPrograms(HDC dc, const RECT& r, bool hot, const std::wstring& text);   // false: draw it yourself
void PanelFooterButton(HDC dc, const RECT& r, bool hot);
COLORREF PanelFooterText();

// The classic Start menu's "Theme" skin: the menu parts below, painted for Open-Shell's layout.
std::shared_ptr<Os::Painter> MenuPainter();

// Menus
void MenuBackground(HDC dc, const RECT& r);
int  MenuInset();
void MenuItem(HDC dc, const RECT& r, bool hot);
COLORREF MenuText(bool hot, bool disabled);
void MenuSeparator(HDC dc, const RECT& r);
void MenuScroll(HDC dc, const RECT& r, bool up, bool enabled, bool hot);

// Dialog box (Turn Off / Log Off / End Programs)
void DialogBackground(HDC dc, const RECT& r);
int  DialogTitleHeight();
void DialogTitle(HDC dc, const RECT& r, const std::wstring& title);
COLORREF DialogText();
void Button(HDC dc, const RECT& r, const std::wstring& label, bool hot, bool isDefault);

} // namespace Skin
