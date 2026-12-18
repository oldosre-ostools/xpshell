// The RetroBar themes' implementation of MsSkin's parts (rbskin.cpp). MsSkin forwards each
// call here while a RetroBar theme is active.
#pragma once
#include "msskin.h"
#include "retrobar.h"

namespace MsSkin {
namespace Retro {

bool On();
void Set(const Rb::Theme* t, double scale);   // null: off
void SetScale(double scale);

Mss::Font UiFont();
int StartWidth(int barH);
int StartChrome();
int BarHeight();
bool TaskMetrics(int& top, int& bottom, int& gap, int& maxW, int& minW);
bool FloatingStart(int& w, int& h);
void PaintFloatingStart(const Surface& s, IRect r, int state);
void Bar(const Surface& s, IRect r);
IRect StartButton(const Surface& s, IRect r, int state, int labelW);
Text StartText();
IRect TaskButton(const Surface& s, IRect r, int state, bool attention);
Text TaskText(int state);
void Tray(const Surface& s, IRect r);
Text ClockText();
void Chevron(const Surface& s, IRect r, bool expanded, int state);
void PanelBackground(const Surface& s, IRect all);
IRect PanelHeader(const Surface& s, IRect r);
Text HeaderText();
void PanelColumns(const Surface& s, IRect left, IRect right);
void PanelItem(const Surface& s, IRect r, bool hot, bool right);
Text PanelText(bool hot, bool right);
void PanelSeparator(const Surface& s, int x1, int x2, int y, bool right);
void PanelFooter(const Surface& s, IRect r);
void PanelFooterButton(const Surface& s, IRect r, bool hot);
Text FooterText(bool hot);
bool AllPrograms(const Surface& s, IRect r, bool hot, IRect& arrow);
void MenuBackground(const Surface& s, IRect r);
void MenuItem(const Surface& s, IRect r, bool hot, bool disabled);
Text MenuText(bool hot, bool disabled);
void MenuSeparator(const Surface& s, IRect r);
void MenuScroll(const Surface& s, IRect r, bool up, bool enabled, bool hot);
void Tooltip(const Surface& s, IRect r);
Text TipText();
void DialogBackground(const Surface& s, IRect r);
void DialogFrame(const Surface& s, IRect r);
int DialogTitleHeight();
void DialogTitle(const Surface& s, IRect r);
Text DialogTitleText();
Text DialogText();
IRect Button(const Surface& s, IRect r, int state, bool isDefault);
Text ButtonText(int state);
void Entry(const Surface& s, IRect r);
const char* StartLabel();
int PanelHeaderHeight();
int MenuInset();

} // namespace Retro
} // namespace MsSkin
