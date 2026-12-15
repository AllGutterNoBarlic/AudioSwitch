#pragma once

#include "AudioDevices.h"
#include "Common.h"
#include "Feedback.h"
#include "NaturalVoice.h"
#include "Overlay.h"
#include "Settings.h"
#include "Tray.h"
#include "Voice.h"

#include <memory>

class SettingsWindow;

struct LaunchOptions {
    bool startup = false;  // started by Windows at sign-in
    bool log = false;      // write %TEMP%\AudioSwitch.log
    RemoteCommand command = RemoteCommand::None;
};

class App {
public:
    App();
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    int Run(HINSTANCE instance, const LaunchOptions& options);

    // --- used by the Settings window ---
    const Settings& GetSettings() const { return m_settings; }
    const std::vector<AudioDevice>& Outputs() const { return m_outputs; }
    const std::vector<AudioDevice>& Inputs() const { return m_inputs; }
    bool LookupDevice(const std::wstring& id, AudioDevice& out) const { return m_devices.GetDevice(id, out); }
    const std::wstring& DefaultId(Flow flow) const { return flow == Flow::Output ? m_defaultOutput : m_defaultInput; }
    // The name Windows gives a device (made unique among its peers), ignoring any nickname.
    std::wstring DefaultDeviceName(const AudioDevice& device, Flow flow) const;
    static wchar_t DeviceGlyph(const AudioDevice& device, Flow flow);
    // Why voice commands aren't working, or empty.
    const std::wstring& VoiceError() const { return m_voiceError; }
    // Which shortcuts are unavailable because another app has them, or empty.
    const std::wstring& HotkeyError() const { return m_hotkeyError; }
    // Plays what a switch will sound like with this sound setting.
    void PreviewSound(SoundMode mode);
    // Deletes the natural voice's downloaded files, while it's turned off.
    bool RemoveNaturalVoice();
    // The natural voice's progress and problems, for Settings.
    const NaturalVoice& GetNaturalVoice() const { return m_naturalVoice; }
    // Checks and applies new settings. On failure nothing changes and
    // `error` says what to fix.
    bool ApplySettings(const Settings& settings, std::wstring& error);
    // While a shortcut box in Settings has focus it needs the keys itself.
    void SuspendHotkeys();
    void ResumeHotkeys();

private:
    enum class Session { Idle, Holding, HandsFree, Lingering };
    enum class Trigger { Voice, Shortcut, Menu, Remote };
    enum class Outcome { Switched, Unchanged, Warning, Error };

    struct Result {
        Outcome outcome = Outcome::Warning;
        std::wstring message;              // shown in the overlay
        std::vector<std::wstring> spoken;  // said aloud when the sound setting is "speech", in parts
    };

    // A device name the user can say. A headset whose playback and
    // recording sides share a name switches both.
    struct VoiceTarget {
        std::wstring outputId;
        std::wstring inputId;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);
    void Shutdown();

    // Devices
    void RefreshDevices();
    const std::vector<AudioDevice>& Devices(Flow flow) const { return flow == Flow::Output ? m_outputs : m_inputs; }
    const AudioDevice* FindActive(Flow flow, const std::wstring& id) const;
    std::wstring DisplayName(const AudioDevice& device, Flow flow) const;
    std::wstring DisplayNameForId(const std::wstring& id, Flow flow) const;
    OverlayRow BuildRow(Flow flow) const;
    OverlayContent BuildOverlay() const;

    // Switching
    Result SwitchNext(Flow flow);
    Result SwitchTo(Flow flow, const std::wstring& id);
    static Result Combine(const Result& output, const Result& input);
    void RunCommand(UINT command, Trigger trigger);
    void SelectTarget(const VoiceTarget& target, Trigger trigger);
    void Report(const Result& result, Chime chime);
    void BeginAction(Trigger trigger);

    // Shortcuts and the push-to-talk session
    // Returns the shortcuts Windows refused (taken by another app).
    std::vector<Hotkey> RegisterHotkeys(const Settings& settings);
    void UnregisterHotkeys();
    void OnHoldHotkey();
    void StartListening();
    void OnKeyPoll();
    void OnSessionTick();
    void EndSession(bool immediately, UINT minVisibleMs = 0);
    void SetStatus(OverlayStatus status, const std::wstring& text);
    std::wstring ListeningText() const;
    std::wstring HintText() const;

    // The natural voice (spoken feedback)
    std::wstring NaturalVoiceFolder() const;
    void UpdateNaturalVoice(bool preview);  // on or off to match the settings
    void PrepareNaturalVoice();             // renders clips for names it may say
    void PreviewNaturalVoiceIfReady();
    std::wstring PreviewPhrase() const;  // what PreviewSound says
    void OnNaturalVoiceMessage(WPARAM wp, LPARAM lp);

    // Voice
    bool EnsureVoice(bool notifyOnError);  // loads the speech engine on demand
    void ScheduleIdle();
    void OnIdle();
    void SetVoiceEnabled(bool enabled);
    void RebuildGrammar();
    void OnSpeechEvents();
    void OnVoiceCommand(UINT id, ULONGLONG startTick);
    void NoteOwnVoice();
    void StartTrayRetry();

    // Tray, menu, settings window
    void UpdateTray(bool forceIcon = false);
    void RetryTray();
    void ShowTrayMenu(POINT anchor);
    void OpenSettings();  // or brings it to the front
    void OnOverlayAction(OverlayAction action);
    void OnRemoteCommand(RemoteCommand command);
    void ShowOverlay(UINT hideAfterMs);

    HINSTANCE m_instance = nullptr;
    HWND m_hwnd = nullptr;
    UINT m_taskbarCreated = 0;

    SettingsStore m_store;
    Settings m_settings;

    AudioDevices m_devices;
    std::vector<AudioDevice> m_outputs;
    std::vector<AudioDevice> m_inputs;
    std::wstring m_defaultOutput;
    std::wstring m_defaultInput;

    Overlay m_overlay;
    Tray m_tray;
    HICON m_trayIcon = nullptr;
    std::wstring m_trayTip;
    wchar_t m_trayGlyph = 0;
    D2D1_COLOR_F m_trayInk = {};
    int m_trayRetries = 0;
    bool m_trayRetrying = false;
    bool m_trayMenuOpen = false;
    ULONGLONG m_ownVoiceAt = 0;  // when AudioSwitch was last heard talking
    Feedback m_feedback;
    NaturalVoice m_naturalVoice;
    NaturalVoice::State m_naturalVoiceState = NaturalVoice::State::Off;
    bool m_previewNaturalVoice = false;  // say the device name once the voice is ready

    Voice m_voice;
    std::wstring m_voiceError;
    bool m_grammarDirty = true;
    std::vector<VoiceTarget> m_voiceTargets;

    bool m_hotkeysRegistered = false;
    std::wstring m_hotkeyError;
    bool m_holdTaken = false;  // the hold shortcut belongs to another app
    Session m_session = Session::Idle;
    UINT m_triggerVk = 0;
    ULONGLONG m_sessionStart = 0;
    bool m_firstKeyPoll = false;
    ULONGLONG m_lingerStart = 0;
    ULONGLONG m_handsFreeDeadline = 0;
    bool m_phraseActive = false;
    bool m_soundActive = false;

    OverlayStatus m_status = OverlayStatus::None;
    std::wstring m_statusText;
    ULONGLONG m_messageShownAt = 0;  // when the last result or warning appeared
    bool m_highlightOutput = false;
    bool m_highlightInput = false;

    std::unique_ptr<SettingsWindow> m_settingsWindow;
    bool m_showWelcome = false;  // the next Settings window greets a new user
    bool m_saveFailed = false;   // settings.ini couldn't be written last time
};
