// Taskbar toolbars (Windows 98's "Toolbars" menu): folders whose contents are buttons on the
// bar. Kept in settings.ini as Toolbars=<folder>*<flags>*<width>|..., where the folder is a path
// or one of the built-in ones (":quicklaunch", ":desktop", ":links"), flags are "t" (show text)
// and "n" (show title), and width is the band's width at 96 dpi (0: as wide as its buttons).
// A toolbar dragged off the taskbar floats in its own window: flag "f", and a fifth field
// "x,y,w,h" with that window's place (96 dpi for the size). Flag "r": docked at the right end
// of the taskbar, against the notification area, instead of after the Start button.
#pragma once
#include "theme.h"
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

namespace Toolbars {

struct Spec {
    std::string folder;
    bool text = false, title = true;
    int width = 0;
    bool floating = false;
    bool right = false;
    int fx = 0, fy = 0, fw = 0, fh = 0;
};

inline std::vector<Spec> Load()
{
    std::vector<Spec> out;
    std::string all = XpTheme::Setting("Toolbars");
    size_t s = 0;
    while (s < all.size()) {
        size_t e = all.find('|', s);
        if (e == std::string::npos) e = all.size();
        std::string one = all.substr(s, e - s);
        s = e + 1;
        if (one.empty()) continue;
        Spec sp;
        size_t a = one.find('*');
        sp.folder = one.substr(0, a);
        if (a != std::string::npos) {
            size_t b = one.find('*', a + 1);
            std::string flags = one.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
            sp.text = flags.find('t') != std::string::npos;
            sp.title = flags.find('n') != std::string::npos;
            sp.floating = flags.find('f') != std::string::npos;
            sp.right = flags.find('r') != std::string::npos;
            if (b != std::string::npos) {
                sp.width = atoi(one.c_str() + b + 1);
                size_t c = one.find('*', b + 1);
                if (c != std::string::npos)
                    sscanf(one.c_str() + c + 1, "%d,%d,%d,%d", &sp.fx, &sp.fy, &sp.fw, &sp.fh);
            }
        }
        out.push_back(sp);
    }
    return out;
}

inline void Save(const std::vector<Spec>& v)
{
    std::string all;
    for (auto& sp : v) {
        if (!all.empty()) all += "|";
        all += sp.folder + "*" + (sp.text ? "t" : "") + (sp.title ? "n" : "") + (sp.floating ? "f" : "") + (sp.right ? "r" : "") + "*" +
               std::to_string(sp.width);
        if (sp.floating)
            all += "*" + std::to_string(sp.fx) + "," + std::to_string(sp.fy) + "," + std::to_string(sp.fw) + "," + std::to_string(sp.fh);
    }
    XpTheme::SetSetting("Toolbars", all);
}

// The built-in toolbars: their titles, and whether one is shown.
inline const char* BuiltinTitle(const std::string& folder)
{
    if (folder == ":quicklaunch") return "Quick Launch";
    if (folder == ":desktop") return "Desktop";
    if (folder == ":links") return "Links";
    return nullptr;
}

inline bool Has(const std::string& folder)
{
    for (auto& sp : Load()) if (sp.folder == folder) return true;
    return false;
}

// Adds or removes a toolbar. Quick Launch is shown without its title, as XP did.
inline void Toggle(const std::string& folder)
{
    auto v = Load();
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i].folder == folder) { v.erase(v.begin() + i); Save(v); return; }
    Spec sp;
    sp.folder = folder;
    sp.title = folder != ":quicklaunch";
    v.push_back(sp);
    Save(v);
}

// Changes one toolbar's settings in place.
template <class F> inline void Edit(const std::string& folder, F f)
{
    auto v = Load();
    for (auto& sp : v) if (sp.folder == folder) f(sp);
    Save(v);
}

// Moves a docked toolbar to position `index` among the docked ones (the order on the bar).
inline void MoveDocked(const std::string& folder, int index)
{
    auto v = Load();
    Spec moving;
    bool found = false;
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i].folder == folder) { moving = v[i]; v.erase(v.begin() + i); found = true; break; }
    if (!found) return;
    int docked = 0;
    size_t at = v.size();
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i].floating) continue;
        if (docked == index) { at = i; break; }
        ++docked;
    }
    v.insert(v.begin() + at, moving);
    Save(v);
}

// Saves the docked toolbars in this order (with their sides), keeping the floating ones.
inline void SaveDocked(const std::vector<Spec>& docked)
{
    auto v = Load();
    std::vector<Spec> out;
    for (auto& d : docked) {
        auto it = std::find_if(v.begin(), v.end(), [&](const Spec& s) { return s.folder == d.folder; });
        if (it == v.end()) continue;
        Spec s = *it;
        s.right = d.right;
        s.width = d.width;
        out.push_back(s);
    }
    for (auto& s : v)
        if (std::none_of(out.begin(), out.end(), [&](const Spec& o) { return o.folder == s.folder; })) out.push_back(s);
    Save(out);
}

// What a file dropped onto a toolbar becomes: Quick Launch and Links get shortcuts (as on
// Windows); other folders get a copy, so nothing is moved away from where it was.
inline bool ShortcutsOnDrop(const std::string& folder) { return folder == ":quicklaunch" || folder == ":links"; }

} // namespace Toolbars
