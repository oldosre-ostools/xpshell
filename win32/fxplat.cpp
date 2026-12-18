// FauxDWM's platform hooks (common/fx/fxcore.h) for Windows and Wine.
// Images come from WIC as premultiplied BGRA, which is FauxDWM's pixel format;
// text is drawn with GDI into a scratch DIB and composited onto the Surface.
#include "../common/theme.h"
#include "shell.h"
#include <wincodec.h>

static std::wstring Widen(const std::string& s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    for (auto& c : w) if (c == L'/') c = L'\\';
    return w;
}

static std::string Narrow(const std::wstring& w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

bool platReadFile(const std::string& path, std::string& out)
{
    FILE* f = _wfopen(Widen(path).c_str(), L"rb");
    if (!f) return false;
    char buf[65536];
    size_t n;
    out.clear();
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    fclose(f);
    return true;
}

bool platWriteFile(const std::string& path, const std::string& data)
{
    FILE* f = _wfopen(Widen(path).c_str(), L"wb");
    if (!f) return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    return fclose(f) == 0 && ok;
}

bool platIsDir(const std::string& path)
{
    DWORD a = GetFileAttributesW(Widen(path).c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool platIsFile(const std::string& path)
{
    DWORD a = GetFileAttributesW(Widen(path).c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::vector<std::string> platListDir(const std::string& dir)
{
    std::vector<std::string> v;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((Widen(dir) + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return v;
    do {
        if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) v.push_back(Narrow(fd.cFileName));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return v;
}

static IWICImagingFactory* Wic()
{
    static IWICImagingFactory* f = nullptr;
    if (!f) CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, (void**)&f);
    return f;
}

static bool FromDecoder(IWICBitmapDecoder* dec, Image& out)
{
    bool ok = false;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    UINT w = 0, h = 0;
    if (SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&w, &h)) && w && h &&
        SUCCEEDED(Wic()->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                   WICBitmapPaletteTypeCustom))) {
        out.alloc((int)w, (int)h);
        ok = SUCCEEDED(conv->CopyPixels(nullptr, w * 4, w * h * 4, (BYTE*)out.px.data()));
    }
    if (conv) conv->Release();
    if (frame) frame->Release();
    return ok;
}

bool platLoadImage(const std::string& path, Image& out)
{
    if (!Wic()) return false;
    IWICBitmapDecoder* dec = nullptr;
    if (FAILED(Wic()->CreateDecoderFromFilename(Widen(path).c_str(), nullptr, GENERIC_READ,
                                                WICDecodeMetadataCacheOnLoad, &dec)))
        return false;
    bool ok = FromDecoder(dec, out);
    dec->Release();
    return ok;
}

bool platDecodeImage(const void* data, size_t size, Image& out)
{
    if (!Wic()) return false;
    IWICStream* st = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    bool ok = false;
    if (SUCCEEDED(Wic()->CreateStream(&st)) && SUCCEEDED(st->InitializeFromMemory((BYTE*)data, (DWORD)size)) &&
        SUCCEEDED(Wic()->CreateDecoderFromStream(st, nullptr, WICDecodeMetadataCacheOnLoad, &dec)))
        ok = FromDecoder(dec, out);
    if (dec) dec->Release();
    if (st) st->Release();
    return ok;
}

bool platAccentColor(RGBA& out)
{
    using Fn = HRESULT (WINAPI*)(DWORD*, BOOL*);
    static Fn fn = []() -> Fn {
        HMODULE m = LoadLibraryW(L"dwmapi.dll");
        return m ? (Fn)(void*)GetProcAddress(m, "DwmGetColorizationColor") : nullptr;
    }();
    DWORD argb = 0;
    BOOL opaque = FALSE;
    if (!fn || FAILED(fn(&argb, &opaque))) return false;
    out = RGBA{ (uint8_t)(argb >> 16), (uint8_t)(argb >> 8), (uint8_t)argb, 255 };
    return true;
}

// Title fonts: the system caption font, as FauxDWM uses.
static HFONT FontFor(const FontSpec& f, int dpi)
{
    static std::map<long long, HFONT> cache;
    long long key = ((long long)dpi << 24) | ((long long)std::lround(f.scale * 1000) << 2) | (f.bold ? 2 : 0) | (f.tiny ? 1 : 0);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof(ncm);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    LOGFONTW lf = f.tiny ? ncm.lfSmCaptionFont : ncm.lfCaptionFont;
    lf.lfHeight = -std::max(6, (int)std::lround(std::abs(lf.lfHeight) * (double)dpi / g_dpi * f.scale));
    lf.lfQuality = CLEARTYPE_QUALITY;
    lf.lfWeight = f.bold ? FW_BOLD : FW_NORMAL;
    return cache[key] = CreateFontIndirectW(&lf);
}

static HDC MemDC()
{
    static HDC dc = CreateCompatibleDC(nullptr);
    return dc;
}

int platTextHeight(const FontSpec& f, int dpi)
{
    HGDIOBJ old = SelectObject(MemDC(), FontFor(f, dpi));
    TEXTMETRICW tm{};
    GetTextMetricsW(MemDC(), &tm);
    SelectObject(MemDC(), old);
    return tm.tmHeight;
}

int platTextWidth(const std::wstring& s, const FontSpec& f, int dpi)
{
    if (s.empty()) return 0;
    HGDIOBJ old = SelectObject(MemDC(), FontFor(f, dpi));
    SIZE sz{};
    GetTextExtentPoint32W(MemDC(), s.c_str(), (int)s.size(), &sz);
    SelectObject(MemDC(), old);
    return sz.cx;
}

void platDrawText(Surface& s, const std::wstring& text, const FontSpec& f, int dpi, IRect box, RGBA color, bool rtl)
{
    IRect clip = isect(box, s.clip);
    if (clip.empty() || text.empty()) return;
    // Copy the area into a DIB, draw with GDI (which leaves alpha alone or zeroes it),
    // then copy back marking every touched pixel opaque.
    int w = clip.w(), h = clip.h();
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    uint32_t* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0);
    if (!bmp) return;
    std::vector<uint32_t> before((size_t)w * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) before[(size_t)y * w + x] = bits[(size_t)y * w + x] = *s.at(clip.l + x, clip.t + y);
    HDC dc = MemDC();
    HGDIOBJ ob = SelectObject(dc, bmp), of = SelectObject(dc, FontFor(f, dpi));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(color.r, color.g, color.b));
    RECT rc{ box.l - clip.l, box.t - clip.t, box.r - clip.l, box.b - clip.t };
    UINT fl = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS | DT_LEFT | (rtl ? DT_RTLREADING : 0);
    DrawTextW(dc, text.c_str(), (int)text.size(), &rc, fl);
    GdiFlush();
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint32_t p = bits[(size_t)y * w + x];
            if ((p & 0xFFFFFF) != (before[(size_t)y * w + x] & 0xFFFFFF)) *s.at(clip.l + x, clip.t + y) = p | 0xFF000000;
        }
    SelectObject(dc, of);
    SelectObject(dc, ob);
    DeleteObject(bmp);
}

void platDrawIcon(Surface&, void*, IRect, int) {}   // xpshell passes no window icon to the engines

std::vector<std::string> platThemeDirs()
{
    std::vector<std::string> v;
    v.push_back(Narrow(Platform::ConfigDir() + L"\\themes"));
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring ed = exe;
    ed = ed.substr(0, ed.find_last_of(L"\\/"));
    v.push_back(Narrow(ed + L"\\themes"));
    std::wstring prof = Platform::EnvVar(L"USERPROFILE");
    if (!prof.empty()) v.push_back(Narrow(prof + L"\\.themes"));
    // Windows' own visual styles (aero, luna...), and any added beside them.
    std::wstring win = Platform::EnvVar(L"WINDIR");
    if (!win.empty()) v.push_back(Narrow(win + L"\\Resources\\Themes"));
    if (g_cfg.underWine) {
        // The Linux side's themes, through Wine's Z: drive.
        std::wstring home = Platform::EnvVar(L"WINEHOMEDIR");          // "\??\Z:\home\name"
        if (home.compare(0, 4, L"\\??\\") == 0) home = home.substr(4);
        if (!home.empty()) {
            v.push_back(Narrow(home + L"\\.themes"));
            v.push_back(Narrow(home + L"\\.local\\share\\themes"));
        }
        v.push_back("Z:/usr/share/themes");
    }
    return v;
}

// Open-Shell start menu skins: the user's, those beside xpshell.exe (the bundled ones), and
// Open-Shell's own when it is installed (its compiled .skin files).
std::vector<std::string> platSkinDirs()
{
    std::vector<std::string> v;
    v.push_back(Narrow(Platform::ConfigDir() + L"\\startmenu-skins"));
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring ed = exe;
    ed = ed.substr(0, ed.find_last_of(L"\\/"));
    v.push_back(Narrow(ed + L"\\startmenu-skins"));
    for (const wchar_t* var : { L"ProgramFiles", L"ProgramW6432" }) {
        std::wstring pf = Platform::EnvVar(var);
        if (!pf.empty()) v.push_back(Narrow(pf + L"\\Open-Shell\\Skins"));
    }
    return v;
}

std::string platConfigDir() { return Narrow(Platform::ConfigDir()); }
