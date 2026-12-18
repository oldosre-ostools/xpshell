#include "openshell.h"
#include "msstyles.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

std::vector<std::string> platListDir(const std::string& dir);   // fxplat.cpp
std::vector<std::string> platSkinDirs();                         // fxplat.cpp

namespace Os {

namespace {

// ---- text ----------------------------------------------------------------------------------

std::string Decode(const std::vector<uint8_t>& b)
{
    size_t n = b.size(), i = 0;
    bool u16 = false;
    if (n >= 2 && b[0] == 0xFF && b[1] == 0xFE) { u16 = true; i = 2; }
    else if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) i = 3;
    else if (n >= 4 && b[1] == 0 && b[3] == 0) u16 = true;   // UTF-16 without a byte-order mark
    std::string s;
    if (u16) {
        for (; i + 1 < n; i += 2) {
            unsigned c = b[i] | (b[i + 1] << 8);
            if (c < 0x80) s += (char)c;
            else if (c < 0x800) { s += (char)(0xC0 | (c >> 6)); s += (char)(0x80 | (c & 63)); }
            else { s += (char)(0xE0 | (c >> 12)); s += (char)(0x80 | ((c >> 6) & 63)); s += (char)(0x80 | (c & 63)); }
        }
    } else {
        s.assign(b.begin() + i, b.end());
    }
    return s;
}

bool IEq(const std::string& a, const std::string& b) { return lower(a) == lower(b); }

// Splits on any of `seps`, trimming; empty tokens kept only when keepEmpty.
std::vector<std::string> Tokens(const std::string& s, const char* seps)
{
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (strchr(seps, c)) { if (!trim(cur).empty()) out.push_back(trim(cur)); cur.clear(); }
        else cur += c;
    }
    if (!trim(cur).empty()) out.push_back(trim(cur));
    return out;
}

// ---- Open-Shell's settings parser ----------------------------------------------------------

struct Parser {
    std::vector<std::string> lines;

    void Add(const std::string& text)
    {
        for (const std::string& raw : splitLines(text)) {
            std::string l = trim(raw);
            if (l.empty() || l[0] == ';') continue;
            lines.push_back(l);
        }
    }

    // The last line "name = value" wins, as in CSettingsParser::FindSettingInt.
    const std::string* FindRaw(const std::string& name) const
    {
        for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
            const std::string& l = *it;
            if (l.size() <= name.size() || !IEq(l.substr(0, name.size()), name)) continue;
            size_t p = name.size();
            while (p < l.size() && (l[p] == ' ' || l[p] == '\t')) ++p;
            if (p >= l.size() || l[p] != '=') continue;
            static thread_local std::string v;
            v = trim(l.substr(p + 1));
            return &v;
        }
        return nullptr;
    }

    bool Find(const std::string& name, std::string& out) const
    {
        static const char* aliases[] = {
            "Main2_selection", "Main_selection2", "Main2_selection_slices_X", "Main_selection_slices_X2",
            "Main2_selection_slices_Y", "Main_selection_slices_Y2", "Main2_separator", "Main_separator2",
            "Main2_separator_slices_X", "Main_separator_slices_X2", "Main2_font", "Main_font2",
            "Main2_glow_size", "Main_glow_size2", "Main2_text_color", "Main_text_color2", "Main2_arrow", "Main_arrow2",
            "Main2_arrow_color", "Main_arrow_color2", "Main2_arrow_padding", "Main_arrow_padding2",
            "Main2_padding", "Main_padding2", "Main2_icon_padding", "Main_icon_padding2",
            "Main2_text_padding", "Main_text_padding2", "Main2_opacity", "Main_opacity2",
            "Main_separatorV_slices_Y", "Main_separator_slices_Y", nullptr };
        const std::string* v = FindRaw(name);
        if (!v) {
            for (int i = 0; aliases[i]; i += 2)
                if (name == aliases[i]) { v = FindRaw(aliases[i + 1]); break; }
        }
        if (!v || v->empty()) return false;
        out = *v;
        return true;
    }

    // [CONDITION] sections: keep the lines whose condition holds (CSkinParser::FilterConditions).
    void Filter(const std::vector<std::string>& values)
    {
        std::vector<std::string> in;
        in.swap(lines);
        bool on = true;
        for (const std::string& l : in) {
            if (l[0] == '[') {
                size_t e = l.find(']');
                on = e != std::string::npos && Eval(l.substr(1, e - 1), values) == 1;
                continue;
            }
            if (on) lines.push_back(l);
        }
    }

    // AND / OR (equal precedence, left to right), NOT, parentheses (EvalCondition).
    static int Eval(const std::string& c, const std::vector<std::string>& values)
    {
        enum { AND, OR, NOT, PAR };
        std::vector<int> ops;
        std::vector<bool> vals;
        auto apply = [&](int op) {
            if (op == NOT) { if (vals.empty()) return false; vals.back() = !vals.back(); return true; }
            if (vals.size() < 2) return false;
            bool b = vals.back();
            vals.pop_back();
            vals.back() = op == AND ? (vals.back() && b) : (vals.back() || b);
            return true;
        };
        size_t i = 0;
        while (i < c.size()) {
            char ch = c[i];
            if (ch == ' ' || ch == '\t') { ++i; continue; }
            if (ch == '(') { ops.push_back(PAR); ++i; continue; }
            if (ch == ')') {
                bool found = false;
                while (!ops.empty()) {
                    int op = ops.back();
                    ops.pop_back();
                    if (op == PAR) { found = true; break; }
                    if (!apply(op)) return -1;
                }
                if (!found) return -1;
                ++i;
                continue;
            }
            size_t e = i;
            while (e < c.size() && c[e] != ' ' && c[e] != '\t' && c[e] != '(' && c[e] != ')') ++e;
            std::string tok = c.substr(i, e - i);
            i = e;
            if (IEq(tok, "and") || IEq(tok, "or")) {
                while (!ops.empty() && ops.back() != PAR) { int op = ops.back(); ops.pop_back(); if (!apply(op)) return -1; }
                ops.push_back(IEq(tok, "and") ? AND : OR);
            } else if (IEq(tok, "not")) {
                ops.push_back(NOT);
            } else {
                bool v = IEq(tok, "true");
                for (auto& x : values) if (IEq(tok, x)) v = true;
                vals.push_back(v);
                while (!ops.empty() && ops.back() == NOT) { ops.pop_back(); apply(NOT); }
            }
        }
        while (!ops.empty()) {
            int op = ops.back();
            ops.pop_back();
            if (op == PAR || !apply(op)) return -1;
        }
        return vals.size() == 1 ? (vals[0] ? 1 : 0) : -1;
    }
};

// ---- skin sources: an Open-Shell .skin file, or a source folder ------------------------------

struct Source {
    virtual ~Source() {}
    virtual bool Text(int id, std::string& out) = 0;
    virtual bool Bmp(int id, std::vector<uint8_t>& out) = 0;   // a DIB (no file header)
    virtual std::string TextName(int id) { return std::to_string(id); }
};

struct PeSource : Source {
    PeResources pe;
    bool Res(const char* type, int typeId, int id, std::vector<uint8_t>& out)
    {
        uint32_t a, b, c;
        if (!pe.entry(pe.rsrcOff, type, type ? 0 : typeId, a) || !(a & 0x80000000u)) return false;
        if (!pe.entry(pe.rsrcOff + (a & 0x7fffffff), nullptr, id, b) || !(b & 0x80000000u)) return false;
        if (!pe.entry(pe.rsrcOff + (b & 0x7fffffff), nullptr, -1, c) || (c & 0x80000000u)) return false;
        size_t de = pe.rsrcOff + c, off;
        uint32_t rva = pe.u32(de), size = pe.u32(de + 4);
        if (!pe.rvaToOff(rva, off) || off + size > pe.data.size()) return false;
        out.assign((const uint8_t*)pe.data.data() + off, (const uint8_t*)pe.data.data() + off + size);
        return true;
    }
    bool Text(int id, std::string& out) override
    {
        std::vector<uint8_t> b;
        if (!Res("SKIN", 0, id, b)) return false;
        out = Decode(b);
        return true;
    }
    bool Bmp(int id, std::vector<uint8_t>& out) override { return Res(nullptr, 2, id, out); }
};

struct DirSource : Source {
    std::string dir;
    std::map<int, std::string> texts, bmps;
    bool Open(const std::string& d)
    {
        dir = d;
        for (const std::string& n : platListDir(d)) {
            if (n.size() < 4 || lower(n.substr(n.size() - 3)) != ".rc") continue;
            std::string rc;
            if (!platReadFile(d + "/" + n, rc)) continue;
            rc = Decode(std::vector<uint8_t>(rc.begin(), rc.end()));
            for (const std::string& raw : splitLines(rc)) {
                auto t = Tokens(raw, " \t");
                if (t.size() < 3 || !isdigit((unsigned char)t[0][0])) continue;
                std::string f = t[2];
                if (f.size() > 1 && f.front() == '"') f = f.substr(1, f.size() - 2);
                int id = atoi(t[0].c_str());
                if (IEq(t[1], "SKIN")) texts[id] = f;
                else if (IEq(t[1], "BITMAP")) bmps[id] = f;
            }
        }
        if (texts.empty() && platIsFile(d + "/SkinDescription.txt")) texts[1] = "SkinDescription.txt";
        return !texts.empty();
    }
    bool Text(int id, std::string& out) override
    {
        auto it = texts.find(id);
        if (it == texts.end() || !platReadFile(dir + "/" + it->second, out)) return false;
        out = Decode(std::vector<uint8_t>(out.begin(), out.end()));
        return true;
    }
    bool Bmp(int id, std::vector<uint8_t>& out) override
    {
        auto it = bmps.find(id);
        std::string data;
        if (it == bmps.end() || !platReadFile(dir + "/" + it->second, data) || data.size() < 14) return false;
        out.assign(data.begin() + 14, data.end());   // past BITMAPFILEHEADER
        return true;
    }
    std::string TextName(int id) override
    {
        auto it = texts.find(id);
        return it == texts.end() ? std::to_string(id) : it->second;
    }
};

std::unique_ptr<Source> OpenSource(const std::string& path, std::string& err)
{
    if (platIsDir(path)) {
        auto d = std::make_unique<DirSource>();
        if (d->Open(path)) return d;
        err = path + ": no SkinDescription.txt";
        return nullptr;
    }
    auto p = std::make_unique<PeSource>();
    if (p->pe.open(path)) return p;
    err = path + ": not a readable skin";
    return nullptr;
}

// ---- values ----------------------------------------------------------------------------------

std::vector<int> Nums(const std::string& s, int count, double k = 1.0, bool scale = false)
{
    std::vector<int> v;
    int pct = 100;
    for (auto& t : Tokens(s, ", \t")) {
        if (t.back() == '%') { pct = std::clamp(atoi(t.c_str()), 0, 100); continue; }
        if ((int)v.size() >= count) continue;
        if (t[0] == '#') v.push_back((int)strtoul(t.c_str() + 1, nullptr, 16));
        else v.push_back(atoi(t.c_str()));
    }
    if (scale)
        for (int& x : v) x = (int)std::lround(x * (1.0 + (k - 1.0) * pct / 100.0));
    return v;
}

bool Color(const Parser& p, const std::string& name, RGBA* out, int count)
{
    std::string s;
    if (!p.Find(name, s)) return false;
    auto t = Tokens(s, ", \t");
    if (t.empty()) return false;
    for (int i = 0; i < count && i < (int)t.size(); ++i) {
        if (t[i][0] != '#') continue;
        uint32_t c = (uint32_t)strtoul(t[i].c_str() + 1, nullptr, 16);
        out[i] = RGBA{ (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c, 255 };
    }
    return t[0][0] == '#';
}

bool LoadFont(const Parser& p, const std::string& name, Font& f)
{
    std::string s;
    if (!p.Find(name, s) || IEq(s, "none")) return false;
    auto t = Tokens(s, ",");
    if (t.empty()) return false;
    Font out;
    out.family = t[0];
    if (out.family.size() > 1 && out.family.front() == '"') out.family = out.family.substr(1, out.family.size() - 2);
    if (t.size() > 1) {
        std::string w = lower(t[1]);
        out.bold = w == "bold" || w == "bold_italic";
        out.italic = w == "italic" || w == "bold_italic";
    }
    if (t.size() > 2) out.pt = std::fabs(atof(t[2].c_str()));
    f = out;
    return true;
}

void Pad(const Parser& p, const std::string& name, int* out, int n, double k)
{
    std::string s;
    if (!p.Find(name, s)) return;
    auto v = Nums(s, n, k, true);
    for (int i = 0; i < n && i < (int)v.size(); ++i) out[i] = v[i];
}

// "Main_bitmap=1" or "=#RRGGBB"; slices follow as _slices_X / _slices_Y.
void Background(const Parser& p, const std::string& name, Paintable& out, int* sx, int nx, int* sy, int ny)
{
    std::string s;
    out = Paintable();
    if (!p.Find(name, s)) return;
    if (s[0] == '#') {
        uint32_t c = (uint32_t)strtoul(s.c_str() + 1, nullptr, 16);
        out.isColor = true;
        out.color = RGBA{ (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c, 255 };
        return;
    }
    out.bitmap = atoi(s.c_str());
    if (out.bitmap <= 0) { out.bitmap = 0; return; }
    std::string t;
    if (sx && p.Find(name + "_slices_X", t)) { auto v = Nums(t, nx); for (int i = 0; i < (int)v.size(); ++i) sx[i] = v[i]; }
    if (sy && p.Find(name + "_slices_Y", t)) { auto v = Nums(t, ny); for (int i = 0; i < (int)v.size(); ++i) sy[i] = v[i]; }
}

Opacity ParseOpacity(const std::string& s)
{
    std::string l = lower(s);
    return l == "region" ? REGION : l == "alpha" ? ALPHA : l == "glass" ? GLASS : l == "fullalpha" ? FULLALPHA
         : l == "fullglass" ? FULLGLASS : SOLID;
}

void LoadItem(const Parser& p, const std::string& n, ItemSkin& it, const ItemSkin* def, double k)
{
    if (def) it = *def;
    else {
        it = ItemSkin();
        it.text[0] = RGBA{ 0, 0, 0, 255 };
        it.text[1] = RGBA{ 255, 255, 255, 255 };
        it.text[2] = RGBA{ 128, 128, 128, 255 };
        it.text[3] = RGBA{ 255, 255, 255, 255 };
        it.selection.isColor = true;
        it.selection.color = RGBA{ 49, 106, 197, 255 };
        for (int& x : it.textPad) x = (int)std::lround(x * k);
        for (int& x : it.iconPad) x = (int)std::lround(x * k);
    }
    LoadFont(p, n + "_font", it.font);
    std::string s;
    if (p.Find(n + "_glow_size", s)) it.glow = atoi(s.c_str());
    bool hadText = Color(p, n + "_text_color", it.text, 4);
    Pad(p, n + "_text_padding", it.textPad, 4, k);
    Pad(p, n + "_icon_padding", it.iconPad, 4, k);
    if (!Color(p, n + "_arrow_color", it.arrowColor, 2) && (hadText || !def)) {
        it.arrowColor[0] = it.text[0];
        it.arrowColor[1] = it.text[1];
    }
    if (p.Find(n + "_selection", s)) {
        int sx[6] = {}, sy[3] = {};
        Background(p, n + "_selection", it.selection, sx, 6, sy, 3);
        memcpy(it.selX, sx, sizeof sx);
        memcpy(it.selY, sy, sizeof sy);
    }
    if (p.Find(n + "_arrow", s)) {
        if (s == "0") it.arrow = Paintable();
        else Background(p, n + "_arrow", it.arrow, nullptr, 0, nullptr, 0);
    }
    if (p.Find(n + "_arrow_padding", s)) {
        auto v = Nums(s, 2, k, true);
        for (int i = 0; i < 2 && i < (int)v.size(); ++i) it.arrowPad[i] = v[i];
    }
}

} // namespace

// ---- loading -------------------------------------------------------------------------------

const Image* Skin::Bitmap(int id) const
{
    auto it = bitmaps.find(id);
    return it == bitmaps.end() || !it->second.ok() ? nullptr : &it->second;
}

std::vector<Entry> Available()
{
    std::vector<Entry> out;
    for (const std::string& root : platSkinDirs()) {
        for (const std::string& n : platListDir(root)) {
            std::string path = root + "/" + n, name;
            std::string l = lower(n);
            if (platIsDir(path) && (platIsFile(path + "/SkinDescription.txt"))) name = n;
            else if (l.size() > 5 && l.substr(l.size() - 5) == ".skin" && platIsFile(path)) name = n.substr(0, n.size() - 5);
            else continue;
            bool dup = std::any_of(out.begin(), out.end(), [&](const Entry& e) { return IEq(e.name, name); });
            if (dup) continue;
            Entry e{ name, path, {} };
            std::string err;
            if (auto src = OpenSource(path, err)) {
                std::string text;
                if (src->Text(1, text)) {
                    Parser p;
                    p.Add(text);
                    for (int i = 1;; ++i) {
                        std::string v;
                        if (!p.Find("Variation" + std::to_string(i), v)) break;
                        auto t = Tokens(v, ",");
                        int id = t.empty() ? 0 : atoi(t[0].c_str());
                        std::string label = t.size() > 1 ? t[1] : "";
                        if (label.empty() || label[0] == '#') {
                            // Open-Shell keeps these labels in its string table; use the text file's name
                            std::string f = src->TextName(id);
                            if (f.compare(0, 15, "SkinDescription") == 0) f = f.substr(15);
                            if (f.size() >= 4 && lower(f.substr(f.size() - 4)) == ".txt") f = f.substr(0, f.size() - 4);
                            label = f.empty() || isdigit((unsigned char)f[0]) ? (i == 1 ? "Default" : "Variation " + std::to_string(i)) : f;
                        }
                        e.variations.push_back(label);
                    }
                }
            }
            out.push_back(e);
        }
    }
    std::sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) { return lower(a.name) < lower(b.name); });
    return out;
}

bool Load(const std::string& path, bool twoColumns, const std::string& variation, const std::string& optionsStr,
          Skin& out, std::string& err)
{
    double k = 1.0;   // numbers are kept at 96 dpi; the painters scale
    auto src = OpenSource(path, err);
    if (!src) return false;
    std::string text;
    if (!src->Text(1, text)) { err = path + ": no skin description"; return false; }
    Parser p;
    p.Add(text);

    // variation: its text is appended after a [TRUE] line so its settings win
    if (!variation.empty()) {
        for (int i = 1;; ++i) {
            std::string v;
            if (!p.Find("Variation" + std::to_string(i), v)) break;
            auto t = Tokens(v, ",");
            int id = t.empty() ? 0 : atoi(t[0].c_str());
            std::string f = src->TextName(id);
            std::string label = t.size() > 1 ? t[1] : "";
            bool match = IEq(label, variation) || lower(f).find(lower(variation)) != std::string::npos ||
                         (IEq(variation, "Default") && i == 1) || IEq(variation, "Variation " + std::to_string(i));
            if (!match) continue;
            std::string vt;
            if (id > 1 && src->Text(id, vt)) { p.lines.push_back("[TRUE]"); p.Add(vt); }
            break;
        }
    }

    // options: their defaults, the user's choices, and their conditions
    std::string listName = twoColumns ? "Classic2_options" : "Classic1_options", list;
    bool restricted = p.Find(listName, list);
    auto listed = Tokens(list, ", \t");
    std::map<std::string, std::string> user;
    for (auto& kv : Tokens(optionsStr, ",;")) {
        size_t eq = kv.find('=');
        if (eq != std::string::npos) user[lower(trim(kv.substr(0, eq)))] = trim(kv.substr(eq + 1));
    }
    std::vector<std::string> values;
    if (twoColumns) values.push_back("TWO_COLUMNS");
    struct Opt { std::string name, cond, dis; bool value; };
    std::vector<Opt> opts;
    for (const std::string& l : p.lines) {
        if (l.compare(0, 7, "OPTION ") != 0) continue;   // boolean options only
        size_t eq = l.find('=');
        if (eq == std::string::npos) continue;
        Opt o;
        o.name = trim(l.substr(7, eq - 7));
        auto t = Tokens(l.substr(eq + 1), ",");
        o.value = t.size() > 1 && atoi(t[1].c_str()) != 0;
        o.cond = t.size() > 2 ? t[2] : "";
        o.dis = t.size() > 3 ? t[3] : "";
        if (restricted && std::none_of(listed.begin(), listed.end(), [&](const std::string& x) { return IEq(x, o.name); })) continue;
        if (IEq(o.name, "TWO_COLUMNS")) continue;
        auto u = user.find(lower(o.name));
        if (u != user.end()) o.value = u->second == "1";
        opts.push_back(o);
    }
    for (auto& o : opts) if (o.value) values.push_back(o.name);
    for (auto& o : opts) {
        if (o.cond.empty()) continue;
        if (Parser::Eval(o.cond, values) != 1) {
            bool v = o.dis == "1";
            if (v != o.value) {
                o.value = v;
                values.erase(std::remove_if(values.begin(), values.end(), [&](const std::string& x) { return IEq(x, o.name); }), values.end());
                if (v) values.push_back(o.name);
            }
        }
    }
    p.Filter(values);

    Skin s;
    s.path = path;
    s.twoColumns = twoColumns;
    std::string v;

    // main menu
    Color(p, "Main_background", &s.mainBg, 1);
    LoadFont(p, "Caption_font", s.captionFont);
    Color(p, "Caption_text_color", &s.captionColor, 1);
    Color(p, "Caption_glow_color", &s.captionGlow, 1);
    if (p.Find("Caption_glow_size", v)) s.captionGlowSize = atoi(v.c_str());
    Pad(p, "Caption_padding", s.captionPad, 4, k);
    Background(p, "Main_bitmap", s.mainBitmap, s.mainX + (twoColumns ? 3 : 0), 6, s.mainY, 6);
    if (p.Find("Main_opacity", v) && s.mainBitmap.bitmap) s.mainOpacity = ParseOpacity(v);
    if (p.Find("Main_thin_frame", v)) s.mainThinFrame = atoi(v.c_str()) != 0;
    if (p.Find("Main_large_icons", v) && atoi(v.c_str())) s.mainIcon = 2;
    s.main2Icon = s.mainIcon;
    if (twoColumns && p.Find("Main_no_icons2", v) && atoi(v.c_str())) s.main2Icon = 0;
    Pad(p, "Main_padding", s.mainPad, 4, k);
    for (int i = 0; i < 4; ++i) s.main2Pad[i] = -1;
    Pad(p, "Main2_padding", s.main2Pad, 4, k);
    if (s.main2Pad[0] < 0) memcpy(s.main2Pad, s.mainPad, sizeof s.mainPad);
    if (twoColumns) {
        Background(p, "Main_separatorV", s.separatorV, nullptr, 0, s.separatorVY, 3);
    }
    LoadItem(p, "Main", s.items[MAIN], nullptr, k);
    LoadItem(p, "Main_separator", s.items[MAIN_SEP], &s.items[MAIN], k);
    Background(p, "Main_separator", s.items[MAIN_SEP].separator, s.items[MAIN_SEP].sepX, 3, nullptr, 0);
    LoadItem(p, "Main2", s.items[MAIN2], &s.items[MAIN], k);
    LoadItem(p, "Main2_separator", s.items[MAIN2_SEP], &s.items[MAIN2], k);
    Background(p, "Main2_separator", s.items[MAIN2_SEP].separator, s.items[MAIN2_SEP].sepX, 3, nullptr, 0);
    if (!s.items[MAIN2_SEP].separator.any()) {
        s.items[MAIN2_SEP].separator = s.items[MAIN_SEP].separator;
        memcpy(s.items[MAIN2_SEP].sepX, s.items[MAIN_SEP].sepX, sizeof s.items[MAIN_SEP].sepX);
    }

    // user picture and name
    if (p.Find("User_image_size", v)) s.userImageSize = atoi(v.c_str());
    Background(p, "User_bitmap", s.userBitmap, nullptr, 0, nullptr, 0);
    if (p.Find("User_frame_position", v)) {
        auto t = Tokens(v, ", \t");
        if (t.size() > 0) s.userFrameX = IEq(t[0], "center") ? 10000 : IEq(t[0], "center1") ? 10001 : IEq(t[0], "center2") ? 10002 : atoi(t[0].c_str());
        if (t.size() > 1) s.userFrameY = atoi(t[1].c_str());
    }
    if (p.Find("User_image_offset", v)) { auto n = Nums(v, 2); for (size_t i = 0; i < n.size(); ++i) s.userImageOffset[i] = n[i]; }
    if (p.Find("User_name_position", v)) { auto n = Nums(v, 4); for (size_t i = 0; i < n.size(); ++i) s.userNamePos[i] = n[i]; }
    if (p.Find("User_name_align", v)) {
        std::string a = lower(v);
        s.userNameAlign = a.compare(0, 6, "center") == 0 ? 1 : a.compare(0, 5, "right") == 0 ? 2 : 0;
    }
    LoadFont(p, "User_font", s.userFont);
    Color(p, "User_text_color", &s.userColor, 1);
    if (Color(p, "User_glow_color", &s.userGlow, 1) && p.Find("User_glow_size", v)) s.userGlowSize = atoi(v.c_str());

    // sub-menus
    s.subBg = RGBA{ 255, 255, 255, 255 };
    Color(p, "Submenu_background", &s.subBg, 1);
    Background(p, "Submenu_bitmap", s.subBitmap, s.subX + 3, 6, s.subY, 3);
    if (p.Find("Submenu_opacity", v) && s.subBitmap.bitmap) s.subOpacity = ParseOpacity(v);
    if (p.Find("Submenu_thin_frame", v)) s.subThinFrame = atoi(v.c_str()) != 0;
    Pad(p, "Submenu_padding", s.subPad, 4, k);
    if (p.Find("Submenu_offset", v)) s.subOffset = atoi(v.c_str());
    LoadItem(p, "Submenu", s.items[SUB], nullptr, k);
    LoadItem(p, "Submenu_separator", s.items[SUB_SEP], &s.items[SUB], k);
    Background(p, "Submenu_separator", s.items[SUB_SEP].separator, s.items[SUB_SEP].sepX, 3, nullptr, 0);

    // bitmaps: decode, apply <name>_mask with <name>_tint1..3 (the glass colour by default)
    RGBA glass;
    if (!platAccentColor(glass)) glass = RGBA{ 64, 110, 170, 255 };
    auto loadBmp = [&](int id, const std::string& name, RGBA background) {
        if (id <= 0 || s.bitmaps.count(id)) return;
        std::vector<uint8_t> dib;
        Image& im = s.bitmaps[id];
        if (!src->Bmp(id, dib) || !Mss::DecodeDib(dib.data(), dib.size(), false, RGBA{}, im)) return;
        std::string mv;
        if (!p.Find(name + "_mask", mv) || mv[0] == '#') return;
        std::vector<uint8_t> mdib;
        Image mask;
        if (!src->Bmp(atoi(mv.c_str()), mdib) || !Mss::DecodeDib(mdib.data(), mdib.size(), false, RGBA{}, mask)) return;
        if (mask.w != im.w || mask.h != im.h) return;
        RGBA t2 = background, t3{ 0, 0, 0, 0 }, t1 = glass;
        Color(p, name + "_tint1", &t1, 1);
        Color(p, name + "_tint2", &t2, 1);
        if (Color(p, name + "_tint3", &t3, 1)) t3.a = 255;
        for (size_t i = 0; i < im.px.size(); ++i) {
            uint32_t px = im.px[i], m = mask.px[i];
            int a = px >> 24;
            if (!a) continue;
            int r = ((px >> 16) & 255) * 255 / a, g = ((px >> 8) & 255) * 255 / a, b = (px & 255) * 255 / a;
            int a1 = (m >> 16) & 255, a2 = (m >> 8) & 255, a3 = m & 255;   // mask: red, green, blue
            int w1 = a1 * 255, w2 = a2 * t2.a, w3 = a3 * t3.a, w4 = std::max(0, 255 * 255 - w1 - w2 - w3);
            auto mixc = [&](int c1, int c2, int c3, int c) { return std::min(255, (c1 * w1 + c2 * w2 + c3 * w3 + c * w4) / (255 * 255)); };
            r = mixc(glass.r, t2.r, t3.r, r);
            g = mixc(glass.g, t2.g, t3.g, g);
            b = mixc(glass.b, t2.b, t3.b, b);
            (void)t1;
            im.px[i] = (uint32_t)a << 24 | (uint32_t)(r * a / 255) << 16 | (uint32_t)(g * a / 255) << 8 | (uint32_t)(b * a / 255);
        }
    };
    loadBmp(s.mainBitmap.bitmap, "Main_bitmap", s.mainBg);
    loadBmp(s.subBitmap.bitmap, "Submenu_bitmap", s.subBg);
    loadBmp(s.userBitmap.bitmap, "User_bitmap", s.mainBg);
    loadBmp(s.separatorV.bitmap, "Main_separatorV", s.mainBg);
    const char* names[KIND_COUNT] = { "Main", "Main_separator", "Main2", "Main2_separator", "Submenu", "Submenu_separator" };
    for (int i = 0; i < KIND_COUNT; ++i) {
        ItemSkin& it = s.items[i];
        RGBA bg = i >= SUB ? s.subBg : s.mainBg;
        loadBmp(it.selection.bitmap, std::string(names[i]) + "_selection", bg);
        loadBmp(it.arrow.bitmap, std::string(names[i]) + "_arrow", bg);
        loadBmp(it.separator.bitmap, names[i], bg);
        if (const Image* a = s.Bitmap(it.arrow.bitmap)) { it.arrowW = a->w; it.arrowH = a->h / 2; }
        if (const Image* sp = s.Bitmap(it.separator.bitmap)) it.sepH = sp->h;
    }
    std::string nm = baseName(path);
    if (nm.size() > 5 && lower(nm.substr(nm.size() - 5)) == ".skin") nm = nm.substr(0, nm.size() - 5);
    s.name = nm;
    out = std::move(s);
    return true;
}

// ---- the desktop theme as a skin ------------------------------------------------------------

void ThemeSkin(bool twoColumns, const std::string& options, std::shared_ptr<Painter> painter, double k, Skin& out)
{
    auto opt = [&](const std::string& name, bool def) {
        size_t p = ("," + options).find("," + name + "=");
        return p == std::string::npos ? def : options.compare(p + name.size() + 1, 1, "1") == 0;
    };
    Skin s;
    s.name = "Theme";
    s.twoColumns = twoColumns;
    s.painter = painter;
    int in = (int)std::lround(painter->Inset() / k);
    bool caption = opt("CAPTION", true);
    s.mainX[1] = caption ? 1 : 0;
    s.mainIcon = opt("SMALL_ICONS", false) ? 1 : 2;   // Windows' classic menu: large icons on the main menu
    s.main2Icon = twoColumns ? 1 : s.mainIcon;
    int pad[4] = { caption ? 0 : in, in, in, in };
    memcpy(s.mainPad, pad, sizeof pad);
    int pad2[4] = { 0, in, in, in };
    memcpy(s.main2Pad, pad2, sizeof pad2);
    int sp[4] = { in, in, in, in };
    memcpy(s.subPad, sp, sizeof sp);
    s.subOffset = -in;   // sub-menus overlap the frame, as Windows' do
    for (int i = 0; i < KIND_COUNT; ++i) {
        ItemSkin& it = s.items[i];
        int tp[4] = { 2, 2, 12, 2 };
        if (i == MAIN && s.mainIcon == 2) { tp[1] = 4; tp[3] = 4; }
        memcpy(it.textPad, tp, sizeof tp);
        int ip[4] = { 3, 2, 3, 2 };
        if ((i == MAIN && s.mainIcon == 2)) { ip[0] = 6; ip[2] = 8; ip[1] = 3; ip[3] = 3; }
        memcpy(it.iconPad, ip, sizeof ip);
        it.arrowW = 4;
        it.arrowH = 7;
        it.arrowPad[0] = 6;
        it.arrowPad[1] = 8;
        it.sepH = 8;
    }
    out = std::move(s);
}

std::string MatchSkin(const XpTheme::Theme& t, std::string& variation)
{
    variation.clear();
    std::string skin = "Theme";
    if (t.Luna()) {
        skin = "Windows XP Luna";
    } else if (t.retro) {
        std::string n = t.retro->name, f = t.retro->family;
        if (n == "Windows XP Blue") skin = "Windows XP Luna";
        else if (n == "Windows XP Olive Green") skin = "Windows XP Luna", variation = "Olive";
        else if (n == "Windows XP Silver") skin = "Windows XP Luna", variation = "Silver";
        else if (n == "Windows Vista Basic") skin = "Windows Basic";
        else if (f == "vista") skin = "Windows Aero";
        else if (f == "longhorn") skin = "Smoked Glass";
    } else if (t.mss) {
        std::string file = lower(baseName(t.mss->file));
        if (t.mss->gen == Mss::Gen::XP) {
            if (file == "luna.msstyles") {
                std::string sc = lower(t.mss->scheme);
                skin = "Windows XP Luna";
                if (sc == "homestead") variation = "Olive";
                else if (sc == "metallic") variation = "Silver";
            }
        } else if (t.mss->gen == Mss::Gen::Ten) {
            skin = "Windows 8";
        } else {
            skin = "Windows Aero";
        }
    }
    if (skin != "Theme") {
        auto all = Available();
        if (std::none_of(all.begin(), all.end(), [&](const Entry& e) { return e.name == skin; })) { skin = "Theme"; variation.clear(); }
    }
    return skin;
}

void Chosen(const XpTheme::Theme& t, std::string& name, std::string& variation, bool& automatic)
{
    name = XpTheme::Setting("StartMenuSkin", "auto");
    variation = XpTheme::Setting("StartMenuSkinVariation");
    automatic = name == "auto";
    if (automatic) name = MatchSkin(t, variation);
}

// ---- layout ----------------------------------------------------------------------------------

namespace {

int K(int v, double k) { return (int)std::lround(v * k); }

int IconPx(int size, double k) { return size == 0 ? 0 : K(size == 2 ? 32 : 16, k); }

int RowW(const ItemSkin& it, const ItemSpec& sp, int icon, double k)
{
    int w = K(it.textPad[0] + it.textPad[2], k) + sp.textW;
    if (icon) w += K(it.iconPad[0] + it.iconPad[2], k) + icon;
    if (sp.submenu) w += K(it.arrowPad[0] + it.arrowPad[1], k) + K(it.arrowW, k);
    return w;
}

int RowH(const ItemSkin& it, const ItemSpec& sp, int icon, double k)
{
    if (sp.separator) return K(it.sepH, k);
    int t = sp.textH + K(it.textPad[1] + it.textPad[3], k);
    int i = icon ? icon + K(it.iconPad[1] + it.iconPad[3], k) : 0;
    return std::max(t, i);
}

// Copies the region (x, y, w, h) of im.
Image Crop(const Image& im, int x, int y, int w, int h)
{
    Image c;
    w = std::min(w, im.w - x);
    h = std::min(h, im.h - y);
    if (w <= 0 || h <= 0) return c;
    c.alloc(w, h);
    for (int r = 0; r < h; ++r) memcpy(&c.px[(size_t)r * w], &im.px[(size_t)(y + r) * im.w + x], (size_t)w * 4);
    return c;
}

// Draws the part of `im` starting at sx, sliced l / middle / r horizontally and t / middle / b
// vertically, stretched over dst.
void Sliced(const Surface& s, const Image& im, int sx, int sy, const int x3[3], const int y3[3], IRect dst, double k)
{
    int w = x3[0] + x3[1] + x3[2], h = y3[0] + y3[1] + y3[2];
    if (w <= 0 || h <= 0) { w = im.w - sx; h = im.h - sy; }
    Image part = Crop(im, sx, sy, w, h);
    if (!part.ok()) return;
    drawNine(s, part, dst, x3[0], x3[2], y3[0], y3[2], k);
}

} // namespace

MainLayout LayoutMain(const Skin& sk, const std::vector<ItemSpec>& items, int captionTextW, int captionTextH, double k)
{
    MainLayout L;
    bool caption = sk.mainX[1] > 0 && captionTextW > 0;
    int strip = 0, along = 0;
    if (caption && sk.painter) {
        // the theme's title bar, inside the menu frame
        int in = sk.painter->Inset();
        strip = in + sk.painter->CaptionWidth();
        along = captionTextW + K(24, k) + 2 * in;
    } else if (caption) {
        strip = captionTextH + K(sk.captionPad[0] + sk.captionPad[2], k);   // OpenShell: left/right across the strip
        along = captionTextW + K(sk.captionPad[1] + sk.captionPad[3], k);
        strip = std::max(strip, K(sk.mainX[0] + sk.mainX[2], k));
    }
    L.captionW = strip;
    int w[2] = { 0, 0 }, h[2] = { 0, 0 };
    for (const ItemSpec& it : items) {
        int c = sk.twoColumns ? it.column : 0;
        Kind kind = it.separator ? (c ? MAIN2_SEP : MAIN_SEP) : (c ? MAIN2 : MAIN);
        int icon = IconPx(c ? sk.main2Icon : sk.mainIcon, k);
        if (!it.separator) w[c] = std::max(w[c], RowW(sk.items[kind], it, it.icon ? icon : icon, k));
        h[c] += RowH(sk.items[kind], it, icon, k);
    }
    const int* p0 = sk.mainPad;
    const int* p1 = sk.main2Pad;
    int tw1 = strip + w[0] + K(p0[0] + p0[2], k);
    int total = K(sk.mainX[0] + sk.mainX[2], k);
    tw1 = std::max(tw1, K(sk.mainX[3] + sk.mainX[5], k));
    int tw2 = sk.twoColumns ? w[1] + K(p1[0] + p1[2], k) : 0;
    L.w = tw1 + tw2;
    L.h = std::max(h[0] + K(p0[1] + p0[3], k), sk.twoColumns ? h[1] + K(p1[1] + p1[3], k) : 0);
    L.h = std::max(L.h, K(sk.mainY[0] + sk.mainY[2], k));
    L.h = std::max(L.h, along);
    (void)total;
    L.content[0] = IRect{ strip + K(p0[0], k), K(p0[1], k), tw1 - K(p0[2], k), K(p0[1], k) + h[0] };
    if (sk.twoColumns)
        L.content[1] = IRect{ tw1 + K(p1[0], k), K(p1[1], k), L.w - K(p1[2], k), K(p1[1], k) + h[1] };
    int y[2] = { L.content[0].t, L.content[1].t };
    for (const ItemSpec& it : items) {
        int c = sk.twoColumns ? it.column : 0;
        Kind kind = it.separator ? (c ? MAIN2_SEP : MAIN_SEP) : (c ? MAIN2 : MAIN);
        int rh = RowH(sk.items[kind], it, IconPx(c ? sk.main2Icon : sk.mainIcon, k), k);
        L.items.push_back(IRect{ L.content[c].l, y[c], L.content[c].r, y[c] + rh });
        y[c] += rh;
    }
    if (caption && sk.painter) {
        int in = sk.painter->Inset();
        L.captionText = IRect{ in, in, strip, L.h - in };
    } else if (caption) {
        L.captionText = IRect{ K(sk.captionPad[0], k), K(sk.captionPad[1], k), strip - K(sk.captionPad[2], k),
                               L.h - K(sk.captionPad[3], k) };
    }
    // user picture frame and name (positions are relative to the menu; negative: from the far edge)
    if (sk.userImageSize > 0) {
        const Image* fr = sk.Bitmap(sk.userBitmap.bitmap);
        int fw = fr ? K(fr->w, k) : K(sk.userImageSize + 8, k), fh = fr ? K(fr->h, k) : fw;
        int x = sk.userFrameX;
        int fx = x >= 10000 ? (x == 10002 && sk.twoColumns ? tw1 + (tw2 - fw) / 2 : x == 10001 ? (tw1 - fw) / 2 : (L.w - fw) / 2)
                            : x < 0 ? L.w + K(x, k) - fw : K(x, k);
        int fy = sk.userFrameY < 0 ? L.h + K(sk.userFrameY, k) - fh : K(sk.userFrameY, k);
        L.userFrame = IRect{ fx, fy, fx + fw, fy + fh };
        int is = K(sk.userImageSize, k);
        int ix = fr ? fx + K(sk.userImageOffset[0], k) : fx + (fw - is) / 2;
        int iy = fr ? fy + K(sk.userImageOffset[1], k) : fy + (fh - is) / 2;
        L.userImage = IRect{ ix, iy, ix + is, iy + is };
    }
    const int* n = sk.userNamePos;
    if (n[0] || n[1] || n[2] || n[3]) {
        auto X = [&](int v) { return v < 0 ? L.w + K(v, k) : K(v, k); };
        auto Y = [&](int v) { return v < 0 ? L.h + K(v, k) : K(v, k); };
        L.userName = IRect{ X(n[0]), Y(n[1]), X(n[2]), Y(n[3]) };
    }
    return L;
}

void LayoutSub(const Skin& sk, const std::vector<ItemSpec>& items, double k, int& w, int& h, std::vector<IRect>& rects)
{
    int icon = IconPx(1, k), mw = 0, th = 0;
    for (const ItemSpec& it : items) {
        Kind kind = it.separator ? SUB_SEP : SUB;
        if (!it.separator) mw = std::max(mw, RowW(sk.items[kind], it, icon, k));
        th += RowH(sk.items[kind], it, icon, k);
    }
    const int* p = sk.subPad;
    w = mw + K(p[0] + p[2], k);
    h = th + K(p[1] + p[3], k);
    w = std::max(w, K(sk.subX[3] + sk.subX[5], k));
    h = std::max(h, K(sk.subY[0] + sk.subY[2], k));
    rects.clear();
    int y = K(p[1], k);
    for (const ItemSpec& it : items) {
        int rh = RowH(sk.items[it.separator ? SUB_SEP : SUB], it, icon, k);
        rects.push_back(IRect{ K(p[0], k), y, w - K(p[2], k), y + rh });
        y += rh;
    }
}

// ---- painting ---------------------------------------------------------------------------------

void PaintMainBackground(const Surface& s, const Skin& sk, const MainLayout& L, double k, const std::string& caption)
{
    IRect all{ 0, 0, L.w, L.h };
    if (sk.painter) {
        sk.painter->Background(s, all);
        if (!L.captionText.empty()) sk.painter->Caption(s, L.captionText, caption);
        if (sk.twoColumns) {
            // a faint line between the columns, in the theme's disabled-text colour
            int x = L.content[0].r + (L.content[1].l - L.content[0].r) / 2;
            RGBA c = sk.painter->Text(false, true);
            c.a = 120;
            ::fill(s, IRect{ x, std::min(L.content[0].t, L.content[1].t) + K(2, k), x + std::max(1, K(1, k)),
                             std::max(L.content[0].b, L.content[1].b) - K(2, k) }, premul(c));
        }
        return;
    }
    const Image* im = sk.Bitmap(sk.mainBitmap.bitmap);
    if (sk.mainOpacity == SOLID || !im) ::fill(s, all, sk.mainBitmap.isColor ? sk.mainBitmap.color : sk.mainBg);
    if (im) {
        const int* X = sk.mainX;
        int tw1 = sk.twoColumns ? L.content[1].l - (L.content[1].l - L.content[0].r) / 2 : L.w;
        if (sk.twoColumns) tw1 = L.content[0].r + K(sk.mainPad[2], k);
        int sx = 0;
        if (L.captionW > 0) Sliced(s, *im, 0, 0, X, sk.mainY, IRect{ 0, 0, L.captionW, L.h }, k);
        sx += X[0] + X[1] + X[2];
        Sliced(s, *im, sx, 0, X + 3, sk.mainY, IRect{ L.captionW, 0, tw1, L.h }, k);
        sx += X[3] + X[4] + X[5];
        if (sk.twoColumns && X[6] + X[7] + X[8] > 0) Sliced(s, *im, sx, 0, X + 6, sk.mainY, IRect{ tw1, 0, L.w, L.h }, k);
    }
    if (sk.twoColumns) {
        if (const Image* sv = sk.Bitmap(sk.separatorV.bitmap)) {
            int x = L.content[0].r + K(sk.mainPad[2], k) - sv->w / 2;
            int y3[3] = { sk.separatorVY[0], sk.separatorVY[1], sk.separatorVY[2] }, x3[3] = { 0, sv->w, 0 };
            Sliced(s, *sv, 0, 0, x3, y3, IRect{ x, L.content[0].t, x + K(sv->w, k), std::max(L.content[0].b, L.content[1].b) }, k);
        }
    }
    if (sk.mainOpacity == SOLID) {
        // Windows' own frame around a solid menu: thin, or the classic raised edge
        if (sk.mainThinFrame) outlineRect(s, all, premul(RGBA{ 128, 128, 128, 255 }));
        else {
            outlineRect(s, all, premul(RGBA{ 64, 64, 64, 255 }));
            outlineRect(s, IRect{ 1, 1, L.w - 1, L.h - 1 }, premul(RGBA{ 255, 255, 255, 255 }));
        }
    }
}

void PaintSubBackground(const Surface& s, const Skin& sk, IRect r, double k)
{
    if (sk.painter) { sk.painter->Background(s, r); return; }
    const Image* im = sk.Bitmap(sk.subBitmap.bitmap);
    if (sk.subOpacity == SOLID || !im) ::fill(s, r, sk.subBitmap.isColor ? sk.subBitmap.color : sk.subBg);
    if (im) Sliced(s, *im, 0, 0, sk.subX + 3, sk.subY, r, k);
    if (sk.subOpacity == SOLID) {
        if (sk.subThinFrame) outlineRect(s, r, premul(RGBA{ 128, 128, 128, 255 }));
        else {
            outlineRect(s, r, premul(RGBA{ 64, 64, 64, 255 }));
            outlineRect(s, IRect{ r.l + 1, r.t + 1, r.r - 1, r.b - 1 }, premul(RGBA{ 255, 255, 255, 255 }));
        }
    }
}

int IconSize(const Skin& sk, Kind kind, double k)
{
    if (kind == MAIN || kind == MAIN_SEP) return IconPx(sk.mainIcon, k);
    if (kind == MAIN2 || kind == MAIN2_SEP) return IconPx(sk.main2Icon, k);
    return IconPx(1, k);
}

void ItemParts(const Skin& sk, Kind kind, IRect r, bool hasIcon, double k, IRect& icon, IRect& text)
{
    const ItemSkin& it = sk.items[kind];
    int is = IconSize(sk, kind, k);
    int x = r.l;
    icon = IRect{};
    if (is) {
        x += K(it.iconPad[0], k);
        int iy = r.t + (r.h() - is) / 2;
        if (hasIcon) icon = IRect{ x, iy, x + is, iy + is };
        x += is + K(it.iconPad[2], k);
    }
    text = IRect{ x + K(it.textPad[0], k), r.t + K(it.textPad[1], k), r.r - K(it.textPad[2], k), r.b - K(it.textPad[3], k) };
}

RGBA TextColor(const Skin& sk, Kind kind, bool selected, bool disabled)
{
    if (sk.painter) return sk.painter->Text(selected && !disabled, disabled);
    return sk.items[kind].text[(disabled ? 2 : 0) + (selected ? 1 : 0)];
}

int ItemHeight(const Skin& sk, Kind kind, int textH, double k)
{
    ItemSpec sp;
    sp.textH = textH;
    sp.separator = kind == MAIN_SEP || kind == MAIN2_SEP || kind == SUB_SEP;
    return RowH(sk.items[kind], sp, IconSize(sk, kind, k), k);
}

int MenuInset(const Skin& sk, bool main, double k) { return K(main ? sk.mainPad[1] : sk.subPad[1], k); }

void PaintItem(const Surface& s, const Skin& sk, Kind kind, IRect r, bool selected, bool disabled, bool submenu, double k)
{
    const ItemSkin& it = sk.items[kind];
    if (selected && sk.painter) {
        sk.painter->Selection(s, r, disabled);
    } else if (selected) {
        if (const Image* sel = sk.Bitmap(it.selection.bitmap)) {
            int x3[3] = { it.selX[0], it.selX[1], it.selX[2] }, y3[3] = { it.selY[0], it.selY[1], it.selY[2] };
            Sliced(s, *sel, 0, 0, x3, y3, r, k);
        } else if (it.selection.isColor) {
            ::fill(s, r, it.selection.color);
        }
    }
    if (!submenu) return;
    int aw = K(it.arrowW, k), ah = K(it.arrowH, k);
    int ax = r.r - K(it.arrowPad[1], k) - aw, ay = r.t + (r.h() - ah) / 2;
    if (const Image* a = sk.Bitmap(it.arrow.bitmap)) {
        Image part = Crop(*a, 0, selected ? it.arrowH : 0, it.arrowW, it.arrowH);
        if (part.ok()) drawScaled(s, part, IRect{ ax, ay, ax + aw, ay + ah });
        return;
    }
    // the classic solid triangle
    RGBA c = it.arrowColor[selected ? 1 : 0];
    if (disabled) c = it.text[selected ? 3 : 2];
    if (sk.painter) c = sk.painter->Text(selected && !disabled, disabled);
    int n = std::max(3, K(4, k));
    int cy = r.t + r.h() / 2;
    for (int i = 0; i < n; ++i) ::fill(s, IRect{ ax + i, cy - (n - 1 - i), ax + i + 1, cy + (n - 1 - i) + 1 }, c);
}

void PaintSeparator(const Surface& s, const Skin& sk, Kind kind, IRect r, double k)
{
    if (sk.painter) { sk.painter->Separator(s, r); return; }
    const ItemSkin& it = sk.items[kind];
    if (const Image* sp = sk.Bitmap(it.separator.bitmap)) {
        int y3[3] = { 0, sp->h, 0 };
        int h = K(sp->h, k);
        IRect d{ r.l, r.t + (r.h() - h) / 2, r.r, r.t + (r.h() - h) / 2 + h };
        Sliced(s, *sp, 0, 0, it.sepX, y3, d, k);
        return;
    }
    int y = r.t + r.h() / 2;
    ::fill(s, IRect{ r.l + K(2, k), y - 1, r.r - K(2, k), y }, RGBA{ 128, 128, 128, 255 });
    ::fill(s, IRect{ r.l + K(2, k), y, r.r - K(2, k), y + 1 }, RGBA{ 255, 255, 255, 255 });
}

void PaintUserFrame(const Surface& s, const Skin& sk, const MainLayout& L, double k)
{
    (void)k;
    if (L.userFrame.empty()) return;
    if (const Image* fr = sk.Bitmap(sk.userBitmap.bitmap)) drawScaled(s, *fr, L.userFrame);
}

bool Flatten(Image& im, const Skin& sk, bool main)
{
    Opacity op = main ? sk.mainOpacity : sk.subOpacity;
    RGBA bg = main ? sk.mainBg : sk.subBg, frost = bg;
    if (op == GLASS || op == FULLGLASS) {
        RGBA g;
        if (!platAccentColor(g)) g = RGBA{ 64, 110, 170, 255 };
        frost = RGBA{ (uint8_t)(g.r + (255 - g.r) * 6 / 10), (uint8_t)(g.g + (255 - g.g) * 6 / 10),
                      (uint8_t)(g.b + (255 - g.b) * 6 / 10), 255 };
        if (op == FULLGLASS) frost = RGBA{ (uint8_t)(frost.r * 85 / 100), (uint8_t)(frost.g * 85 / 100), (uint8_t)(frost.b * 85 / 100), 255 };
    }
    bool holes = false;
    for (uint32_t& p : im.px) {
        uint32_t a = p >> 24;
        if (a == 255) continue;
        if (a < 24) { p = 0; holes = true; continue; }
        uint32_t ia = 255 - a;
        uint32_t r = ((p >> 16) & 255) + frost.r * ia / 255, g = ((p >> 8) & 255) + frost.g * ia / 255, b = (p & 255) + frost.b * ia / 255;
        p = 0xff000000u | std::min(255u, r) << 16 | std::min(255u, g) << 8 | std::min(255u, b);
    }
    return holes;
}

} // namespace Os
