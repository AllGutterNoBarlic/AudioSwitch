#include "Overlay.h"

#include "Demo.h"
#include "Util.h"

#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace {

constexpr wchar_t kClassName[] = L"AudioSwitch.Overlay";

// Layout, in device-independent pixels.
constexpr float kPanelW = 340.0f;
constexpr float kMargin = 16.0f;  // transparent room around the panel for the shadow
constexpr float kPadX = 14.0f;
constexpr float kTop = 6.0f;
constexpr float kRowH = 54.0f;
constexpr float kStatusH = 40.0f;
constexpr float kBottom = 4.0f;
constexpr float kPanelH = kTop + 2 * kRowH + 1 + kStatusH + kBottom;
constexpr float kRadius = 8.0f;
constexpr float kScreenGap = 28.0f;  // distance from the taskbar / top of the screen
constexpr float kCircle = 36.0f;
constexpr float kGearSize = 30.0f;
constexpr UINT kHideAfterLeaveMs = 500;  // once the mouse leaves a panel that was due to hide

constexpr float RowTop(int index) {
    return kMargin + kTop + index * kRowH;
}
constexpr float StatusTop() {
    return kMargin + kTop + 2 * kRowH + 1.0f;
}
constexpr float ContentRight() {
    return kMargin + kPanelW - kPadX;
}

D2D1_RECT_F RowRect(int index) {
    return D2D1::RectF(kMargin + 6.0f, RowTop(index) + 3.0f, kMargin + kPanelW - 6.0f, RowTop(index) + kRowH - 3.0f);
}

D2D1_RECT_F GearRect() {
    // Lines up with the check mark on the device rows.
    const float cx = ContentRight() - 10.0f;
    const float cy = StatusTop() + kStatusH / 2.0f;
    return D2D1::RectF(cx - kGearSize / 2, cy - kGearSize / 2, cx + kGearSize / 2, cy + kGearSize / 2);
}

bool Contains(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

constexpr UINT_PTR kAnimTimer = 1;
constexpr UINT_PTR kHideTimer = 2;
constexpr float kFadeInMs = 150.0f;
constexpr float kFadeOutMs = 180.0f;
constexpr float kSlideDip = 10.0f;

D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float a) {
    c.a *= a;
    return c;
}

}  // namespace

Overlay::~Overlay() {
    Destroy();
}

bool Overlay::Create(HINSTANCE instance, HWND appWindow) {
    m_appWindow = appWindow;
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    // Not WS_EX_TRANSPARENT: the rows and the gear take clicks. Fully
    // transparent pixels (around the panel) still let clicks through.
    m_hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClassName, kAppName,
                             WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, this);
    if (!m_hwnd) return false;

    const wchar_t* ui = gfx::UiFont();
    m_titleFormat = gfx::CreateTextFormat(ui, 14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    m_subtitleFormat = gfx::CreateTextFormat(ui, 12.0f);
    m_statusFormat = gfx::CreateTextFormat(ui, 12.5f);
    m_glyphFormat = gfx::CreateTextFormat(gfx::IconFont(), 16.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
    m_smallGlyphFormat =
        gfx::CreateTextFormat(gfx::IconFont(), 14.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
    m_theme = gfx::CurrentTheme();
    return m_titleFormat && m_subtitleFormat && m_statusFormat && m_glyphFormat && m_smallGlyphFormat;
}

void Overlay::Destroy() {
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    ReleaseSurface();
    m_phase = Phase::Hidden;
}

LRESULT CALLBACK Overlay::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }
    auto* self = reinterpret_cast<Overlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && self->m_hwnd == hwnd) return self->HandleMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT Overlay::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_TIMER:
            if (wp == kAnimTimer) {
                OnAnimationTick();
                return 0;
            }
            if (wp == kHideTimer) {
                KillTimer(m_hwnd, kHideTimer);
                if (m_hovered)
                    DeferHide();
                else
                    HideNow();
                return 0;
            }
            break;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_MOUSEMOVE:
            OnMouseMove(lp);
            return 0;
        case WM_MOUSELEAVE:
            OnMouseLeave();
            return 0;
        case WM_LBUTTONDOWN:
            if (m_phase == Phase::FadingOut || m_phase == Phase::Hidden) return 0;
            // A click without moving first still means the pointer is here:
            // keep the panel up while it stays.
            if (!m_hovered) StartHover();
            m_pressed = HitTest(lp);
            if (m_pressed != OverlayAction::None) SetCapture(m_hwnd);
            Render();
            Present();
            return 0;
        case WM_LBUTTONUP: {
            const OverlayAction pressed = m_pressed;
            m_pressed = OverlayAction::None;
            if (GetCapture() == m_hwnd) ReleaseCapture();
            const OverlayAction action = pressed != OverlayAction::None && HitTest(lp) == pressed
                                             ? pressed
                                             : OverlayAction::None;
            if (m_phase != Phase::Hidden) {
                Render();
                Present();
            }
            // Last: the handler may show, update or hide this panel.
            if (action != OverlayAction::None && m_onAction) m_onAction(action);
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, m_hot != OverlayAction::None ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_CLOSE:
            // taskkill (without /f) asks the topmost window, which is this
            // one, to close. Close the app rather than just the panel.
            if (m_appWindow) PostMessageW(m_appWindow, WM_CLOSE, 0, 0);
            return 0;
        case WM_DPICHANGED:
            return 0;  // sized by hand in PlaceOnMonitor()
        default:
            break;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}

void Overlay::Show(const OverlayContent& content) {
    if (!m_hwnd || !m_titleFormat || !m_subtitleFormat || !m_statusFormat || !m_glyphFormat || !m_smallGlyphFormat) return;
    m_content = content;
    KillTimer(m_hwnd, kHideTimer);
    m_hideDeferred = false;

    if (m_phase == Phase::Hidden) {
        m_theme = gfx::CurrentTheme();
        GetCursorPos(&m_cursorAtShow);
        m_hovered = false;
        m_hot = m_pressed = OverlayAction::None;
        PlaceOnMonitor();
        m_opacity = 0.0f;
        m_level = 0.0f;
        StartFade(Phase::FadingIn);
        Render();
        Present();
        // Re-assert topmost each time: other topmost windows may have come up.
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
    } else {
        if (m_phase == Phase::FadingOut) StartFade(Phase::FadingIn);
        Render();
        Present();
    }
    UpdateTimers();
}

void Overlay::Update(const OverlayContent& content) {
    if (!m_hwnd || m_phase == Phase::Hidden) return;
    m_content = content;
    Render();
    Present();
    UpdateTimers();
}

void Overlay::HideAfter(UINT milliseconds) {
    if (!m_hwnd || m_phase == Phase::Hidden || m_phase == Phase::FadingOut) return;
    if (milliseconds == 0) {
        KillTimer(m_hwnd, kHideTimer);
        if (m_hovered)
            DeferHide();
        else
            HideNow();
        return;
    }
    SetTimer(m_hwnd, kHideTimer, milliseconds, nullptr);
}

void Overlay::DeferHide() {
    // The panel was due to close but the mouse is on it: wait for it to
    // leave. Whatever was live (listening) is over, so stop showing it.
    m_hideDeferred = true;
    if (m_content.status == OverlayStatus::Listening || m_content.showMeter) {
        if (m_content.status == OverlayStatus::Listening) {
            m_content.status = OverlayStatus::None;
            m_content.statusText.clear();
        }
        m_content.showMeter = false;
        Render();
        Present();
        UpdateTimers();
    }
}

void Overlay::HideNow() {
    if (!m_hwnd) return;
    KillTimer(m_hwnd, kHideTimer);
    m_hideDeferred = false;
    m_hovered = false;
    m_hot = m_pressed = OverlayAction::None;
    if (GetCapture() == m_hwnd) ReleaseCapture();
    if (m_phase == Phase::Hidden || m_phase == Phase::FadingOut) return;
    StartFade(Phase::FadingOut);
    UpdateTimers();
}

OverlayAction Overlay::HitTest(LPARAM clientPos) const {
    const float scale = m_dpi / 96.0f;
    const float x = static_cast<float>(GET_X_LPARAM(clientPos)) / scale;
    const float y = static_cast<float>(GET_Y_LPARAM(clientPos)) / scale;
    if (Contains(GearRect(), x, y)) return OverlayAction::OpenSettings;
    if (Contains(RowRect(0), x, y)) return OverlayAction::SwitchOutput;
    if (Contains(RowRect(1), x, y)) return OverlayAction::SwitchInput;
    return OverlayAction::None;
}

void Overlay::OnMouseMove(LPARAM clientPos) {
    if (m_phase == Phase::Hidden || m_phase == Phase::FadingOut) return;
    if (!m_hovered) {
        // Windows sends a mouse move when a window appears under a cursor
        // that hasn't moved. Only a real move means the user came here.
        POINT pt = {};
        GetCursorPos(&pt);
        if (pt.x == m_cursorAtShow.x && pt.y == m_cursorAtShow.y) return;
        StartHover();
    }
    SetHot(HitTest(clientPos));
}

void Overlay::StartHover() {
    m_hovered = true;
    TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, m_hwnd, 0};
    TrackMouseEvent(&track);
}

void Overlay::Reposition() {
    if (m_phase == Phase::Hidden) return;
    PlaceOnMonitor();
    Render();
    Present();
}

void Overlay::OnMouseLeave() {
    m_hovered = false;
    SetHot(OverlayAction::None);
    if (m_hideDeferred) {
        m_hideDeferred = false;
        SetTimer(m_hwnd, kHideTimer, kHideAfterLeaveMs, nullptr);
    }
}

void Overlay::SetHot(OverlayAction hot) {
    if (hot == m_hot) return;
    m_hot = hot;
    if (m_phase == Phase::Hidden) return;
    Render();
    Present();
}

void Overlay::OnThemeChanged() {
    m_theme = gfx::CurrentTheme();
    if (m_phase != Phase::Hidden) {
        Render();
        Present();
    }
}

void Overlay::StartFade(Phase phase) {
    m_phase = phase;
    m_phaseStart = GetTickCount64();
    m_opacityFrom = m_opacity;
}

void Overlay::UpdateTimers() {
    const bool fading = m_phase == Phase::FadingIn || m_phase == Phase::FadingOut;
    const bool live = (m_phase == Phase::FadingIn || m_phase == Phase::Shown) &&
                      (m_content.showMeter || m_content.status == OverlayStatus::Listening);
    const UINT interval = fading ? 16 : (live ? 33 : 0);
    if (interval == m_timerInterval) return;
    if (interval)
        SetTimer(m_hwnd, kAnimTimer, interval, nullptr);
    else
        KillTimer(m_hwnd, kAnimTimer);
    m_timerInterval = interval;
}

void Overlay::OnAnimationTick() {
    if (m_phase == Phase::Hidden) return;  // a tick already queued when it hid
    const float scale = m_dpi / 96.0f;
    const float elapsed = static_cast<float>(GetTickCount64() - m_phaseStart);
    bool redraw = false;

    if (m_phase == Phase::FadingIn) {
        const float t = std::min(1.0f, elapsed / kFadeInMs);
        const float eased = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
        m_opacity = m_opacityFrom + (1.0f - m_opacityFrom) * eased;
        const float direction = m_mode == OverlayMode::Top ? -1.0f : 1.0f;
        m_slide = (1.0f - eased) * kSlideDip * scale * direction * (1.0f - m_opacityFrom);
        if (t >= 1.0f) {
            m_phase = Phase::Shown;
            m_slide = 0.0f;
        }
    } else if (m_phase == Phase::FadingOut) {
        const float t = std::min(1.0f, elapsed / kFadeOutMs);
        m_opacity = m_opacityFrom * (1.0f - t * t);
        m_slide = 0.0f;
        if (t >= 1.0f) {
            m_phase = Phase::Hidden;
            m_opacity = 0.0f;
            ShowWindow(m_hwnd, SW_HIDE);
            ReleaseSurface();  // nothing kept around while hidden
            UpdateTimers();
            return;
        }
    }

    if (m_content.showMeter || m_content.status == OverlayStatus::Listening) {
        if (m_content.showMeter && m_levelSource) {
            const float raw = m_levelSource();
            m_level = std::max(raw, m_level * 0.80f);
        }
        redraw = true;
    }
    if (redraw) Render();
    Present();
    UpdateTimers();
}

void Overlay::PlaceOnMonitor() {
    HMONITOR monitor = nullptr;
    if (HWND fg = GetForegroundWindow()) monitor = MonitorFromWindow(fg, MONITOR_DEFAULTTONULL);
    if (!monitor) {
        POINT pt = {};
        GetCursorPos(&pt);
        monitor = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    }
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(monitor, &mi);
    UINT dpiX = 96, dpiY = 96;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) dpiX = 96;
    m_dpi = dpiX;
#ifdef AUDIOSWITCH_DEMO
    m_dpi = demo::OverlayDpi(m_dpi);
#endif

    const float scale = m_dpi / 96.0f;
    const int width = static_cast<int>(std::ceil((kPanelW + 2 * kMargin) * scale));
    const int height = static_cast<int>(std::ceil((kPanelH + 2 * kMargin) * scale));
    const RECT& work = mi.rcWork;
    m_origin.x = work.left + (work.right - work.left - width) / 2;
    const int margin = static_cast<int>(std::lround(kMargin * scale));
    const int gap = static_cast<int>(std::lround(kScreenGap * scale));
    if (m_mode == OverlayMode::Top)
        m_origin.y = work.top + gap - margin;
    else
        m_origin.y = work.bottom - gap - height + margin;
    m_slide = 0.0f;
}

bool Overlay::EnsureSurface() {
    const float scale = m_dpi / 96.0f;
    const int width = static_cast<int>(std::ceil((kPanelW + 2 * kMargin) * scale));
    const int height = static_cast<int>(std::ceil((kPanelH + 2 * kMargin) * scale));
    if (!m_dib.Matches(width, height) && !m_dib.Create(width, height)) return false;
    if (!m_target) {
        m_target = gfx::CreateDcTarget();
        if (!m_target) return false;
        m_brush.Reset();
    }
    if (!m_brush && FAILED(m_target->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0), &m_brush))) return false;
    return true;
}

void Overlay::ReleaseSurface() {
    m_brush.Reset();
    m_target.Reset();
    m_dib.Release();
}

void Overlay::Render() {
    if (!EnsureSurface()) return;
    RECT rc = {0, 0, m_dib.Width(), m_dib.Height()};
    if (FAILED(m_target->BindDC(m_dib.Dc(), &rc))) return;
    m_target->SetDpi(static_cast<float>(m_dpi), static_cast<float>(m_dpi));

    ID2D1RenderTarget* rt = m_target.Get();
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    const D2D1_RECT_F panel = D2D1::RectF(kMargin, kMargin, kMargin + kPanelW, kMargin + kPanelH);

    // Soft shadow: stacked translucent rounded rects (no blur effect needed).
    for (int i = m_theme.highContrast ? 0 : 6; i >= 1; --i) {
        const float spread = i * 2.0f;
        m_brush->SetColor(D2D1::ColorF(0, 0, 0, m_theme.light ? 0.020f : 0.040f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(panel.left - spread, panel.top - spread + 3.0f,
                                                               panel.right + spread, panel.bottom + spread + 3.0f),
                                                   kRadius + spread, kRadius + spread),
                                 m_brush.Get());
    }

    m_brush->SetColor(m_theme.panel);
    rt->FillRoundedRectangle(D2D1::RoundedRect(panel, kRadius, kRadius), m_brush.Get());
    m_brush->SetColor(m_theme.border);
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(panel.left + 0.5f, panel.top + 0.5f, panel.right - 0.5f, panel.bottom - 0.5f),
                          kRadius - 0.5f, kRadius - 0.5f),
        m_brush.Get(), 1.0f);

    DrawRow(rt, m_content.output, RowTop(0), OverlayAction::SwitchOutput);
    DrawRow(rt, m_content.input, RowTop(1), OverlayAction::SwitchInput);

    const float dividerY = StatusTop() - 0.5f;
    m_brush->SetColor(m_theme.divider);
    rt->DrawLine(D2D1::Point2F(kMargin + kPadX, dividerY), D2D1::Point2F(kMargin + kPanelW - kPadX, dividerY),
                 m_brush.Get(), 1.0f);

    DrawStatus(rt, StatusTop());

    // Settings gear, bottom right.
    const D2D1_RECT_F gear = GearRect();
    DrawHover(rt, gear, OverlayAction::OpenSettings);
    const wchar_t gearGlyph = glyph::Settings;
    m_brush->SetColor(m_hot == OverlayAction::OpenSettings ? m_theme.text : m_theme.textSecondary);
    rt->DrawText(&gearGlyph, 1, m_smallGlyphFormat.Get(), gear, m_brush.Get());

    if (rt->EndDraw() == D2DERR_RECREATE_TARGET) {
        m_brush.Reset();
        m_target.Reset();
    }
    GdiFlush();
}

void Overlay::DrawHover(ID2D1RenderTarget* rt, const D2D1_RECT_F& rect, OverlayAction action) {
    if (m_hot != action) return;
    if (m_theme.highContrast) {  // an outline, as contrast themes show hover
        const D2D1_RECT_F inner = D2D1::RectF(rect.left + 0.5f, rect.top + 0.5f, rect.right - 0.5f, rect.bottom - 0.5f);
        m_brush->SetColor(m_theme.accent);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(inner, 6.0f, 6.0f), m_brush.Get(), m_pressed == action ? 2.0f : 1.0f);
        return;
    }
    const float strength = m_pressed == action ? 0.5f : 1.0f;
    m_brush->SetColor(m_theme.light ? D2D1::ColorF(0, 0, 0, 0.04f / strength) : D2D1::ColorF(1, 1, 1, 0.05f / strength));
    rt->FillRoundedRectangle(D2D1::RoundedRect(rect, 6.0f, 6.0f), m_brush.Get());
}

void Overlay::DrawRow(ID2D1RenderTarget* rt, const OverlayRow& row, float top, OverlayAction action) {
    DrawHover(rt, RowRect(action == OverlayAction::SwitchOutput ? 0 : 1), action);
    const float x0 = kMargin + kPadX;
    const float cy = top + kRowH / 2.0f;
    const float r = kCircle / 2.0f;

    m_brush->SetColor(row.highlight ? m_theme.accent : m_theme.subtle);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x0 + r, cy), r, r), m_brush.Get());
    if (row.glyph) {
        m_brush->SetColor(row.highlight ? m_theme.onAccent : m_theme.text);
        rt->DrawText(&row.glyph, 1, m_glyphFormat.Get(), D2D1::RectF(x0, cy - r, x0 + kCircle, cy + r), m_brush.Get());
    }

    const float textLeft = x0 + kCircle + 12.0f;
    const float right = kMargin + kPanelW - kPadX;
    const float textRight = row.highlight ? right - 26.0f : right;

    m_brush->SetColor(m_theme.text);
    if (row.subtitle.empty()) {
        rt->DrawText(row.title.c_str(), static_cast<UINT32>(row.title.size()), m_titleFormat.Get(),
                     D2D1::RectF(textLeft, cy - 11.0f, textRight, cy + 11.0f), m_brush.Get());
    } else {
        rt->DrawText(row.title.c_str(), static_cast<UINT32>(row.title.size()), m_titleFormat.Get(),
                     D2D1::RectF(textLeft, top + 7.0f, textRight, top + 28.0f), m_brush.Get());
        m_brush->SetColor(m_theme.textSecondary);
        rt->DrawText(row.subtitle.c_str(), static_cast<UINT32>(row.subtitle.size()), m_subtitleFormat.Get(),
                     D2D1::RectF(textLeft, top + 28.0f, textRight, top + 46.0f), m_brush.Get());
    }

    if (row.highlight) {
        const wchar_t check = glyph::Check;
        m_brush->SetColor(m_theme.accent);
        rt->DrawText(&check, 1, m_smallGlyphFormat.Get(), D2D1::RectF(right - 20.0f, cy - 10.0f, right, cy + 10.0f),
                     m_brush.Get());
    }
}

void Overlay::DrawStatus(ID2D1RenderTarget* rt, float top) {
    if (m_content.status == OverlayStatus::None && m_content.statusText.empty()) return;
    const float x0 = kMargin + kPadX;
    const float cy = top + kStatusH / 2.0f;
    const float right = GearRect().left - 6.0f;  // the gear sits at the far right

    wchar_t icon = glyph::Info;
    D2D1_COLOR_F color = m_theme.textSecondary;
    switch (m_content.status) {
        case OverlayStatus::Listening: {
            icon = glyph::Microphone;
            // Gentle pulse so it's obviously live.
            const float t = static_cast<float>(GetTickCount64() % 1400) / 1400.0f;
            color = WithAlpha(m_theme.accent, 0.6f + 0.4f * (0.5f + 0.5f * std::cos(t * 6.2831853f)));
            break;
        }
        case OverlayStatus::Success: icon = glyph::Check; color = m_theme.accent; break;
        case OverlayStatus::Warning: icon = glyph::Warning; color = m_theme.warning; break;
        case OverlayStatus::Error: icon = glyph::Error; color = m_theme.error; break;
        default: break;
    }
    m_brush->SetColor(color);
    rt->DrawText(&icon, 1, m_smallGlyphFormat.Get(), D2D1::RectF(x0, cy - 12.0f, x0 + kCircle, cy + 12.0f),
                 m_brush.Get());

    const bool meter = m_content.showMeter;
    const float textLeft = x0 + kCircle + 12.0f;
    const float textRight = meter ? right - 34.0f : right;
    m_brush->SetColor(m_content.status == OverlayStatus::Listening ? m_theme.textSecondary : m_theme.text);
    rt->DrawText(m_content.statusText.c_str(), static_cast<UINT32>(m_content.statusText.size()), m_statusFormat.Get(),
                 D2D1::RectF(textLeft, cy - 11.0f, textRight, cy + 11.0f), m_brush.Get());

    if (meter) {
        // Five bars, lit by level in dB (-48 dB .. -12 dB).
        const float db = 20.0f * std::log10(std::max(m_level, 1e-5f));
        const float lit = std::clamp((db + 48.0f) / 36.0f * 5.0f, 0.0f, 5.0f);
        const float heights[5] = {6.0f, 9.0f, 12.0f, 15.0f, 18.0f};
        const float barW = 3.0f, gap = 3.0f;
        float x = right - 5 * barW - 4 * gap;
        for (int i = 0; i < 5; ++i) {
            const float h = heights[i];
            const bool on = lit > static_cast<float>(i) + 0.15f;
            m_brush->SetColor(on                    ? m_theme.accent
                              : m_theme.highContrast ? m_theme.divider
                                                     : WithAlpha(m_theme.textSecondary, 0.35f));
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(x, cy + 9.0f - h, x + barW, cy + 9.0f), barW / 2, barW / 2),
                m_brush.Get());
            x += barW + gap;
        }
    }
}

void Overlay::Present() {
    if (!m_hwnd || !m_dib.Dc()) return;
    POINT dst = {m_origin.x, m_origin.y + static_cast<LONG>(std::lround(m_slide))};
#ifdef AUDIOSWITCH_DEMO
    // Recording the panel for the README: keep it off the screen.
    if (demo::OverlayFrame(m_dib.Bits(), m_dib.Width(), m_dib.Height(), std::clamp(m_opacity, 0.0f, 1.0f),
                           dst.y - m_origin.y))
        dst = {-32000, -32000};
#endif
    SIZE size = {m_dib.Width(), m_dib.Height()};
    POINT src = {0, 0};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, static_cast<BYTE>(std::lround(std::clamp(m_opacity, 0.0f, 1.0f) * 255.0f)),
                           AC_SRC_ALPHA};
    UpdateLayeredWindow(m_hwnd, nullptr, &dst, &size, m_dib.Dc(), &src, 0, &blend, ULW_ALPHA);
}
