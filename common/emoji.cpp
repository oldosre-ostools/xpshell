#include "emoji.h"
#include "theme.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <sstream>

namespace {

struct EmojiDef {
    const char* e;
    const char* name;
    const char* keys;   // the name, tags and emoticon, lower case, space separated
    int group;
    const char* tones[5];
};

#include "emoji_data.inc"

const int kCount = (int)(sizeof(kEmoji) / sizeof(kEmoji[0]));

std::vector<std::string> Words(const std::string& s)
{
    std::vector<std::string> w;
    std::string cur;
    for (char c : s) {
        if (c == ' ' || c == '-' || c == '_' || c == ':' || c == ',') { if (!cur.empty()) w.push_back(cur); cur.clear(); }
        else cur += (char)tolower((unsigned char)c);
    }
    if (!cur.empty()) w.push_back(cur);
    return w;
}

} // namespace

namespace Emoji {

int Count() { return kCount; }
const char* Name(int i) { return i >= 0 && i < kCount ? kEmoji[i].name : ""; }
int Group(int i) { return i >= 0 && i < kCount ? kEmoji[i].group : 0; }
bool Toned(int i) { return i >= 0 && i < kCount && kEmoji[i].tones[0]; }

const char* Text(int i, int tone)
{
    if (i < 0 || i >= kCount) return "";
    if (tone >= 1 && tone <= 5 && kEmoji[i].tones[tone - 1]) return kEmoji[i].tones[tone - 1];
    return kEmoji[i].e;
}

const std::vector<Tab>& Tabs()
{
    static const std::vector<Tab> t = {
        { RECENT, "\xF0\x9F\x95\x92", "Most recently used" },   // clock
        { 0, "\xF0\x9F\x98\x80", "Smiley faces" },
        { 1, "\xF0\x9F\x91\x8B", "People" },
        { 3, "\xF0\x9F\x90\xB6", "Animals and nature" },
        { 4, "\xF0\x9F\x8D\x94", "Food and drink" },
        { 5, "\xE2\x9C\x88\xEF\xB8\x8F", "Travel and places" },
        { 6, "\xE2\x9A\xBD", "Activities" },
        { 7, "\xF0\x9F\x92\xA1", "Objects" },
        { 8, "\xE2\x9D\xA4\xEF\xB8\x8F", "Symbols" },
        { 9, "\xF0\x9F\x8F\x81", "Flags" },
    };
    return t;
}

std::vector<int> InGroup(int group)
{
    std::vector<int> v;
    if (group == RECENT) {
        std::stringstream ss(XpTheme::Setting("EmojiRecent"));
        std::string tok;
        while (std::getline(ss, tok, ',')) {
            int i = atoi(tok.c_str());
            if (!tok.empty() && i >= 0 && i < kCount) v.push_back(i);
        }
        return v;
    }
    for (int i = 0; i < kCount; ++i) if (kEmoji[i].group == group) v.push_back(i);
    return v;
}

std::vector<int> Search(const std::string& query)
{
    std::vector<int> v;
    auto q = Words(query);
    if (q.empty()) return v;
    std::vector<std::pair<int, int>> scored;   // (score, index): names that start with the query first
    for (int i = 0; i < kCount; ++i) {
        auto k = Words(kEmoji[i].keys);
        bool all = true;
        for (auto& w : q)
            if (std::none_of(k.begin(), k.end(), [&](const std::string& x) { return x.compare(0, w.size(), w) == 0; })) { all = false; break; }
        if (!all) continue;
        std::string name = kEmoji[i].name;
        int score = name.compare(0, q[0].size(), q[0]) == 0 ? 0 : name.find(q[0]) != std::string::npos ? 1 : 2;
        scored.push_back({ score, i });
    }
    std::stable_sort(scored.begin(), scored.end(), [](auto& a, auto& b) { return a.first < b.first; });
    for (auto& s : scored) v.push_back(s.second);
    return v;
}

void Used(int i)
{
    auto r = InGroup(RECENT);
    r.erase(std::remove(r.begin(), r.end(), i), r.end());
    r.insert(r.begin(), i);
    if (r.size() > 40) r.resize(40);
    std::string s;
    for (int x : r) s += (s.empty() ? "" : ",") + std::to_string(x);
    XpTheme::SetSetting("EmojiRecent", s);
}

int Tone() { return std::clamp(atoi(XpTheme::Setting("EmojiTone", "0").c_str()), 0, 5); }
void SetTone(int t) { XpTheme::SetSetting("EmojiTone", std::to_string(std::clamp(t, 0, 5))); }

std::vector<unsigned> CodePoints(const std::string& s)
{
    std::vector<unsigned> out;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i];
        unsigned cp;
        int n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c >> 5) == 6) { cp = c & 0x1F; n = 2; }
        else if ((c >> 4) == 14) { cp = c & 0x0F; n = 3; }
        else { cp = c & 0x07; n = 4; }
        for (int k = 1; k < n && i + k < s.size(); ++k) cp = (cp << 6) | (s[i + k] & 0x3F);
        out.push_back(cp);
        i += n;
    }
    return out;
}

} // namespace Emoji
