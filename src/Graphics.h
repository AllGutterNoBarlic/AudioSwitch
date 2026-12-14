#pragma once

#include "Common.h"

#include <d2d1.h>
#include <dwrite.h>

// Segoe Fluent Icons / Segoe MDL2 Assets code points (same in both fonts).
namespace glyph {
inline constexpr wchar_t Speaker = 0xE7F5;  // speaker box (0xE767, the volume glyph, looks like Windows' own tray icon)
inline constexpr wchar_t Headphones = 0xE7F6;
inline constexpr wchar_t Headset = 0xE95B;
inline constexpr wchar_t Monitor = 0xE7F4;
inline constexpr wchar_t Microphone = 0xE720;
inline constexpr wchar_t Check = 0xE73E;
inline constexpr wchar_t Warning = 0xE7BA;
inline constexpr wchar_t Error = 0xE783;
inline constexpr wchar_t Info = 0xE946;
inline constexpr wchar_t Mute = 0xE74F;
inline constexpr wchar_t Settings = 0xE713;
inline constexpr wchar_t Edit = 0xE70F;
inline constexpr wchar_t ChevronRight = 0xE76C;
inline constexpr wchar_t OpenInNew = 0xE8A7;
}  // namespace glyph

namespace gfx {

ID2D1Factory* D2D();
IDWriteFactory* DWrite();
void Shutdown();

const wchar_t* UiFont();    // Segoe UI Variable Text (Windows 11) or Segoe UI
const wchar_t* IconFont();  // Segoe Fluent Icons (Windows 11) or Segoe MDL2 Assets

// Software render target that draws into a GDI DC: no GPU, tiny footprint,
// premultiplied alpha for layered windows.
ComPtr<ID2D1DCRenderTarget> CreateDcTarget();

ComPtr<IDWriteTextFormat> CreateTextFormat(const wchar_t* family, float size,
                                           DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
                                           DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING);

struct Theme {
    bool light = false;
    bool highContrast = false;  // system colors only: no shadows or translucency
    D2D1_COLOR_F panel, border, text, textSecondary, subtle, divider;
    D2D1_COLOR_F accent, onAccent, success, warning, error;
};
// Follows the taskbar/shell light-dark setting and the user's accent color,
// or the high contrast theme's colors when one is on.
Theme CurrentTheme();
// A high contrast theme is on: draw with SysColor() only.
bool HighContrast();
// GetSysColor as a Direct2D color.
D2D1_COLOR_F SysColor(int index);
// The color the taskbar draws its icons in.
D2D1_COLOR_F TaskbarInk();
// A shade from the accent palette Windows derives from the user's accent
// color: 0 Light3, 1 Light2, 2 Light1, 3 Accent, 4 Dark1, 5 Dark2, 6 Dark3.
D2D1_COLOR_F AccentShade(int index, D2D1_COLOR_F fallback);
bool SystemUsesLightTheme();
bool AppsUseLightTheme();

// Lets popup menus follow the Windows dark mode setting (no-op where unsupported).
void AllowDarkMenus();

// A 32-bit top-down DIB selected into a memory DC.
class Dib {
public:
    Dib() = default;
    ~Dib() { Release(); }
    Dib(const Dib&) = delete;
    Dib& operator=(const Dib&) = delete;

    bool Create(int width, int height);
    void Release();
    bool Matches(int width, int height) const { return m_dc && m_width == width && m_height == height; }

    HDC Dc() const { return m_dc; }
    HBITMAP Bitmap() const { return m_bitmap; }
    BYTE* Bits() const { return m_bits; }
    int Width() const { return m_width; }
    int Height() const { return m_height; }

private:
    HDC m_dc = nullptr;
    HBITMAP m_bitmap = nullptr;
    HGDIOBJ m_old = nullptr;
    BYTE* m_bits = nullptr;
    int m_width = 0;
    int m_height = 0;
};

// Renders an icon-font glyph into an HICON (for the tray). Caller destroys it.
HICON CreateGlyphIcon(wchar_t glyphChar, int sizePx, D2D1_COLOR_F color);

}  // namespace gfx
