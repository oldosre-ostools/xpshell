// XP-style cascading popup menus for the Start menu, matching linux/menu.cpp:
// white, blue highlight, 16px shell icons, submenus on hover, and scrolling
// (wheel, hover on the arrow bands, keyboard) when a menu is taller than the screen.
//
// Menus never take activation (MA_NOACTIVATE), so the Start panel stays the
// active window; when it deactivates, it closes the menus with it.
#include "skin.h"
#include "../common/openshell.h"
#include <cmath>

namespace {

class Menu;
std::vector<Menu*> g_stack;     // root first
HIMAGELIST g_sysSmall = nullptr, g_sysLarge = nullptr;

constexpr UINT_PTR TIMER_SUB = 1, TIMER_SCROLL = 2, TIMER_CLOSESUB = 3;

int ItemH()  { return S(22); }
int SepH()   { return S(9); }
int ArrowH() { return S(16); }
int Pad()    { return Skin::Gtk() ? Skin::MenuInset() : S(3); }
int Side()   { return Skin::Gtk() ? Skin::MenuInset() : S(2); }

int IconIndex(const std::wstring& path)
{
    if (path.empty()) return -1;
    SHFILEINFOW sfi{};
    HIMAGELIST il = (HIMAGELIST)SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
    if (!il) return -1;
    g_sysSmall = il;
    return sfi.iIcon;
}

void CloseFrom(int level);

// ---- Open-Shell skins --------------------------------------------------------------------

double OsK() { return g_dpi / 96.0; }

std::wstring Wide(const std::string& s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, 0);
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}

HFONT OsFont(const Os::Font& f, bool vertical = false)
{
    static std::map<std::wstring, HFONT> cache;
    std::wstring fam = Wide(f.family.empty() ? "Segoe UI" : f.family);
    int px = (int)std::lround((f.pt > 0 ? f.pt : 9) * g_dpi / 72.0);
    std::wstring key = fam + L"|" + std::to_wstring(px) + (f.bold ? L"b" : L"") + (f.italic ? L"i" : L"") + (vertical ? L"v" : L"");
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    HFONT h = CreateFontW(-px, 0, vertical ? 900 : 0, vertical ? 900 : 0, f.bold ? FW_BOLD : FW_NORMAL, f.italic, 0, 0,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, fam.c_str());
    cache[key] = h;
    return h;
}

void OsMeasure(const std::wstring& text, const Os::Font& f, int& w, int& h)
{
    HDC dc = GetDC(nullptr);
    HGDIOBJ of = SelectObject(dc, OsFont(f));
    SIZE sz{};
    std::wstring t = text.empty() ? L" " : text;
    GetTextExtentPoint32W(dc, t.c_str(), (int)t.size(), &sz);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, of);
    ReleaseDC(nullptr, dc);
    w = text.empty() ? 0 : sz.cx;
    h = tm.tmHeight;
}

void OsText(HDC dc, const std::wstring& text, IRect r, const Os::Font& f, RGBA c, int align = 0)
{
    if (r.empty() || text.empty()) return;
    HGDIOBJ of = SelectObject(dc, OsFont(f));
    SetTextColor(dc, RGB(c.r, c.g, c.b));
    RECT rc{ r.l, r.t, r.r, r.b };
    UINT fl = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX |
              (align == 1 ? DT_CENTER : align == 2 ? DT_RIGHT : DT_LEFT);
    DrawTextW(dc, text.c_str(), -1, &rc, fl);
    SelectObject(dc, of);
}

// Text in the theme's UI font, as ordinary menus measure it.
void ThemeMeasure(const std::wstring& text, bool bold, int& w, int& h)
{
    HDC dc = GetDC(nullptr);
    HGDIOBJ of = SelectObject(dc, bold ? Theme::UiBold() : Theme::Ui());
    SIZE sz{};
    std::wstring t = text.empty() ? L" " : text;
    GetTextExtentPoint32W(dc, t.c_str(), (int)t.size(), &sz);
    SelectObject(dc, of);
    ReleaseDC(nullptr, dc);
    w = text.empty() ? 0 : sz.cx + S(4);
    h = std::max<int>(sz.cy, S(15));
}

// The caption: bottom to top, along the strip.
void OsCaption(HDC dc, const std::wstring& text, IRect r, const Os::Font& f, RGBA c)
{
    if (r.empty() || text.empty()) return;
    int tw, th;
    OsMeasure(text, f, tw, th);
    HGDIOBJ of = SelectObject(dc, OsFont(f, true));
    SetTextColor(dc, RGB(c.r, c.g, c.b));
    HRGN clip = CreateRectRgn(r.l, r.t, r.r, r.b);
    SelectClipRgn(dc, clip);
    TextOutW(dc, r.l + (r.w() - th) / 2, r.b, text.c_str(), (int)text.size());
    SelectClipRgn(dc, nullptr);
    DeleteObject(clip);
    SelectObject(dc, of);
}

class Menu {
public:
    HWND hwnd = nullptr;
    std::vector<Menus::Item> items;
    std::vector<RECT> rects;      // content coordinates
    std::vector<int> icons;       // -2 = not looked up yet
    int w = 0, h = 0;
    int hot = -1, childFor = -1, level = 0;
    int contentH = 0, scroll = 0;
    bool scrollable = false;
    int arrowHot = 0;
    bool tracking = false;

    // Painted with an Open-Shell skin: the classic Start menu (main) or one of its cascades.
    std::shared_ptr<const Os::Skin> os;
    bool osMain = false;
    std::wstring caption;
    Os::MainLayout L;
    bool shaped = false;

    Os::Kind KindOf(size_t i) const
    {
        const Menus::Item& it = items[i];
        if (!osMain) return it.separator ? Os::SUB_SEP : Os::SUB;
        bool second = os->twoColumns && it.column;
        return it.separator ? (second ? Os::MAIN2_SEP : Os::MAIN_SEP) : (second ? Os::MAIN2 : Os::MAIN);
    }

    int ViewTop() const
    {
        if (os) return scrollable ? ArrowH() : 0;
        return scrollable ? ArrowH() + (Skin::Gtk() ? Pad() : 0) : Pad();
    }
    int ViewH() const { return h - 2 * ViewTop(); }
    int MaxScroll() const { return std::max(0, contentH - ViewH()); }

    RECT ItemRect(int i) const
    {
        RECT r = rects[i];
        OffsetRect(&r, 0, ViewTop() - scroll);
        return r;
    }

    void Open(std::vector<Menus::Item> its, int x, int y, bool upward, int lvl);
    void Measure(int& width, int& height);
    void Paint(HDC dc);
    void PaintSkinned(HDC dc);
    void DrawIcon(HDC dc, size_t i, int x, int y, int size);
    int  HitTest(POINT pt);
    void ScrollTo(int px);
    void EnsureVisible(int i);
    void SetHot(int i);
    void SetArrowHot(int dir);
    void OpenChild(int i);
    void CloseChildren();
    void Activate(int i);
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
};

void Menu::Open(std::vector<Menus::Item> its, int x, int y, bool upward, int lvl)
{
    items = std::move(its);
    level = lvl;
    if (items.empty()) { Menus::Item e; e.text = L"(Empty)"; e.disabled = true; items.push_back(e); }
    icons.assign(items.size(), -2);

    if (os) {
        int width, height;
        Measure(width, height);
        w = width;
        h = height;
    } else {
    HDC dc = GetDC(nullptr);
    HGDIOBJ of = SelectObject(dc, Theme::Ui());
    int tw = S(120);
    for (auto& it : items) {
        if (it.separator) continue;
        SIZE sz{};
        GetTextExtentPoint32W(dc, it.text.c_str(), (int)it.text.size(), &sz);
        tw = std::max<int>(tw, sz.cx);
    }
    SelectObject(dc, of);
    ReleaseDC(nullptr, dc);

    w = std::min<int>(2 * Side() + S(2) + S(16) + S(10) + tw + S(28), S(420));
    contentH = 0;
    rects.clear();
    for (auto& it : items) {
        int ih = it.separator ? SepH() : ItemH();
        rects.push_back(RECT{ Side(), contentH, w - Side(), contentH + ih });
        contentH += ih;
    }
    h = contentH + 2 * Pad();
    }

    RECT scrn = Platform::PrimaryMonitorRect();
    int sh = scrn.bottom - scrn.top;
    if (h > sh) { scrollable = true; h = sh; }
    if (os && osMain) Taskbar::PlaceMenu(w, h, x, y);   // beside the Start button, wherever the bar is
    else if (upward) y -= h;
    if (x + w > scrn.right) x = std::max<int>(scrn.left, scrn.right - w);
    if (y + h > scrn.bottom) y = scrn.bottom - h;
    if (y < scrn.top) y = scrn.top;

    // The classic Start menu itself takes activation (and so the keyboard); cascades never do.
    bool root = os && osMain;
    hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | (root ? 0 : WS_EX_NOACTIVATE), L"XPShell_Menu", L"", WS_POPUP,
                           x, y, w, h, nullptr, nullptr, g_hInst, this);
    if (root) {
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        SetForegroundWindow(hwnd);
        SetFocus(hwnd);
    } else {
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

void Menu::Measure(int& width, int& height)
{
    double k = OsK();
    std::vector<Os::ItemSpec> specs;
    for (size_t i = 0; i < items.size(); ++i) {
        Os::ItemSpec sp;
        sp.separator = items[i].separator;
        sp.submenu = (bool)items[i].submenu;
        sp.column = items[i].column;
        if (os->painter) {
            ThemeMeasure(items[i].text, items[i].bold, sp.textW, sp.textH);
        } else {
            Os::Font f = os->items[KindOf(i)].font;
            if (items[i].bold) f.bold = true;
            OsMeasure(items[i].text, f, sp.textW, sp.textH);
        }
        specs.push_back(sp);
    }
    rects.clear();
    if (osMain) {
        int cw = 0, ch = 0;
        if (os->painter) ThemeMeasure(caption, true, cw, ch);
        else OsMeasure(caption, os->captionFont, cw, ch);
        L = Os::LayoutMain(*os, specs, cw, ch, k);
        width = L.w;
        height = L.h;
        for (const IRect& r : L.items) rects.push_back(RECT{ r.l, r.t, r.r, r.b });
    } else {
        std::vector<IRect> rr;
        Os::LayoutSub(*os, specs, k, width, height, rr);
        for (const IRect& r : rr) rects.push_back(RECT{ r.l, r.t, r.r, r.b });
    }
    contentH = height;
}

void Menu::DrawIcon(HDC dc, size_t i, int x, int y, int size)
{
    auto& it = items[i];
    if (icons[i] == -2) {
        icons[i] = IconIndex(it.iconPath);
        if (icons[i] >= 0 && !g_sysLarge) {
            SHFILEINFOW sfi{};
            g_sysLarge = (HIMAGELIST)SHGetFileInfoW(it.iconPath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX | SHGFI_LARGEICON);
        }
    }
    HIMAGELIST il = size > S(20) && g_sysLarge ? g_sysLarge : g_sysSmall;
    if (icons[i] >= 0 && il)
        ImageList_DrawEx(il, icons[i], dc, x, y, size, size, CLR_NONE, CLR_NONE, ILD_TRANSPARENT);
    else if (it.icon)
        DrawIconEx(dc, x, y, it.icon, size, size, 0, nullptr, DI_NORMAL);
}

void Menu::PaintSkinned(HDC wdc)
{
    double k = OsK();
    Image im;
    im.alloc(w, h);
    Surface s = surfaceOf(im);
    if (osMain) {
        int n = WideCharToMultiByte(CP_UTF8, 0, caption.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string cap(n > 0 ? n - 1 : 0, 0);
        if (n > 1) WideCharToMultiByte(CP_UTF8, 0, caption.c_str(), -1, &cap[0], n, nullptr, nullptr);
        Os::PaintMainBackground(s, *os, L, k, cap);
    }
    else Os::PaintSubBackground(s, *os, IRect{ 0, 0, w, h }, k);
    Surface view = s;
    view.clip = IRect{ 0, ViewTop(), w, h - ViewTop() };
    for (size_t i = 0; i < items.size(); ++i) {
        RECT r = ItemRect((int)i);
        IRect ir{ r.left, r.top, r.right, r.bottom };
        if (items[i].separator) Os::PaintSeparator(view, *os, KindOf(i), ir, k);
        else Os::PaintItem(view, *os, KindOf(i), ir, (int)i == hot, items[i].disabled, (bool)items[i].submenu, k);
    }
    if (osMain) Os::PaintUserFrame(s, *os, L, k);
    bool holes = Os::Flatten(im, *os, osMain);
    if (holes && !shaped) {
        // the skin's rounded corners: the window is cut to the painted pixels
        HRGN rgn = CreateRectRgn(0, 0, 0, 0);
        for (int yy = 0; yy < h; ++yy)
            for (int xx = 0; xx < w;) {
                while (xx < w && !(im.px[(size_t)yy * w + xx] >> 24)) ++xx;
                int x0 = xx;
                while (xx < w && (im.px[(size_t)yy * w + xx] >> 24)) ++xx;
                if (xx > x0) {
                    HRGN row = CreateRectRgn(x0, yy, xx, yy + 1);
                    CombineRgn(rgn, rgn, row, RGN_OR);
                    DeleteObject(row);
                }
            }
        SetWindowRgn(hwnd, rgn, FALSE);
    }
    shaped = true;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateDIBSection(wdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ ob = SelectObject(dc, bmp);
    memcpy(bits, im.px.data(), (size_t)w * h * 4);
    SetBkMode(dc, TRANSPARENT);

    HRGN clip = CreateRectRgn(0, ViewTop(), w, h - ViewTop());
    SelectClipRgn(dc, clip);
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].separator) continue;
        RECT r = ItemRect((int)i);
        if (r.bottom < ViewTop() || r.top > h - ViewTop()) continue;
        Os::Kind kind = KindOf(i);
        IRect icon, text;
        Os::ItemParts(*os, kind, IRect{ r.left, r.top, r.right, r.bottom }, true, k, icon, text);
        bool hl = (int)i == hot && !items[i].disabled;
        RGBA fg = Os::TextColor(*os, kind, hl, items[i].disabled);
        if (!icon.empty()) {
            if (items[i].iconPath.empty() && !items[i].icon && items[i].check) {
                HBRUSH b = CreateSolidBrush(RGB(fg.r, fg.g, fg.b));
                HGDIOBJ obr = SelectObject(dc, b), opn = SelectObject(dc, GetStockObject(NULL_PEN));
                int cx = icon.l + icon.w() / 2, cy = icon.t + icon.h() / 2, rr = S(3);
                Ellipse(dc, cx - rr, cy - rr, cx + rr + 1, cy + rr + 1);
                SelectObject(dc, obr); SelectObject(dc, opn);
                DeleteObject(b);
            } else {
                DrawIcon(dc, i, icon.l, icon.t, icon.w());
            }
        }
        const Os::ItemSkin& is = os->items[kind];
        if (items[i].submenu)
            text.r = std::min(text.r, (int)r.right - (int)std::lround((is.arrowPad[0] + is.arrowPad[1] + is.arrowW) * k));
        if (os->painter) {
            // the desktop theme's menu font, as in ordinary menus
            HGDIOBJ of = SelectObject(dc, items[i].bold ? Theme::UiBold() : Theme::Ui());
            SetTextColor(dc, RGB(fg.r, fg.g, fg.b));
            RECT tr{ text.l, text.t, text.r, text.b };
            DrawTextW(dc, items[i].text.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(dc, of);
            continue;
        }
        Os::Font f = is.font;
        if (items[i].bold) f.bold = true;
        OsText(dc, items[i].text, text, f, fg);
    }
    SelectClipRgn(dc, nullptr);
    DeleteObject(clip);
    if (osMain) {
        if (!os->painter) OsCaption(dc, caption, L.captionText, os->captionFont, os->captionColor);
        if (!L.userImage.empty()) {
            HICON pic = Platform::LoadShellIcon(1029, L.userImage.w());   // shell32's user picture
            if (pic) { DrawIconEx(dc, L.userImage.l, L.userImage.t, pic, L.userImage.w(), L.userImage.w(), 0, nullptr, DI_NORMAL); DestroyIcon(pic); }
        }
        if (!L.userName.empty()) {
            wchar_t name[256];
            DWORD n = 256;
            if (GetUserNameW(name, &n)) OsText(dc, name, L.userName, os->userFont, os->userColor, os->userNameAlign);
        }
    }
    if (scrollable) {
        for (int band = 0; band < 2; ++band) {
            bool up = band == 0;
            int y0 = up ? 0 : h - ArrowH();
            bool enabled = up ? scroll > 0 : scroll < MaxScroll();
            RECT br{ 0, y0, w, y0 + ArrowH() };
            Theme::Fill(dc, br, os->subBg.r ? RGB(os->subBg.r, os->subBg.g, os->subBg.b) : RGB(0xF1, 0xEF, 0xE2));
            int cx = w / 2, cy = y0 + ArrowH() / 2, a = S(4);
            POINT tri[3] = { { cx - a, cy + (up ? a / 2 : -a / 2) }, { cx + a, cy + (up ? a / 2 : -a / 2) },
                             { cx, cy + (up ? -a / 2 : a / 2) } };
            HBRUSH b = CreateSolidBrush(enabled ? RGB(0, 0, 0) : RGB(0xA6, 0xA6, 0xA6));
            HGDIOBJ obr = SelectObject(dc, b), opn = SelectObject(dc, GetStockObject(NULL_PEN));
            Polygon(dc, tri, 3);
            SelectObject(dc, obr); SelectObject(dc, opn);
            DeleteObject(b);
        }
    }
    BitBlt(wdc, 0, 0, w, h, dc, 0, 0, SRCCOPY);
    SelectObject(dc, ob);
    DeleteObject(bmp);
    DeleteDC(dc);
}

void Menu::Paint(HDC wdc)
{
    if (os) { PaintSkinned(wdc); return; }
    HDC dc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, w, h);
    HGDIOBJ ob = SelectObject(dc, bmp);
    RECT all{ 0, 0, w, h };
    bool gtk = Skin::Gtk();
    if (gtk) Skin::MenuBackground(dc, all);
    else Theme::Fill(dc, all, RGB(255, 255, 255));

    HRGN clip = CreateRectRgn(0, ViewTop(), w, ViewTop() + ViewH());
    SelectClipRgn(dc, clip);
    HGDIOBJ of = SelectObject(dc, Theme::Ui());
    SetBkMode(dc, TRANSPARENT);
    for (size_t i = 0; i < items.size(); ++i) {
        RECT r = ItemRect((int)i);
        if (r.bottom < ViewTop() || r.top > ViewTop() + ViewH()) continue;
        auto& it = items[i];
        if (it.separator) {
            if (gtk) Skin::MenuSeparator(dc, r);
            else Theme::HLine(dc, r.left + S(2), r.right - S(2), (r.top + r.bottom) / 2, RGB(0xC5, 0xC2, 0xB8));
            continue;
        }
        bool hl = (int)i == hot && !it.disabled;
        if (gtk) Skin::MenuItem(dc, r, hl);
        else if (hl) Theme::Fill(dc, r, RGB(0x31, 0x6A, 0xC5));
        if (icons[i] == -2) icons[i] = IconIndex(it.iconPath);
        int iy = r.top + (r.bottom - r.top - S(16)) / 2;
        if (icons[i] >= 0 && g_sysSmall)
            ImageList_DrawEx(g_sysSmall, icons[i], dc, r.left + S(4), iy, S(16), S(16), CLR_NONE, CLR_NONE, ILD_TRANSPARENT);
        else if (it.icon)
            DrawIconEx(dc, r.left + S(4), iy, it.icon, S(16), S(16), 0, nullptr, DI_NORMAL);
        COLORREF fg0 = gtk ? Skin::MenuText(hl, it.disabled) : it.disabled ? RGB(0xA0, 0xA0, 0xA0) : hl ? RGB(255, 255, 255) : RGB(0, 0, 0);
        if (it.check && it.iconPath.empty() && !it.icon) {
            HBRUSH b = CreateSolidBrush(fg0);
            HGDIOBJ obr = SelectObject(dc, b), opn = SelectObject(dc, GetStockObject(NULL_PEN));
            int cx = r.left + S(12), cy = (r.top + r.bottom) / 2, rr = S(3);
            if (it.check == 2) Ellipse(dc, cx - rr, cy - rr, cx + rr + 1, cy + rr + 1);
            else {
                POINT ck[6] = { { cx - S(4), cy - S(1) }, { cx - S(1), cy + S(2) }, { cx + S(4), cy - S(3) },
                                { cx + S(4), cy - S(1) }, { cx - S(1), cy + S(4) }, { cx - S(4), cy + S(1) } };
                Polygon(dc, ck, 6);
            }
            SelectObject(dc, obr); SelectObject(dc, opn);
            DeleteObject(b);
        }
        COLORREF fg = gtk ? Skin::MenuText(hl, it.disabled) : it.disabled ? RGB(0xA0, 0xA0, 0xA0) : hl ? RGB(255, 255, 255) : RGB(0, 0, 0);
        SetTextColor(dc, fg);
        RECT tr{ r.left + S(28), r.top, r.right - S(20), r.bottom };
        DrawTextW(dc, it.text.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (it.submenu) {
            int cx = r.right - S(10), cy = (r.top + r.bottom) / 2;
            POINT tri[3] = { { cx - S(2), cy - S(4) }, { cx + S(2), cy }, { cx - S(2), cy + S(4) } };
            HBRUSH br = CreateSolidBrush(fg);
            HGDIOBJ obr = SelectObject(dc, br), opn = SelectObject(dc, GetStockObject(NULL_PEN));
            Polygon(dc, tri, 3);
            SelectObject(dc, obr); SelectObject(dc, opn);
            DeleteObject(br);
        }
    }
    SelectObject(dc, of);
    SelectClipRgn(dc, nullptr);
    DeleteObject(clip);

    if (scrollable) {
        for (int band = 0; band < 2; ++band) {
            bool up = band == 0;
            int y0 = up ? 0 : h - ArrowH();
            bool enabled = up ? scroll > 0 : scroll < MaxScroll();
            bool hl = up ? arrowHot < 0 : arrowHot > 0;
            RECT br{ 1, y0, w - 1, y0 + ArrowH() };
            if (gtk) {
                int top = up ? Pad() : h - Pad() - ArrowH();
                Skin::MenuScroll(dc, RECT{ Side(), top, w - Side(), top + ArrowH() }, up, enabled, hl);
                continue;
            }
            Theme::Fill(dc, br, hl && enabled ? RGB(0xC1, 0xD2, 0xEE) : RGB(0xF1, 0xEF, 0xE2));
            int cx = w / 2, cy = y0 + ArrowH() / 2, a = S(4);
            POINT tri[3] = { { cx - a, cy + (up ? a / 2 : -a / 2) }, { cx + a, cy + (up ? a / 2 : -a / 2) },
                             { cx, cy + (up ? -a / 2 : a / 2) } };
            HBRUSH b = CreateSolidBrush(enabled ? RGB(0, 0, 0) : RGB(0xA6, 0xA6, 0xA6));
            HGDIOBJ obr = SelectObject(dc, b), opn = SelectObject(dc, GetStockObject(NULL_PEN));
            Polygon(dc, tri, 3);
            SelectObject(dc, obr); SelectObject(dc, opn);
            DeleteObject(b);
        }
    }
    if (!gtk) {
        HBRUSH border = CreateSolidBrush(RGB(0x8A, 0x86, 0x7A));
        FrameRect(dc, &all, border);
        DeleteObject(border);
    }

    BitBlt(wdc, 0, 0, w, h, dc, 0, 0, SRCCOPY);
    SelectObject(dc, ob);
    DeleteObject(bmp);
    DeleteDC(dc);
}

// -2 top band, -3 bottom band, -1 nothing, else item index
int Menu::HitTest(POINT pt)
{
    if (pt.x < 0 || pt.y < 0 || pt.x >= w || pt.y >= h) return -1;
    if (scrollable && pt.y < ViewTop()) return -2;
    if (scrollable && pt.y >= h - ViewTop()) return -3;
    for (size_t i = 0; i < rects.size(); ++i) {
        RECT r = ItemRect((int)i);
        if (PtInRect(&r, pt) && !items[i].separator) return (int)i;
    }
    return -1;
}

void Menu::ScrollTo(int px)
{
    px = std::max(0, std::min(MaxScroll(), px));
    if (px == scroll) return;
    scroll = px;
    if (childFor >= 0) CloseChildren();   // a cascade attached to a moving row closes, as on XP
    InvalidateRect(hwnd, nullptr, FALSE);
}

void Menu::EnsureVisible(int i)
{
    if (!scrollable || i < 0) return;
    if (rects[i].top < scroll) ScrollTo(rects[i].top);
    else if (rects[i].bottom > scroll + ViewH()) ScrollTo(rects[i].bottom - ViewH());
}

void Menu::SetArrowHot(int dir)
{
    if (dir == arrowHot) return;
    arrowHot = dir;
    if (dir) SetTimer(hwnd, TIMER_SCROLL, 40, nullptr);
    else KillTimer(hwnd, TIMER_SCROLL);
    InvalidateRect(hwnd, nullptr, FALSE);
}

void Menu::SetHot(int i)
{
    if (i == hot) return;
    hot = i;
    EnsureVisible(i);
    InvalidateRect(hwnd, nullptr, FALSE);
    KillTimer(hwnd, TIMER_SUB);
    KillTimer(hwnd, TIMER_CLOSESUB);
    if (i >= 0 && items[i].submenu && !items[i].disabled) {
        if (childFor != i) SetTimer(hwnd, TIMER_SUB, 250, nullptr);
    } else if (childFor >= 0) {
        SetTimer(hwnd, TIMER_CLOSESUB, 400, nullptr);
    }
}

void Menu::CloseChildren()
{
    CloseFrom(level + 1);
    childFor = -1;
}

void Menu::OpenChild(int i)
{
    CloseChildren();
    if (i < 0 || !items[i].submenu || items[i].disabled) return;
    EnsureVisible(i);
    RECT wr;
    GetWindowRect(hwnd, &wr);
    RECT ir = ItemRect(i);
    int x = wr.right - S(3), y = wr.top + ir.top - Pad();
    if (os) {
        x = wr.left + ir.right + (int)std::lround(os->subOffset * OsK());
        y = wr.top + ir.top - Os::MenuInset(*os, false, OsK());
    }
    auto sub = items[i].submenu();
    childFor = i;
    Menu* m = new Menu();
    m->os = os;
    g_stack.push_back(m);
    m->Open(std::move(sub), x, y, false, level + 1);
    RECT scrn = Platform::PrimaryMonitorRect();
    if (x + m->w > scrn.right) {
        RECT mr;
        GetWindowRect(m->hwnd, &mr);
        int left = os ? wr.left + ir.left - m->w : wr.left - m->w + S(3);
        SetWindowPos(m->hwnd, nullptr, std::max<int>(scrn.left, left), mr.top, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void Menu::Activate(int i)
{
    auto& it = items[i];
    if (it.disabled || it.separator) return;
    if (it.submenu) { KillTimer(hwnd, TIMER_SUB); OpenChild(i); return; }
    auto action = it.action;
    Menus::CloseAll();       // deletes this menu
    StartMenu::Hide();
    if (action) action();
}

LRESULT CALLBACK Menu::Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto m = (Menu*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)lp)->lpCreateParams);
        break;
    case WM_MOUSEACTIVATE: return m && m->os && m->osMain ? MA_ACTIVATE : MA_NOACTIVATE;
    case WM_ACTIVATE:
        // the classic Start menu closes with its cascades when another window takes over
        if (m && m->osMain && LOWORD(wp) == WA_INACTIVE && !Menus::Owns((HWND)lp)) {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
        }
        return 0;
    case WM_CLOSE:
        if (m && m->osMain) { Menus::CloseAll(); Taskbar::Invalidate(); }
        return 0;
    case WM_KEYDOWN:
        if (m && m->osMain) { Menus::HandleKey((UINT)wp); return 0; }
        break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (m) m->Paint(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!m) break;
        if (!m->tracking) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            m->tracking = TrackMouseEvent(&tme) != 0;
        }
        int k = m->HitTest(POINT{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
        m->SetArrowHot(k == -2 ? -1 : k == -3 ? 1 : 0);
        if (k >= -1) m->SetHot(k);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (!m) break;
        m->tracking = false;
        m->SetArrowHot(0);
        if (m->childFor < 0) m->SetHot(-1);
        return 0;
    case WM_MOUSEWHEEL: {
        if (!m) break;
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        Menus::HandleWheel(GET_WHEEL_DELTA_WPARAM(wp), pt);
        return 0;
    }
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: {
        if (!m) break;
        int k = m->HitTest(POINT{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
        if (k >= 0) m->Activate(k);
        return 0;
    }
    case WM_TIMER:
        if (!m) break;
        if (wp == TIMER_SUB) { KillTimer(hwnd, TIMER_SUB); if (m->hot >= 0 && m->childFor != m->hot) m->OpenChild(m->hot); }
        else if (wp == TIMER_CLOSESUB) {
            KillTimer(hwnd, TIMER_CLOSESUB);
            if (m->hot < 0 || !m->items[m->hot].submenu) m->CloseChildren();
        } else if (wp == TIMER_SCROLL) m->ScrollTo(m->scroll + m->arrowHot * S(6));
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void CloseFrom(int level)
{
    while ((int)g_stack.size() > level) {
        Menu* m = g_stack.back();
        g_stack.pop_back();
        DestroyWindow(m->hwnd);
        delete m;
    }
    if (!g_stack.empty()) g_stack.back()->childFor = -1;
}

void Register()
{
    static bool done = false;
    if (done) return;
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = Menu::Proc;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"XPShell_Menu";
    done = RegisterClassExW(&wc) != 0;
}

} // namespace

namespace Menus {

void Show(std::vector<Item> items, int x, int y, bool upward)
{
    Register();
    CloseAll();
    Menu* m = new Menu();
    g_stack.push_back(m);
    m->Open(std::move(items), x, y, upward, 0);
}

void CloseAll() { CloseFrom(0); }

void ShowStart(std::vector<Item> items, int x, int y, const std::wstring& caption, std::shared_ptr<const Os::Skin> skin)
{
    Register();
    CloseAll();
    Menu* m = new Menu();
    m->os = skin;
    m->osMain = true;
    m->caption = caption;
    g_stack.push_back(m);
    m->Open(std::move(items), x, y, true, 0);
    Taskbar::Invalidate();
}

bool StartOpen() { return !g_stack.empty() && g_stack[0]->osMain; }

bool AnyOpen() { return !g_stack.empty(); }

bool Owns(HWND h)
{
    for (Menu* m : g_stack) if (m->hwnd == h) return true;
    return false;
}

bool HandleWheel(int delta, POINT screen)
{
    // Scroll the menu under the pointer, else the deepest one.
    Menu* target = nullptr;
    HWND under = WindowFromPoint(screen);
    for (Menu* m : g_stack) if (m->hwnd == under) target = m;
    if (!target && !g_stack.empty()) target = g_stack.back();
    if (!target) return false;
    if (target->scrollable) {
        int rows = std::max(1, std::abs(delta) / WHEEL_DELTA) * 3;
        target->ScrollTo(target->scroll + (delta < 0 ? 1 : -1) * rows * ItemH());
    }
    POINT pt = screen;
    ScreenToClient(target->hwnd, &pt);
    int k = target->HitTest(pt);
    if (k >= 0) { target->hot = -1; target->SetHot(k); }
    return true;
}

bool HandleKey(UINT vk)
{
    if (g_stack.empty()) return false;
    Menu* m = g_stack.back();
    auto step = [&](int d) {
        int n = (int)m->items.size(), i = m->hot;
        for (int k = 0; k < n; ++k) {
            i = (i + d + n) % n;
            if (!m->items[i].separator && !m->items[i].disabled) { m->SetHot(i); return; }
        }
    };
    switch (vk) {
    case VK_ESCAPE: case VK_LEFT:
        if (vk == VK_LEFT && g_stack.size() == 1) {
            if (m->osMain && m->os->twoColumns)   // the two-column Start menu: across to the left column
                for (size_t i = 0; i < m->items.size(); ++i)
                    if (m->items[i].column == 0 && !m->items[i].separator && !m->items[i].disabled) { m->SetHot((int)i); break; }
            return true;
        }
        CloseFrom((int)g_stack.size() - 1);
        if (g_stack.empty()) Taskbar::Invalidate();
        return true;
    case VK_DOWN: step(1); return true;
    case VK_UP: step(-1); return true;
    case VK_NEXT: m->ScrollTo(m->scroll + m->ViewH()); return true;
    case VK_PRIOR: m->ScrollTo(m->scroll - m->ViewH()); return true;
    case VK_HOME: m->hot = -1; step(1); return true;
    case VK_END: m->hot = 0; step(-1); return true;
    case VK_RIGHT:
        if (m->osMain && m->os->twoColumns && !(m->hot >= 0 && m->items[m->hot].submenu)) {
            for (size_t i = 0; i < m->items.size(); ++i)
                if (m->items[i].column == 1 && !m->items[i].separator && !m->items[i].disabled) { m->SetHot((int)i); break; }
            return true;
        }
        if (m->hot >= 0 && m->items[m->hot].submenu) { m->OpenChild(m->hot); if (g_stack.back() != m) { g_stack.back()->hot = -1; } } return true;
    case VK_RETURN: if (m->hot >= 0) m->Activate(m->hot); return true;
    }
    return true;
}

} // namespace Menus
