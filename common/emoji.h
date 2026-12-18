// The emoji picker's data and logic, shared by both builds (Win+. or Win+;).
#pragma once
#include <string>
#include <vector>

namespace Emoji {

enum { RECENT = -1, GROUPS = 9 };   // groups 0..9 except 2 (skin-tone components)

int Count();
const char* Text(int i, int tone);    // tone 0: none (yellow), 1..5 light..dark where the emoji has them
const char* Name(int i);
int Group(int i);
bool Toned(int i);                    // has skin-tone variants

// The tabs, in order: Recent, then the Unicode groups. Each has a symbol and a title.
struct Tab { int group; const char* symbol; const char* title; };
const std::vector<Tab>& Tabs();

std::vector<int> InGroup(int group);   // RECENT: the recently used ones, newest first
std::vector<int> Search(const std::string& query);   // every word must start a word of the name or keywords

void Used(int i);                      // put at the front of Recent (kept in settings.ini)
int Tone();                            // EmojiTone= in settings.ini
void SetTone(int t);

// UTF-8 to code points, and code points to UTF-16 (for typing them into other programs)
std::vector<unsigned> CodePoints(const std::string& s);

} // namespace Emoji
