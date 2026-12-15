#pragma once

#include "AudioDevices.h"
#include "Common.h"
#include "Graphics.h"
#include "Settings.h"

#include <functional>
#include <memory>

class App;
class SettingsElement;
struct IRawElementProviderSimple;

// The Settings window. Drawn with Direct2D in the Windows 11 style and
// following the Windows light/dark setting. Every change applies (and is
// saved) immediately: there is no OK button. App owns it and deletes it after
// it posts WM_APP_SETTINGS_CLOSED.
class SettingsWindow {
public:
    SettingsWindow(App& app, HINSTANCE instance, HWND notifyWnd);
    ~SettingsWindow();
    SettingsWindow(const SettingsWindow&) = delete;
    SettingsWindow& operator=(const SettingsWindow&) = delete;

    // `welcome` adds a first-run note at the top.
    bool Open(bool welcome);
    void BringToFront();
    // Devices or settings changed outside this window (tray menu, plug-in).
    void Refresh();

private:
    friend class SettingsElement;  // its screen reader view (SettingsAccessibility.cpp)

    // Something that can be hovered, clicked or focused, or text a screen
    // reader reads (Heading, Note).
    enum class Kind { None, Device, Rename, Hotkey, Toggle, Field, Segment, Link, WelcomeClose, Heading, Note, Choice };
    struct Target {
        Kind kind = Kind::None;
        int a = 0;  // which control (device list: 0 playback, 1 microphone); text: its number
        int b = 0;  // which item within it (device row, segment option; -1 is the whole segment control)
        bool operator==(const Target& o) const { return kind == o.kind && a == o.a && b == o.b; }
        bool operator!=(const Target& o) const { return !(*this == o); }
    };
    struct Hit {
        Target target;
        D2D1_RECT_F rect;  // content coordinates, DIPs
        bool focusable;
        std::wstring text;  // Heading and Note only
    };
    struct DeviceRow {
        AudioDevice device;
        bool connected = true;
    };
    // What a device row says.
    struct DeviceLabels {
        std::wstring name;    // nickname, or the name Windows gives it
        std::wstring detail;  // what else identifies it, or "Not connected"
        bool current = false;
        bool ticked = false;
        bool connected = true;
    };
    // An element as a screen reader sees it.
    struct A11yInfo {
        long controlType = 0;  // UIA_*ControlTypeId
        std::wstring name, help, localizedType, value;
        bool enabled = true;
        bool focusable = false;
        bool invoke = false;    // Invoke pattern
        int toggle = -1;        // Toggle pattern: -1 none, else 0 off / 1 on
        int selected = -1;      // SelectionItem pattern: -1 none, else 0 / 1
        bool selectionContainer = false;  // Selection pattern (a segmented control as a whole)
        bool hasValue = false;  // Value pattern
        bool readOnly = true;
        int headingLevel = 0;
    };
    // What a screen reader was last told, to compare after a change.
    struct A11yItem {
        Target target;
        std::wstring key;  // a device row's device id: rows move when devices come and go
        std::wstring name, value;
        int toggle = -1;
    };
    // Hints and errors, each read out when it appears: recording hint,
    // shortcut error, Start with Windows error, voice error, natural voice problem.
    static constexpr int kNoticeCount = 5;
    struct A11yState {
        A11yItem focus;
        A11yItem subject;  // what a screen reader acted on
        int segment[2] = {-1, -1};  // chosen option of each segmented control
        std::wstring notices[kNoticeCount];
    };
    struct A11yRequest {
        Target target;
        std::wstring key;
    };
    struct Palette {
        bool light = false;
        bool highContrast = false;
        D2D1_COLOR_F bg, card, cardStroke, divider;
        D2D1_COLOR_F text, text2, text3, textDisabled;
        D2D1_COLOR_F control, controlHover, controlPressed, controlStroke, controlStrong, controlAlt, selected;
        D2D1_COLOR_F subtleHover, subtlePressed;
        D2D1_COLOR_F accent, accentHover, onAccent, accentText;
        D2D1_COLOR_F selection, selectionText;  // the chosen option of a segmented control
        D2D1_COLOR_F error, focus, field;
    };
    enum Toggle { kToggleVoice, kToggleCalls, kToggleStartup, kToggleNatural };
    enum Segment { kSegmentSound, kSegmentPanel };
    enum EndEdit { kEndCancel, kEndCommit, kEndCommitNext, kEndCommitPrev };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    // Model
    void RebuildRows();
    bool Apply(const std::function<void(Settings&)>& change, std::wstring* errorSlot);
    void ToggleDevice(int flow, int index);
    void FlipToggle(int which);
    void ChooseVoice();  // the voice menu; may run a message loop that closes this window
    void SelectSegment(int which, int option);
    void SetHotkey(int which, const Hotkey& key);
    void Activate(const Target& target, bool fromKeyboard);

    // Shortcut recording
    void StartRecording(int which);
    void StopRecording();
    void OnRecordKey(UINT vk);

    // Inline text editing (device nicknames, voice words)
    void BeginEdit(const Target& target);
    void FinishEdit(bool commit);
    void PositionEdit();
    void PostEndEdit(EndEdit how);
    void CommitWords(int which, const std::wstring& text);
    void CommitNickname(int flow, int index, const std::wstring& text);
    DeviceLabels LabelsFor(int flow, int index) const;

    // Screen readers (UI Automation). Elements are addressed by Target and
    // looked up in the current layout on every call.
    void EnsureLayout();
    std::vector<Target> A11yChildren(const Target& parent);
    Target A11yParent(const Target& target) const;
    bool A11yExists(const Target& target);
    A11yInfo Describe(const Target& target);
    RECT A11yScreenRect(const Target& target);
    Target A11yFocus() const;
    void A11ySetFocus(const Target& target);
    void A11yActivate(const Target& target);
    void A11yQueueActivate(const Target& target, const std::wstring& key);
    std::wstring A11yKey(const Target& target) const;
    // `target` where the element it names is now (a device row may have
    // moved), or no target if it's gone.
    Target A11yResolve(const Target& target, const std::wstring& key) const;
    bool A11ySetValue(const Target& target, const std::wstring& text);
    ComPtr<IRawElementProviderSimple> A11yProvider(const Target& target);
    A11yItem CaptureA11yItem(const Target& target, const std::wstring& key);
    A11yState CaptureA11yState(const Target& subject = {});
    void RaiseA11yEvents(const A11yState& before);
    void NoticeTexts(std::wstring (&out)[kNoticeCount]) const;
    static bool IsPointerTarget(const Target& target);

    // Layout and drawing: one pass that records hit areas and, given a
    // render target, draws.
    void Build(ID2D1RenderTarget* rt);
    float BuildWelcome(ID2D1RenderTarget* rt, float left, float right, float y);
    float BuildDevices(ID2D1RenderTarget* rt, int flow, float left, float right, float y);
    void BuildDeviceRow(ID2D1RenderTarget* rt, int flow, int index, D2D1_RECT_F rect);
    float Header(ID2D1RenderTarget* rt, const wchar_t* text, float left, float y);
    float Caption(ID2D1RenderTarget* rt, const std::wstring& text, D2D1_COLOR_F color, float left, float right,
                  float y);
    void Card(ID2D1RenderTarget* rt, D2D1_RECT_F rect, const std::vector<float>& rowHeights);
    void RowLabel(ID2D1RenderTarget* rt, D2D1_RECT_F row, const wchar_t* title, const std::wstring& description,
                  D2D1_COLOR_F descriptionColor, bool enabled);
    void HotkeyControl(ID2D1RenderTarget* rt, int which, float right, float cy);
    void ToggleControl(ID2D1RenderTarget* rt, int which, bool on, float right, float cy);
    void ChoiceControl(ID2D1RenderTarget* rt, float right, float cy);
    float LinkCaption(ID2D1RenderTarget* rt, const std::wstring& text, const Target& target, float left, float y);
    void FieldControl(ID2D1RenderTarget* rt, int which, const std::wstring& text, bool enabled, float right,
                      float cy);
    void SegmentControl(ID2D1RenderTarget* rt, int which, int selected, float right, float cy);
    void Checkbox(ID2D1RenderTarget* rt, D2D1_RECT_F rect, bool checked, bool hot);
    void Hover(ID2D1RenderTarget* rt, D2D1_RECT_F rect, float radius, bool pressed);
    void FocusRing(ID2D1RenderTarget* rt, const Target& target, D2D1_RECT_F rect, float radius);
    void AddHit(const Target& target, D2D1_RECT_F rect, bool focusable);
    void AddText(Kind kind, const std::wstring& text, D2D1_RECT_F rect);

    void Text(ID2D1RenderTarget* rt, const std::wstring& text, IDWriteTextFormat* format, D2D1_RECT_F rect,
              D2D1_COLOR_F color);
    float TextWidth(IDWriteTextFormat* format, const std::wstring& text) const;
    void Fill(ID2D1RenderTarget* rt, D2D1_RECT_F rect, float radius, D2D1_COLOR_F color);
    void Stroke(ID2D1RenderTarget* rt, D2D1_RECT_F rect, float radius, D2D1_COLOR_F color, float width = 1.0f);

    // Window
    void Paint();
    bool EnsureSurface();
    void LoadPalette();
    void LoadThemePalette();  // light or dark
    void ApplyWindowTheme();
    void Invalidate();
    float Scale() const { return m_dpi / 96.0f; }
    float ViewHeight() const { return m_clientH / Scale(); }
    float MaxScroll() const;
    void ScrollTo(float y);
    void EnsureVisible(const D2D1_RECT_F& rect);
    D2D1_RECT_F ThumbRect() const;
    Target HitTest(int x, int y) const;
    const Hit* FindHit(const Target& target) const;
    void UpdateHot();
    void MoveFocus(int direction);
    bool OnKey(UINT vk, bool repeat);
    bool IsHot(Kind kind, int a, int b = 0) const;
    bool IsFocused(const Target& target) const;

    App& m_app;
    HINSTANCE m_instance;
    HWND m_notifyWnd;
    HWND m_hwnd = nullptr;
    HICON m_iconSmall = nullptr;
    bool m_welcome = false;
    bool m_choosingVoice = false;  // the voice menu is open
    bool m_removeFailed = false;   // some of the natural voice's files couldn't be deleted
    bool m_closing = false;

    UINT m_dpi = 96;
    int m_clientW = 0;
    int m_clientH = 0;
    float m_scroll = 0.0f;
    float m_contentHeight = 0.0f;
    Palette m_c;

    std::vector<DeviceRow> m_rows[2];
    bool m_startupEnabled = false;
    std::wstring m_shortcutError;
    std::wstring m_startupError;
    std::wstring m_recordHint;

    std::vector<Hit> m_hits;
    bool m_layoutDirty = true;  // m_hits may not match what the next paint shows
    Target m_hot;
    Target m_pressed;
    Target m_focus;
    bool m_keyboardCues = false;  // focus rings show after keyboard use
    bool m_trackingMouse = false;
    bool m_draggingThumb = false;
    float m_dragStartY = 0.0f;
    float m_dragStartScroll = 0.0f;

    int m_recording = -1;  // which shortcut is being typed, or -1
    UINT m_recordMods = 0;

    HWND m_edit = nullptr;
    Target m_editTarget;
    D2D1_RECT_F m_editRect = {};  // where the text goes, content DIPs
    UINT m_editGeneration = 0;
    bool m_editNamed = false;  // the text box carries a name for screen readers
    HFONT m_editFont = nullptr;
    UINT m_editFontDpi = 0;
    HBRUSH m_editBrush = nullptr;

    // Created when a screen reader first asks; elements check the link (set
    // to null when the window goes) before touching it.
    ComPtr<IRawElementProviderSimple> m_a11yRoot;
    std::shared_ptr<SettingsWindow*> m_a11yLink;
    std::vector<A11yRequest> m_a11yQueue;  // screen reader requests waiting for the message loop

    gfx::Dib m_dib;
    ComPtr<ID2D1DCRenderTarget> m_target;
    ComPtr<ID2D1SolidColorBrush> m_brush;
    ComPtr<IDWriteTextFormat> m_body, m_bodyStrong, m_caption, m_keycap, m_center, m_glyph, m_glyphSmall, m_wrap,
        m_captionWrap;
};
