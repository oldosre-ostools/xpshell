// xpshell's parts drawn from a Windows visual style (common/msstyles.h).
//
// Each function paints one part into an fx Surface (premultiplied ARGB, shared by both
// builds); the platform skins blit the result and draw the text themselves in the colour
// and font returned here. The mapping follows each generation's own classes:
//
//   XP       Start::Button, TaskBand::Toolbar, TrayNotifyHoriz::TrayNotify, StartPanel,
//            Window captions and frames, [SysMetrics] colours for menus and tooltips
//   Vista    glass tinted from FILLCOLORHINT and the accent, TaskBand::Toolbar, StartPanel,
//            Menu, Tooltip, Button
//   7        as Vista, with TaskBand2 buttons and the StartPanelPriv program pane
//   8-11     flat dark taskbar and Start menu, TaskBand2 overlays, Menu, Tooltip, Button
//
// The Start orb and Windows logo never lived in a visual style (explorer.exe drew them),
// so they are drawn here in the same spirit.
#pragma once
#include "msstyles.h"
#include "retrobar.h"

namespace MsSkin {

enum : int { Normal = 0, Hover = 1, Pressed = 2, Checked = 4, Disabled = 8 };

struct Text {
    RGBA color{ 0, 0, 0, 255 };
    Mss::Font font;
    bool shadow = false;            // a 1-pixel-blur-free offset copy, as XP draws it
    RGBA shadowColor{ 0, 0, 0, 255 };
    int dx = 1, dy = 1;             // shadow offset in pixels (already scaled)
};

void Set(std::shared_ptr<Mss::Style> st, double scale);   // null: no visual style active
void SetRetro(const Rb::ThemeData* t);                       // a RetroBar theme instead (null: none)
bool BoldTitle();                                            // dialog titles are bold
bool Active();
Mss::Gen Gen();
const Mss::Style& Style();
void SetScale(double scale);
Mss::Font UiFont();

// Taskbar
int   BarHeight();                               // 0: xpshell's usual height
// Task-list geometry: insets of the buttons from the bar's top and bottom, the gap between
// buttons, and their widest and narrowest. False: xpshell's usual layout.
bool  TaskMetrics(int& top, int& bottom, int& gap, int& maxW, int& minW);
// A Start button bigger than the bar (Vista's orb) is shown whole in a window of its own
// over the bar: its size, and its picture for a state. False: none.
bool  FloatingStart(int& w, int& h);
void  PaintFloatingStart(const Surface& s, IRect r, int state);
int   StartWidth(int barH);                      // 0: xpshell's usual width; -1: fit the label
int   StartChrome();                             // with -1: width besides the label text
void  Bar(const Surface& s, IRect r);
IRect StartButton(const Surface& s, IRect r, int state, int labelW = 0);   // returns the text box (empty: no text)
Text  StartText();
const char* StartLabel();                        // "start" on XP
IRect TaskButton(const Surface& s, IRect r, int state, bool attention);  // returns the content box
Text  TaskText(int state);
void  Tray(const Surface& s, IRect r);
Text  ClockText();
void  Chevron(const Surface& s, IRect r, bool expanded, int state);

// Start panel
int   PanelHeaderHeight();
void  PanelBackground(const Surface& s, IRect all);
IRect PanelHeader(const Surface& s, IRect r);    // returns the user-name box
IRect PanelPicture();                            // after PanelHeader: where the user's picture goes (may be empty)
bool  FrameTitles();                             // dialogs may use the theme's title-bar engine (Vista, 7)
Text  HeaderText();
void  PanelColumns(const Surface& s, IRect left, IRect right);
void  PanelItem(const Surface& s, IRect r, bool hot, bool right);
Text  PanelText(bool hot, bool right);
void  PanelSeparator(const Surface& s, int x1, int x2, int y, bool right);
void  PanelFooter(const Surface& s, IRect r);
void  PanelFooterButton(const Surface& s, IRect r, bool hot);
Text  FooterText(bool hot);
bool  AllPrograms(const Surface& s, IRect r, bool hot, IRect& arrowDrawn);   // true: the style drew the arrow

// Menus
void  MenuBackground(const Surface& s, IRect r);
int   MenuInset();
void  MenuItem(const Surface& s, IRect r, bool hot, bool disabled);
Text  MenuText(bool hot, bool disabled);
void  MenuSeparator(const Surface& s, IRect r);
void  MenuScroll(const Surface& s, IRect r, bool up, bool enabled, bool hot);

// Tooltip
void  Tooltip(const Surface& s, IRect r);
Text  TipText();

// Dialogs
void  DialogBackground(const Surface& s, IRect r);
void  DialogFrame(const Surface& s, IRect r);
int   DialogTitleHeight();
void  DialogTitle(const Surface& s, IRect r);     // used when the theme has no title-bar engine
Text  DialogTitleText();
Text  DialogText();
IRect Button(const Surface& s, IRect r, int state, bool isDefault);   // returns the label box
Text  ButtonText(int state);
void  Entry(const Surface& s, IRect r);

} // namespace MsSkin
