#include "SettingsWindow.h"

#include "SettingsAccessibility.h"

#include "App.h"
#include "DeviceCycle.h"
#include "Hotkey.h"
#include "KittenVoice.h"
#include "Util.h"
#include "Version.h"
#include "resource.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace {

constexpr wchar_t kClassName[] = L"AudioSwitch.Settings";
constexpr wchar_t kTitle[] = L"AudioSwitch Settings";
constexpr DWORD kStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME | WS_CLIPCHILDREN;
constexpr UINT kMsgEndEdit = WM_APP + 1;
constexpr UINT kMsgA11yActivate = WM_APP + 2;  // run what a screen reader asked for (see A11yQueueActivate)
constexpr UINT kMsgChooseVoice = WM_APP + 3;   // open the voice menu, from the message loop
constexpr UINT_PTR kEditSubclassId = 1;

// Layout, in DIPs.
constexpr float kWidth = 560.0f;
constexpr float kPage = 20.0f;  // space left and right of the cards
constexpr float kTopPad = 4.0f;
constexpr float kHeaderH = 40.0f;
constexpr float kDeviceRowH = 36.0f;
constexpr float kListPad = 4.0f;
constexpr float kRowH = 48.0f;
constexpr float kRowTallH = 60.0f;
constexpr float kCardRadius = 6.0f;
constexpr float kRadius = 4.0f;
constexpr float kInset = 16.0f;
constexpr float kFieldW = 236.0f;
constexpr float kNameLeft = 74.0f;  // device name, from the row's left edge
constexpr float kMinHeight = 320.0f;
constexpr float kMaxHeight = 1040.0f;
constexpr float kWheelStep = 60.0f;

// DWM attributes newer than some SDK headers.
constexpr DWORD kDwmUseImmersiveDarkMode = 20;
constexpr DWORD kDwmCaptionColor = 35;

D2D1_COLOR_F Rgb(UINT32 rgb, float a = 1.0f) {
    return D2D1::ColorF(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, a);
}
D2D1_COLOR_F White(float a) { return D2D1::ColorF(1.0f, 1.0f, 1.0f, a); }
D2D1_COLOR_F Black(float a) { return D2D1::ColorF(0.0f, 0.0f, 0.0f, a); }
D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float a) {
    c.a *= a;
    return c;
}

// `c` blended over an opaque background, as a GDI color.
COLORREF ToColorRef(D2D1_COLOR_F c, D2D1_COLOR_F over = D2D1::ColorF(0, 0, 0)) {
    auto channel = [&](float fg, float bg) {
        return static_cast<BYTE>(std::lround(std::clamp(fg * c.a + bg * (1.0f - c.a), 0.0f, 1.0f) * 255.0f));
    };
    return RGB(channel(c.r, over.r), channel(c.g, over.g), channel(c.b, over.b));
}

D2D1_RECT_F Inflate(D2D1_RECT_F r, float d) {
    return D2D1::RectF(r.left - d, r.top - d, r.right + d, r.bottom + d);
}

bool Contains(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

bool Has(const std::vector<std::wstring>& list, const std::wstring& value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

UINT HeldModifiers() {
    UINT mods = 0;
    if ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) mods |= MOD_WIN;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
    if (GetKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;
    if (GetKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;
    return mods;
}

std::wstring WindowText(HWND hwnd) {
    const int len = GetWindowTextLengthW(hwnd);
    std::wstring text(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(hwnd, text.data(), len + 1);
    text.resize(static_cast<size_t>(len));
    return text;
}

std::vector<std::wstring> ParseWords(const std::wstring& text) {
    std::vector<std::wstring> out;
    for (const auto& w : util::Split(text, L',')) {
        std::wstring lower = util::ToLower(w);
        if (!Has(out, lower)) out.push_back(lower);
    }
    return out;
}

int SoundIndex(SoundMode mode) {
    return mode == SoundMode::Speech ? 1 : mode == SoundMode::Off ? 2 : 0;
}
int PanelIndex(OverlayMode mode) {
    return mode == OverlayMode::Top ? 1 : mode == OverlayMode::Off ? 2 : 0;
}

// Words on screen, shared with what a screen reader says. Indexes follow the
// Toggle and Segment enums and the shortcut order (hold, playback, microphone).
constexpr const wchar_t* kShortcutTitles[] = {L"Show panel and listen", L"Switch playback", L"Switch microphone"};
constexpr wchar_t kHoldDescription[] = L"Hold to talk, or tap to listen for 5 seconds";
constexpr wchar_t kRecordingHint[] = L"Press the keys you want. Backspace removes it, Esc cancels.";
constexpr const wchar_t* kWordTitles[] = {L"Words for playback", L"Words for microphone"};
constexpr const wchar_t* kToggleTitles[] = {L"Voice commands", L"Switch calls too", L"Start with Windows",
                                            L"Natural voice"};
// Natural voice's description is its status (NaturalVoice::Status).
constexpr const wchar_t* kToggleDescriptions[] = {L"Works offline, with Windows speech recognition",
                                                  L"Also change the device apps use for calls", L"", L""};
constexpr const wchar_t* kSegmentTitles[] = {L"Sound", L"Panel"};
constexpr const wchar_t* kSegmentOptions[2][3] = {{L"Chime", L"Say name", L"None"}, {L"Bottom", L"Top", L"Off"}};
constexpr wchar_t kLinkText[] = L"Windows sound settings";
constexpr wchar_t kVoiceTitle[] = L"Speaking voice";  // not just "Voice": that's the voice commands' section
// Link targets: b is unused.
constexpr int kLinkSoundSettings = 0;
constexpr int kLinkRemoveVoice = 1;

std::wstring RemoveVoiceText(uint64_t bytes, bool failed) {
    const std::wstring size =
        bytes < 1000000 ? std::wstring(L"under 1 MB")
                        : util::Printf(L"%llu MB", static_cast<unsigned long long>((bytes + 500000) / 1000000));
    return (failed ? L"Couldn't delete all of the natural voice's files. Try again (" : L"Delete the natural voice's files (") +
           size + L")";
}

}  // namespace

// ---------------------------------------------------------------------------
// Lifetime
// ---------------------------------------------------------------------------

SettingsWindow::SettingsWindow(App& app, HINSTANCE instance, HWND notifyWnd)
    : m_app(app), m_instance(instance), m_notifyWnd(notifyWnd), m_a11yLink(std::make_shared<SettingsWindow*>(this)) {}

SettingsWindow::~SettingsWindow() {
    *m_a11yLink = nullptr;  // screen reader elements still held elsewhere now fail cleanly
    if (m_hwnd) DestroyWindow(m_hwnd);
    if (m_editFont) DeleteObject(m_editFont);
    if (m_editBrush) DeleteObject(m_editBrush);
    if (m_iconSmall) DestroyIcon(m_iconSmall);
}

bool SettingsWindow::Open(bool welcome) {
    m_welcome = welcome;

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = m_instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(m_instance, MAKEINTRESOURCEW(IDI_APP));
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);  // fails harmlessly when already registered

    const wchar_t* ui = gfx::UiFont();
    m_body = gfx::CreateTextFormat(ui, 14.0f);
    m_bodyStrong = gfx::CreateTextFormat(ui, 14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    m_caption = gfx::CreateTextFormat(ui, 12.0f);
    m_keycap = gfx::CreateTextFormat(ui, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    m_center = gfx::CreateTextFormat(ui, 14.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
    m_glyph = gfx::CreateTextFormat(gfx::IconFont(), 16.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
    m_glyphSmall =
        gfx::CreateTextFormat(gfx::IconFont(), 12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
    m_wrap = gfx::CreateTextFormat(ui, 13.0f);
    m_captionWrap = gfx::CreateTextFormat(ui, 12.0f);
    if (!m_body || !m_bodyStrong || !m_caption || !m_keycap || !m_center || !m_glyph || !m_glyphSmall || !m_wrap ||
        !m_captionWrap)
        return false;
    m_wrap->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    m_captionWrap->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    m_captionWrap->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    m_wrap->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    const DWRITE_TRIMMING noTrimming = {DWRITE_TRIMMING_GRANULARITY_NONE, 0, 0};
    m_wrap->SetTrimming(&noTrimming, nullptr);

    LoadPalette();
    RebuildRows();
    m_startupEnabled = startup::IsEnabled();

    // Open on the monitor the mouse is on, as tall as the content allows.
    POINT pt = {};
    GetCursorPos(&pt);
    HMONITOR monitor = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(monitor, &mi);
    UINT dpiX = 96, dpiY = 96;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) dpiX = 96;
    m_dpi = dpiX;
    m_clientW = static_cast<int>(std::lround(kWidth * Scale()));
    Build(nullptr);  // measures the content

    const RECT& work = mi.rcWork;
    const float available = (work.bottom - work.top) / Scale() * 0.88f;
    const float height = std::clamp(m_contentHeight, kMinHeight, std::max(kMinHeight, std::min(available, kMaxHeight)));
    RECT rc = {0, 0, m_clientW, static_cast<int>(std::lround(height * Scale()))};
    AdjustWindowRectExForDpi(&rc, kStyle, FALSE, 0, m_dpi);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    const int x = work.left + (work.right - work.left - w) / 2;
    const int y = work.top + std::max(0L, (work.bottom - work.top - h) / 2);

    m_hwnd = CreateWindowExW(0, kClassName, kTitle, kStyle, x, y, w, h, nullptr, nullptr, m_instance, this);
    if (!m_hwnd) return false;
    ApplyWindowTheme();
    if (SUCCEEDED(LoadIconMetric(m_instance, MAKEINTRESOURCEW(IDI_APP), LIM_SMALL, &m_iconSmall)))
        SendMessageW(m_hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(m_iconSmall));

    ShowWindow(m_hwnd, SW_SHOWNORMAL);
    BringToFront();
    return true;
}

void SettingsWindow::BringToFront() {
    if (!m_hwnd) return;
    if (IsIconic(m_hwnd)) ShowWindow(m_hwnd, SW_RESTORE);
    SetForegroundWindow(m_hwnd);
}

void SettingsWindow::Refresh() {
    // Called from App, outside this window's message handling: tell a screen
    // reader what changed (a device's name, voice turned off from the tray).
    const bool watch = m_a11yRoot && m_hwnd && UiaClientsAreListening();
    A11yState before;
    if (watch) before = CaptureA11yState();
    // Rows are addressed by position, and a device that went away shifts the
    // ones below it: keep focus, hover, a press and a rename on their device.
    Target* const targets[] = {&m_editTarget, &m_focus, &m_hot, &m_pressed};
    std::wstring ids[std::size(targets)];
    for (size_t i = 0; i < std::size(targets); ++i) {
        const Target& t = *targets[i];
        if ((t.kind == Kind::Device || t.kind == Kind::Rename) && t.b < static_cast<int>(m_rows[t.a].size()))
            ids[i] = m_rows[t.a][static_cast<size_t>(t.b)].device.id;
    }
    RebuildRows();
    for (size_t i = 0; i < std::size(targets); ++i) {
        Target& t = *targets[i];
        if (t.kind != Kind::Device && t.kind != Kind::Rename) continue;
        const auto& rows = m_rows[t.a];
        auto it = std::find_if(rows.begin(), rows.end(), [&](const DeviceRow& r) { return r.device.id == ids[i]; });
        if (it != rows.end()) {
            t.b = static_cast<int>(it - rows.begin());
        } else if (&t == &m_editTarget) {
            if (m_edit) FinishEdit(false);  // the device is gone
        } else {
            t = {};
        }
    }
    m_startupEnabled = startup::IsEnabled();
    Invalidate();
    if (watch && m_hwnd) RaiseA11yEvents(before);
}

// ---------------------------------------------------------------------------
// Model
// ---------------------------------------------------------------------------

void SettingsWindow::RebuildRows() {
    const Settings& s = m_app.GetSettings();
    for (int flow = 0; flow < 2; ++flow) {
        const auto& active = flow == 0 ? m_app.Outputs() : m_app.Inputs();
        const auto& cycle = flow == 0 ? s.outputCycle : s.inputCycle;
        std::vector<DeviceRow> rows;
        auto add = [&](const std::wstring& id) {
            if (std::any_of(rows.begin(), rows.end(), [&](const DeviceRow& r) { return r.device.id == id; })) return;
            auto it = std::find_if(active.begin(), active.end(), [&](const AudioDevice& d) { return d.id == id; });
            if (it != active.end()) {
                rows.push_back({*it, true});
                return;
            }
            // Ticked but unplugged: keep it, so it isn't forgotten.
            AudioDevice d;
            if (Has(cycle, id) && m_app.LookupDevice(id, d)) rows.push_back({d, false});
        };
        for (const auto& row : m_rows[flow]) add(row.device.id);  // keep the order on screen
        for (const auto& id : cycle) add(id);                     // the first time: ticked devices first
        for (const auto& d : active) add(d.id);
        m_rows[flow] = std::move(rows);
    }
}

bool SettingsWindow::Apply(const std::function<void(Settings&)>& change, std::wstring* errorSlot) {
    Settings s = m_app.GetSettings();
    change(s);
    std::wstring error;
    const bool ok = m_app.ApplySettings(s, error);
    if (errorSlot) *errorSlot = ok ? std::wstring() : error;
    Invalidate();
    return ok;
}

void SettingsWindow::ToggleDevice(int flow, int index) {
    if (flow < 0 || flow > 1 || index < 0 || index >= static_cast<int>(m_rows[flow].size())) return;
    const std::vector<DeviceRow> rows = m_rows[flow];
    const std::wstring id = rows[static_cast<size_t>(index)].device.id;
    Apply(
        [&](Settings& s) {
            auto& cycle = flow == 0 ? s.outputCycle : s.inputCycle;
            const bool ticked = Has(cycle, id);
            // The cycle follows the order on screen.
            std::vector<std::wstring> next;
            for (const auto& row : rows) {
                const std::wstring& rid = row.device.id;
                if (rid == id ? !ticked : Has(cycle, rid)) next.push_back(rid);
            }
            cycle = std::move(next);
        },
        nullptr);
}

void SettingsWindow::FlipToggle(int which) {
    switch (which) {
        case kToggleVoice:
            Apply([](Settings& s) { s.voiceEnabled = !s.voiceEnabled; }, nullptr);
            break;
        case kToggleCalls:
            Apply([](Settings& s) { s.switchCommunications = !s.switchCommunications; }, nullptr);
            break;
        case kToggleNatural:
            // Turning it on downloads it the first time; App says a name once it is ready.
            Apply([](Settings& s) { s.naturalVoice = !s.naturalVoice; }, nullptr);
            break;
        case kToggleStartup: {
            const bool want = !m_startupEnabled;
            if (startup::SetEnabled(want)) {
                m_startupEnabled = want;
                m_startupError.clear();
            } else {
                m_startupError = L"Windows didn't allow this change.";
            }
            Invalidate();
            break;
        }
        default:
            break;
    }
}

void SettingsWindow::SelectSegment(int which, int option) {
    if (which == kSegmentSound) {
        const SoundMode mode = option == 1 ? SoundMode::Speech : option == 2 ? SoundMode::Off : SoundMode::Chime;
        Apply([&](Settings& s) { s.sound = mode; }, nullptr);
        m_app.PreviewSound(mode);  // let the choice be heard
    } else {
        const OverlayMode mode = option == 1 ? OverlayMode::Top : option == 2 ? OverlayMode::Off : OverlayMode::Bottom;
        Apply([&](Settings& s) { s.overlay = mode; }, nullptr);
    }
}

void SettingsWindow::SetHotkey(int which, const Hotkey& key) {
    Apply(
        [&](Settings& s) {
            Hotkey& slot = which == 0 ? s.holdHotkey : which == 1 ? s.outputHotkey : s.inputHotkey;
            slot = key;
        },
        &m_shortcutError);
}

void SettingsWindow::Activate(const Target& target, bool fromKeyboard) {
    switch (target.kind) {
        case Kind::Device:
            m_focus = target;
            ToggleDevice(target.a, target.b);
            break;
        case Kind::Rename:
            m_focus = {Kind::Device, target.a, target.b};
            BeginEdit(target);
            break;
        case Kind::Hotkey:
            m_focus = target;
            if (m_recording == target.a)
                StopRecording();
            else
                StartRecording(target.a);
            break;
        case Kind::Toggle:
            m_focus = target;
            FlipToggle(target.a);
            break;
        case Kind::Field:
            if (!m_app.GetSettings().voiceEnabled) break;  // unavailable while voice is off
            m_focus = target;
            BeginEdit(target);
            break;
        case Kind::Segment: {
            m_focus = {Kind::Segment, target.a, 0};
            const Settings& s = m_app.GetSettings();
            const int current = target.a == kSegmentSound ? SoundIndex(s.sound) : PanelIndex(s.overlay);
            const int option = fromKeyboard ? (current + 1) % 3 : target.b;
            if (option >= 0) SelectSegment(target.a, option);  // again on the chosen sound: hear it again
            break;
        }
        case Kind::Choice:
            m_focus = target;
            PostMessageW(m_hwnd, kMsgChooseVoice, 0, 0);
            break;
        case Kind::Link:
            m_focus = target;
            if (target.a == kLinkRemoveVoice) {
                m_removeFailed = !m_app.RemoveNaturalVoice();
                if (!m_removeFailed) {
                    // The link is gone: focus what it was about.
                    const bool speech = m_app.GetSettings().sound == SoundMode::Speech;
                    m_focus = speech ? Target{Kind::Toggle, kToggleNatural, 0} : Target{Kind::Segment, kSegmentSound, 0};
                }
                EnsureLayout();
                if (const Hit* hit = FindHit(m_focus)) EnsureVisible(hit->rect);
                UpdateHot();
                Invalidate();
                break;
            }
            ShellExecuteW(m_hwnd, L"open", L"ms-settings:sound", nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case Kind::WelcomeClose:
            m_welcome = false;
            Invalidate();
            break;
        default:
            break;
    }
}

// ---------------------------------------------------------------------------
// Shortcut recording
// ---------------------------------------------------------------------------

void SettingsWindow::StartRecording(int which) {
    FinishEdit(true);
    if (m_recording == which) return;
    StopRecording();
    m_recording = which;
    m_recordMods = 0;
    m_recordHint.clear();
    m_shortcutError.clear();
    m_app.SuspendHotkeys();  // so the current shortcut can be typed here
    // Started by a screen reader or voice control, the window may be in the
    // background: bring it forward so the keys come here, and so leaving it
    // gives the shortcuts back.
    SetForegroundWindow(m_hwnd);
    SetFocus(m_hwnd);
    Invalidate();
}

void SettingsWindow::StopRecording() {
    if (m_recording < 0) return;
    m_recording = -1;
    m_recordMods = 0;
    m_recordHint.clear();
    m_app.ResumeHotkeys();
    Invalidate();
}

void SettingsWindow::OnRecordKey(UINT vk) {
    if (vk == VK_PROCESSKEY || vk == VK_PACKET) return;
    const UINT mods = HeldModifiers();
    if (Hotkey::IsModifierKey(vk)) {
        m_recordMods = mods;
        m_recordHint.clear();
        Invalidate();
        return;
    }
    if (mods == 0 && vk == VK_ESCAPE) {
        StopRecording();
        return;
    }
    if ((mods == 0 || mods == MOD_SHIFT) && vk == VK_TAB) {
        StopRecording();
        MoveFocus(mods == 0 ? 1 : -1);
        return;
    }
    const int which = m_recording;
    if (mods == 0 && (vk == VK_BACK || vk == VK_DELETE)) {
        StopRecording();
        SetHotkey(which, {});
        return;
    }
    if (!Hotkey::IsAllowed(mods, vk)) {
        m_recordHint = L"Add Ctrl, Alt or Win to that key.";
        Invalidate();
        return;
    }
    StopRecording();
    SetHotkey(which, Hotkey{mods, vk});
}

// ---------------------------------------------------------------------------
// Inline text editing
// ---------------------------------------------------------------------------

void SettingsWindow::BeginEdit(const Target& target) {
    FinishEdit(true);
    StopRecording();
    const Settings& s = m_app.GetSettings();
    std::wstring text;
    int limit = 200;
    if (target.kind == Kind::Field) {
        text = util::Join(target.a == 0 ? s.outputWords : s.inputWords, L", ");
    } else if (target.kind == Kind::Rename) {
        if (target.a < 0 || target.a > 1 || target.b < 0 || target.b >= static_cast<int>(m_rows[target.a].size()))
            return;
        const AudioDevice& d = m_rows[target.a][static_cast<size_t>(target.b)].device;
        auto nick = s.nicknames.find(d.id);
        text = nick != s.nicknames.end() && !nick->second.empty()
                   ? nick->second
                   : m_app.DefaultDeviceName(d, target.a == 0 ? Flow::Output : Flow::Input);
        limit = 60;
    } else {
        return;
    }

    if (!m_editFont || m_editFontDpi != m_dpi) {
        if (m_editFont) DeleteObject(m_editFont);
        LOGFONTW lf = {};
        lf.lfHeight = -MulDiv(14, static_cast<int>(m_dpi), 96);
        lf.lfWeight = FW_NORMAL;
        lf.lfCharSet = DEFAULT_CHARSET;
        lf.lfQuality = CLEARTYPE_QUALITY;
        wcscpy_s(lf.lfFaceName, gfx::UiFont());
        m_editFont = CreateFontIndirectW(&lf);
        // GDI may not know the variable font by that name; check what we got.
        HDC dc = GetDC(m_hwnd);
        HGDIOBJ old = SelectObject(dc, m_editFont);
        wchar_t face[LF_FACESIZE] = {};
        GetTextFaceW(dc, LF_FACESIZE, face);
        SelectObject(dc, old);
        ReleaseDC(m_hwnd, dc);
        if (_wcsicmp(face, lf.lfFaceName) != 0) {
            DeleteObject(m_editFont);
            wcscpy_s(lf.lfFaceName, L"Segoe UI");
            m_editFont = CreateFontIndirectW(&lf);
        }
        m_editFontDpi = m_dpi;
    }

    m_edit = CreateWindowExW(0, L"EDIT", text.c_str(), WS_CHILD | ES_AUTOHSCROLL, 0, 0, 0, 0, m_hwnd, nullptr,
                             m_instance, nullptr);
    if (!m_edit) return;
    m_editTarget = target;
    ++m_editGeneration;
    SendMessageW(m_edit, WM_SETFONT, reinterpret_cast<WPARAM>(m_editFont), FALSE);
    SendMessageW(m_edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    SendMessageW(m_edit, EM_LIMITTEXT, static_cast<WPARAM>(limit), 0);
    SetWindowSubclass(m_edit, EditProc, kEditSubclassId, reinterpret_cast<DWORD_PTR>(this));
    // Only for a screen reader: naming it loads the accessibility runtime.
    if (m_a11yRoot || ScreenReaderRunning()) {
        SetAccessibleName(m_edit, target.kind == Kind::Field ? std::wstring(kWordTitles[target.a == 0 ? 0 : 1])
                                                             : L"Name for this device");
        m_editNamed = true;
    }

    Build(nullptr);  // finds where the text goes
    const Target row = target.kind == Kind::Rename ? Target{Kind::Device, target.a, target.b} : target;
    if (const Hit* hit = FindHit(row)) EnsureVisible(hit->rect);
    PositionEdit();
    ShowWindow(m_edit, SW_SHOW);
    SetFocus(m_edit);
    SendMessageW(m_edit, EM_SETSEL, 0, -1);
    Invalidate();
}

void SettingsWindow::PositionEdit() {
    if (!m_edit) return;
    HDC dc = GetDC(m_edit);
    HGDIOBJ old = SelectObject(dc, m_editFont);
    TEXTMETRICW tm = {};
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(m_edit, dc);

    const float scale = Scale();
    const int left = static_cast<int>(std::lround(m_editRect.left * scale));
    const int right = static_cast<int>(std::lround(m_editRect.right * scale));
    const int cy = static_cast<int>(std::lround(((m_editRect.top + m_editRect.bottom) / 2.0f - m_scroll) * scale));
    const RECT want = {left, cy - tm.tmHeight / 2, left + std::max(1, right - left), cy - tm.tmHeight / 2 + tm.tmHeight};
    RECT have = {};
    GetWindowRect(m_edit, &have);
    MapWindowPoints(nullptr, m_hwnd, reinterpret_cast<POINT*>(&have), 2);
    if (EqualRect(&want, &have)) return;
    SetWindowPos(m_edit, nullptr, want.left, want.top, want.right - want.left, want.bottom - want.top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

void SettingsWindow::PostEndEdit(EndEdit how) {
    if (m_hwnd) PostMessageW(m_hwnd, kMsgEndEdit, static_cast<WPARAM>(how), static_cast<LPARAM>(m_editGeneration));
}

void SettingsWindow::FinishEdit(bool commit) {
    if (!m_edit) return;
    const std::wstring text = WindowText(m_edit);
    HWND edit = m_edit;
    const Target target = m_editTarget;
    m_edit = nullptr;
    m_editTarget = {};
    if (GetFocus() == edit && !m_closing) SetFocus(m_hwnd);
    if (std::exchange(m_editNamed, false)) ClearAccessibleName(edit);
    DestroyWindow(edit);

    if (commit && target.kind == Kind::Field)
        CommitWords(target.a, text);
    else if (commit && target.kind == Kind::Rename)
        CommitNickname(target.a, target.b, text);
    Invalidate();
}

void SettingsWindow::CommitWords(int which, const std::wstring& text) {
    const auto words = ParseWords(text);
    Apply(
        [&](Settings& s) {
            auto& list = which == 0 ? s.outputWords : s.inputWords;
            if (!words.empty())
                list = words;
            else
                list = which == 0 ? Settings::DefaultOutputWords() : Settings::DefaultInputWords();  // cleared
        },
        nullptr);
}

void SettingsWindow::CommitNickname(int flow, int index, const std::wstring& text) {
    if (flow < 0 || flow > 1 || index < 0 || index >= static_cast<int>(m_rows[flow].size())) return;
    const AudioDevice& d = m_rows[flow][static_cast<size_t>(index)].device;
    const std::wstring id = d.id;
    const std::wstring defaultName = m_app.DefaultDeviceName(d, flow == 0 ? Flow::Output : Flow::Input);
    const std::wstring nickname = util::Trim(text);
    Apply(
        [&](Settings& s) {
            if (nickname.empty() || nickname == defaultName)
                s.nicknames.erase(id);
            else
                s.nicknames[id] = nickname;
        },
        nullptr);
}

SettingsWindow::DeviceLabels SettingsWindow::LabelsFor(int flow, int index) const {
    DeviceLabels out;
    if (flow < 0 || flow > 1 || index < 0 || index >= static_cast<int>(m_rows[flow].size())) return out;
    const DeviceRow& row = m_rows[flow][static_cast<size_t>(index)];
    const Settings& s = m_app.GetSettings();
    const Flow f = flow == 0 ? Flow::Output : Flow::Input;
    const std::wstring defaultName = m_app.DefaultDeviceName(row.device, f);
    auto nick = s.nicknames.find(row.device.id);
    const bool hasNickname = nick != s.nicknames.end() && !nick->second.empty();
    out.name = hasNickname ? nick->second : defaultName;
    if (!row.connected)
        out.detail = L"Not connected";
    else if (hasNickname)
        out.detail = defaultName;
    else if (defaultName == row.device.name)
        out.detail = CleanAdapterName(row.device.adapter);
    else if (defaultName != row.device.fullName)
        out.detail = row.device.name;  // named by its hardware, so show what Windows calls it
    if (util::EqualsNoCase(out.detail, out.name)) out.detail.clear();
    out.connected = row.connected;
    out.current = row.connected && row.device.id == m_app.DefaultId(f);
    out.ticked = Has(flow == 0 ? s.outputCycle : s.inputCycle, row.device.id);
    return out;
}

LRESULT CALLBACK SettingsWindow::EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
    auto* self = reinterpret_cast<SettingsWindow*>(ref);
    switch (msg) {
        case WM_KEYDOWN:
            if (wp == VK_RETURN) {
                self->PostEndEdit(kEndCommit);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                self->PostEndEdit(kEndCancel);
                return 0;
            }
            if (wp == VK_TAB) {
                self->PostEndEdit((GetKeyState(VK_SHIFT) & 0x8000) ? kEndCommitPrev : kEndCommitNext);
                return 0;
            }
            break;
        case WM_CHAR:
            if (wp == L'\r' || wp == L'\t' || wp == 0x1B) return 0;  // no beep
            break;
        case WM_KILLFOCUS:
            self->PostEndEdit(kEndCommit);
            break;
        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, EditProc, kEditSubclassId);
            break;
        default:
            break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Layout and drawing
// ---------------------------------------------------------------------------

void SettingsWindow::Build(ID2D1RenderTarget* rt) {
    m_hits.clear();
    const Settings& s = m_app.GetSettings();
    const float width = m_clientW / Scale();
    const float left = kPage;
    const float right = width - kPage;
    float y = kTopPad;

    if (m_welcome) y = BuildWelcome(rt, left, right, y);

    // Devices
    y = Header(rt, L"Playback", left, y);
    y = BuildDevices(rt, 0, left, right, y);
    y = Header(rt, L"Microphone", left, y);
    y = BuildDevices(rt, 1, left, right, y);
    y = Caption(rt, L"“Switch” goes through the ticked devices, or all of them if none are ticked.", m_c.text2, left,
                right, y);

    // Shortcuts
    y = Header(rt, L"Shortcuts", left, y);
    {
        const std::vector<float> heights = {kRowTallH, kRowH, kRowH};
        float h = 0;
        for (float v : heights) h += v;
        Card(rt, D2D1::RectF(left, y, right, y + h), heights);
        float top = y;
        for (int i = 0; i < 3; ++i) {
            const D2D1_RECT_F row = D2D1::RectF(left, top, right, top + heights[static_cast<size_t>(i)]);
            const float cy = (row.top + row.bottom) / 2;
            HotkeyControl(rt, i, right - kInset, cy);
            const float controlLeft = m_hits.back().rect.left;
            RowLabel(rt, D2D1::RectF(row.left, row.top, controlLeft - 12, row.bottom), kShortcutTitles[i],
                     i == 0 ? kHoldDescription : L"", m_c.text2, true);
            top = row.bottom;
        }
        y += h;
        // A failed change first, then a shortcut another app has taken.
        const std::wstring& error = !m_shortcutError.empty() ? m_shortcutError : m_app.HotkeyError();
        if (m_recording >= 0)
            y = Caption(rt, m_recordHint.empty() ? std::wstring(kRecordingHint) : m_recordHint, m_c.text2, left,
                        right, y);
        else if (!error.empty())
            y = Caption(rt, error, m_c.error, left, right, y);
    }

    // Voice
    y = Header(rt, L"Voice", left, y);
    {
        const std::wstring error = s.voiceEnabled ? m_app.VoiceError() : std::wstring();
        const std::vector<float> heights = {kRowTallH, kRowH, kRowH};
        float h = 0;
        for (float v : heights) h += v;
        Card(rt, D2D1::RectF(left, y, right, y + h), heights);

        D2D1_RECT_F row = D2D1::RectF(left, y, right, y + heights[0]);
        ToggleControl(rt, kToggleVoice, s.voiceEnabled, right - kInset, (row.top + row.bottom) / 2);
        RowLabel(rt, D2D1::RectF(row.left, row.top, m_hits.back().rect.left - 12, row.bottom),
                 kToggleTitles[kToggleVoice], error.empty() ? kToggleDescriptions[kToggleVoice] : error,
                 error.empty() ? m_c.text2 : m_c.error, true);

        for (int i = 0; i < 2; ++i) {
            row = D2D1::RectF(left, row.bottom, right, row.bottom + heights[static_cast<size_t>(i + 1)]);
            FieldControl(rt, i, util::Join(i == 0 ? s.outputWords : s.inputWords, L", "), s.voiceEnabled,
                         right - kInset, (row.top + row.bottom) / 2);
            RowLabel(rt, D2D1::RectF(row.left, row.top, right - kInset - kFieldW - 12, row.bottom), kWordTitles[i],
                     L"", m_c.text2, s.voiceEnabled);
        }
        y += h;
    }

    // General
    y = Header(rt, L"General", left, y);
    {
        // "Natural voice" only matters when names are said, and its voice
        // only when it's on.
        const bool speech = s.sound == SoundMode::Speech;
        const bool naturalOn = speech && s.naturalVoice;
        std::vector<float> heights = {kRowH, kRowH, kRowTallH, kRowH};
        if (speech) heights.insert(heights.begin() + 1, kRowTallH);
        if (naturalOn) heights.insert(heights.begin() + 2, kRowH);
        float h = 0;
        for (float v : heights) h += v;
        Card(rt, D2D1::RectF(left, y, right, y + h), heights);
        size_t next = 0;

        D2D1_RECT_F row = D2D1::RectF(left, y, right, y + heights[next++]);
        SegmentControl(rt, kSegmentSound, SoundIndex(s.sound), right - kInset, (row.top + row.bottom) / 2);
        RowLabel(rt, D2D1::RectF(row.left, row.top, right - 300, row.bottom), kSegmentTitles[kSegmentSound], L"",
                 m_c.text2, true);

        const NaturalVoice& natural = m_app.GetNaturalVoice();
        if (speech) {
            row = D2D1::RectF(left, row.bottom, right, row.bottom + heights[next++]);
            ToggleControl(rt, kToggleNatural, s.naturalVoice, right - kInset, (row.top + row.bottom) / 2);
            const float controlLeft = m_hits.back().rect.left;
            RowLabel(rt, D2D1::RectF(row.left, row.top, controlLeft - 12, row.bottom), kToggleTitles[kToggleNatural],
                     natural.Status(), natural.StatusIsError() ? m_c.error : m_c.text2, true);
            if (rt && naturalOn && natural.GetState() == NaturalVoice::State::Downloading) {
                // How far the download is, under its status line.
                // Like Windows' progress bar: a thin rail, a thicker bar.
                const float railRight = std::min(controlLeft - 24, row.left + 300);
                const D2D1_RECT_F rail = D2D1::RectF(row.left + kInset, row.bottom - 7.5f, railRight, row.bottom - 6.5f);
                Fill(rt, rail, 0.5f, m_c.highContrast ? m_c.divider : m_c.controlStrong);
                const float done = rail.left + (rail.right - rail.left) * static_cast<float>(natural.Progress());
                if (done > rail.left) Fill(rt, D2D1::RectF(rail.left, row.bottom - 8.5f, done, row.bottom - 5.5f), 1.5f, m_c.accent);
            }
        }
        if (naturalOn) {
            row = D2D1::RectF(left, row.bottom, right, row.bottom + heights[next++]);
            ChoiceControl(rt, right - kInset, (row.top + row.bottom) / 2);
            RowLabel(rt, D2D1::RectF(row.left, row.top, m_hits.back().rect.left - 12, row.bottom), kVoiceTitle, L"",
                     m_c.text2, true);
        }

        row = D2D1::RectF(left, row.bottom, right, row.bottom + heights[next++]);
        SegmentControl(rt, kSegmentPanel, PanelIndex(s.overlay), right - kInset, (row.top + row.bottom) / 2);
        RowLabel(rt, D2D1::RectF(row.left, row.top, right - 300, row.bottom), kSegmentTitles[kSegmentPanel], L"",
                 m_c.text2, true);

        row = D2D1::RectF(left, row.bottom, right, row.bottom + heights[next++]);
        ToggleControl(rt, kToggleCalls, s.switchCommunications, right - kInset, (row.top + row.bottom) / 2);
        RowLabel(rt, D2D1::RectF(row.left, row.top, m_hits.back().rect.left - 12, row.bottom),
                 kToggleTitles[kToggleCalls], kToggleDescriptions[kToggleCalls], m_c.text2, true);

        row = D2D1::RectF(left, row.bottom, right, row.bottom + heights[next++]);
        ToggleControl(rt, kToggleStartup, m_startupEnabled, right - kInset, (row.top + row.bottom) / 2);
        RowLabel(rt, D2D1::RectF(row.left, row.top, m_hits.back().rect.left - 12, row.bottom),
                 kToggleTitles[kToggleStartup], kToggleDescriptions[kToggleStartup], m_c.text2, true);
        y += h;
        if (naturalOn && !natural.Advice().empty()) y = Caption(rt, natural.Advice(), m_c.error, left, right, y);
        // Its files stay when it's turned off; here is how to get the space back.
        if (naturalOn || natural.FilesSize() == 0) m_removeFailed = false;
        if (!naturalOn && natural.FilesSize() > 0)
            y = LinkCaption(rt, RemoveVoiceText(natural.FilesSize(), m_removeFailed), {Kind::Link, kLinkRemoveVoice, 0},
                            left, y);
        if (!m_startupError.empty()) y = Caption(rt, m_startupError, m_c.error, left, right, y);
    }

    // Footer: version, and a way to the Windows sound settings.
    y += 12;
    const D2D1_RECT_F versionRect = D2D1::RectF(left + 2, y, left + 200, y + 20);
    AddText(Kind::Note, L"AudioSwitch " AUDIOSWITCH_VERSION_WSTR, versionRect);
    Text(rt, L"AudioSwitch " AUDIOSWITCH_VERSION_WSTR, m_caption.Get(), versionRect, m_c.text3);
    const std::wstring link = kLinkText;
    const float linkW = TextWidth(m_caption.Get(), link);
    const D2D1_RECT_F linkRect = D2D1::RectF(right - linkW - 2, y, right - 2, y + 20);
    const Target linkTarget{Kind::Link, kLinkSoundSettings, 0};
    AddHit(linkTarget, linkRect, true);
    Text(rt, link, m_caption.Get(), linkRect, m_c.accentText);
    if (rt && m_hot == linkTarget) Fill(rt, D2D1::RectF(linkRect.left, y + 16, linkRect.right, y + 17), 0, m_c.accentText);
    FocusRing(rt, linkTarget, linkRect, 2.0f);
    y += 20 + 16;

    m_contentHeight = y;
    m_layoutDirty = false;
}

float SettingsWindow::BuildWelcome(ID2D1RenderTarget* rt, float left, float right, float y) {
    y += 12;
    const Hotkey& hold = m_app.GetSettings().holdHotkey;
    std::wstring message = L"Tick the devices you switch between. ";
    message += hold.IsSet() ? L"Then hold " + hold.ToDisplay() + L" and say “switch”."
                            : std::wstring(L"Then switch from the tray icon.");
    const float textLeft = left + 48;
    const float textRight = right - 48;
    ComPtr<IDWriteTextLayout> layout;
    float textH = 18.0f;
    if (SUCCEEDED(gfx::DWrite()->CreateTextLayout(message.c_str(), static_cast<UINT32>(message.size()), m_wrap.Get(),
                                                  textRight - textLeft, 200.0f, &layout))) {
        DWRITE_TEXT_METRICS m = {};
        layout->GetMetrics(&m);
        textH = m.height;
    }
    const float h = 14 + 20 + 2 + textH + 14;
    const D2D1_RECT_F box = D2D1::RectF(left, y, right, y + h);
    const D2D1_RECT_F close = D2D1::RectF(right - 40, y + 8, right - 8, y + 40);
    AddText(Kind::Heading, L"Welcome to AudioSwitch", D2D1::RectF(textLeft, y + 14, textRight, y + 34));
    AddText(Kind::Note, message, D2D1::RectF(textLeft, y + 36, textRight, y + 36 + textH));
    AddHit({Kind::WelcomeClose, 0, 0}, close, false);
    if (rt) {
        Fill(rt, box, kCardRadius, m_c.card);
        Fill(rt, box, kCardRadius, WithAlpha(m_c.accent, 0.10f));
        Stroke(rt, box, kCardRadius, m_c.cardStroke);
        Text(rt, std::wstring(1, glyph::Info), m_glyph.Get(), D2D1::RectF(left + 14, y + 14, left + 34, y + 34),
             m_c.accent);
        Text(rt, L"Welcome to AudioSwitch", m_bodyStrong.Get(), D2D1::RectF(textLeft, y + 14, textRight, y + 34),
             m_c.text);
        if (layout) {
            m_brush->SetColor(m_c.text);
            rt->DrawTextLayout(D2D1::Point2F(textLeft, y + 36), layout.Get(), m_brush.Get());
        }
        const bool hot = m_hot.kind == Kind::WelcomeClose;
        if (hot) Hover(rt, close, kRadius, false);
        Text(rt, L"\xE711", m_glyphSmall.Get(), close, hot ? m_c.text : m_c.text2);
    }
    return y + h + 4;
}

float SettingsWindow::BuildDevices(ID2D1RenderTarget* rt, int flow, float left, float right, float y) {
    const auto& rows = m_rows[flow];
    const float h = kListPad * 2 + static_cast<float>(std::max<size_t>(rows.size(), 1)) * kDeviceRowH;
    Card(rt, D2D1::RectF(left, y, right, y + h), {});
    if (rows.empty()) {
        const wchar_t* empty = flow == 0 ? L"No playback devices found" : L"No microphones found";
        const D2D1_RECT_F rect = D2D1::RectF(left + kInset, y + kListPad, right - kInset, y + kListPad + kDeviceRowH);
        AddText(Kind::Note, empty, rect);
        Text(rt, empty, m_body.Get(), rect, m_c.text3);
    }
    for (size_t i = 0; i < rows.size(); ++i) {
        const float top = y + kListPad + static_cast<float>(i) * kDeviceRowH;
        BuildDeviceRow(rt, flow, static_cast<int>(i), D2D1::RectF(left + kListPad, top, right - kListPad, top + kDeviceRowH));
    }
    return y + h;
}

void SettingsWindow::BuildDeviceRow(ID2D1RenderTarget* rt, int flow, int index, D2D1_RECT_F rect) {
    const DeviceRow& row = m_rows[flow][static_cast<size_t>(index)];
    const Flow f = flow == 0 ? Flow::Output : Flow::Input;
    const Target target{Kind::Device, flow, index};
    const Target rename{Kind::Rename, flow, index};
    const bool renaming = m_edit && m_editTarget == rename;
    const bool hot = (IsHot(Kind::Device, flow, index) || IsHot(Kind::Rename, flow, index)) && !renaming;
    const bool focused = IsFocused(target) && m_keyboardCues;
    const float cy = (rect.top + rect.bottom) / 2;

    AddHit(target, rect, true);
    const D2D1_RECT_F pencil = D2D1::RectF(rect.right - 38, cy - 14, rect.right - 8, cy + 14);
    const bool showPencil = hot || focused;
    if (showPencil) AddHit(rename, pencil, false);  // after the row, so it wins the hit test

    const DeviceLabels labels = LabelsFor(flow, index);
    const std::wstring& name = labels.name;
    const std::wstring& detail = labels.detail;

    float textRight = rect.right - 46;
    const float nameLeft = rect.left + kNameLeft;
    if (labels.current) {
        const float w = TextWidth(m_caption.Get(), L"Current");
        Text(rt, L"Current", m_caption.Get(), D2D1::RectF(textRight - w, cy - 9, textRight + 1, cy + 9),
             m_c.highContrast ? m_c.text : m_c.accentText);
        textRight -= w + 12;
    }
    if (renaming) m_editRect = D2D1::RectF(nameLeft, cy - 14, textRight - 8, cy + 14);
    if (!rt) return;

    if (hot || m_pressed == target) Hover(rt, rect, kRadius, m_pressed == target);
    Checkbox(rt, D2D1::RectF(rect.left + 12, cy - 10, rect.left + 32, cy + 10), labels.ticked, hot);
    Text(rt, std::wstring(1, App::DeviceGlyph(row.device, f)), m_glyph.Get(),
         D2D1::RectF(rect.left + 42, cy - 10, rect.left + 62, cy + 10), row.connected ? m_c.text2 : m_c.textDisabled);

    if (renaming) {
        const D2D1_RECT_F box = D2D1::RectF(nameLeft - 8, cy - 15, textRight, cy + 15);
        Fill(rt, box, kRadius, m_c.field);
        Stroke(rt, box, kRadius, m_c.controlStroke);
        Fill(rt, D2D1::RectF(box.left + 1, box.bottom - 2, box.right - 1, box.bottom), 0, m_c.accent);
    } else {
        const float nameW = std::min(TextWidth(m_body.Get(), name), textRight - nameLeft);
        Text(rt, name, m_body.Get(), D2D1::RectF(nameLeft, cy - 10, nameLeft + nameW + 2, cy + 10),
             row.connected ? m_c.text : m_c.text2);
        const float detailLeft = nameLeft + nameW + 8;
        if (!detail.empty() && textRight - detailLeft > 40)
            Text(rt, detail, m_caption.Get(), D2D1::RectF(detailLeft, cy - 9, textRight, cy + 9), m_c.text3);
    }

    if (showPencil) {
        const bool pencilHot = IsHot(Kind::Rename, flow, index);
        if (pencilHot) Hover(rt, pencil, kRadius, m_pressed == rename);
        Text(rt, std::wstring(1, glyph::Edit), m_glyphSmall.Get(), pencil, pencilHot ? m_c.text : m_c.text2);
    }
    FocusRing(rt, target, rect, kRadius);
}

float SettingsWindow::Header(ID2D1RenderTarget* rt, const wchar_t* text, float left, float y) {
    const D2D1_RECT_F rect = D2D1::RectF(left + 2, y + 16, left + 400, y + 36);
    AddText(Kind::Heading, text, rect);
    Text(rt, text, m_bodyStrong.Get(), rect, m_c.text);
    return y + kHeaderH;
}

float SettingsWindow::Caption(ID2D1RenderTarget* rt, const std::wstring& text, D2D1_COLOR_F color, float left,
                              float right, float y) {
    // As many lines as it needs: advice is often longer than the window is wide.
    float textH = 18.0f;
    ComPtr<IDWriteTextLayout> layout;
    if (SUCCEEDED(gfx::DWrite()->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), m_captionWrap.Get(),
                                                  right - left - 2, 400.0f, &layout))) {
        DWRITE_TEXT_METRICS m = {};
        layout->GetMetrics(&m);
        textH = std::max(textH, std::ceil(m.height));
    }
    const D2D1_RECT_F rect = D2D1::RectF(left + 2, y + 6, right, y + 6 + textH);
    AddText(Kind::Note, text, rect);
    Text(rt, text, m_captionWrap.Get(), rect, color);
    return y + 8 + textH;
}

void SettingsWindow::Card(ID2D1RenderTarget* rt, D2D1_RECT_F rect, const std::vector<float>& rowHeights) {
    if (!rt) return;
    Fill(rt, rect, kCardRadius, m_c.card);
    Stroke(rt, rect, kCardRadius, m_c.cardStroke);
    float y = rect.top;
    for (size_t i = 0; i + 1 < rowHeights.size(); ++i) {
        y += rowHeights[i];
        Fill(rt, D2D1::RectF(rect.left + 1, y - 0.5f, rect.right - 1, y + 0.5f), 0, m_c.divider);
    }
}

void SettingsWindow::RowLabel(ID2D1RenderTarget* rt, D2D1_RECT_F row, const wchar_t* title,
                              const std::wstring& description, D2D1_COLOR_F descriptionColor, bool enabled) {
    if (!rt) return;
    const float x = row.left + kInset;
    const float cy = (row.top + row.bottom) / 2;
    const D2D1_COLOR_F titleColor = enabled ? m_c.text : m_c.textDisabled;
    if (description.empty()) {
        Text(rt, title, m_body.Get(), D2D1::RectF(x, cy - 10, row.right, cy + 10), titleColor);
    } else {
        Text(rt, title, m_body.Get(), D2D1::RectF(x, cy - 19, row.right, cy + 1), titleColor);
        Text(rt, description, m_caption.Get(), D2D1::RectF(x, cy + 1, row.right, cy + 19),
             enabled ? descriptionColor : m_c.textDisabled);
    }
}

void SettingsWindow::HotkeyControl(ID2D1RenderTarget* rt, int which, float right, float cy) {
    const Settings& s = m_app.GetSettings();
    const Hotkey& key = which == 0 ? s.holdHotkey : which == 1 ? s.outputHotkey : s.inputHotkey;
    const bool recording = m_recording == which;

    std::vector<std::wstring> keys;
    std::wstring placeholder;
    if (recording) {
        keys = Hotkey::ModifierNames(m_recordMods);
        if (keys.empty())
            placeholder = L"Press keys";
        else
            keys.push_back(L"…");
    } else if (key.IsSet()) {
        keys = key.DisplayParts();
    } else {
        placeholder = L"Not set";
    }

    constexpr float capH = 26.0f, gap = 4.0f, pad = 5.0f;
    std::vector<float> widths;
    float contentW = 0;
    for (const auto& k : keys) {
        widths.push_back(std::max(28.0f, TextWidth(m_keycap.Get(), k) + 16.0f));
        contentW += widths.back();
    }
    if (!keys.empty()) contentW += gap * static_cast<float>(keys.size() - 1);
    if (!placeholder.empty()) contentW = TextWidth(m_body.Get(), placeholder) + 16.0f;
    const float w = std::max(contentW + pad * 2, 104.0f);
    const D2D1_RECT_F box = D2D1::RectF(right - w, cy - 18, right, cy + 18);
    const Target target{Kind::Hotkey, which, 0};
    AddHit(target, box, true);
    if (!rt) return;

    const bool hot = m_hot == target;
    if (recording) {
        Fill(rt, box, kRadius, m_c.field);
        Stroke(rt, box, kRadius, m_c.accent, 1.5f);
    } else if (!placeholder.empty()) {
        Fill(rt, box, kRadius, m_pressed == target ? m_c.controlPressed : hot ? m_c.controlHover : m_c.control);
        Stroke(rt, box, kRadius, hot && m_c.highContrast ? m_c.accent : m_c.controlStroke);
    } else if (hot) {
        Hover(rt, box, kRadius, m_pressed == target);
    }

    if (!placeholder.empty()) {
        Text(rt, placeholder, m_center.Get(), box, m_c.text2);
    } else {
        float x = box.right - pad - contentW;
        for (size_t i = 0; i < keys.size(); ++i) {
            const D2D1_RECT_F cap = D2D1::RectF(x, cy - capH / 2, x + widths[i], cy + capH / 2);
            Fill(rt, cap, kRadius, m_c.selected);
            Stroke(rt, cap, kRadius, m_c.controlStroke);
            Text(rt, keys[i], m_keycap.Get(), cap, m_c.text);
            x += widths[i] + gap;
        }
    }
    FocusRing(rt, target, box, kRadius);
}

void SettingsWindow::ChoiceControl(ID2D1RenderTarget* rt, float right, float cy) {
    const std::wstring label = voice::VoiceLabel(m_app.GetSettings().naturalVoiceName);
    const float w = std::max(TextWidth(m_body.Get(), label) + 12 + 32, 120.0f);
    const D2D1_RECT_F box = D2D1::RectF(right - w, cy - 16, right, cy + 16);
    const Target target{Kind::Choice, 0, 0};
    AddHit(target, box, true);
    if (!rt) return;
    const bool hot = m_hot == target;
    Fill(rt, box, kRadius, m_pressed == target ? m_c.controlPressed : hot ? m_c.controlHover : m_c.control);
    Stroke(rt, box, kRadius, hot && m_c.highContrast ? m_c.accent : m_c.controlStroke);
    Text(rt, label, m_body.Get(), D2D1::RectF(box.left + 12, cy - 10, box.right - 32, cy + 10), m_c.text);
    Text(rt, L"\xE70D", m_glyphSmall.Get(), D2D1::RectF(box.right - 32, cy - 16, box.right - 4, cy + 16), m_c.text2);
    FocusRing(rt, target, box, kRadius);
}

float SettingsWindow::LinkCaption(ID2D1RenderTarget* rt, const std::wstring& text, const Target& target, float left,
                                  float y) {
    const float w = TextWidth(m_caption.Get(), text);
    const D2D1_RECT_F rect = D2D1::RectF(left + 2, y + 6, left + 2 + w, y + 26);
    AddHit(target, rect, true);
    Text(rt, text, m_caption.Get(), rect, m_c.accentText);
    if (rt && m_hot == target) Fill(rt, D2D1::RectF(rect.left, rect.top + 16, rect.right, rect.top + 17), 0, m_c.accentText);
    FocusRing(rt, target, rect, 2.0f);
    return y + 28;
}

void SettingsWindow::ChooseVoice() {
    if (m_choosingVoice || !m_hwnd) return;  // a second Space or Invoke while it's open
    EnsureLayout();
    const Hit* hit = FindHit({Kind::Choice, 0, 0});
    if (!hit) return;
    // A screen reader or Voice Access can open it while the window is in the
    // background or the button scrolled away: bring both into view first.
    if (GetForegroundWindow() != m_hwnd) SetForegroundWindow(m_hwnd);
    EnsureVisible(hit->rect);
    EnsureLayout();
    hit = FindHit({Kind::Choice, 0, 0});
    if (!hit) return;
    const std::wstring current = m_app.GetSettings().naturalVoiceName;
    const auto voices = voice::Voices();
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    for (size_t i = 0; i < voices.size(); ++i)
        AppendMenuW(menu, MF_STRING | (current == voices[i].id ? MF_CHECKED : MF_UNCHECKED), static_cast<UINT>(i + 1),
                    voices[i].label);
    // Under the button, in screen coordinates.
    const float scale = Scale();
    const bool rightAligned = GetSystemMetrics(SM_MENUDROPALIGNMENT) != 0;
    POINT at = {std::lround((rightAligned ? hit->rect.right : hit->rect.left) * scale),
                std::lround((hit->rect.bottom - m_scroll + 2) * scale)};
    ClientToScreen(m_hwnd, &at);
    // If it has to open upward, it goes above the button, not over it.
    POINT topLeft = {std::lround(hit->rect.left * scale), std::lround((hit->rect.top - m_scroll) * scale)};
    POINT bottomRight = {std::lround(hit->rect.right * scale), std::lround((hit->rect.bottom - m_scroll) * scale)};
    ClientToScreen(m_hwnd, &topLeft);
    ClientToScreen(m_hwnd, &bottomRight);
    TPMPARAMS params = {sizeof(params), {topLeft.x, topLeft.y, bottomRight.x, bottomRight.y}};
    const std::shared_ptr<SettingsWindow*> link = m_a11yLink;
    m_choosingVoice = true;
    const UINT chosen = static_cast<UINT>(TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_TOPALIGN | TPM_VERTICAL | (rightAligned ? TPM_RIGHTALIGN : TPM_LEFTALIGN),
        at.x, at.y, m_hwnd, &params));
    DestroyMenu(menu);
    if (*link != this || !m_hwnd) return;  // closed meanwhile
    m_choosingVoice = false;
    PostMessageW(m_hwnd, WM_NULL, 0, 0);  // as Windows asks after a menu
    if (chosen == 0 || chosen > voices.size()) return;  // no choice
    const std::wstring id = voices[chosen - 1].id;
    if (id == m_app.GetSettings().naturalVoiceName) {
        m_app.PreviewSound(SoundMode::Speech);  // the same voice again: hear it again
        return;
    }
    Apply([&](Settings& s) { s.naturalVoiceName = id; }, nullptr);  // App says the name in it once it's ready
}

void SettingsWindow::ToggleControl(ID2D1RenderTarget* rt, int which, bool on, float right, float cy) {
    const D2D1_RECT_F track = D2D1::RectF(right - 40, cy - 10, right, cy + 10);
    const float labelW = std::max(TextWidth(m_body.Get(), L"On"), TextWidth(m_body.Get(), L"Off"));
    const D2D1_RECT_F label = D2D1::RectF(track.left - 12 - labelW, cy - 10, track.left - 10, cy + 10);
    const Target target{Kind::Toggle, which, 0};
    AddHit(target, D2D1::RectF(label.left - 4, cy - 16, right + 4, cy + 16), true);
    if (!rt) return;

    const bool hot = m_hot == target;
    Text(rt, on ? L"On" : L"Off", m_body.Get(), label, m_c.text);
    const float knob = hot ? 7.0f : 6.0f;
    if (on) {
        Fill(rt, track, 10, hot ? m_c.accentHover : m_c.accent);
        m_brush->SetColor(m_c.onAccent);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(track.right - 10, cy), knob, knob), m_brush.Get());
    } else {
        Fill(rt, track, 10, m_c.controlAlt);
        if (hot) Fill(rt, track, 10, m_c.subtleHover);
        Stroke(rt, track, 10, m_c.controlStrong);
        m_brush->SetColor(m_c.text2);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(track.left + 10, cy), knob, knob), m_brush.Get());
    }
    FocusRing(rt, target, track, 10);
}

void SettingsWindow::FieldControl(ID2D1RenderTarget* rt, int which, const std::wstring& text, bool enabled,
                                  float right, float cy) {
    const D2D1_RECT_F box = D2D1::RectF(right - kFieldW, cy - 16, right, cy + 16);
    const D2D1_RECT_F textRect = D2D1::RectF(box.left + 11, box.top, box.right - 11, box.bottom);
    const Target target{Kind::Field, which, 0};
    const bool editing = m_edit && m_editTarget == target;
    AddHit(target, box, enabled);  // listed even when off, so a screen reader can say it's unavailable
    if (editing) m_editRect = textRect;
    if (!rt) return;

    if (editing) {
        Fill(rt, box, kRadius, m_c.field);
        Stroke(rt, box, kRadius, m_c.controlStroke);
        Fill(rt, D2D1::RectF(box.left + 1, box.bottom - 2, box.right - 1, box.bottom), 0, m_c.accent);
        return;  // the edit control draws the text
    }
    const bool hot = enabled && m_hot == target;
    Fill(rt, box, kRadius, !enabled ? m_c.controlAlt : hot ? m_c.controlHover : m_c.control);
    Stroke(rt, box, kRadius, !enabled && m_c.highContrast ? m_c.textDisabled
                             : hot && m_c.highContrast    ? m_c.accent
                                                          : m_c.controlStroke);
    if (enabled)
        Fill(rt, D2D1::RectF(box.left + kRadius, box.bottom - 1, box.right - kRadius, box.bottom), 0,
             WithAlpha(m_c.controlStrong, 0.7f));
    Text(rt, text, m_body.Get(), textRect, enabled ? m_c.text : m_c.textDisabled);
    FocusRing(rt, target, box, kRadius);
}

void SettingsWindow::SegmentControl(ID2D1RenderTarget* rt, int which, int selected, float right, float cy) {
    const auto& labels = kSegmentOptions[which];
    constexpr size_t count = std::size(kSegmentOptions[0]);
    float optionW = 68.0f;
    for (const wchar_t* l : labels) optionW = std::max(optionW, TextWidth(m_center.Get(), l) + 28.0f);
    const float total = optionW * static_cast<float>(count) + 4.0f;
    const D2D1_RECT_F track = D2D1::RectF(right - total, cy - 16, right, cy + 16);
    AddHit({Kind::Segment, which, -1}, track, false);  // the group, for screen readers; not clickable itself
    if (rt) {
        Fill(rt, track, kRadius + 1, m_c.controlAlt);
        Stroke(rt, track, kRadius + 1, m_c.controlStroke);
    }
    for (size_t i = 0; i < count; ++i) {
        const float x = track.left + 2 + optionW * static_cast<float>(i);
        const D2D1_RECT_F option = D2D1::RectF(x, track.top + 2, x + optionW, track.bottom - 2);
        const Target target{Kind::Segment, which, static_cast<int>(i)};
        AddHit(target, option, i == 0);  // one tab stop; arrow keys move within
        if (!rt) continue;
        const bool isSelected = static_cast<int>(i) == selected;
        if (isSelected) {
            Fill(rt, option, kRadius, m_c.selection);
            Stroke(rt, option, kRadius, m_c.controlStroke);
        } else if (m_hot == target) {
            Hover(rt, option, kRadius, m_pressed == target);
        }
        Text(rt, labels[i], m_center.Get(), option, isSelected ? m_c.selectionText : m_c.text2);
    }
    FocusRing(rt, {Kind::Segment, which, 0}, track, kRadius + 1);
}

void SettingsWindow::Checkbox(ID2D1RenderTarget* rt, D2D1_RECT_F rect, bool checked, bool hot) {
    if (checked) {
        Fill(rt, rect, kRadius, hot ? m_c.accentHover : m_c.accent);
        Text(rt, std::wstring(1, glyph::Check), m_glyphSmall.Get(), rect, m_c.onAccent);
    } else {
        Fill(rt, rect, kRadius, m_c.controlAlt);
        if (hot) Fill(rt, rect, kRadius, m_c.subtleHover);
        Stroke(rt, rect, kRadius, m_c.controlStrong);
    }
}

void SettingsWindow::Hover(ID2D1RenderTarget* rt, D2D1_RECT_F rect, float radius, bool pressed) {
    if (m_c.highContrast)  // contrast themes show hover as an outline in the highlight color
        Stroke(rt, Inflate(rect, -0.5f), radius, m_c.accent, pressed ? 2.0f : 1.0f);
    else
        Fill(rt, rect, radius, pressed ? m_c.subtlePressed : m_c.subtleHover);
}

void SettingsWindow::FocusRing(ID2D1RenderTarget* rt, const Target& target, D2D1_RECT_F rect, float radius) {
    if (!rt || !m_keyboardCues || m_edit || m_recording >= 0 || GetFocus() != m_hwnd || !IsFocused(target)) return;
    Stroke(rt, Inflate(rect, 3.0f), radius + 3.0f, m_c.focus, 2.0f);
}

void SettingsWindow::AddHit(const Target& target, D2D1_RECT_F rect, bool focusable) {
    m_hits.push_back({target, rect, focusable, {}});
}

void SettingsWindow::AddText(Kind kind, const std::wstring& text, D2D1_RECT_F rect) {
    // Keyed by the words, so a heading stays the same element when text
    // above it comes or goes.
    if (text.empty()) return;
    const int key = static_cast<int>(std::hash<std::wstring>{}(text) & 0x7FFFFFFF);
    m_hits.push_back({{kind, key, 0}, rect, false, text});
}

void SettingsWindow::Text(ID2D1RenderTarget* rt, const std::wstring& text, IDWriteTextFormat* format,
                          D2D1_RECT_F rect, D2D1_COLOR_F color) {
    if (!rt || text.empty() || !format) return;
    m_brush->SetColor(color);
    rt->DrawText(text.c_str(), static_cast<UINT32>(text.size()), format, rect, m_brush.Get());
}

float SettingsWindow::TextWidth(IDWriteTextFormat* format, const std::wstring& text) const {
    if (text.empty() || !format || !gfx::DWrite()) return 0.0f;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(gfx::DWrite()->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format, 4096.0f,
                                                100.0f, &layout)))
        return 0.0f;
    DWRITE_TEXT_METRICS m = {};
    layout->GetMetrics(&m);
    return std::ceil(m.widthIncludingTrailingWhitespace);
}

void SettingsWindow::Fill(ID2D1RenderTarget* rt, D2D1_RECT_F rect, float radius, D2D1_COLOR_F color) {
    if (!rt) return;
    m_brush->SetColor(color);
    if (radius > 0)
        rt->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), m_brush.Get());
    else
        rt->FillRectangle(rect, m_brush.Get());
}

void SettingsWindow::Stroke(ID2D1RenderTarget* rt, D2D1_RECT_F rect, float radius, D2D1_COLOR_F color, float width) {
    if (!rt) return;
    m_brush->SetColor(color);
    const float inset = width / 2;
    const D2D1_RECT_F r = D2D1::RectF(rect.left + inset, rect.top + inset, rect.right - inset, rect.bottom - inset);
    rt->DrawRoundedRectangle(D2D1::RoundedRect(r, std::max(0.0f, radius - inset), std::max(0.0f, radius - inset)),
                             m_brush.Get(), width);
}

// ---------------------------------------------------------------------------
// Window
// ---------------------------------------------------------------------------

LRESULT CALLBACK SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        auto* self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    }
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self || self->m_hwnd != hwnd) return DefWindowProcW(hwnd, msg, wp, lp);
    // Once a screen reader is attached, tell it what each message changed.
    // Messages that can't change anything it hears are skipped.
    const bool watch = self->m_a11yRoot && msg != WM_GETOBJECT && msg != WM_PAINT && msg != WM_NCHITTEST &&
                       msg != WM_SETCURSOR && msg != WM_MOUSEMOVE && msg != WM_ERASEBKGND &&
                       msg != WM_DESTROY && msg != WM_NCDESTROY && msg != kMsgA11yActivate &&
                       UiaClientsAreListening();
    if (!watch) return self->HandleMessage(msg, wp, lp);
    const A11yState before = self->CaptureA11yState();
    const std::shared_ptr<SettingsWindow*> link = self->m_a11yLink;
    const LRESULT result = self->HandleMessage(msg, wp, lp);
    if (*link == self && self->m_hwnd == hwnd) self->RaiseA11yEvents(before);
    return result;
}

LRESULT SettingsWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT:
            Paint();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
            m_clientW = LOWORD(lp);
            m_clientH = HIWORD(lp);
            ScrollTo(m_scroll);
            Invalidate();
            return 0;
        case WM_GETMINMAXINFO: {
            // Fixed width; any height.
            const UINT dpi = GetDpiForWindow(m_hwnd);
            RECT rc = {0, 0, static_cast<int>(std::lround(kWidth * dpi / 96.0f)),
                       static_cast<int>(std::lround(kMinHeight * dpi / 96.0f))};
            AdjustWindowRectExForDpi(&rc, kStyle, FALSE, 0, dpi);
            auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
            mm->ptMinTrackSize.x = mm->ptMaxTrackSize.x = rc.right - rc.left;
            mm->ptMinTrackSize.y = rc.bottom - rc.top;
            return 0;
        }
        case WM_DPICHANGED: {
            FinishEdit(true);  // the font size changes
            m_dpi = HIWORD(wp);
            const RECT* r = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(m_hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            Invalidate();
            return 0;
        }
        case WM_SETTINGCHANGE:
            if (wp == SPI_SETHIGHCONTRAST ||
                (lp && CompareStringOrdinal(reinterpret_cast<LPCWSTR>(lp), -1, L"ImmersiveColorSet", -1, TRUE) ==
                           CSTR_EQUAL)) {
                LoadPalette();
                ApplyWindowTheme();
                Invalidate();
            }
            break;
        case WM_SYSCOLORCHANGE:
            LoadPalette();
            ApplyWindowTheme();
            Invalidate();
            break;
        case WM_DWMCOLORIZATIONCOLORCHANGED:
            LoadPalette();
            Invalidate();
            break;

        case WM_MOUSEMOVE: {
            if (!m_trackingMouse) {
                TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, m_hwnd, 0};
                TrackMouseEvent(&track);
                m_trackingMouse = true;
            }
            if (m_draggingThumb) {
                const float y = GET_Y_LPARAM(lp) / Scale();
                const D2D1_RECT_F thumb = ThumbRect();
                const float track = ViewHeight() - 8 - (thumb.bottom - thumb.top);
                ScrollTo(m_dragStartScroll + (y - m_dragStartY) * MaxScroll() / std::max(1.0f, track));
                return 0;
            }
            const Target hot = HitTest(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            if (hot != m_hot) {
                m_hot = hot;
                Invalidate();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            m_trackingMouse = false;
            if (m_hot.kind != Kind::None) {
                m_hot = {};
                Invalidate();
            }
            return 0;
        case WM_LBUTTONDOWN: {
            m_keyboardCues = false;
            const float x = GET_X_LPARAM(lp) / Scale();
            const float y = GET_Y_LPARAM(lp) / Scale();
            SetFocus(m_hwnd);  // ends a text edit
            if (MaxScroll() > 0 && x >= m_clientW / Scale() - 12) {
                StopRecording();
                const D2D1_RECT_F thumb = ThumbRect();
                if (y >= thumb.top && y < thumb.bottom) {
                    m_draggingThumb = true;
                    m_dragStartY = y;
                    m_dragStartScroll = m_scroll;
                    SetCapture(m_hwnd);
                } else {
                    ScrollTo(m_scroll + (y < thumb.top ? -1.0f : 1.0f) * ViewHeight() * 0.9f);
                }
                Invalidate();
                return 0;
            }
            // A tap or a quick click can come before the paint that shows what
            // the pointer is over, such as a row's rename pencil: lay that out first.
            const Target under = HitTest(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            if (under != m_hot) {
                m_hot = under;
                Invalidate();
            }
            EnsureLayout();
            const Target target = HitTest(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            if (m_recording >= 0 && !(target.kind == Kind::Hotkey && target.a == m_recording)) StopRecording();
            m_pressed = target;
            if (target.kind != Kind::None) SetCapture(m_hwnd);
            Invalidate();
            return 0;
        }
        case WM_LBUTTONUP: {
            if (m_draggingThumb) {
                m_draggingThumb = false;
                ReleaseCapture();
                Invalidate();
                return 0;
            }
            const Target pressed = m_pressed;
            m_pressed = {};
            if (GetCapture() == m_hwnd) ReleaseCapture();
            Invalidate();
            if (pressed.kind != Kind::None && pressed == HitTest(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)))
                Activate(pressed, false);
            return 0;
        }
        case WM_CAPTURECHANGED:
            m_draggingThumb = false;
            if (m_pressed.kind != Kind::None) {
                m_pressed = {};
                Invalidate();
            }
            return 0;
        case WM_MOUSEWHEEL:
            ScrollTo(m_scroll - GET_WHEEL_DELTA_WPARAM(wp) / static_cast<float>(WHEEL_DELTA) * kWheelStep);
            UpdateHot();
            return 0;
        case WM_SETCURSOR:
            // Not over the text box (it shows its own I-beam).
            if (reinterpret_cast<HWND>(wp) == m_hwnd && LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, m_hot.kind == Kind::Link ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (m_recording >= 0) {
                // TranslateMessage has already queued this key's character:
                // drop it, or Alt+Space would open the system menu and Alt+A beep.
                MSG chr;
                while (PeekMessageW(&chr, m_hwnd, WM_CHAR, WM_DEADCHAR, PM_REMOVE) ||
                       PeekMessageW(&chr, m_hwnd, WM_SYSCHAR, WM_SYSDEADCHAR, PM_REMOVE)) {
                }
                OnRecordKey(static_cast<UINT>(wp));
                return 0;
            }
            if (msg == WM_KEYDOWN && OnKey(static_cast<UINT>(wp), (lp & 0x40000000) != 0)) return 0;
            break;
        case WM_KEYUP:
        case WM_SYSKEYUP:
            if (m_recording >= 0) {
                m_recordMods = HeldModifiers();
                Invalidate();
                return 0;
            }
            break;
        case WM_CHAR:
        case WM_SYSCHAR:
        case WM_DEADCHAR:
        case WM_SYSDEADCHAR:
            if (m_recording >= 0) return 0;
            break;

        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) StopRecording();
            Invalidate();
            break;
        case WM_SETFOCUS:
            Invalidate();
            break;
        case WM_KILLFOCUS:
            StopRecording();
            Invalidate();
            break;

        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, ToColorRef(m_c.text, m_c.field));
            SetBkColor(dc, ToColorRef(m_c.field));
            return reinterpret_cast<LRESULT>(m_editBrush);
        }
        case kMsgEndEdit:
            if (m_edit && static_cast<UINT>(lp) == m_editGeneration) {
                FinishEdit(wp != kEndCancel);
                if (wp == kEndCommitNext || wp == kEndCommitPrev) {
                    m_keyboardCues = true;
                    MoveFocus(wp == kEndCommitNext ? 1 : -1);
                }
            }
            return 0;

        case WM_CLOSE:
            DestroyWindow(m_hwnd);
            return 0;
        case kMsgChooseVoice:
            ChooseVoice();  // touches nothing after it: the window may be gone
            return 0;
        case kMsgA11yActivate: {
            const std::vector<A11yRequest> queue = std::exchange(m_a11yQueue, {});
            const std::shared_ptr<SettingsWindow*> link = m_a11yLink;
            for (const A11yRequest& request : queue) {
                EnsureLayout();
                const Target target = A11yResolve(request.target, request.key);  // its row may have moved
                if (target.kind == Kind::None || !A11yExists(target) || !Describe(target).enabled) continue;
                const bool watch = m_a11yRoot && UiaClientsAreListening();
                A11yState before;
                if (watch) before = CaptureA11yState(target);
                A11yActivate(target);
                // Opening a link or loading speech can run a message loop
                // that closes (and deletes) this window.
                if (*link != this || !m_hwnd) return 0;
                if (watch) RaiseA11yEvents(before);
            }
            return 0;
        }
        case WM_GETOBJECT:
            if (static_cast<long>(lp) == static_cast<long>(UiaRootObjectId)) {
                if (!m_a11yRoot) m_a11yRoot = SettingsElement::Create(m_a11yLink, {}, {});
                if (m_a11yRoot) return UiaReturnRawElementProvider(m_hwnd, wp, lp, m_a11yRoot.Get());
            }
            break;
        case WM_DESTROY:
            m_closing = true;
            FinishEdit(true);
            StopRecording();
            m_a11yQueue.clear();
            if (m_a11yRoot) {
                // Clients may hold elements for a while; they now fail cleanly.
                *m_a11yLink = nullptr;
                UiaReturnRawElementProvider(m_hwnd, 0, 0, nullptr);
                UiaDisconnectProvider(m_a11yRoot.Get());
                m_a11yRoot.Reset();
                m_a11yLink = std::make_shared<SettingsWindow*>(this);  // fresh link should it open again
            }
            return 0;
        case WM_NCDESTROY:
            m_hwnd = nullptr;
            PostMessageW(m_notifyWnd, WM_APP_SETTINGS_CLOSED, 0, 0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}

bool SettingsWindow::OnKey(UINT vk, bool repeat) {
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    switch (vk) {
        case VK_TAB:
            MoveFocus(shift ? -1 : 1);
            return true;
        case VK_DOWN:
            MoveFocus(1);
            return true;
        case VK_UP:
            MoveFocus(-1);
            return true;
        case VK_LEFT:
        case VK_RIGHT:
            if (m_focus.kind == Kind::Segment) {
                const Settings& s = m_app.GetSettings();
                const int current = m_focus.a == kSegmentSound ? SoundIndex(s.sound) : PanelIndex(s.overlay);
                const int next = std::clamp(current + (vk == VK_RIGHT ? 1 : -1), 0, 2);
                if (next != current) SelectSegment(m_focus.a, next);
                m_keyboardCues = true;
                return true;
            }
            return false;
        case VK_SPACE:
        case VK_RETURN:
            // Held down, a toggle would flip on every repeat.
            if (m_focus.kind != Kind::None && !repeat) {
                m_keyboardCues = true;
                Activate(m_focus, true);
            }
            return true;
        case VK_F2:
            if (m_focus.kind == Kind::Device) BeginEdit({Kind::Rename, m_focus.a, m_focus.b});
            return true;
        case VK_PRIOR:
            ScrollTo(m_scroll - ViewHeight() * 0.9f);
            return true;
        case VK_NEXT:
            ScrollTo(m_scroll + ViewHeight() * 0.9f);
            return true;
        case VK_HOME:
            ScrollTo(0);
            return true;
        case VK_END:
            ScrollTo(MaxScroll());
            return true;
        case VK_ESCAPE:
            PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
            return true;
        default:
            return false;
    }
}

void SettingsWindow::MoveFocus(int direction) {
    Build(nullptr);
    std::vector<const Hit*> stops;
    for (const Hit& h : m_hits)
        if (h.focusable) stops.push_back(&h);
    if (stops.empty()) return;
    const int n = static_cast<int>(stops.size());
    int index = -1;
    for (int i = 0; i < n; ++i)
        if (IsFocused(stops[static_cast<size_t>(i)]->target)) index = i;
    const int next = index < 0 ? (direction > 0 ? 0 : n - 1) : (index + direction + n) % n;
    const Hit* stop = stops[static_cast<size_t>(next)];
    m_focus = stop->target;
    m_keyboardCues = true;
    EnsureVisible(stop->rect);
    Invalidate();
}

bool SettingsWindow::IsHot(Kind kind, int a, int b) const {
    return m_hot.kind == kind && m_hot.a == a && m_hot.b == b;
}

bool SettingsWindow::IsFocused(const Target& target) const {
    if (target.kind == Kind::Segment) return m_focus.kind == Kind::Segment && m_focus.a == target.a;
    return m_focus == target;
}

// ---------------------------------------------------------------------------
// Screen readers: the model behind SettingsElement (SettingsAccessibility.cpp)
// ---------------------------------------------------------------------------

bool SettingsWindow::IsPointerTarget(const Target& target) {
    // Text, and a segmented control as a whole, exist only for screen readers.
    return target.kind != Kind::Heading && target.kind != Kind::Note &&
           !(target.kind == Kind::Segment && target.b < 0);
}

void SettingsWindow::EnsureLayout() {
    if (m_layoutDirty && m_hwnd) Build(nullptr);
}

std::vector<SettingsWindow::Target> SettingsWindow::A11yChildren(const Target& parent) {
    EnsureLayout();
    std::vector<Target> out;
    for (const Hit& h : m_hits) {
        const Target& t = h.target;
        if (parent.kind == Kind::None) {
            // The pencil is the mouse's way to rename; F2 is the keyboard's.
            if (t.kind != Kind::Rename && !(t.kind == Kind::Segment && t.b >= 0)) out.push_back(t);
        } else if (parent.kind == Kind::Segment && parent.b < 0) {
            if (t.kind == Kind::Segment && t.a == parent.a && t.b >= 0) out.push_back(t);
        }
    }
    return out;
}

SettingsWindow::Target SettingsWindow::A11yParent(const Target& target) const {
    if (target.kind == Kind::Segment && target.b >= 0) return {Kind::Segment, target.a, -1};
    return {};
}

bool SettingsWindow::A11yExists(const Target& target) {
    if (target.kind == Kind::None) return true;
    EnsureLayout();
    return FindHit(target) != nullptr;
}

SettingsWindow::A11yInfo SettingsWindow::Describe(const Target& t) {
    A11yInfo info;
    const Settings& s = m_app.GetSettings();
    switch (t.kind) {
        case Kind::Device:
        case Kind::Rename: {
            const DeviceLabels labels = LabelsFor(t.a, t.b);
            info.controlType = UIA_CheckBoxControlTypeId;
            info.name = labels.name;
            if (!labels.detail.empty()) info.name += L", " + labels.detail;
            if (labels.current) info.name += L", current";
            info.help = L"Ticked devices are the ones Switch goes through. F2 renames it.";
            info.toggle = labels.ticked ? 1 : 0;
            info.focusable = true;
            break;
        }
        case Kind::Hotkey: {
            if (t.a < 0 || t.a > 2) break;
            const Hotkey& key = t.a == 0 ? s.holdHotkey : t.a == 1 ? s.outputHotkey : s.inputHotkey;
            info.controlType = UIA_ButtonControlTypeId;
            info.value = m_recording == t.a ? L"press the keys" : key.IsSet() ? key.ToDisplay() : L"not set";
            info.name = std::wstring(kShortcutTitles[t.a]) + L": " + info.value;
            info.help = t.a == 0 ? std::wstring(kHoldDescription) + L". Press Space to change it."
                                 : std::wstring(L"Press Space to change it.");
            info.invoke = true;
            info.hasValue = true;
            info.focusable = true;
            break;
        }
        case Kind::Toggle: {
            if (t.a < 0 || t.a > kToggleNatural) break;
            const bool on = t.a == kToggleVoice     ? s.voiceEnabled
                            : t.a == kToggleCalls   ? s.switchCommunications
                            : t.a == kToggleNatural ? s.naturalVoice
                                                    : m_startupEnabled;
            info.controlType = UIA_ButtonControlTypeId;
            info.localizedType = L"toggle switch";
            info.name = kToggleTitles[t.a];
            info.help = kToggleDescriptions[t.a];
            if (t.a == kToggleNatural) {
                const NaturalVoice& natural = m_app.GetNaturalVoice();
                info.help = natural.Status();
                if (s.naturalVoice && !natural.Advice().empty()) info.help += L". " + natural.Advice();
            }
            if (t.a == kToggleVoice && s.voiceEnabled && !m_app.VoiceError().empty()) info.help = m_app.VoiceError();
            if (t.a == kToggleStartup && !m_startupError.empty()) info.help = m_startupError;
            info.toggle = on ? 1 : 0;
            info.focusable = true;
            break;
        }
        case Kind::Field:
            if (t.a < 0 || t.a > 1) break;
            info.controlType = UIA_EditControlTypeId;
            info.name = kWordTitles[t.a];
            info.help = L"Separate words with commas. Press Enter to change them.";
            info.value = util::Join(t.a == 0 ? s.outputWords : s.inputWords, L", ");
            info.hasValue = true;
            info.readOnly = !s.voiceEnabled;
            info.enabled = s.voiceEnabled;
            info.focusable = s.voiceEnabled;
            break;
        case Kind::Segment: {
            if (t.a < 0 || t.a > 1) break;
            if (t.b < 0) {
                info.controlType = UIA_GroupControlTypeId;
                info.name = kSegmentTitles[t.a];
                info.selectionContainer = true;
                break;
            }
            if (t.b > 2) break;
            const int current = t.a == kSegmentSound ? SoundIndex(s.sound) : PanelIndex(s.overlay);
            info.controlType = UIA_RadioButtonControlTypeId;
            info.name = kSegmentOptions[t.a][t.b];
            info.selected = t.b == current ? 1 : 0;
            info.focusable = true;
            break;
        }
        case Kind::Link:
            info.controlType = UIA_HyperlinkControlTypeId;
            info.name = kLinkText;
            if (t.a == kLinkRemoveVoice) {
                info.name = RemoveVoiceText(m_app.GetNaturalVoice().FilesSize(), m_removeFailed);
                info.help = L"Turning Natural voice on again downloads them again.";
            }
            info.invoke = true;
            info.focusable = true;
            break;
        case Kind::Choice:
            info.controlType = UIA_ButtonControlTypeId;
            info.value = voice::VoiceLabel(s.naturalVoiceName);
            info.name = std::wstring(kVoiceTitle) + L": " + info.value;
            info.help = L"Which voice says the names. Press Space to choose another.";
            info.invoke = true;
            info.hasValue = true;
            info.focusable = true;
            break;
        case Kind::WelcomeClose:
            info.controlType = UIA_ButtonControlTypeId;
            info.name = L"Close the welcome note";
            info.invoke = true;
            break;
        case Kind::Heading:
        case Kind::Note:
            if (const Hit* hit = FindHit(t)) info.name = hit->text;
            info.controlType = UIA_TextControlTypeId;
            if (t.kind == Kind::Heading) info.headingLevel = HeadingLevel2;
            break;
        default:
            break;
    }
    return info;
}

RECT SettingsWindow::A11yScreenRect(const Target& target) {
    RECT r = {};
    EnsureLayout();
    const Hit* hit = FindHit(target);
    if (!hit || !m_hwnd) return r;
    const float scale = Scale();
    r.left = std::lround(hit->rect.left * scale);
    r.right = std::lround(hit->rect.right * scale);
    r.top = std::lround((hit->rect.top - m_scroll) * scale);
    r.bottom = std::lround((hit->rect.bottom - m_scroll) * scale);
    MapWindowPoints(m_hwnd, nullptr, reinterpret_cast<POINT*>(&r), 2);
    return r;
}

SettingsWindow::Target SettingsWindow::A11yFocus() const {
    if (!m_hwnd || m_edit) return {};  // the text box is a window of its own
    Target focus = m_focus;
    if (focus.kind == Kind::Segment) {
        const Settings& s = m_app.GetSettings();
        focus.b = focus.a == kSegmentSound ? SoundIndex(s.sound) : PanelIndex(s.overlay);
    } else if (focus.kind == Kind::Rename) {
        focus.kind = Kind::Device;
    }
    return focus;
}

void SettingsWindow::A11ySetFocus(const Target& target) {
    if (!m_hwnd || !Describe(target).focusable) return;
    FinishEdit(true);
    StopRecording();
    m_focus = target.kind == Kind::Segment ? Target{Kind::Segment, target.a, 0} : target;
    m_keyboardCues = true;
    if (GetForegroundWindow() != m_hwnd) SetForegroundWindow(m_hwnd);  // screen readers may move focus here
    ::SetFocus(m_hwnd);
    EnsureLayout();
    if (const Hit* hit = FindHit(target)) EnsureVisible(hit->rect);
    Invalidate();
}

void SettingsWindow::A11yActivate(const Target& target) {
    switch (target.kind) {
        case Kind::Device:
        case Kind::Hotkey:
        case Kind::Toggle:
        case Kind::Link:
        case Kind::WelcomeClose:
        case Kind::Choice:
            Activate(target, false);
            break;
        case Kind::Segment:
            if (target.b < 0) break;
            m_focus = {Kind::Segment, target.a, 0};
            SelectSegment(target.a, target.b);
            break;
        default:
            break;
    }
}

void SettingsWindow::A11yQueueActivate(const Target& target, const std::wstring& key) {
    // A screen reader waits on these calls, so they return at once (as UI
    // Automation asks of Invoke) and the work runs like a click would, from
    // the message loop. Loading the speech engine inside the call, when
    // voice is switched back on, left it unable to shut down.
    if (!m_hwnd) return;
    m_a11yQueue.push_back({target, key});
    if (m_a11yQueue.size() == 1) PostMessageW(m_hwnd, kMsgA11yActivate, 0, 0);
}

std::wstring SettingsWindow::A11yKey(const Target& target) const {
    if ((target.kind != Kind::Device && target.kind != Kind::Rename) || target.a < 0 || target.a > 1 || target.b < 0 ||
        target.b >= static_cast<int>(m_rows[target.a].size()))
        return {};
    return m_rows[target.a][static_cast<size_t>(target.b)].device.id;
}

SettingsWindow::Target SettingsWindow::A11yResolve(const Target& target, const std::wstring& key) const {
    if (key.empty()) return target;
    if (target.a < 0 || target.a > 1) return {};
    const auto& rows = m_rows[target.a];
    auto it = std::find_if(rows.begin(), rows.end(), [&](const DeviceRow& r) { return r.device.id == key; });
    if (it == rows.end()) return {};
    Target moved = target;
    moved.b = static_cast<int>(it - rows.begin());
    return moved;
}

bool SettingsWindow::A11ySetValue(const Target& target, const std::wstring& text) {
    if (target.kind != Kind::Field || !m_app.GetSettings().voiceEnabled) return false;
    if (m_edit && m_editTarget == target) FinishEdit(false);  // the new value wins over a half-typed one
    CommitWords(target.a, text);
    return true;
}

ComPtr<IRawElementProviderSimple> SettingsWindow::A11yProvider(const Target& target) {
    if (target.kind == Kind::None && m_a11yRoot) return m_a11yRoot;
    return SettingsElement::Create(m_a11yLink, target, A11yKey(target));
}

void SettingsWindow::NoticeTexts(std::wstring (&out)[kNoticeCount]) const {
    if (m_recording >= 0) out[0] = m_recordHint.empty() ? std::wstring(kRecordingHint) : m_recordHint;
    out[1] = !m_shortcutError.empty() ? m_shortcutError : m_app.HotkeyError();
    out[2] = m_startupError;
    if (m_app.GetSettings().voiceEnabled) out[3] = m_app.VoiceError();
    const Settings& s = m_app.GetSettings();
    if (s.sound == SoundMode::Speech && s.naturalVoice) out[4] = m_app.GetNaturalVoice().Advice();
}

SettingsWindow::A11yItem SettingsWindow::CaptureA11yItem(const Target& target, const std::wstring& key) {
    A11yItem item;
    EnsureLayout();
    const Target where = A11yResolve(target, key);
    if (where.kind == Kind::None || !A11yExists(where)) return item;
    const A11yInfo info = Describe(where);
    item.target = where;
    item.key = key;
    item.name = info.name;
    item.value = info.value;
    item.toggle = info.toggle;
    return item;
}

SettingsWindow::A11yState SettingsWindow::CaptureA11yState(const Target& subject) {
    A11yState state;
    const Target focus = A11yFocus();
    state.focus = CaptureA11yItem(focus, A11yKey(focus));
    if (subject.kind != Kind::None) state.subject = CaptureA11yItem(subject, A11yKey(subject));
    const Settings& s = m_app.GetSettings();
    state.segment[kSegmentSound] = SoundIndex(s.sound);
    state.segment[kSegmentPanel] = PanelIndex(s.overlay);
    NoticeTexts(state.notices);
    return state;
}

namespace {

void RaiseStringChange(IRawElementProviderSimple* provider, PROPERTYID id, const std::wstring& before,
                       const std::wstring& now) {
    VARIANT oldValue = {}, newValue = {};
    oldValue.vt = newValue.vt = VT_BSTR;
    oldValue.bstrVal = SysAllocString(before.c_str());
    newValue.bstrVal = SysAllocString(now.c_str());
    if (oldValue.bstrVal && newValue.bstrVal) UiaRaiseAutomationPropertyChangedEvent(provider, id, oldValue, newValue);
    VariantClear(&oldValue);
    VariantClear(&newValue);
}

}  // namespace

void SettingsWindow::RaiseA11yEvents(const A11yState& before) {
    if (!m_a11yRoot || !m_hwnd || !UiaClientsAreListening()) return;
    A11yState now;
    {
        const Target focus = A11yFocus();
        now.focus = CaptureA11yItem(focus, A11yKey(focus));
        if (before.subject.target.kind != Kind::None)
            now.subject = CaptureA11yItem(before.subject.target, before.subject.key);
        const Settings& s = m_app.GetSettings();
        now.segment[kSegmentSound] = SoundIndex(s.sound);
        now.segment[kSegmentPanel] = PanelIndex(s.overlay);
        NoticeTexts(now.notices);
    }
    auto same = [](const A11yItem& a, const A11yItem& b) {
        if (a.target.kind != b.target.kind || a.target.a != b.target.a) return false;
        return a.key.empty() && b.key.empty() ? a.target.b == b.target.b : a.key == b.key;
    };

    // Changes to an element: the one acted on, and the focused one if focus
    // stayed on it (and it isn't the one acted on, already covered).
    auto compare = [&](const A11yItem& was, const A11yItem& is) {
        if (was.target.kind == Kind::None || is.target.kind == Kind::None || !same(was, is)) return;
        auto provider = A11yProvider(is.target);
        if (!provider) return;
        if (was.toggle >= 0 && is.toggle >= 0 && was.toggle != is.toggle) {
            VARIANT oldValue = {}, newValue = {};
            oldValue.vt = newValue.vt = VT_I4;
            oldValue.lVal = was.toggle ? ToggleState_On : ToggleState_Off;
            newValue.lVal = is.toggle ? ToggleState_On : ToggleState_Off;
            UiaRaiseAutomationPropertyChangedEvent(provider.Get(), UIA_ToggleToggleStatePropertyId, oldValue, newValue);
        }
        if (was.value != is.value) RaiseStringChange(provider.Get(), UIA_ValueValuePropertyId, was.value, is.value);
        if (was.name != is.name) RaiseStringChange(provider.Get(), UIA_NamePropertyId, was.name, is.name);
    };
    compare(before.subject, now.subject);
    const bool focusStayed = same(before.focus, now.focus);
    if (focusStayed && !same(before.focus, before.subject)) compare(before.focus, now.focus);

    // A newly chosen option of a segmented control.
    for (int i = 0; i < 2; ++i) {
        if (now.segment[i] == before.segment[i] || now.segment[i] < 0) continue;
        if (auto provider = A11yProvider({Kind::Segment, i, now.segment[i]}))
            UiaRaiseAutomationEvent(provider.Get(), UIA_SelectionItem_ElementSelectedEventId);
    }

    // Focus moved within the window (Tab, arrows, a closed text box).
    if (!focusStayed && now.focus.target.kind != Kind::None && ::GetFocus() == m_hwnd)
        if (auto provider = A11yProvider(now.focus.target))
            UiaRaiseAutomationEvent(provider.Get(), UIA_AutomationFocusChangedEventId);

    // A hint or error appeared: read it out.
    for (int i = 0; i < kNoticeCount; ++i)
        if (now.notices[i] != before.notices[i] && !now.notices[i].empty())
            AnnounceNotice(m_a11yRoot.Get(), now.notices[i], i);
}

SettingsWindow::Target SettingsWindow::HitTest(int x, int y) const {
    const float dx = x / Scale();
    const float dy = y / Scale() + m_scroll;
    for (auto it = m_hits.rbegin(); it != m_hits.rend(); ++it)
        if (IsPointerTarget(it->target) && Contains(it->rect, dx, dy)) return it->target;
    return {};
}

const SettingsWindow::Hit* SettingsWindow::FindHit(const Target& target) const {
    for (const Hit& h : m_hits)
        if (h.target == target) return &h;
    return nullptr;
}

void SettingsWindow::UpdateHot() {
    POINT pt = {};
    GetCursorPos(&pt);
    ScreenToClient(m_hwnd, &pt);
    RECT rc = {};
    GetClientRect(m_hwnd, &rc);
    const Target hot = PtInRect(&rc, pt) ? HitTest(pt.x, pt.y) : Target{};
    if (hot != m_hot) {
        m_hot = hot;
        Invalidate();
    }
}

float SettingsWindow::MaxScroll() const {
    return std::max(0.0f, m_contentHeight - ViewHeight());
}

void SettingsWindow::ScrollTo(float y) {
    // Whole pixels, so text stays crisp, and never past the end: rounding up
    // past it would have every paint scroll back (and repaint) again.
    const float scale = Scale();
    const float maxPx = std::floor(MaxScroll() * scale);
    const float next = std::clamp(std::round(y * scale), 0.0f, maxPx) / scale;
    if (next != m_scroll) {
        m_scroll = next;
        Invalidate();
    }
    PositionEdit();
}

void SettingsWindow::EnsureVisible(const D2D1_RECT_F& rect) {
    constexpr float margin = 12.0f;
    if (rect.top - margin < m_scroll)
        ScrollTo(rect.top - margin);
    else if (rect.bottom + margin > m_scroll + ViewHeight())
        ScrollTo(rect.bottom + margin - ViewHeight());
}

D2D1_RECT_F SettingsWindow::ThumbRect() const {
    const float view = ViewHeight();
    const float width = m_clientW / Scale();
    const float thumbH = std::max(40.0f, view * view / std::max(view, m_contentHeight));
    const float track = view - 8 - thumbH;
    const float top = 4 + (MaxScroll() > 0 ? m_scroll / MaxScroll() * track : 0);
    return D2D1::RectF(width - 8, top, width - 4, top + thumbH);
}

void SettingsWindow::Paint() {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(m_hwnd, &ps);
    if (EnsureSurface()) {
        RECT rc = {0, 0, m_dib.Width(), m_dib.Height()};
        if (SUCCEEDED(m_target->BindDC(m_dib.Dc(), &rc))) {
            ID2D1RenderTarget* rt = m_target.Get();
            rt->SetDpi(static_cast<float>(m_dpi), static_cast<float>(m_dpi));
            rt->BeginDraw();
            rt->Clear(m_c.bg);
            rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            rt->SetTransform(D2D1::Matrix3x2F::Translation(0, -m_scroll));
            Build(rt);
            PositionEdit();  // rows may have moved
            rt->SetTransform(D2D1::Matrix3x2F::Identity());
            if (MaxScroll() > 0) Fill(rt, ThumbRect(), 2, m_draggingThumb ? m_c.text2 : m_c.text3);
            if (rt->EndDraw() == D2DERR_RECREATE_TARGET) {
                m_brush.Reset();
                m_target.Reset();
                InvalidateRect(m_hwnd, nullptr, FALSE);  // draw it again on a new target
            }
            GdiFlush();
            BitBlt(dc, 0, 0, m_dib.Width(), m_dib.Height(), m_dib.Dc(), 0, 0, SRCCOPY);
        }
    }
    EndPaint(m_hwnd, &ps);
    // The content may have become shorter (an error line went away).
    if (m_scroll > MaxScroll() + 0.01f) ScrollTo(m_scroll);
}

bool SettingsWindow::EnsureSurface() {
    if (m_clientW <= 0 || m_clientH <= 0) return false;
    if (!m_dib.Matches(m_clientW, m_clientH) && !m_dib.Create(m_clientW, m_clientH)) return false;
    if (!m_target) {
        m_target = gfx::CreateDcTarget();
        if (!m_target) return false;
        m_brush.Reset();
    }
    if (!m_brush && FAILED(m_target->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0), &m_brush))) return false;
    return true;
}

void SettingsWindow::LoadPalette() {
    Palette& c = m_c;
    if (gfx::HighContrast()) {
        // Only the theme's own colors, each used for what it's meant for.
        // Controls use the window pair throughout (not the button pair), so a
        // theme whose button colors differ can't put text on a clashing fill.
        const D2D1_COLOR_F window = gfx::SysColor(COLOR_WINDOW), text = gfx::SysColor(COLOR_WINDOWTEXT);
        const D2D1_COLOR_F gray = gfx::SysColor(COLOR_GRAYTEXT), highlight = gfx::SysColor(COLOR_HIGHLIGHT);
        const D2D1_COLOR_F highlightText = gfx::SysColor(COLOR_HIGHLIGHTTEXT);
        const D2D1_COLOR_F clear = D2D1::ColorF(0, 0, 0, 0);
        c.light = 0.2126f * window.r + 0.7152f * window.g + 0.0722f * window.b > 0.5f;
        c.highContrast = true;
        c.bg = c.card = c.field = window;
        c.cardStroke = c.divider = gray;
        c.text = c.text2 = c.text3 = text;
        c.textDisabled = gray;
        c.control = c.controlHover = c.controlPressed = window;
        c.controlStroke = c.controlStrong = text;
        c.controlAlt = window;
        c.selected = window;
        c.subtleHover = c.subtlePressed = clear;  // hover shows as an outline instead
        c.accent = c.accentHover = highlight;
        c.onAccent = highlightText;
        c.accentText = gfx::SysColor(COLOR_HOTLIGHT);
        c.selection = highlight;
        c.selectionText = highlightText;
        c.error = text;
        c.focus = text;
    } else {
        LoadThemePalette();
    }
    if (m_editBrush) DeleteObject(m_editBrush);
    m_editBrush = CreateSolidBrush(ToColorRef(c.field));
    if (m_edit) InvalidateRect(m_edit, nullptr, TRUE);  // WS_CLIPCHILDREN keeps it out of our repaint
}

void SettingsWindow::LoadThemePalette() {
    Palette& c = m_c;
    c.highContrast = false;
    c.light = gfx::AppsUseLightTheme();
    if (c.light) {
        c.bg = Rgb(0xF3F3F3);
        c.card = White(0.70f);
        c.cardStroke = Black(0.0578f);
        c.divider = Black(0.0578f);
        c.text = Black(0.894f);
        c.text2 = Black(0.606f);
        c.text3 = Black(0.447f);
        c.textDisabled = Black(0.361f);
        c.control = White(0.70f);
        c.controlHover = Rgb(0xF9F9F9, 0.5f);
        c.controlPressed = Rgb(0xF9F9F9, 0.3f);
        c.controlStroke = Black(0.0803f);
        c.controlStrong = Black(0.446f);
        c.controlAlt = Black(0.0241f);
        c.selected = White(1.0f);
        c.subtleHover = Black(0.0373f);
        c.subtlePressed = Black(0.0241f);
        c.accent = gfx::AccentShade(4, Rgb(0x005FB8));
        c.accentText = gfx::AccentShade(5, Rgb(0x003E92));
        c.onAccent = White(1.0f);
        c.error = Rgb(0xC42B1C);
        c.focus = Black(0.894f);
        c.field = Rgb(0xFFFFFF);
    } else {
        c.bg = Rgb(0x202020);
        c.card = White(0.0512f);
        c.cardStroke = Black(0.10f);
        c.divider = Black(0.22f);
        c.text = White(1.0f);
        c.text2 = White(0.786f);
        c.text3 = White(0.545f);
        c.textDisabled = White(0.363f);
        c.control = White(0.0605f);
        c.controlHover = White(0.0837f);
        c.controlPressed = White(0.0326f);
        c.controlStroke = White(0.0698f);
        c.controlStrong = White(0.545f);
        c.controlAlt = Black(0.10f);
        c.selected = White(0.0837f);
        c.subtleHover = White(0.0605f);
        c.subtlePressed = White(0.0419f);
        c.accent = gfx::AccentShade(1, Rgb(0x60CDFF));
        c.accentText = gfx::AccentShade(0, Rgb(0x99EBFF));
        c.onAccent = Black(1.0f);
        c.error = Rgb(0xFF99A4);
        c.focus = White(1.0f);
        c.field = Rgb(0x1F1F1F);
    }
    c.accentHover = WithAlpha(c.accent, 0.9f);
    c.selection = c.selected;
    c.selectionText = c.text;
}

void SettingsWindow::ApplyWindowTheme() {
    if (!m_hwnd) return;
    if (m_c.highContrast) {
        // The contrast theme draws the title bar itself.
        const BOOL dark = FALSE;
        DwmSetWindowAttribute(m_hwnd, kDwmUseImmersiveDarkMode, &dark, sizeof(dark));
        const COLORREF caption = 0xFFFFFFFF;  // DWMWA_COLOR_DEFAULT
        DwmSetWindowAttribute(m_hwnd, kDwmCaptionColor, &caption, sizeof(caption));
        return;
    }
    // Title bar to match: dark mode (Windows 10 2004+), and the same color as
    // the window on Windows 11. Ignored where unsupported.
    const BOOL dark = m_c.light ? FALSE : TRUE;
    DwmSetWindowAttribute(m_hwnd, kDwmUseImmersiveDarkMode, &dark, sizeof(dark));
    const COLORREF caption = ToColorRef(m_c.bg);
    DwmSetWindowAttribute(m_hwnd, kDwmCaptionColor, &caption, sizeof(caption));
}

void SettingsWindow::Invalidate() {
    m_layoutDirty = true;
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}
