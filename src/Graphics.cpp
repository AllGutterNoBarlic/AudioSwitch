#include "Graphics.h"

#include "Util.h"

#include <algorithm>

namespace gfx {

namespace {

ComPtr<ID2D1Factory> g_d2d;
ComPtr<IDWriteFactory> g_dwrite;
const wchar_t* g_uiFont = nullptr;
const wchar_t* g_iconFont = nullptr;

bool HasFontFamily(const wchar_t* name) {
    ComPtr<IDWriteFontCollection> fonts;
    if (!DWrite() || FAILED(DWrite()->GetSystemFontCollection(&fonts))) return false;
    UINT32 index = 0;
    BOOL exists = FALSE;
    return SUCCEEDED(fonts->FindFamilyName(name, &index, &exists)) && exists;
}

DWORD ReadPersonalize(const wchar_t* name, DWORD fallback) {
    DWORD value = fallback;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", name,
                     RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS)
        return fallback;
    return value;
}

D2D1_COLOR_F Rgb(UINT32 rgb, float a = 1.0f) {
    return D2D1::ColorF(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, a);
}

D2D1_COLOR_F White(float a) { return D2D1::ColorF(1.0f, 1.0f, 1.0f, a); }
D2D1_COLOR_F Black(float a) { return D2D1::ColorF(0.0f, 0.0f, 0.0f, a); }

// The accent palette Windows derives from the user's accent color:
// [0] Light3 [1] Light2 [2] Light1 [3] Accent [4] Dark1 [5] Dark2 [6] Dark3.
bool ReadAccent(int index, D2D1_COLOR_F& out) {
#ifdef AUDIOSWITCH_DEMO
    // Demo builds show the Windows default blue, not this PC's accent color.
    (void)index;
    (void)out;
    return false;
#else
    BYTE palette[32] = {};
    DWORD size = sizeof(palette);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent",
                     L"AccentPalette", RRF_RT_REG_BINARY, nullptr, palette, &size) != ERROR_SUCCESS ||
        size < 32)
        return false;
    const BYTE* c = palette + index * 4;
    out = D2D1::ColorF(c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, 1.0f);
    return true;
#endif
}

}  // namespace

ID2D1Factory* D2D() {
    if (!g_d2d) D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, g_d2d.GetAddressOf());
    return g_d2d.Get();
}

IDWriteFactory* DWrite() {
    if (!g_dwrite)
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(g_dwrite.GetAddressOf()));
    return g_dwrite.Get();
}

void Shutdown() {
    g_dwrite.Reset();
    g_d2d.Reset();
}

const wchar_t* UiFont() {
    if (!g_uiFont) g_uiFont = HasFontFamily(L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI";
    return g_uiFont;
}

const wchar_t* IconFont() {
    if (!g_iconFont)
        g_iconFont = HasFontFamily(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
    return g_iconFont;
}

ComPtr<ID2D1DCRenderTarget> CreateDcTarget() {
    ComPtr<ID2D1DCRenderTarget> target;
    if (!D2D()) return target;
    const auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    if (FAILED(D2D()->CreateDCRenderTarget(&props, &target))) target.Reset();
    return target;
}

ComPtr<IDWriteTextFormat> CreateTextFormat(const wchar_t* family, float size, DWRITE_FONT_WEIGHT weight,
                                           DWRITE_TEXT_ALIGNMENT align) {
    ComPtr<IDWriteTextFormat> format;
    if (!DWrite() || FAILED(DWrite()->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                                       DWRITE_FONT_STRETCH_NORMAL, size, L"", &format)))
        return format;
    format->SetTextAlignment(align);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(DWrite()->CreateEllipsisTrimmingSign(format.Get(), &ellipsis)))
        format->SetTrimming(&trimming, ellipsis.Get());
    return format;
}

D2D1_COLOR_F AccentShade(int index, D2D1_COLOR_F fallback) {
    D2D1_COLOR_F c;
    return ReadAccent(index, c) ? c : fallback;
}

// Developer builds: AUDIOSWITCH_THEME=light, dark or contrast stands in for
// the Windows setting, to check (and screenshot) each without changing it.
enum class ForcedTheme { None, Dark, Light, Contrast };
static ForcedTheme ThemeOverride() {
#ifdef AUDIOSWITCH_DEV_INSTANCE
    wchar_t value[16] = {};
    if (GetEnvironmentVariableW(L"AUDIOSWITCH_THEME", value, ARRAYSIZE(value))) {
        if (_wcsicmp(value, L"light") == 0) return ForcedTheme::Light;
        if (_wcsicmp(value, L"dark") == 0) return ForcedTheme::Dark;
        if (_wcsicmp(value, L"contrast") == 0) return ForcedTheme::Contrast;
    }
#endif
    return ForcedTheme::None;
}

bool HighContrast() {
    const ForcedTheme forced = ThemeOverride();
    if (forced != ForcedTheme::None) return forced == ForcedTheme::Contrast;
    HIGHCONTRASTW hc = {sizeof(hc)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}

D2D1_COLOR_F SysColor(int index) {
    if (ThemeOverride() == ForcedTheme::Contrast) {
        // Windows 11's "Aquatic" contrast theme, so it can be seen without
        // switching the whole desktop.
        switch (index) {
            case COLOR_WINDOW: case COLOR_BTNFACE: return Rgb(0x202020);
            case COLOR_WINDOWTEXT: case COLOR_BTNTEXT: return Rgb(0xFFFFFF);
            case COLOR_HIGHLIGHT: return Rgb(0x8EE3F0);
            case COLOR_HIGHLIGHTTEXT: return Rgb(0x263B50);
            case COLOR_GRAYTEXT: return Rgb(0xA6A6A6);
            case COLOR_HOTLIGHT: return Rgb(0x75E9FC);
            default: break;
        }
    }
    const COLORREF c = GetSysColor(index);
    return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, 1.0f);
}

bool SystemUsesLightTheme() {
    const ForcedTheme forced = ThemeOverride();
    if (forced != ForcedTheme::None) return forced == ForcedTheme::Light;
    return ReadPersonalize(L"SystemUsesLightTheme", 0) != 0;
}

bool AppsUseLightTheme() {
    const ForcedTheme forced = ThemeOverride();
    if (forced != ForcedTheme::None) return forced == ForcedTheme::Light;
    return ReadPersonalize(L"AppsUseLightTheme", 1) != 0;
}

static bool IsLight(D2D1_COLOR_F c) {
    return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b > 0.5f;
}

D2D1_COLOR_F TaskbarInk() {
    if (HighContrast()) return SysColor(COLOR_WINDOWTEXT);
    return SystemUsesLightTheme() ? D2D1::ColorF(0.10f, 0.10f, 0.10f) : D2D1::ColorF(1, 1, 1);
}

Theme CurrentTheme() {
    Theme t;
    if (HighContrast()) {
        t.highContrast = true;
        t.panel = SysColor(COLOR_WINDOW);
        t.light = IsLight(t.panel);
        t.border = SysColor(COLOR_WINDOWTEXT);
        t.text = SysColor(COLOR_WINDOWTEXT);
        t.textSecondary = t.text;
        t.subtle = t.panel;
        t.divider = SysColor(COLOR_GRAYTEXT);
        t.accent = SysColor(COLOR_HIGHLIGHT);
        t.onAccent = SysColor(COLOR_HIGHLIGHTTEXT);
        t.success = t.accent;
        t.warning = t.text;
        t.error = t.text;
        return t;
    }
    t.light = SystemUsesLightTheme();
    if (t.light) {
        t.panel = Rgb(0xF9F9F9, 0.98f);
        t.border = Black(0.10f);
        t.text = Rgb(0x1B1B1B);
        t.textSecondary = Black(0.60f);
        t.subtle = Black(0.055f);
        t.divider = Black(0.08f);
        if (!ReadAccent(4, t.accent)) t.accent = Rgb(0x005FB8);
        t.onAccent = White(1.0f);
        t.success = Rgb(0x0F7B0F);
        t.warning = Rgb(0x9D5D00);
        t.error = Rgb(0xC42B1C);
    } else {
        t.panel = Rgb(0x2B2B2B, 0.98f);
        t.border = White(0.09f);
        t.text = White(1.0f);
        t.textSecondary = White(0.64f);
        t.subtle = White(0.07f);
        t.divider = White(0.08f);
        if (!ReadAccent(1, t.accent)) t.accent = Rgb(0x4CC2FF);
        t.onAccent = Black(0.90f);
        t.success = Rgb(0x6CCB5F);
        t.warning = Rgb(0xFCE100);
        t.error = Rgb(0xFF99A4);
    }
    return t;
}

void AllowDarkMenus() {
    // uxtheme ordinal 135 is SetPreferredAppMode (1903+) / AllowDarkModeForApp
    // (1809); both treat 1 as "follow the system setting". Ordinal 136 makes
    // existing menus pick the change up. Undocumented, but used widely and
    // harmless when absent: menus simply stay light.
    HMODULE uxtheme = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!uxtheme) return;
    using SetAppModeFn = int(WINAPI*)(int);
    using FlushFn = void(WINAPI*)();
    auto setMode = reinterpret_cast<SetAppModeFn>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(135)));
    auto flush = reinterpret_cast<FlushFn>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(136)));
    if (setMode) setMode(1);
    if (flush) flush();
}

bool Dib::Create(int width, int height) {
    Release();
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    m_bitmap = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!m_bitmap) return false;
    m_dc = CreateCompatibleDC(nullptr);
    if (!m_dc) {
        Release();
        return false;
    }
    m_old = SelectObject(m_dc, m_bitmap);
    m_bits = static_cast<BYTE*>(bits);
    m_width = width;
    m_height = height;
    return true;
}

void Dib::Release() {
    if (m_dc) {
        if (m_old) SelectObject(m_dc, m_old);
        DeleteDC(m_dc);
    }
    if (m_bitmap) DeleteObject(m_bitmap);
    m_dc = nullptr;
    m_bitmap = nullptr;
    m_old = nullptr;
    m_bits = nullptr;
    m_width = m_height = 0;
}

HICON CreateGlyphIcon(wchar_t glyphChar, int sizePx, D2D1_COLOR_F color) {
    Dib dib;
    auto target = CreateDcTarget();
    auto format = CreateTextFormat(IconFont(), static_cast<float>(sizePx), DWRITE_FONT_WEIGHT_NORMAL,
                                   DWRITE_TEXT_ALIGNMENT_CENTER);
    if (!target || !format || !dib.Create(sizePx, sizePx)) return nullptr;

    RECT rc = {0, 0, sizePx, sizePx};
    if (FAILED(target->BindDC(dib.Dc(), &rc))) return nullptr;
    ComPtr<ID2D1SolidColorBrush> brush;
    target->CreateSolidColorBrush(color, &brush);
    target->BeginDraw();
    target->Clear(D2D1::ColorF(0, 0, 0, 0));
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    const wchar_t text[2] = {glyphChar, 0};
    target->DrawText(text, 1, format.Get(), D2D1::RectF(0, 0, static_cast<float>(sizePx), static_cast<float>(sizePx)),
                     brush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
    if (FAILED(target->EndDraw())) return nullptr;
    GdiFlush();

    // Icons want straight (not premultiplied) alpha.
    BYTE* p = dib.Bits();
    for (int i = 0; i < sizePx * sizePx; ++i, p += 4) {
        const BYTE a = p[3];
        if (a && a < 255) {
            p[0] = static_cast<BYTE>(std::min(255, p[0] * 255 / a));
            p[1] = static_cast<BYTE>(std::min(255, p[1] * 255 / a));
            p[2] = static_cast<BYTE>(std::min(255, p[2] * 255 / a));
        }
    }

    // CreateIconIndirect copies the bitmaps, but they must not be selected
    // into a DC while it does; copy the pixels into a fresh DIB.
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = sizePx;
    bmi.bmiHeader.biHeight = -sizePx;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP color32 = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!color32) return nullptr;
    memcpy(bits, dib.Bits(), static_cast<size_t>(sizePx) * sizePx * 4);
    std::vector<BYTE> zeros(static_cast<size_t>((sizePx + 15) / 16) * 2 * sizePx, 0);
    HBITMAP mask = CreateBitmap(sizePx, sizePx, 1, 1, zeros.data());
    ICONINFO info = {TRUE, 0, 0, mask, color32};
    HICON icon = CreateIconIndirect(&info);
    DeleteObject(mask);
    DeleteObject(color32);
    return icon;
}

}  // namespace gfx
