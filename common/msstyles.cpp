#include "msstyles.h"
#include <algorithm>
#include <cstring>

std::vector<std::string> platListDir(const std::string& dir);   // fxplat.cpp

namespace Mss {

namespace {

// ---- PE resources by numeric or string type --------------------------------------------

bool FindRes(const PeResources& pe, int typeId, const char* typeStr, const char* name, int nameId, const uint8_t*& p, size_t& n)
{
    uint32_t a, b, c;
    if (!pe.entry(pe.rsrcOff, typeStr, typeStr ? 0 : typeId, a) || !(a & 0x80000000u)) return false;
    if (!pe.entry(pe.rsrcOff + (a & 0x7fffffff), name, nameId, b) || !(b & 0x80000000u)) return false;
    if (!pe.entry(pe.rsrcOff + (b & 0x7fffffff), nullptr, -1, c) || (c & 0x80000000u)) return false;
    size_t de = pe.rsrcOff + c, off;
    uint32_t rva = pe.u32(de), size = pe.u32(de + 4);
    if (!pe.rvaToOff(rva, off) || off + size > pe.data.size()) return false;
    p = (const uint8_t*)pe.data.data() + off;
    n = size;
    return true;
}

std::string Utf16ToAscii(const uint8_t* p, size_t n)
{
    std::string s;
    s.reserve(n / 2);
    size_t i = 0;
    if (n >= 2 && p[0] == 0xff && p[1] == 0xfe) i = 2;   // byte-order mark
    for (; i + 1 < n; i += 2) {
        unsigned ch = p[i] | (p[i + 1] << 8);
        if (!ch) break;
        s += ch < 128 ? (char)ch : '?';
    }
    return s;
}

std::string Lower(std::string s) { return lower(std::move(s)); }

// ---- XP INI names -------------------------------------------------------------------

struct Named { const char* name; int id; };

// Part names of the classes xpshell draws (and a few neighbours), from tmschema.h.
const std::map<std::string, std::vector<Named>>& PartNames()
{
    static const std::map<std::string, std::vector<Named>> m = {
        { "button", { { "pushbutton", 1 }, { "radiobutton", 2 }, { "checkbox", 3 }, { "groupbox", 4 }, { "userbutton", 5 } } },
        { "toolbar", { { "button", 1 }, { "dropdownbutton", 2 }, { "splitbutton", 3 }, { "splitbuttondropdown", 4 },
                       { "separator", 5 }, { "separatorvert", 6 } } },
        { "taskbar", { { "backgroundbottom", 1 }, { "backgroundright", 2 }, { "backgroundtop", 3 }, { "backgroundleft", 4 },
                       { "sizingbarbottom", 5 }, { "sizingbarright", 6 }, { "sizingbartop", 7 }, { "sizingbarleft", 8 } } },
        { "taskband", { { "groupcount", 1 }, { "flashbutton", 2 }, { "flashbuttongroupmenu", 3 } } },
        { "traynotify", { { "background", 1 }, { "animbackground", 2 } } },
        { "clock", { { "time", 1 } } },
        { "startpanel", { { "userpane", 1 }, { "moreprograms", 2 }, { "moreprogramsarrow", 3 }, { "proglist", 4 },
                          { "proglistseparator", 5 }, { "placeslist", 6 }, { "placeslistseparator", 7 }, { "logoff", 8 },
                          { "logoffbuttons", 9 }, { "userpicture", 10 }, { "preview", 11 } } },
        { "tooltip", { { "standard", 1 }, { "standardtitle", 2 }, { "balloon", 3 }, { "balloontitle", 4 }, { "close", 5 } } },
        { "edit", { { "edittext", 1 }, { "caret", 2 } } },
        { "rebar", { { "gripper", 1 }, { "grippervert", 2 }, { "band", 3 }, { "chevron", 4 }, { "chevronvert", 5 } } },
        { "menuband", { { "newappbutton", 1 }, { "seperator", 2 } } },
        { "window", { { "caption", 1 }, { "smallcaption", 2 }, { "mincaption", 3 }, { "smallmincaption", 4 },
                      { "maxcaption", 5 }, { "smallmaxcaption", 6 }, { "frameleft", 7 }, { "frameright", 8 },
                      { "framebottom", 9 }, { "smallframeleft", 10 }, { "smallframeright", 11 }, { "smallframebottom", 12 },
                      { "sysbutton", 13 }, { "mdisysbutton", 14 }, { "minbutton", 15 }, { "mdiminbutton", 16 },
                      { "maxbutton", 17 }, { "closebutton", 18 }, { "smallclosebutton", 19 }, { "mdiclosebutton", 20 },
                      { "restorebutton", 21 }, { "mdirestorebutton", 22 }, { "helpbutton", 23 }, { "mdihelpbutton", 24 },
                      { "horzscroll", 25 }, { "horzthumb", 26 }, { "vertscroll", 27 }, { "vertthumb", 28 }, { "dialog", 29 },
                      { "captionsizingtemplate", 30 }, { "smallcaptionsizingtemplate", 31 } } },
        { "scrollbar", { { "arrowbtn", 1 }, { "thumbbtnhorz", 2 }, { "thumbbtnvert", 3 }, { "lowertrackhorz", 4 },
                         { "uppertrackhorz", 5 }, { "lowertrackvert", 6 }, { "uppertrackvert", 7 }, { "gripperhorz", 8 },
                         { "grippervert", 9 }, { "sizebox", 10 } } },
    };
    return m;
}

// State names; the numbers follow the part's own enum where names collide.
int StateId(const std::string& cls, int part, const std::string& name)
{
    if (cls == "window" && (part == 1 || part == 2 || part == 3 || part == 5 || (part >= 7 && part <= 12))) {
        if (name == "active") return 1;
        if (name == "inactive") return 2;
        if (name == "disabled") return 3;
    }
    if (cls == "toolbar" || cls == "taskbar::toolbar" || cls.find("::toolbar") != std::string::npos) {
        static const Named t[] = { { "normal", 1 }, { "hot", 2 }, { "pressed", 3 }, { "disabled", 4 },
                                   { "checked", 5 }, { "hotchecked", 6 } };
        for (auto& n : t) if (name == n.name) return n.id;
    }
    if ((cls == "button" || cls.find("::button") != std::string::npos) && (part == 2 || part == 3)) {
        static const Named t[] = { { "uncheckednormal", 1 }, { "uncheckedhot", 2 }, { "uncheckedpressed", 3 },
                                   { "uncheckeddisabled", 4 }, { "checkednormal", 5 }, { "checkedhot", 6 },
                                   { "checkedpressed", 7 }, { "checkeddisabled", 8 }, { "mixednormal", 9 },
                                   { "mixedhot", 10 }, { "mixedpressed", 11 }, { "mixeddisabled", 12 } };
        for (auto& n : t) if (name == n.name) return n.id;
    }
    static const Named g[] = { { "normal", 1 }, { "hot", 2 }, { "pressed", 3 }, { "disabled", 4 }, { "defaulted", 5 },
                               { "checked", 5 }, { "hotchecked", 6 }, { "active", 1 }, { "inactive", 2 },
                               { "readonly", 6 }, { "focused", 5 }, { "selected", 3 } };
    for (auto& n : g) if (name == n.name) return n.id;
    return -1;
}

struct PropName { const char* name; int id; char kind; };   // kind: c colour, m 4 ints, p 2 ints, i int, b bool, e enum, s string

const std::vector<PropName>& PropNames()
{
    static const std::vector<PropName> v = {
        { "imagefile", TMT_IMAGEFILE, 's' }, { "imagefile1", TMT_IMAGEFILE1, 's' }, { "imagefile2", TMT_IMAGEFILE2, 's' },
        { "imagefile3", TMT_IMAGEFILE3, 's' }, { "imagefile4", TMT_IMAGEFILE4, 's' }, { "imagefile5", TMT_IMAGEFILE5, 's' },
        { "glyphimagefile", TMT_GLYPHIMAGEFILE, 's' }, { "font", TMT_FONT, 's' },
        { "imagecount", TMT_IMAGECOUNT, 'i' }, { "bordersize", TMT_BORDERSIZE, 'i' },
        { "width", TMT_WIDTH, 'i' }, { "height", TMT_HEIGHT, 'i' },
        { "transparent", TMT_TRANSPARENT, 'b' }, { "borderonly", TMT_BORDERONLY, 'b' },
        { "sizingmargins", TMT_SIZINGMARGINS, 'm' }, { "contentmargins", TMT_CONTENTMARGINS, 'm' },
        { "textshadowoffset", TMT_TEXTSHADOWOFFSET, 'p' }, { "minsize", TMT_MINSIZE, 'p' },
        { "bordercolor", TMT_BORDERCOLOR, 'c' }, { "fillcolor", TMT_FILLCOLOR, 'c' }, { "textcolor", TMT_TEXTCOLOR, 'c' },
        { "transparentcolor", TMT_TRANSPARENTCOLOR, 'c' }, { "gradientcolor1", TMT_GRADIENTCOLOR1, 'c' },
        { "textshadowcolor", TMT_TEXTSHADOWCOLOR, 'c' }, { "fillcolorhint", TMT_FILLCOLORHINT, 'c' },
        { "bordercolorhint", TMT_BORDERCOLORHINT, 'c' }, { "accentcolorhint", TMT_ACCENTCOLORHINT, 'c' },
        { "bgtype", TMT_BGTYPE, 'e' }, { "sizingtype", TMT_SIZINGTYPE, 'e' }, { "halign", TMT_HALIGN, 'e' },
        { "valign", TMT_VALIGN, 'e' }, { "imagelayout", TMT_IMAGELAYOUT, 'e' }, { "textshadowtype", TMT_TEXTSHADOWTYPE, 'e' },
    };
    return v;
}

int EnumValue(const std::string& v)
{
    static const Named t[] = { { "imagefile", 0 }, { "borderfill", 1 }, { "none", 2 },
                               { "truesize", 0 }, { "stretch", 1 }, { "tile", 2 },
                               { "vertical", 0 }, { "horizontal", 1 },
                               { "left", 0 }, { "center", 1 }, { "centre", 1 }, { "right", 2 }, { "top", 0 }, { "bottom", 2 },
                               { "single", 1 }, { "continuous", 2 } };
    for (auto& n : t) if (v == n.name) return n.id;
    return atoi(v.c_str());
}

std::vector<int> Numbers(const std::string& s)
{
    std::vector<int> out;
    const char* p = s.c_str();
    while (*p) {
        while (*p && !(isdigit((unsigned char)*p) || *p == '-')) ++p;
        if (!*p) break;
        char* e;
        long v = strtol(p, &e, 10);
        if (e == p) { ++p; continue; }
        out.push_back((int)v);
        p = e;
    }
    return out;
}

std::string StripComment(const std::string& s)
{
    size_t c = s.find(';');
    return trim(c == std::string::npos ? s : s.substr(0, c));
}

// "Blue\StartButton.bmp" -> "BLUE_STARTBUTTON_BMP", the name packthem gave the resource.
std::string XpResourceName(const std::string& path)
{
    std::string r;
    for (char c : trim(path)) r += (c == '\\' || c == '/' || c == '.' || c == ' ') ? '_' : (char)toupper((unsigned char)c);
    return r;
}

} // namespace

// ---- DIB decoding (XP bitmaps) ------------------------------------------------------

bool DecodeDib(const uint8_t* p, size_t n, bool transparent, RGBA key, Image& out)
{
    if (n < 40) return false;
    auto u32 = [&](size_t o) { uint32_t v; memcpy(&v, p + o, 4); return v; };
    auto u16 = [&](size_t o) { uint16_t v; memcpy(&v, p + o, 2); return v; };
    uint32_t hs = u32(0);
    if (hs < 40 || hs > n) return false;
    int32_t w = (int32_t)u32(4), h = (int32_t)u32(8);
    int bpp = u16(14);
    uint32_t comp = u32(16), used = u32(32);
    bool topDown = h < 0;
    if (topDown) h = -h;
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return false;
    if (comp != 0 && comp != 3) return false;   // BI_RGB, BI_BITFIELDS (masks are the default ones in themes)
    size_t pal = hs + (comp == 3 && hs == 40 ? 12 : 0);
    int ncol = bpp <= 8 ? (used ? (int)used : 1 << bpp) : 0;
    size_t bits = pal + (size_t)ncol * 4;
    size_t stride = (((size_t)w * bpp + 31) / 32) * 4;
    if (bits + stride * h > n) return false;

    out.alloc(w, h);
    bool anyAlpha = false;
    if (bpp == 32)
        for (int y = 0; y < h && !anyAlpha; ++y)
            for (int x = 0; x < w; ++x)
                if (p[bits + y * stride + x * 4 + 3]) { anyAlpha = true; break; }

    for (int y = 0; y < h; ++y) {
        const uint8_t* row = p + bits + (size_t)(topDown ? y : h - 1 - y) * stride;
        uint32_t* d = &out.px[(size_t)y * w];
        for (int x = 0; x < w; ++x) {
            uint8_t r, g, b, a = 255;
            if (bpp == 32 || bpp == 24) {
                const uint8_t* q = row + x * (bpp / 8);
                b = q[0]; g = q[1]; r = q[2];
                if (bpp == 32 && anyAlpha) a = q[3];
            } else if (bpp == 16) {
                uint16_t v = row[x * 2] | (row[x * 2 + 1] << 8);
                r = (uint8_t)(((v >> 10) & 31) * 255 / 31); g = (uint8_t)(((v >> 5) & 31) * 255 / 31); b = (uint8_t)((v & 31) * 255 / 31);
            } else if (bpp == 8 || bpp == 4 || bpp == 1) {
                int idx;
                if (bpp == 8) idx = row[x];
                else if (bpp == 4) idx = (row[x / 2] >> ((x & 1) ? 0 : 4)) & 15;
                else idx = (row[x / 8] >> (7 - (x & 7))) & 1;
                if (idx >= ncol) idx = 0;
                const uint8_t* q = p + pal + idx * 4;
                b = q[0]; g = q[1]; r = q[2];
            } else {
                return false;
            }
            if (transparent && !anyAlpha && r == key.r && g == key.g && b == key.b) a = 0;
            d[x] = premul(RGBA{ r, g, b, a });
        }
    }
    return true;
}

std::vector<std::string> StylesIn(const std::string& dir)
{
    std::vector<std::string> v;
    for (const std::string& n : platListDir(dir))
        if (n.size() > 9 && lower(n.substr(n.size() - 9)) == ".msstyles" && platIsFile(dir + "/" + n)) v.push_back(n);
    std::sort(v.begin(), v.end());
    return v;
}

// ---- opening ----------------------------------------------------------------------------

std::vector<std::pair<std::string, std::string>> Style::Schemes(const std::string& file)
{
    std::vector<std::pair<std::string, std::string>> out;
    PeResources pe;
    if (!pe.open(file)) return out;
    const uint8_t* p;
    size_t n;
    if (!FindRes(pe, 0, "TEXTFILE", "THEMES_INI", 0, p, n)) return out;
    std::string ini = Utf16ToAscii(p, n), section;
    for (const std::string& raw : splitLines(ini)) {
        std::string line = StripComment(raw);
        if (line.size() > 2 && line[0] == '[') { section = line.substr(1, line.find(']') - 1); continue; }
        if (Lower(section).compare(0, 12, "colorscheme.") == 0) {
            size_t eq = line.find('=');
            if (eq == std::string::npos || Lower(trim(line.substr(0, eq))) != "displayname") continue;
            out.push_back({ section.substr(12), trim(line.substr(eq + 1)) });
        }
    }
    return out;
}

bool Style::Open(const std::string& path, const std::string& wantScheme, std::string& err)
{
    file = path;
    if (!pe_.open(path)) { err = baseName(path) + ": not a readable .msstyles file"; return false; }
    const uint8_t* p;
    size_t n;
    if (FindRes(pe_, 0, "TEXTFILE", "THEMES_INI", 0, p, n)) return OpenXp(wantScheme, err);
    return OpenVista(err);
}

void Style::AddXpSection(const std::string& name, const std::vector<std::pair<std::string, std::string>>& kv)
{
    // [App::Class.Part(State)], any piece optional but the class.
    std::string sec = Lower(trim(name)), cls = sec, part, state;
    size_t paren = cls.find('(');
    if (paren != std::string::npos) {
        state = cls.substr(paren + 1, cls.find(')', paren) - paren - 1);
        cls = cls.substr(0, paren);
    }
    size_t colons = cls.rfind("::");
    size_t dot = cls.find('.', colons == std::string::npos ? 0 : colons + 2);
    if (dot != std::string::npos) { part = cls.substr(dot + 1); cls = cls.substr(0, dot); }
    cls = trim(cls); part = trim(part); state = trim(state);

    if (cls == "sysmetrics") {
        for (auto& [k, v] : kv) {
            auto c = Numbers(v);
            if (c.size() >= 3) sys_[Lower(k)] = RGBA{ (uint8_t)c[0], (uint8_t)c[1], (uint8_t)c[2], 255 };
        }
        return;
    }
    std::string base = colons == std::string::npos ? cls : cls.substr(colons + 2);
    int partId = 0, stateId = 0;
    if (!part.empty()) {
        auto it = PartNames().find(base);
        if (it == PartNames().end()) return;
        partId = -1;
        for (auto& nm : it->second) if (part == nm.name) partId = nm.id;
        if (partId < 0) return;
    }
    if (!state.empty()) {
        stateId = StateId(cls, partId, state);
        if (stateId < 0) return;
    }
    Props& props = classes_[cls];
    for (auto& [k, v] : kv) {
        std::string key = Lower(k);
        for (const PropName& pn : PropNames()) {
            if (key != pn.name) continue;
            Value val;
            switch (pn.kind) {
            case 's': val.s = trim(v); break;
            case 'b': val.v = { Lower(trim(v)) == "true" || trim(v) == "1" }; break;
            case 'e': val.v = { EnumValue(Lower(trim(v))) }; break;
            default: val.v = Numbers(v); break;
            }
            if (pn.kind == 'c' && val.v.size() < 3) break;
            if (pn.kind == 'm') val.v.resize(4, 0);
            props[Key{ partId, stateId, pn.id }] = val;
        }
    }
}

bool Style::OpenXp(const std::string& wantScheme, std::string& err)
{
    gen = Gen::XP;
    const uint8_t* p;
    size_t n;
    FindRes(pe_, 0, "TEXTFILE", "THEMES_INI", 0, p, n);
    std::string themes = Utf16ToAscii(p, n);

    // [File.NormalBlue] ColorSchemes = NormalColor, Sizes = NormalSize -> resource NORMALBLUE_INI
    std::string section, fileSec, cur, curScheme, curSizes;
    std::vector<std::pair<std::string, std::string>> files;   // {resource, scheme}
    auto flush = [&]() {
        if (!fileSec.empty() && (curSizes.empty() || Lower(curSizes).find("normalsize") != std::string::npos))
            files.push_back({ XpResourceName(fileSec) + "_INI", curScheme });
        fileSec.clear(); curScheme.clear(); curSizes.clear();
    };
    for (const std::string& raw : splitLines(themes)) {
        std::string line = StripComment(raw);
        if (line.size() > 2 && line[0] == '[') {
            flush();
            section = line.substr(1, line.find(']') - 1);
            if (Lower(section).compare(0, 5, "file.") == 0) fileSec = section.substr(5);
            continue;
        }
        size_t eq = line.find('=');
        if (fileSec.empty() || eq == std::string::npos) continue;
        std::string k = Lower(trim(line.substr(0, eq))), v = trim(line.substr(eq + 1));
        if (k == "colorschemes") curScheme = v;
        else if (k == "sizes") curSizes = v;
    }
    flush();
    if (files.empty()) { err = baseName(file) + ": no colour schemes listed in THEMES_INI"; return false; }

    std::string res = files[0].first;
    scheme = files[0].second;
    for (auto& f : files)
        if (!wantScheme.empty() && Lower(f.second) == Lower(wantScheme)) { res = f.first; scheme = f.second; }
    if (!FindRes(pe_, 0, "TEXTFILE", res.c_str(), 0, p, n)) { err = baseName(file) + ": missing " + res; return false; }

    std::string ini = Utf16ToAscii(p, n);
    std::vector<std::pair<std::string, std::string>> kv;
    section.clear();
    bool inSection = false;
    for (const std::string& raw : splitLines(ini)) {
        std::string line = StripComment(raw);
        if (line.size() > 1 && line[0] == '[') {
            if (inSection) AddXpSection(section, kv);
            kv.clear();
            section = line.substr(1, line.find(']') - 1);
            inSection = true;
            continue;
        }
        size_t eq = line.find('=');
        if (!inSection || eq == std::string::npos) continue;
        kv.push_back({ trim(line.substr(0, eq)), trim(line.substr(eq + 1)) });
    }
    if (inSection) AddXpSection(section, kv);
    if (!classes_.count("taskbar") && !classes_.count("start::button")) {
        err = baseName(file) + ": the colour scheme has no taskbar parts";
        return false;
    }
    return true;
}

bool Style::OpenVista(std::string& err)
{
    const uint8_t *cm, *var;
    size_t cmN, varN;
    if (!FindRes(pe_, 0, "CMAP", "CMAP", 0, cm, cmN) || !FindRes(pe_, 0, "VARIANT", "NORMAL", 0, var, varN)) {
        err = baseName(file) + ": no CMAP / VARIANT resources (not a visual style)";
        return false;
    }
    std::vector<std::string> names;
    std::string curName;
    for (size_t i = 0; i + 1 < cmN; i += 2) {
        unsigned ch = cm[i] | (cm[i + 1] << 8);
        if (ch) { curName += (char)(ch < 128 ? ch : '?'); continue; }
        if (curName.empty()) continue;   // the list ends in padding
        names.push_back(Lower(curName));
        curName.clear();
    }
    for (size_t o = 0; o + 32 <= varN;) {
        int32_t h[8];
        memcpy(h, var + o, 32);
        size_t size = h[5] ? 0 : (size_t)std::max(h[7], 0);   // a short record carries its value in the header
        if (o + 32 + size > varN) break;
        const uint8_t* d = var + o + 32;
        int prop = h[0], type = h[1], cls = h[2];
        if (cls >= 0 && cls < (int)names.size()) {
            Value v;
            auto i32 = [&](size_t k) { int32_t x = 0; if (k * 4 + 4 <= size) memcpy(&x, d + k * 4, 4); return (int)x; };
            switch (type) {
            case 200: case 202: case 203: case 207: v.v = { h[5] ? h[5] : i32(0) }; break;   // enum, int, bool, size
            case 204: {                                                                // COLORREF
                int c = i32(0);
                v.v = { c & 0xff, (c >> 8) & 0xff, (c >> 16) & 0xff };
                break;
            }
            case 205: case 209: v.v = { i32(0), i32(1), i32(2), i32(3) }; break;       // margins, rect
            case 208: v.v = { i32(0), i32(1) }; break;                                 // position
            case 206: case 213: v.image = h[5]; break;                                 // file name -> IMAGE id
            case 201: v.s = Utf16ToAscii(d, size); break;
            default: break;
            }
            classes_[names[cls]][Key{ h[3], h[4], prop }] = std::move(v);
        }
        o += 32 + size;
        o = (o + 7) & ~(size_t)7;
    }
    auto has = [&](const char* c) { return classes_.count(c) > 0; };
    bool anyDark = std::any_of(names.begin(), names.end(), [](const std::string& s) {
        return s.compare(0, 8, "darkmode") == 0 || s.find("immersivestart") != std::string::npos; });
    gen = anyDark ? Gen::Ten : has("taskband2") ? Gen::Seven : Gen::Vista;
    if (!has("taskbar") && !has("menu")) { err = baseName(file) + ": the style has no taskbar or menu parts"; return false; }
    return true;
}

// ---- lookup ------------------------------------------------------------------------------

bool Style::HasClass(const char* cls) const { return classes_.count(Lower(cls)) > 0; }

const Value* Style::Find(const std::string& cls, int part, int state, int prop) const
{
    auto it = classes_.find(cls);
    if (it == classes_.end()) return nullptr;
    const Props& p = it->second;
    auto at = [&](int pt, int st) -> const Value* {
        auto f = p.find(Key{ pt, st, prop });
        return f == p.end() ? nullptr : &f->second;
    };
    if (const Value* v = at(part, state)) return v;
    if (state) if (const Value* v = at(part, 0)) return v;
    if (part) if (const Value* v = at(0, 0)) return v;
    return nullptr;
}

const Value* Style::Get(const char* clsIn, int part, int state, int prop) const
{
    std::string cls = Lower(clsIn);
    if (const Value* v = Find(cls, part, state, prop)) return v;
    size_t c = cls.find("::");
    if (c != std::string::npos) return Find(cls.substr(c + 2), part, state, prop);
    return nullptr;
}

int Style::Int(const char* cls, int part, int state, int prop, int def) const
{
    const Value* v = Get(cls, part, state, prop);
    return v && !v->v.empty() ? v->v[0] : def;
}

bool Style::Color(const char* cls, int part, int state, int prop, RGBA& out) const
{
    const Value* v = Get(cls, part, state, prop);
    if (!v || v->v.size() < 3) return false;
    out = RGBA{ (uint8_t)v->v[0], (uint8_t)v->v[1], (uint8_t)v->v[2], 255 };
    return true;
}

RGBA Style::ColorOr(const char* cls, int part, int state, int prop, RGBA def) const
{
    RGBA c;
    return Color(cls, part, state, prop, c) ? c : def;
}

bool Style::Margins(const char* cls, int part, int state, int prop, int m[4]) const
{
    const Value* v = Get(cls, part, state, prop);
    if (!v || v->v.size() < 4) { m[0] = m[1] = m[2] = m[3] = 0; return false; }
    for (int i = 0; i < 4; ++i) m[i] = std::max(0, v->v[i]);
    return true;
}

bool Style::FontOf(const char* cls, int part, int state, Font& out) const
{
    const Value* v = Get(cls, part, state, TMT_FONT);
    if (!v || v->s.empty()) return false;
    // "Franklin Gothic Medium, 14, italic"
    std::vector<std::string> bits;
    std::string cur;
    for (char ch : v->s + ",") {
        if (ch == ',') { bits.push_back(trim(cur)); cur.clear(); } else cur += ch;
    }
    if (bits.empty() || bits[0].empty()) return false;
    out = Font();
    out.family = bits[0];
    if (bits.size() > 1 && atoi(bits[1].c_str()) > 0) out.pt = atoi(bits[1].c_str());
    for (size_t i = 2; i < bits.size(); ++i) {
        std::string b = lower(bits[i]);
        if (b == "bold") out.bold = true;
        if (b == "italic") out.italic = true;
    }
    return true;
}

RGBA Style::Sys(const char* name, RGBA def) const
{
    auto it = sys_.find(Lower(name));
    return it == sys_.end() ? def : it->second;
}

// ---- images --------------------------------------------------------------------------------

const Image* Style::Resource(const Value& v, bool transparent, RGBA key) const
{
    std::string id = v.image ? "#" + std::to_string(v.image) : XpResourceName(v.s) + (transparent ? "/t" : "");
    auto it = images_.find(id);
    if (it != images_.end()) return it->second.ok() ? &it->second : nullptr;
    Image& im = images_[id];
    const uint8_t* p;
    size_t n;
    if (v.image) {
        if (FindRes(pe_, 0, "IMAGE", nullptr, v.image, p, n)) platDecodeImage(p, n, im);
    } else if (!v.s.empty()) {
        std::string rn = XpResourceName(v.s);
        if (FindRes(pe_, 2, nullptr, rn.c_str(), 0, p, n)) DecodeDib(p, n, transparent, key, im);
    }
    return im.ok() ? &im : nullptr;
}

const Image* Style::StateImage(const char* cls, int part, int state, int dpi) const
{
    // Vista and later keep several resolutions as IMAGEFILE1..7 (IMAGESELECTTYPE picks by DPI);
    // the plain IMAGEFILE is the 96 dpi one.
    const Value* v = nullptr;
    if (dpi >= 120) {
        int want = dpi >= 192 ? 4 : dpi >= 144 ? 3 : 2;
        for (int k = want; k >= 1 && !v; --k) v = Get(cls, part, state, TMT_IMAGEFILE1 + k - 1);
    }
    if (!v) v = Get(cls, part, state, TMT_IMAGEFILE);
    if (!v) v = Get(cls, part, state, TMT_IMAGEFILE1);
    if (!v || (!v->image && v->s.empty())) return nullptr;

    bool transparent = Int(cls, part, state, TMT_TRANSPARENT, 0) != 0;
    RGBA key = ColorOr(cls, part, state, TMT_TRANSPARENTCOLOR, RGBA{ 255, 0, 255, 255 });
    const Image* all = Resource(*v, transparent, key);
    if (!all) return nullptr;

    int count = std::max(1, Int(cls, part, state, TMT_IMAGECOUNT, 1));
    bool horiz = Int(cls, part, state, TMT_IMAGELAYOUT, 0) == 1;
    // An image given for this state alone is that state's picture.
    bool own = false;
    {
        std::string c = Lower(cls);
        auto it = classes_.find(c);
        if (it == classes_.end() && c.find("::") != std::string::npos) it = classes_.find(c.substr(c.find("::") + 2));
        if (it != classes_.end() && state) {
            for (int pr : { (int)TMT_IMAGEFILE, (int)TMT_IMAGEFILE1, TMT_IMAGEFILE1 + 1, TMT_IMAGEFILE1 + 2, TMT_IMAGEFILE1 + 3 })
                if (it->second.count(Key{ part, state, pr }) && &it->second.at(Key{ part, state, pr }) == v) own = true;
        }
    }
    int idx = own ? 0 : std::clamp(state - 1, 0, count - 1);
    int fw = horiz ? all->w / count : all->w, fh = horiz ? all->h : all->h / count;
    if (fw <= 0 || fh <= 0) return nullptr;
    if (count == 1) return all;

    std::string key2 = std::to_string((uintptr_t)all) + "/" + std::to_string(count) + (horiz ? "h" : "v") + std::to_string(idx);
    auto it = frames_.find(key2);
    if (it != frames_.end()) return &it->second;
    Image& f = frames_[key2];
    f.alloc(fw, fh);
    int sx = horiz ? idx * fw : 0, sy = horiz ? 0 : idx * fh;
    for (int y = 0; y < fh; ++y)
        memcpy(&f.px[(size_t)y * fw], &all->px[(size_t)(sy + y) * all->w + sx], (size_t)fw * 4);
    return &f;
}

void Style::ImageSize(const char* cls, int part, int state, int& w, int& h) const
{
    const Image* im = StateImage(cls, part, state);
    w = im ? im->w : 0;
    h = im ? im->h : 0;
}

bool Style::Draw(const Surface& s, IRect r, const char* cls, int part, int state, double scale, int alpha) const
{
    if (r.empty()) return false;
    int bg = Int(cls, part, state, TMT_BGTYPE, -1);
    const Image* im = bg == BT_NONE ? nullptr : StateImage(cls, part, state, (int)std::lround(96 * scale));
    if (bg == BT_BORDERFILL || (!im && bg != BT_NONE)) {
        RGBA fillc, border;
        bool hasFill = Color(cls, part, state, TMT_FILLCOLOR, fillc);
        bool hasBorder = Color(cls, part, state, TMT_BORDERCOLOR, border);
        if (bg != BT_BORDERFILL && !hasFill) return false;
        if (hasFill) { fillc.a = (uint8_t)alpha; ::fill(s, r, fillc); }
        int bs = Int(cls, part, state, TMT_BORDERSIZE, hasBorder ? 1 : 0);
        if (hasBorder && bs > 0) { border.a = (uint8_t)alpha; outlineRect(s, r, premul(border), std::max(1, (int)std::lround(bs * scale))); }
        return hasFill || hasBorder;
    }
    if (!im) return false;
    // Images picked for a higher DPI are drawn 1:1 at that DPI.
    double k = scale;
    if (scale > 1.2) {
        const Image* base = StateImage(cls, part, state, 96);
        if (base && base != im && base->w > 0) k = scale * base->w / im->w;
    }
    int st = Int(cls, part, state, TMT_SIZINGTYPE, ST_STRETCH);
    if (st == ST_TRUESIZE) {
        int w = (int)std::lround(im->w * k), h = (int)std::lround(im->h * k);
        int ha = Int(cls, part, state, TMT_HALIGN, 1), va = Int(cls, part, state, TMT_VALIGN, 1);
        int x = ha == 0 ? r.l : ha == 2 ? r.r - w : r.l + (r.w() - w) / 2;
        int y = va == 0 ? r.t : va == 2 ? r.b - h : r.t + (r.h() - h) / 2;
        if (w == im->w && h == im->h) blit(s, *im, x, y, alpha);
        else drawScaled(s, *im, IRect{ x, y, x + w, y + h }, alpha);
        return true;
    }
    int m[4];
    Margins(cls, part, state, TMT_SIZINGMARGINS, m);
    drawNine(s, *im, r, m[0], m[1], m[2], m[3], k, alpha);
    return true;
}

} // namespace Mss
