// Notification area. The taskbar window is registered as "Shell_TrayWnd", so
// Shell_NotifyIcon() in every program sends its icons here as WM_COPYDATA.
//
// Two wire formats arrive:
//  * Windows: dwData == 1, a TRAYNOTIFYDATAW (signature 0x34753423, message,
//    NOTIFYICONDATAW with 32-bit handles). The HICON is a shared USER handle.
//  * Wine: dwData == NIM_xxx, Wine's private "struct notify_data" with the icon
//    bitmap bits appended. Wine changed the layout in late 2024 (icon info moved
//    to the front, balloon icon added), so both layouts are accepted, told apart
//    by checking which one's size arithmetic matches cbData.
#include "skin.h"
#include <cstddef>

namespace {

#ifndef NIN_SELECT
#define NIN_SELECT (WM_USER + 0)
#endif
#ifndef NIN_BALLOONSHOW
#define NIN_BALLOONSHOW (WM_USER + 2)
#define NIN_BALLOONHIDE (WM_USER + 3)
#define NIN_BALLOONTIMEOUT (WM_USER + 4)
#define NIN_BALLOONUSERCLICK (WM_USER + 5)
#endif
#ifndef NIN_POPUPOPEN
#define NIN_POPUPOPEN (WM_USER + 6)
#define NIN_POPUPCLOSE (WM_USER + 7)
#endif
#ifndef NIF_SHOWTIP
#define NIF_SHOWTIP 0x80
#endif
#ifndef NIF_GUID
#define NIF_GUID 0x20
#endif

// ---- wire formats -----------------------------------------------------------

struct NID32 {                       // NOTIFYICONDATAW as explorer receives it
    DWORD cbSize;
    DWORD hWnd;
    UINT  uID;
    UINT  uFlags;
    UINT  uCallbackMessage;
    DWORD hIcon;
    WCHAR szTip[128];
    DWORD dwState;
    DWORD dwStateMask;
    WCHAR szInfo[256];
    UINT  uTimeoutOrVersion;
    WCHAR szInfoTitle[64];
    DWORD dwInfoFlags;
    GUID  guidItem;
    DWORD hBalloonIcon;
};
struct TrayData {
    DWORD signature;                 // 0x34753423
    DWORD message;                   // NIM_xxx
    NID32 nid;
};

struct WineIconInfo { UINT width, height, planes, bpp; };

struct WineDataOld {                 // Wine up to 2024
    LONG  hWnd;
    UINT  uID;
    UINT  uFlags;
    UINT  uCallbackMessage;
    WCHAR szTip[128];
    DWORD dwState;
    DWORD dwStateMask;
    WCHAR szInfo[256];
    UINT  uTimeoutOrVersion;
    WCHAR szInfoTitle[64];
    DWORD dwInfoFlags;
    GUID  guidItem;
    WineIconInfo icon;
    /* mask bits, colour bits */
};

struct WineDataNew {                 // Wine after the balloon-icon change
    LONG  hWnd;
    UINT  uID;
    UINT  uFlags;
    UINT  uCallbackMessage;
    WineIconInfo icon;
    WCHAR szTip[128];
    DWORD dwState;
    DWORD dwStateMask;
    WCHAR szInfo[256];
    UINT  uTimeoutOrVersion;
    WCHAR szInfoTitle[64];
    DWORD dwInfoFlags;
    GUID  guidItem;
    WineIconInfo balloon;
    /* icon mask+colour bits, then balloon mask+colour bits */
};

// The layouts must match the senders byte for byte.
static_assert(sizeof(NID32) == 956, "NOTIFYICONDATAW as sent to explorer is 956 bytes");
static_assert(sizeof(WineDataOld) == 960, "Wine notify_data (2024 and earlier)");
static_assert(sizeof(WineDataNew) == 976, "Wine notify_data (with balloon icon info)");
static_assert(offsetof(WineDataNew, szTip) == 32 && offsetof(WineDataOld, szTip) == 16, "Wine field order");

// Common, format-independent request.
struct Request {
    DWORD message = 0;
    HWND  hwnd = nullptr;
    UINT  uid = 0, flags = 0, callback = 0;
    HICON icon = nullptr;            // owned by the request until adopted
    std::wstring tip, info, infoTitle;
    DWORD state = 0, stateMask = 0, infoFlags = 0;
    UINT  timeoutOrVersion = 0;
    GUID  guid{};
};

// ---- icons ------------------------------------------------------------------

struct Icon {
    HWND  hwnd = nullptr;
    UINT  uid = 0;
    GUID  guid{};
    bool  hasGuid = false;
    UINT  callback = 0;
    HICON icon = nullptr;            // our own copy
    std::wstring tip;
    bool  hidden = false;
    bool  showTip = true;
    UINT  version = 0;
    RECT  rc{};
    std::wstring exe;                // owning program, for the user's show/hide preference
    bool  userHidden = false;        // the user chose to hide it (Windows' own preference store)
};

std::vector<Icon> g_icons;
HWND g_tb = nullptr, g_tips = nullptr, g_balloon = nullptr;
bool g_active = false;
int  g_hover = -1;
int  g_toolCount = 0;
RECT g_chevron{};                    // "show hidden icons" button, empty when not needed
UINT g_taskbarCreated = 0;

// Balloon currently shown
HWND g_bHwnd = nullptr;
UINT g_bUid = 0;
constexpr UINT_PTR TIMER_BALLOON = 0x7B01;

int Side() { return S(16); }
int Gap()  { return S(6); }

size_t Bits(const WineIconInfo& i, bool mask)
{
    // Same formulas Wine's explorer uses on the receiving side.
    uint64_t w = i.width, h = i.height;
    if (mask) return (size_t)((w * h + 15) / 16 * 2);
    return (size_t)(((uint64_t)i.planes * w * h * i.bpp + 15) / 16 * 2);
}

bool SaneIcon(const WineIconInfo& i)
{
    return (i.width == 0 && i.height == 0) ||
           (i.width <= 256 && i.height <= 256 && i.planes == 1 && (i.bpp == 1 || i.bpp == 4 || i.bpp == 8 ||
                                                                  i.bpp == 16 || i.bpp == 24 || i.bpp == 32));
}

HICON IconFromBits(const WineIconInfo& i, const BYTE* bits)
{
    if (!i.width || !i.height) return nullptr;
    return CreateIcon(nullptr, (int)i.width, (int)i.height, (BYTE)i.planes, (BYTE)i.bpp, bits, bits + Bits(i, true));
}

template <class T>
void CopyCommon(Request& r, const T& d)
{
    r.hwnd = (HWND)(LONG_PTR)d.hWnd;
    r.uid = d.uID;
    r.flags = d.uFlags;
    r.callback = d.uCallbackMessage;
    r.tip.assign(d.szTip, wcsnlen(d.szTip, 128));
    r.state = d.dwState;
    r.stateMask = d.dwStateMask;
    r.info.assign(d.szInfo, wcsnlen(d.szInfo, 256));
    r.timeoutOrVersion = d.uTimeoutOrVersion;
    r.infoTitle.assign(d.szInfoTitle, wcsnlen(d.szInfoTitle, 64));
    r.infoFlags = d.dwInfoFlags;
    r.guid = d.guidItem;
}

bool ParseWine(const COPYDATASTRUCT* cds, Request& r)
{
    const BYTE* p = (const BYTE*)cds->lpData;
    size_t n = cds->cbData;
    r.message = (DWORD)cds->dwData;

    if (n >= sizeof(WineDataNew)) {
        auto d = (const WineDataNew*)p;
        if (SaneIcon(d->icon) && SaneIcon(d->balloon)) {
            size_t a = Bits(d->icon, true) + Bits(d->icon, false);
            size_t b = Bits(d->balloon, true) + Bits(d->balloon, false);
            if (!d->icon.width) a = 0;
            if (!d->balloon.width) b = 0;
            if (n == sizeof(WineDataNew) + a + b) {
                CopyCommon(r, *d);
                if (a) r.icon = IconFromBits(d->icon, p + sizeof(WineDataNew));
                return true;
            }
        }
    }
    if (n >= sizeof(WineDataOld)) {
        auto d = (const WineDataOld*)p;
        if (SaneIcon(d->icon)) {
            size_t a = d->icon.width ? Bits(d->icon, true) + Bits(d->icon, false) : 0;
            if (n == sizeof(WineDataOld) + a) {
                CopyCommon(r, *d);
                if (a) r.icon = IconFromBits(d->icon, p + sizeof(WineDataOld));
                return true;
            }
        }
    }
    return false;
}

bool ParseWindows(const COPYDATASTRUCT* cds, Request& r)
{
    if (cds->dwData != 1 || cds->cbData < offsetof(TrayData, nid) + offsetof(NID32, szTip)) return false;
    auto d = (const TrayData*)cds->lpData;
    if (d->signature != 0x34753423) return false;
    const NID32& nid = d->nid;
    r.message = d->message;
    r.hwnd = (HWND)(ULONG_PTR)nid.hWnd;
    r.uid = nid.uID;
    r.flags = nid.uFlags;
    r.callback = nid.uCallbackMessage;
    if ((nid.uFlags & NIF_ICON) && nid.hIcon) r.icon = CopyIcon((HICON)(ULONG_PTR)nid.hIcon);
    // NOTIFYICONDATA v1 (Windows 95 era) has a 64-character tip and nothing after it.
    bool v1 = nid.cbSize <= 168;
    r.tip.assign(nid.szTip, wcsnlen(nid.szTip, v1 ? 64 : 128));
    size_t avail = cds->cbData - offsetof(TrayData, nid);
    if (!v1 && avail >= sizeof(NID32) - sizeof(DWORD)) {
        r.state = nid.dwState;
        r.stateMask = nid.dwStateMask;
        r.info.assign(nid.szInfo, wcsnlen(nid.szInfo, 256));
        r.timeoutOrVersion = nid.uTimeoutOrVersion;
        r.infoTitle.assign(nid.szInfoTitle, wcsnlen(nid.szInfoTitle, 64));
        r.infoFlags = nid.dwInfoFlags;
        r.guid = nid.guidItem;
    }
    return true;
}

int Find(const Request& r)
{
    bool byGuid = (r.flags & NIF_GUID) && r.guid != GUID{};
    for (size_t i = 0; i < g_icons.size(); ++i) {
        const Icon& ic = g_icons[i];
        if (byGuid ? (ic.hasGuid && ic.guid == r.guid) : (ic.hwnd == r.hwnd && ic.uid == r.uid)) return (int)i;
    }
    return -1;
}

DWORD WindowPid(HWND h)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    return pid;
}

// Sends a callback the way explorer does for the icon's protocol version.
void Notify(const Icon& ic, UINT msg, POINT screen)
{
    if (!ic.callback || !IsWindow(ic.hwnd)) return;
    if (ic.version >= 4)
        SendNotifyMessageW(ic.hwnd, ic.callback, MAKEWPARAM(screen.x, screen.y), MAKELPARAM(msg, ic.uid));
    else
        SendNotifyMessageW(ic.hwnd, ic.callback, ic.uid, msg);
}

void HideBalloon(bool notify, UINT why)
{
    if (!g_bHwnd) return;
    KillTimer(g_tb, TIMER_BALLOON);
    TOOLINFOW ti{ sizeof(ti) };
    ti.hwnd = g_tb;
    ti.uId = 1;
    SendMessageW(g_balloon, TTM_TRACKACTIVATE, FALSE, (LPARAM)&ti);
    if (notify) {
        for (auto& ic : g_icons)
            if (ic.hwnd == g_bHwnd && ic.uid == g_bUid) { Notify(ic, why, POINT{}); break; }
    }
    g_bHwnd = nullptr;
}

void ShowBalloon(Icon& ic, const Request& r)
{
    HideBalloon(true, NIN_BALLOONHIDE);
    if (r.info.empty() || ic.hidden) return;   // empty szInfo means "remove the balloon"
    TOOLINFOW ti{ sizeof(ti) };
    ti.hwnd = g_tb;
    ti.uId = 1;
    ti.lpszText = (LPWSTR)r.info.c_str();
    SendMessageW(g_balloon, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti);
    UINT kind = r.infoFlags & 0x0F;            // NIIF_NONE/INFO/WARNING/ERROR/USER
    WPARAM titleIcon = kind <= 3 ? kind : (WPARAM)(ic.icon ? (WPARAM)ic.icon : 1);
    SendMessageW(g_balloon, TTM_SETTITLEW, titleIcon, (LPARAM)r.infoTitle.c_str());
    RECT rc = (ic.rc.right > ic.rc.left) ? ic.rc : g_chevron;
    MapWindowPoints(g_tb, nullptr, (POINT*)&rc, 2);
    SendMessageW(g_balloon, TTM_TRACKPOSITION, 0, MAKELPARAM((rc.left + rc.right) / 2, rc.top + S(2)));
    SendMessageW(g_balloon, TTM_TRACKACTIVATE, TRUE, (LPARAM)&ti);
    g_bHwnd = ic.hwnd;
    g_bUid = ic.uid;
    // Since Vista the requested timeout is ignored; balloons stay about 10 seconds.
    SetTimer(g_tb, TIMER_BALLOON, 10000, nullptr);
    Notify(ic, NIN_BALLOONSHOW, POINT{});
}

void Apply(Icon& ic, Request& r)
{
    if (r.flags & NIF_MESSAGE) ic.callback = r.callback;
    if ((r.flags & NIF_ICON) && r.icon) {
        if (ic.icon) DestroyIcon(ic.icon);
        ic.icon = r.icon;
        r.icon = nullptr;
    }
    if (r.flags & NIF_TIP) ic.tip = r.tip;
    if (r.flags & NIF_STATE) {
        if (r.stateMask & NIS_HIDDEN) ic.hidden = (r.state & NIS_HIDDEN) != 0;
    }
    if ((r.flags & NIF_GUID) && r.guid != GUID{}) { ic.guid = r.guid; ic.hasGuid = true; }
    ic.showTip = ic.version < 4 || (r.flags & NIF_SHOWTIP);
}

LRESULT CALLBACK BalloonSubclass(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR)
{
    if (msg == WM_LBUTTONDOWN) {
        HideBalloon(true, NIN_BALLOONUSERCLICK);
        return 0;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

void RebuildTools()
{
    for (int i = 0; i < g_toolCount; ++i) {
        TOOLINFOW ti{ sizeof(ti) };
        ti.hwnd = g_tb;
        ti.uId = 100 + i;
        SendMessageW(g_tips, TTM_DELTOOLW, 0, (LPARAM)&ti);
    }
    g_toolCount = 0;
    for (size_t i = 0; i < g_icons.size(); ++i) {
        if (g_icons[i].rc.right <= g_icons[i].rc.left) continue;
        TOOLINFOW ti{ sizeof(ti) };
        ti.uFlags = TTF_SUBCLASS;
        ti.hwnd = g_tb;
        ti.uId = 100 + i;
        ti.rect = g_icons[i].rc;
        ti.lpszText = LPSTR_TEXTCALLBACKW;
        SendMessageW(g_tips, TTM_ADDTOOLW, 0, (LPARAM)&ti);
        g_toolCount = (int)i + 1;
    }
}


// ---- the user's show/hide preferences ---------------------------------------
//
// xpshell keeps no settings of its own for this; it reads and writes the places
// Windows keeps them:
//  * EnableAutoTray (Explorer key): XP's "Hide inactive icons" / Windows 10's
//    "Always show all icons" switch. When it is off, nothing is hidden. Windows
//    treats a missing value as on; Wine's tray never hides, so there missing means off.
//  * Windows 11: HKCU\Control Panel\NotifyIconSettings\<n> with ExecutablePath and
//    IsPromoted (1 = shown on the taskbar).
//  * Windows 10: TrayNotify\IconStreams, a 20-byte header and 1640-byte records whose
//    first 528 bytes are the ROT13 executable path, followed by the preference
//    (0 only notifications, 1 hide icon and notifications, 2 show icon and notifications).
// Icons with no stored preference are shown, as XP showed new icons.

bool g_expanded = false;
constexpr UINT_PTR TIMER_COLLAPSE = 0x7B02;
int  g_prefPoll = 0;

const wchar_t* kExplorerKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer";
const wchar_t* kNotify11Key = L"Control Panel\\NotifyIconSettings";
const wchar_t* kTrayNotifyKey = L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\TrayNotify";

bool Shown(const Icon& ic) { return !ic.hidden && (!ic.userHidden || g_expanded); }

bool AutoTray()
{
    DWORD v = 0, size = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, kExplorerKey, L"EnableAutoTray", RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS)
        return v != 0;
    return !g_cfg.underWine;
}

void SetAutoTray(bool on)
{
    DWORD v = on ? 1 : 0;
    RegSetKeyValueW(HKEY_CURRENT_USER, kExplorerKey, L"EnableAutoTray", REG_DWORD, &v, sizeof(v));
}

std::wstring ProcessPath(HWND h)
{
    DWORD pid = WindowPid(h);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return L"";
    wchar_t buf[MAX_PATH * 2];
    DWORD n = MAX_PATH * 2;
    std::wstring r = QueryFullProcessImageNameW(p, 0, buf, &n) ? std::wstring(buf, n) : L"";
    CloseHandle(p);
    return r;
}

// Windows 11 writes paths under known folders as "{FOLDERID}\rest".
std::wstring ResolveKnownFolder(const std::wstring& path)
{
    if (path.size() < 39 || path[0] != L'{' || path[37] != L'}') return path;
    GUID id;
    if (FAILED(CLSIDFromString(path.substr(0, 38).c_str(), &id))) return path;
    PWSTR folder = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &folder))) return path;
    std::wstring r = std::wstring(folder) + path.substr(38);
    CoTaskMemFree(folder);
    return r;
}

bool SamePath(const std::wstring& a, const std::wstring& b)
{
    return !a.empty() && CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), TRUE) == CSTR_EQUAL;
}

// -1 no entry, 0 hidden, 1 shown
int Win11Pref(const std::wstring& exe, UINT uid, std::wstring* subkeyOut)
{
    HKEY root;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kNotify11Key, 0, KEY_READ, &root) != ERROR_SUCCESS) return -1;
    int result = -1;
    wchar_t name[256];
    for (DWORD i = 0; result < 0; ++i) {
        DWORD nlen = 256;
        if (RegEnumKeyExW(root, i, name, &nlen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        wchar_t path[1024];
        DWORD size = sizeof(path);
        if (RegGetValueW(root, name, L"ExecutablePath", RRF_RT_REG_SZ, nullptr, path, &size) != ERROR_SUCCESS) continue;
        if (!SamePath(ResolveKnownFolder(path), exe)) continue;
        DWORD v = 0;
        size = sizeof(v);
        if (RegGetValueW(root, name, L"UID", RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS && v != uid) continue;
        size = sizeof(v);
        v = 0;
        RegGetValueW(root, name, L"IsPromoted", RRF_RT_REG_DWORD, nullptr, &v, &size);
        result = v ? 1 : 0;
        if (subkeyOut) *subkeyOut = name;
    }
    RegCloseKey(root);
    return result;
}

std::vector<BYTE> IconStreams()
{
    std::vector<BYTE> b;
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kTrayNotifyKey, L"IconStreams", RRF_RT_REG_BINARY, nullptr, nullptr, &size) != ERROR_SUCCESS)
        return b;
    b.resize(size);
    if (RegGetValueW(HKEY_CURRENT_USER, kTrayNotifyKey, L"IconStreams", RRF_RT_REG_BINARY, nullptr, b.data(), &size) != ERROR_SUCCESS)
        b.clear();
    return b;
}

constexpr size_t kStreamHeader = 20, kStreamRecord = 1640, kStreamPath = 528;

// -1 no record, 0 hidden, 1 shown; offset of the record's preference DWORD in *prefOffset.
int Win10Pref(const std::vector<BYTE>& b, const std::wstring& exe, size_t* prefOffset)
{
    if (b.size() < kStreamHeader) return -1;
    DWORD count = *(const DWORD*)&b[12];
    for (DWORD i = 0; i < count; ++i) {
        size_t off = kStreamHeader + i * kStreamRecord;
        if (off + kStreamRecord > b.size()) break;
        std::wstring path;
        for (size_t k = 0; k + 1 < kStreamPath; k += 2) {
            wchar_t c = (wchar_t)(b[off + k] | (b[off + k + 1] << 8));
            if (!c) break;
            if (c >= L'a' && c <= L'z') c = L'a' + (c - L'a' + 13) % 26;          // ROT13
            else if (c >= L'A' && c <= L'Z') c = L'A' + (c - L'A' + 13) % 26;
            path += c;
        }
        if (!SamePath(ResolveKnownFolder(path), exe)) continue;
        DWORD pref = *(const DWORD*)&b[off + kStreamPath];
        if (prefOffset) *prefOffset = off + kStreamPath;
        return pref == 2 ? 1 : 0;
    }
    return -1;
}

int StoredPref(const Icon& ic)
{
    int p = Win11Pref(ic.exe, ic.uid, nullptr);
    if (p < 0) p = Win10Pref(IconStreams(), ic.exe, nullptr);
    return p;
}

void SetStoredPref(const Icon& ic, bool show)
{
    std::wstring sub;
    if (Win11Pref(ic.exe, ic.uid, &sub) >= 0) {
        DWORD v = show ? 1 : 0;
        RegSetKeyValueW(HKEY_CURRENT_USER, (std::wstring(kNotify11Key) + L"\\" + sub).c_str(), L"IsPromoted", REG_DWORD, &v, sizeof(v));
        return;
    }
    auto b = IconStreams();
    size_t off = 0;
    if (Win10Pref(b, ic.exe, &off) >= 0) {
        DWORD v = show ? 2 : 0;                    // 0 = "only show notifications": balloons still appear
        memcpy(&b[off], &v, sizeof(v));
        RegSetKeyValueW(HKEY_CURRENT_USER, kTrayNotifyKey, L"IconStreams", REG_BINARY, b.data(), (DWORD)b.size());
        return;
    }
    // No entry yet (or running under Wine): add one in the Windows 11 layout.
    uint64_t h = 1469598103934665603ULL;           // FNV-1a of the path, like Explorer's numeric key names
    for (wchar_t c : ic.exe) { h ^= (uint64_t)towlower(c); h *= 1099511628211ULL; }
    h ^= ic.uid;
    std::wstring key = std::wstring(kNotify11Key) + L"\\" + std::to_wstring(h);
    DWORD v = show ? 1 : 0, uid = ic.uid;
    RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), L"ExecutablePath", REG_SZ, ic.exe.c_str(),
                    (DWORD)((ic.exe.size() + 1) * sizeof(wchar_t)));
    RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), L"IsPromoted", REG_DWORD, &v, sizeof(v));
    RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), L"UID", REG_DWORD, &uid, sizeof(uid));
}

// Re-reads the preferences; true if anything changed.
bool EvaluatePrefs()
{
    bool autoTray = AutoTray(), changed = false;
    for (auto& ic : g_icons) {
        bool hide = autoTray && !ic.exe.empty() && StoredPref(ic) == 0;
        if (hide != ic.userHidden) { ic.userHidden = hide; changed = true; }
    }
    bool any = false;
    for (auto& ic : g_icons) if (!ic.hidden && ic.userHidden) any = true;
    if (!any && g_expanded) { g_expanded = false; changed = true; }
    return changed;
}

std::wstring IconLabel(const Icon& ic)
{
    std::wstring t = ic.tip.substr(0, ic.tip.find(L'\n'));
    if (t.empty()) t = ic.exe.substr(ic.exe.find_last_of(L"\\/") + 1);
    if (t.empty()) t = L"(unnamed icon)";
    if (t.size() > 48) t = t.substr(0, 45) + L"...";
    for (size_t p = 0; (p = t.find(L'&', p)) != std::wstring::npos; p += 2) t.insert(p, 1, L'&');
    return t;
}

} // namespace

namespace Tray {

bool Active() { return g_active; }

void Init(HWND taskbar)
{
    g_tb = taskbar;
    g_active = true;
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    // Lower-integrity programs must still be able to reach us (UIPI on Windows).
    using Filter = BOOL (WINAPI*)(HWND, UINT, DWORD, void*);
    if (auto f = (Filter)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "ChangeWindowMessageFilterEx")) {
        f(taskbar, WM_COPYDATA, 1 /*MSGFLT_ALLOW*/, nullptr);
        f(taskbar, g_taskbarCreated, 1, nullptr);
    }

    g_tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                             0, 0, 0, 0, taskbar, nullptr, g_hInst, nullptr);
    g_balloon = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                                WS_POPUP | TTS_NOPREFIX | TTS_BALLOON | TTS_ALWAYSTIP | TTS_CLOSE,
                                0, 0, 0, 0, taskbar, nullptr, g_hInst, nullptr);
    SendMessageW(g_balloon, TTM_SETMAXTIPWIDTH, 0, S(300));
    TOOLINFOW ti{ sizeof(ti) };
    ti.uFlags = TTF_TRACK | TTF_ABSOLUTE;
    ti.hwnd = taskbar;
    ti.uId = 1;
    ti.lpszText = (LPWSTR)L"";
    SendMessageW(g_balloon, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    SetWindowSubclass(g_balloon, BalloonSubclass, 1, 0);

    // Programs that were already running re-add their icons when they see this.
    SendNotifyMessageW(HWND_BROADCAST, g_taskbarCreated, 0, 0);
}

LRESULT OnCopyData(const COPYDATASTRUCT* cds)
{
    if (!g_active || !cds || !cds->lpData) return FALSE;
    Request r;
    bool ok = ParseWindows(cds, r) || (g_cfg.underWine && ParseWine(cds, r));
    if (!ok) return FALSE;   // appbar (dwData 0), icon-rect queries (3), anything unknown

    int i = Find(r);
    BOOL result = FALSE;
    switch (r.message) {
    case NIM_ADD:
        if (i < 0 && r.hwnd) {
            Icon ic;
            ic.hwnd = r.hwnd;
            ic.uid = r.uid;
            ic.exe = ProcessPath(r.hwnd);
            Apply(ic, r);
            g_icons.push_back(ic);
            EvaluatePrefs();
            if (r.flags & NIF_INFO) ShowBalloon(g_icons.back(), r);
            result = TRUE;
        }
        break;
    case NIM_MODIFY:
        if (i >= 0) {
            Apply(g_icons[i], r);
            if (r.flags & NIF_INFO) ShowBalloon(g_icons[i], r);
            result = TRUE;
        }
        break;
    case NIM_DELETE:
        if (i >= 0) {
            if (g_bHwnd == g_icons[i].hwnd && g_bUid == g_icons[i].uid) HideBalloon(false, 0);
            if (g_icons[i].icon) DestroyIcon(g_icons[i].icon);
            g_icons.erase(g_icons.begin() + i);
            if (g_hover >= (int)g_icons.size()) g_hover = -1;
            result = TRUE;
        }
        break;
    case NIM_SETFOCUS:
        result = i >= 0;
        break;
    case NIM_SETVERSION:
        if (i >= 0) {
            g_icons[i].version = r.timeoutOrVersion;
            g_icons[i].showTip = g_icons[i].version < 4;
            result = TRUE;
        }
        break;
    }
    if (r.icon) DestroyIcon(r.icon);
    Taskbar::Relayout();
    return result;
}

int Width()
{
    int n = 0;
    bool chevron = false;
    for (auto& ic : g_icons) {
        if (Shown(ic)) ++n;
        if (!ic.hidden && ic.userHidden) chevron = true;
    }
    return (chevron ? S(20) : 0) + (n ? S(6) + n * (Side() + Gap()) : 0);
}

void Layout(int x, int height)
{
    bool chevron = false;
    for (auto& ic : g_icons) if (!ic.hidden && ic.userHidden) chevron = true;
    g_chevron = chevron ? RECT{ x - S(2), (height - S(15)) / 2, x - S(2) + S(15), (height - S(15)) / 2 + S(15) } : RECT{};
    if (chevron) x += S(20);
    int y = (height - Side()) / 2;
    for (auto& ic : g_icons) {
        if (!Shown(ic)) { ic.rc = RECT{}; continue; }
        ic.rc = RECT{ x, y, x + Side(), y + Side() };
        x += Side() + Gap();
    }
    if (g_tips) RebuildTools();
}

// A vertical bar: the chevron on top, then rows of icons, inside `area`. Returns the height used.
int LayoutGrid(RECT area)
{
    bool chevron = false;
    int n = 0;
    for (auto& ic : g_icons) { if (!ic.hidden && ic.userHidden) chevron = true; if (Shown(ic)) ++n; }
    int w = area.right - area.left, step = Side() + Gap();
    int cols = std::max(1, (w - S(8)) / step);
    int y = area.top + S(4);
    g_chevron = chevron ? RECT{ area.left + (w - S(15)) / 2, y, area.left + (w - S(15)) / 2 + S(15), y + S(15) } : RECT{};
    if (chevron) y += S(22);
    int left = area.left + (w - std::min(n, cols) * step + Gap()) / 2, i = 0;
    for (auto& ic : g_icons) {
        if (!Shown(ic)) { ic.rc = RECT{}; continue; }
        int x = left + (i % cols) * step, yy = y + (i / cols) * step;
        ic.rc = RECT{ x, yy, x + Side(), yy + Side() };
        ++i;
    }
    if (g_tips) RebuildTools();
    return (y - area.top) + ((n + cols - 1) / cols) * step + S(2);
}

void Paint(HDC dc)
{
    for (auto& ic : g_icons)
        if (ic.rc.right > ic.rc.left && ic.icon)
            DrawIconEx(dc, ic.rc.left, ic.rc.top, ic.icon, Side(), Side(), 0, nullptr, DI_NORMAL);

    if (g_chevron.right > g_chevron.left && Skin::Gtk()) {
        RECT c = g_chevron;
        InflateRect(&c, S(2), S(3));
        Skin::Chevron(dc, c, g_expanded);
    } else if (g_chevron.right > g_chevron.left) {
        // XP's round "show hidden icons" button: << collapsed, >> expanded.
        RECT c = g_chevron;
        HRGN rgn = CreateEllipticRgn(c.left, c.top, c.right + 1, c.bottom + 1);
        SelectClipRgn(dc, rgn);
        Theme::Gradient(dc, c, RGB(0x9E, 0xDB, 0xFC), RGB(0x29, 0x85, 0xE6));
        SelectClipRgn(dc, nullptr);
        HBRUSH border = CreateSolidBrush(RGB(0x1A, 0x5C, 0xC0));
        FrameRgn(dc, rgn, border, 1, 1);
        DeleteObject(border);
        DeleteObject(rgn);
        HPEN pen = CreatePen(PS_SOLID, std::max(1, S(2) - 1), RGB(255, 255, 255));
        HGDIOBJ op = SelectObject(dc, pen);
        int cx = (c.left + c.right) / 2, cy = (c.top + c.bottom) / 2, a = std::max<int>(2, (c.right - c.left) / 6);
        int d = g_expanded ? 1 : -1;
        for (int off : { -a, a - 1 }) {
            MoveToEx(dc, cx + off - d * a / 2 - d, cy - a, nullptr);
            LineTo(dc, cx + off + d * a / 2, cy);
            LineTo(dc, cx + off - d * a / 2 - d, cy + a + 1);
        }
        SelectObject(dc, op);
        DeleteObject(pen);
    }
}

// Index of the icon under the point, -2 for the chevron, -1 for nothing.
int HitTest(POINT client)
{
    if (g_chevron.right > g_chevron.left) {
        RECT hit{ g_chevron.left - S(3), g_chevron.top - S(3), g_chevron.right + S(3), g_chevron.bottom + S(3) };
        if (PtInRect(&hit, client)) return -2;
    }
    for (size_t i = 0; i < g_icons.size(); ++i) {
        const RECT& r = g_icons[i].rc;
        if (r.right <= r.left) continue;
        RECT hit{ r.left - Gap() / 2, r.top - Gap() / 2, r.right + Gap() / 2, r.bottom + Gap() / 2 };
        if (PtInRect(&hit, client)) return (int)i;
    }
    return -1;
}

void ShowCustomizeMenu(POINT screen)
{
    // XP's "Customize Notifications", as a menu over the same Windows settings.
    enum { ID_AUTOTRAY = 1, ID_ICON = 1000 };
    HMENU m = CreatePopupMenu();
    bool autoTray = AutoTray();
    AppendMenuW(m, MF_STRING | (autoTray ? MF_CHECKED : 0), ID_AUTOTRAY, L"&Hide inactive icons");
    std::vector<size_t> map;
    for (size_t i = 0; i < g_icons.size(); ++i) {
        const Icon& ic = g_icons[i];
        if (ic.hidden || ic.exe.empty()) continue;
        if (map.empty()) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        HMENU sub = CreatePopupMenu();
        UINT base = ID_ICON + (UINT)map.size() * 2;
        AppendMenuW(sub, MF_STRING, base, L"Always &show");
        AppendMenuW(sub, MF_STRING, base + 1, L"Always &hide");
        CheckMenuRadioItem(sub, base, base + 1, ic.userHidden ? base + 1 : base, MF_BYCOMMAND);
        if (!autoTray) EnableMenuItem(sub, base + 1, MF_BYCOMMAND | MF_GRAYED);
        AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, IconLabel(ic).c_str());
        map.push_back(i);
    }
    SetForegroundWindow(g_tb);
    UINT cmd = TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, screen.x, screen.y, g_tb, nullptr);
    PostMessageW(g_tb, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd == ID_AUTOTRAY) SetAutoTray(!autoTray);
    else if (cmd >= ID_ICON && (cmd - ID_ICON) / 2 < map.size()) {
        size_t i = map[(cmd - ID_ICON) / 2];
        if (i < g_icons.size()) SetStoredPref(g_icons[i], (cmd - ID_ICON) % 2 == 0);
    }
    if (cmd) { EvaluatePrefs(); Taskbar::Relayout(); }
}

bool Mouse(UINT msg, POINT client)
{
    int i = HitTest(client);
    if (msg == WM_MOUSEMOVE || msg == WM_MOUSELEAVE) {
        int hover = (msg == WM_MOUSELEAVE || i < 0) ? -1 : i;
        if (hover != g_hover) {
            POINT pt = client;
            ClientToScreen(g_tb, &pt);
            if (g_hover >= 0 && g_hover < (int)g_icons.size() && !g_icons[g_hover].showTip)
                Notify(g_icons[g_hover], NIN_POPUPCLOSE, pt);
            g_hover = hover;
            if (hover >= 0 && !g_icons[hover].showTip) Notify(g_icons[hover], NIN_POPUPOPEN, pt);
        }
        if (g_expanded && i != -1) SetTimer(g_tb, TIMER_COLLAPSE, 10000, nullptr);   // stay open while in use
    }
    if (i == -1) return false;

    POINT screen = client;
    ClientToScreen(g_tb, &screen);
    if (i == -2) {
        if (msg == WM_LBUTTONUP) {
            g_expanded = !g_expanded;
            if (g_expanded) SetTimer(g_tb, TIMER_COLLAPSE, 10000, nullptr);
            else KillTimer(g_tb, TIMER_COLLAPSE);
            Taskbar::Relayout();
        } else if (msg == WM_RBUTTONUP) {
            ShowCustomizeMenu(screen);
        }
        return true;
    }

    Icon& ic = g_icons[i];
    // The program usually calls SetForegroundWindow before its menu; let it.
    if (msg != WM_MOUSEMOVE) AllowSetForegroundWindow(WindowPid(ic.hwnd));
    Notify(ic, msg, screen);
    if (ic.version >= 4) {
        if (msg == WM_LBUTTONUP) Notify(ic, NIN_SELECT, screen);
        else if (msg == WM_RBUTTONUP) Notify(ic, WM_CONTEXTMENU, screen);
    }
    if (g_expanded) SetTimer(g_tb, TIMER_COLLAPSE, 10000, nullptr);
    return true;
}

bool OnNotify(NMHDR* nm, LRESULT& result)
{
    if (!g_active || nm->hwndFrom != g_tips) return false;
    if (nm->code == TTN_GETDISPINFOW) {
        auto di = (NMTTDISPINFOW*)nm;
        size_t i = di->hdr.idFrom - 100;
        di->lpszText = (LPWSTR)L"";
        if (i < g_icons.size() && g_icons[i].showTip) di->lpszText = (LPWSTR)g_icons[i].tip.c_str();
        result = 0;
        return true;
    }
    return false;
}

void OnTimer(UINT_PTR id)
{
    if (id == TIMER_BALLOON) HideBalloon(true, NIN_BALLOONTIMEOUT);
    else if (id == TIMER_COLLAPSE) {
        KillTimer(g_tb, TIMER_COLLAPSE);
        if (g_expanded) { g_expanded = false; Taskbar::Relayout(); }
    }
}

bool Poll()
{
    // Programs that crash never send NIM_DELETE.
    bool changed = false;
    for (size_t i = 0; i < g_icons.size();) {
        if (!IsWindow(g_icons[i].hwnd)) {
            if (g_bHwnd == g_icons[i].hwnd) HideBalloon(false, 0);
            if (g_icons[i].icon) DestroyIcon(g_icons[i].icon);
            g_icons.erase(g_icons.begin() + i);
            changed = true;
        } else ++i;
    }
    if (changed) g_hover = -1;
    // Pick up changes made in Settings / the registry every few seconds.
    if (++g_prefPoll % 10 == 0 && EvaluatePrefs()) changed = true;
    return changed;
}

} // namespace Tray
