#pragma once

#include "Common.h"
#include "Graphics.h"
#include "Settings.h"

#include <functional>

struct OverlayRow {
    std::wstring title;     // current device
    std::wstring subtitle;  // what "switch" goes to next, or the adapter
    wchar_t glyph = 0;
    bool highlight = false;  // just switched
};

enum class OverlayStatus { None, Listening, Success, Info, Warning, Error };

struct OverlayContent {
    OverlayRow output;
    OverlayRow input;
    OverlayStatus status = OverlayStatus::None;
    std::wstring statusText;
    bool showMeter = false;  // live microphone level next to the status
};

// What a click on the panel asks for.
enum class OverlayAction { None, SwitchOutput, SwitchInput, OpenSettings };

// The small panel that shows the current devices. A layered, never-activated
// topmost window: it never takes focus from a game or the app being typed in,
// and it costs nothing while hidden (no timers, no bitmap). The device rows and
// the gear can be clicked; the panel stays up while the mouse is over it.
class Overlay {
public:
    Overlay() = default;
    ~Overlay();
    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;

    bool Create(HINSTANCE instance, HWND appWindow);
    void Destroy();

    void SetPlacement(OverlayMode mode) { m_mode = mode; }
    void SetLevelSource(std::function<float()> source) { m_levelSource = std::move(source); }
    void SetActionHandler(std::function<void(OverlayAction)> handler) { m_onAction = std::move(handler); }

    // Shows the panel (fading in) or updates it in place. Cancels a pending hide.
    void Show(const OverlayContent& content);
    // Updates the content if visible, without changing when it hides.
    void Update(const OverlayContent& content);
    void HideAfter(UINT milliseconds);
    void HideNow();
    // After a display or taskbar change: move a visible panel to where it
    // belongs now.
    void Reposition();
    bool IsVisible() const { return m_phase != Phase::Hidden; }
    void OnThemeChanged();
    // Draws the animation frame for the current time. Call before work that
    // may block the message loop, so the panel isn't stuck half faded in.
    void Advance() {
        if (m_phase == Phase::FadingIn) OnAnimationTick();
    }

private:
    enum class Phase { Hidden, FadingIn, Shown, FadingOut };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    void PlaceOnMonitor();
    bool EnsureSurface();
    void Render();
    void Present();
    void StartFade(Phase phase);
    void OnAnimationTick();
    void UpdateTimers();
    void DrawRow(ID2D1RenderTarget* rt, const OverlayRow& row, float top, OverlayAction action);
    void DrawStatus(ID2D1RenderTarget* rt, float top);
    void DrawHover(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, OverlayAction action);
    void ReleaseSurface();

    // Mouse
    OverlayAction HitTest(LPARAM clientPos) const;
    void OnMouseMove(LPARAM clientPos);
    void OnMouseLeave();
    void StartHover();
    void SetHot(OverlayAction hot);
    void DeferHide();

    HWND m_hwnd = nullptr;
    HWND m_appWindow = nullptr;  // gets WM_CLOSE sent to the panel
    OverlayMode m_mode = OverlayMode::Bottom;
    OverlayContent m_content;
    std::function<float()> m_levelSource;
    std::function<void(OverlayAction)> m_onAction;
    gfx::Theme m_theme;

    OverlayAction m_hot = OverlayAction::None;      // under the mouse
    OverlayAction m_pressed = OverlayAction::None;  // mouse button went down on it
    bool m_hovered = false;       // the user moved the mouse onto the panel
    bool m_hideDeferred = false;  // a hide waits for the mouse to leave
    POINT m_cursorAtShow = {};    // a panel appearing under a still cursor isn't "hovered"

    Phase m_phase = Phase::Hidden;
    ULONGLONG m_phaseStart = 0;
    float m_opacity = 0.0f;       // current
    float m_opacityFrom = 0.0f;   // at the start of the current fade
    float m_level = 0.0f;         // smoothed microphone level
    UINT m_timerInterval = 0;     // current animation timer period, 0 = stopped

    UINT m_dpi = 96;
    POINT m_origin = {};  // window position when fully shown
    float m_slide = 0.0f; // slide offset in pixels for the current frame

    gfx::Dib m_dib;
    ComPtr<ID2D1DCRenderTarget> m_target;
    ComPtr<ID2D1SolidColorBrush> m_brush;
    ComPtr<IDWriteTextFormat> m_titleFormat;
    ComPtr<IDWriteTextFormat> m_subtitleFormat;
    ComPtr<IDWriteTextFormat> m_statusFormat;
    ComPtr<IDWriteTextFormat> m_glyphFormat;
    ComPtr<IDWriteTextFormat> m_smallGlyphFormat;
};
