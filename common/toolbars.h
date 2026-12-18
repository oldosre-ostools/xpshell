// Taskbar toolbars (Windows 98's "Toolbars" menu): folders whose contents are buttons on the
// bar. Kept in settings.ini as Toolbars=<folder>*<flags>*<width>|..., where the folder is a path
// or one of the built-in ones (":quicklaunch", ":desktop", ":links"), flags are "t" (show text)
// and "n" (show title), and width is the band's width at 96 dpi (0: as wide as its buttons).
#pragma once
#include "theme.h"
#include <cstdlib>
#include <string>
#include <vector>

namespace Toolbars {

struct Spec {
    std::string folder;
    bool text = false, title = true;
    int width = 0;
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
            if (b != std::string::npos) sp.width = atoi(one.c_str() + b + 1);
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
        all += sp.folder + "*" + (sp.text ? "t" : "") + (sp.title ? "n" : "") + "*" + std::to_string(sp.width);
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

} // namespace Toolbars
