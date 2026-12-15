#include "App.h"

#include "DeviceCycle.h"
#include "SettingsWindow.h"
#include "Util.h"
#include "resource.h"

#include <commctrl.h>
#include <shlobj.h>
#include <windowsx.h>

#include <algorithm>
#include <map>

namespace {

constexpr int kHotkeyHold = 1;
constexpr int kHotkeyOutput = 2;
constexpr int kHotkeyInput = 3;

constexpr UINT_PTR kTimerKeyPoll = 1;
constexpr UINT_PTR kTimerSession = 2;
constexpr UINT_PTR kTimerDevices = 3;
constexpr UINT_PTR kTimerIdle = 4;
constexpr UINT_PTR kTimerStartListening = 5;
constexpr UINT_PTR kTimerTrayRetry = 6;

constexpr UINT kStartListeningDelayMs = 40;  // two frames of the fade-in
constexpr UINT kTrayRetryMs = 3000;          // Explorer can be slow to take the icon at sign-in
constexpr int kTrayRetries = 20;

constexpr ULONGLONG kTapMs = 350;            // a shorter press listens hands-free
constexpr ULONGLONG kHandsFreeMs = 5000;     // how long a tap listens
constexpr ULONGLONG kFollowUpMs = 1500;      // after a hands-free switch, for "mic" etc.
constexpr ULONGLONG kHandsFreeMaxMs = 12000; // hands-free follow-ups never reach past this
constexpr ULONGLONG kOwnVoiceTailMs = 300;   // our voice's echo, and the engine's timing slack
constexpr ULONGLONG kLingerQuietMs = 250;    // after release, if nobody is talking
constexpr ULONGLONG kLingerMaxMs = 2000;     // after release, to finish a phrase
constexpr ULONGLONG kMaxHoldMs = 60000;      // a stuck key can't keep the mic open
constexpr ULONGLONG kResultVisibleMs = 1600; // how long a result stays on screen
constexpr UINT kPeekVisibleMs = 1500;        // a tap without voice
constexpr UINT kDeviceDebounceMs = 150;
// After this long without use, the speech engine is released (it loads again
// in ~50 ms on the next key press) and idle pages go back to Windows.
constexpr UINT kIdleMs = 30000;

// Voice command ids.
constexpr UINT kCmdOutput = 1;
constexpr UINT kCmdInput = 2;
constexpr UINT kCmdBoth = 3;
constexpr UINT kCmdCancel = 4;
constexpr UINT kCmdSettings = 5;
constexpr UINT kCmdDeviceBase = 1000;

// Tray menu ids.
constexpr UINT kMenuSwitchOutput = 10;
constexpr UINT kMenuSwitchInput = 11;
constexpr UINT kMenuVoice = 12;
constexpr UINT kMenuStartup = 13;
constexpr UINT kMenuSettings = 14;
constexpr UINT kMenuExit = 15;
constexpr UINT kMenuOutputBase = 1000;
constexpr UINT kMenuInputBase = 2000;
constexpr size_t kMenuMaxDevices = 900;

wchar_t GlyphFor(const AudioDevice& d, Flow flow) {
    if (flow == Flow::Input)
        return d.formFactor == static_cast<UINT>(Headset) ? glyph::Headset : glyph::Microphone;
    switch (d.formFactor) {
        case static_cast<UINT>(Headphones):
            return glyph::Headphones;
        case static_cast<UINT>(Headset):
        case static_cast<UINT>(Handset):
            return glyph::Headset;
        case static_cast<UINT>(DigitalAudioDisplayDevice):
            return glyph::Monitor;
        default:
            return glyph::Speaker;
    }
}

bool TakeHotkey(HWND hwnd, int id, const Hotkey& key) {
#ifdef AUDIOSWITCH_DEMO
    // Demo builds take no keys: they run next to an everyday copy, which has them.
    (void)hwnd;
    (void)id;
    (void)key;
    return true;
#else
    return RegisterHotKey(hwnd, id, key.mods | MOD_NOREPEAT, key.vk) != FALSE;
#endif
}

std::wstring Quote(const std::wstring& s) {
    return L"“" + s + L"”";
}

std::wstring MenuText(const std::wstring& s) {
    std::wstring out;
    for (wchar_t c : s) {
        out += c;
        if (c == L'&') out += L'&';  // not a mnemonic
    }
    return out;
}

}  // namespace

App::App() = default;

App::~App() {
    Shutdown();
}

int App::Run(HINSTANCE instance, const LaunchOptions& options) {
    m_instance = instance;
    if (options.log) {
        wchar_t temp[MAX_PATH];
        GetTempPathW(MAX_PATH, temp);
        util::SetLogFile(std::wstring(temp) + L"AudioSwitch.log");
    }

    bool firstRun = !m_store.Exists();
    m_settings = m_store.Load();
    // If the file can't be written (read-only folder), don't greet the user
    // as new on every launch; ApplySettings reports the problem.
    if (firstRun) firstRun = m_store.Save(m_settings);
    util::Log(L"Starting. Settings: %s%s", m_store.Path().c_str(), firstRun ? L" (new)" : L"");
    startup::RepairPath();
    gfx::AllowDarkMenus();

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.lpszClassName = kMainWindowClass;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    if (!RegisterClassExW(&wc)) return 1;
    // A hidden top-level window (not message-only): it has to receive the
    // TaskbarCreated and WM_SETTINGCHANGE broadcasts.
    m_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kMainWindowClass, kAppName, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                             instance, this);
    if (!m_hwnd) return 1;

    m_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    ChangeWindowMessageFilterEx(m_hwnd, m_taskbarCreated, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(m_hwnd, WM_APP_COMMAND, MSGFLT_ALLOW, nullptr);

    if (FAILED(m_devices.Init(m_hwnd, WM_APP_DEVICES))) {
        MessageBoxW(nullptr, L"AudioSwitch couldn't access the Windows audio system.", kAppName, MB_ICONERROR);
        return 1;
    }
    if (!m_overlay.Create(instance, m_hwnd)) util::Log(L"The panel couldn't be created; it won't be shown");
    m_overlay.SetPlacement(m_settings.overlay);
    m_overlay.SetLevelSource([this] { return m_devices.GetInputPeak(); });
    m_overlay.SetActionHandler([this](OverlayAction action) { OnOverlayAction(action); });

    m_naturalVoice.Init(m_hwnd, WM_APP_NATURAL_VOICE, NaturalVoiceFolder());
    m_feedback.SetNaturalVoice(&m_naturalVoice);

    RefreshDevices();
    UpdateNaturalVoice(false);
    util::Log(L"%zu playback, %zu recording devices. Default playback: %s  recording: %s", m_outputs.size(),
              m_inputs.size(), m_defaultOutput.c_str(), m_defaultInput.c_str());
    if (!m_tray.Add(m_hwnd, WM_APP_TRAY, m_trayIcon, m_trayTip)) {
        util::Log(L"Tray icon not added yet; retrying");
        StartTrayRetry();
    }

    if (!RegisterHotkeys(m_settings).empty())
        m_tray.Notify(L"Shortcut unavailable", m_hotkeyError + L" Choose a different one in Settings.", true);

    // Load the speech engine once the tray icon is up, so startup feels instant.
    PostMessageW(m_hwnd, WM_APP_INIT_VOICE, 0, 0);

    if (firstRun && !options.startup) {
        // Posted after the voice init so Settings shows the engine as loaded.
        m_showWelcome = true;
        PostMessageW(m_hwnd, WM_APP_COMMAND, static_cast<WPARAM>(RemoteCommand::OpenSettings), 0);
        m_tray.Notify(L"AudioSwitch is running", L"It stays in the tray. " + HintText() + L".");
    }
    if (options.command != RemoteCommand::None)
        PostMessageW(m_hwnd, WM_APP_COMMAND, static_cast<WPARAM>(options.command), 0);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    Shutdown();
    return static_cast<int>(msg.wParam);
}

void App::Shutdown() {
    if (m_session != Session::Idle) EndSession(true);
    m_settingsWindow.reset();
    UnregisterHotkeys();
    m_voice.Shutdown();
    m_feedback.Shutdown();
    m_feedback.SetNaturalVoice(nullptr);
    m_naturalVoice.Shutdown();
    m_tray.Remove();
    m_overlay.Destroy();
    m_devices.Shutdown();
    if (m_trayIcon) {
        DestroyIcon(m_trayIcon);
        m_trayIcon = nullptr;
    }
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    gfx::Shutdown();
}

LRESULT CALLBACK App::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        reinterpret_cast<App*>(cs->lpCreateParams)->m_hwnd = hwnd;
    }
    auto* self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && self->m_hwnd == hwnd) return self->HandleMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT App::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == m_taskbarCreated && m_taskbarCreated) {
        UpdateTray(true);
        if (m_tray.Readd()) {
            KillTimer(m_hwnd, kTimerTrayRetry);
            m_trayRetrying = false;
        } else {  // the new taskbar isn't taking icons yet
            StartTrayRetry();
        }
        return 0;
    }
    switch (msg) {
        case WM_HOTKEY:
            if (wp == kHotkeyHold) OnHoldHotkey();
            else if (wp == kHotkeyOutput) RunCommand(kCmdOutput, Trigger::Shortcut);
            else if (wp == kHotkeyInput) RunCommand(kCmdInput, Trigger::Shortcut);
            return 0;

        case WM_TIMER:
            if (wp == kTimerKeyPoll) OnKeyPoll();
            else if (wp == kTimerSession) OnSessionTick();
            else if (wp == kTimerDevices) {
                KillTimer(m_hwnd, kTimerDevices);
                RefreshDevices();
            } else if (wp == kTimerIdle) {
                KillTimer(m_hwnd, kTimerIdle);
                OnIdle();
            } else if (wp == kTimerStartListening) {
                StartListening();
            } else if (wp == kTimerTrayRetry) {
                RetryTray();
            }
            return 0;

        case WM_APP_TRAY:
            switch (LOWORD(lp)) {
                case WM_CONTEXTMENU:
                case NIN_SELECT:
                case NIN_KEYSELECT:
                    ShowTrayMenu({GET_X_LPARAM(wp), GET_Y_LPARAM(wp)});
                    break;
                default:
                    break;
            }
            return 0;

        case WM_APP_DEVICES:
            // Endpoint notifications arrive in bursts; settle first.
            SetTimer(m_hwnd, kTimerDevices, kDeviceDebounceMs, nullptr);
            return 0;

        case WM_APP_SPEECH:
            OnSpeechEvents();
            return 0;

        case WM_APP_COMMAND:
            OnRemoteCommand(static_cast<RemoteCommand>(wp));
            return 0;

        case WM_APP_INIT_VOICE:
            // Load once at startup to report problems early and warm the
            // disk cache, then let the idle timer release it.
            EnsureVoice(true);
            ScheduleIdle();
            return 0;

        case WM_APP_NATURAL_VOICE:
            OnNaturalVoiceMessage(wp, lp);
            return 0;

        case WM_APP_SETTINGS_CLOSED:
            m_settingsWindow.reset();
            ResumeHotkeys();
            ScheduleIdle();
            return 0;

        case WM_SETTINGCHANGE:
            // Light/dark mode, or a high contrast theme on or off.
            if (wp == SPI_SETHIGHCONTRAST ||
                (lp && CompareStringOrdinal(reinterpret_cast<LPCWSTR>(lp), -1, L"ImmersiveColorSet", -1, TRUE) ==
                           CSTR_EQUAL)) {
                gfx::AllowDarkMenus();
                m_overlay.OnThemeChanged();
                UpdateTray(true);
            }
            if (wp == SPI_SETWORKAREA) m_overlay.Reposition();  // the taskbar moved or resized
            return 0;

        case WM_SYSCOLORCHANGE:  // a contrast theme's colors changed
            m_overlay.OnThemeChanged();
            UpdateTray(true);
            return 0;

        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            UpdateTray(true);
            m_overlay.Reposition();
            return 0;

        case WM_POWERBROADCAST:
            if (wp == PBT_APMRESUMEAUTOMATIC) SetTimer(m_hwnd, kTimerDevices, kDeviceDebounceMs, nullptr);
            return TRUE;

        case WM_ENDSESSION:
            // Sign-out, shutdown, or Restart Manager (an installer) asking us
            // to close: exit cleanly so no icon-less instance is left behind.
            if (wp) DestroyWindow(m_hwnd);
            return 0;

        case WM_CLOSE:
            // Only sent from outside (taskkill without /f): exit cleanly.
            DestroyWindow(m_hwnd);
            return 0;

        case WM_DESTROY:
            m_hwnd = nullptr;
            PostQuitMessage(0);
            return 0;

        default:
            break;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Devices
// ---------------------------------------------------------------------------

void App::RefreshDevices() {
    const std::wstring oldInput = m_defaultInput;
    auto outputs = m_devices.GetActive(Flow::Output);
    auto inputs = m_devices.GetActive(Flow::Input);
    // Device names are voice commands: rebuild the grammar only when they change.
    auto sameNames = [](const std::vector<AudioDevice>& a, const std::vector<AudioDevice>& b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const AudioDevice& x, const AudioDevice& y) {
            return x.id == y.id && x.name == y.name && x.adapter == y.adapter;
        });
    };
    const bool namesChanged = !sameNames(outputs, m_outputs) || !sameNames(inputs, m_inputs);
    if (namesChanged) m_grammarDirty = true;
    m_outputs = std::move(outputs);
    m_inputs = std::move(inputs);
    if (namesChanged) PrepareNaturalVoice();  // a new device's name, ready before it is first said
    m_defaultOutput = m_devices.GetDefaultId(Flow::Output);
    m_defaultInput = m_devices.GetDefaultId(Flow::Input);
    if (oldInput != m_defaultInput) {
        m_devices.ResetInputMeter();
        m_voice.RestartAudio();  // listen on the new default microphone, as the meter does
    }
    UpdateTray();
    if (m_overlay.IsVisible()) m_overlay.Update(BuildOverlay());
    if (m_settingsWindow) m_settingsWindow->Refresh();
}

const AudioDevice* App::FindActive(Flow flow, const std::wstring& id) const {
    for (const auto& d : Devices(flow))
        if (d.id == id) return &d;
    return nullptr;
}

std::wstring App::DisplayName(const AudioDevice& device, Flow flow) const {
    auto nick = m_settings.nicknames.find(device.id);
    if (nick != m_settings.nicknames.end() && !nick->second.empty()) return nick->second;
    return DefaultDeviceName(device, flow);
}

wchar_t App::DeviceGlyph(const AudioDevice& device, Flow flow) {
    return GlyphFor(device, flow);
}

std::wstring App::DefaultDeviceName(const AudioDevice& device, Flow flow) const {
    // Two devices both called "Speakers"? Name them by their hardware instead
    // ("Klipsch The Fives"), or failing that by the full name.
    const auto& peers = Devices(flow);
    const bool nameTaken = std::any_of(peers.begin(), peers.end(), [&](const AudioDevice& d) {
        return d.id != device.id && util::EqualsNoCase(d.name, device.name);
    });
    if (!nameTaken) return device.name;
    const std::wstring hardware = CleanAdapterName(device.adapter);
    const bool hardwareTaken = hardware.empty() || std::any_of(peers.begin(), peers.end(), [&](const AudioDevice& d) {
        return d.id != device.id && util::EqualsNoCase(CleanAdapterName(d.adapter), hardware);
    });
    return hardwareTaken ? device.fullName : hardware;
}

std::wstring App::DisplayNameForId(const std::wstring& id, Flow flow) const {
    if (const AudioDevice* d = FindActive(flow, id)) return DisplayName(*d, flow);
    auto nick = m_settings.nicknames.find(id);
    if (nick != m_settings.nicknames.end() && !nick->second.empty()) return nick->second;
    AudioDevice d;
    if (m_devices.GetDevice(id, d)) return d.name;
    return L"A device";
}

OverlayRow App::BuildRow(Flow flow) const {
    OverlayRow row;
    const std::wstring& currentId = flow == Flow::Output ? m_defaultOutput : m_defaultInput;
    row.highlight = flow == Flow::Output ? m_highlightOutput : m_highlightInput;
    const AudioDevice* current = FindActive(flow, currentId);
    if (!current) {
        row.title = flow == Flow::Output ? L"No playback device" : L"No microphone";
        row.glyph = flow == Flow::Output ? glyph::Mute : glyph::Microphone;
        return row;
    }
    row.title = DisplayName(*current, flow);
    row.glyph = GlyphFor(*current, flow);

    std::vector<std::wstring> ids;
    for (const auto& d : Devices(flow)) ids.push_back(d.id);
    const auto& cycle = flow == Flow::Output ? m_settings.outputCycle : m_settings.inputCycle;
    const CycleChoice next = ChooseNextDevice(cycle, ids, currentId);
    if (next.kind == CycleChoice::Kind::Switch)
        row.subtitle = L"Next: " + DisplayNameForId(next.target, flow);
    else if (!next.missing.empty())
        row.subtitle = DisplayNameForId(next.missing, flow) + L" isn't connected";
    else
        row.subtitle = current->adapter;
    return row;
}

OverlayContent App::BuildOverlay() const {
    OverlayContent content;
    content.output = BuildRow(Flow::Output);
    content.input = BuildRow(Flow::Input);
    content.status = m_status;
    content.statusText = m_statusText;
    content.showMeter = m_session != Session::Idle && m_voice.IsListening();
    return content;
}

// ---------------------------------------------------------------------------
// Switching
// ---------------------------------------------------------------------------

App::Result App::SwitchNext(Flow flow) {
    RefreshDevices();  // act on the system as it is right now
    std::vector<std::wstring> ids;
    for (const auto& d : Devices(flow)) ids.push_back(d.id);
    const auto& cycle = flow == Flow::Output ? m_settings.outputCycle : m_settings.inputCycle;
    const std::wstring& current = flow == Flow::Output ? m_defaultOutput : m_defaultInput;
    const CycleChoice choice = ChooseNextDevice(cycle, ids, current);
    if (choice.kind == CycleChoice::Kind::Switch) return SwitchTo(flow, choice.target);

    const wchar_t* kind = flow == Flow::Output ? L"playback" : L"recording";
    Result r;
    r.outcome = Outcome::Warning;
    if (!choice.missing.empty())
        r.message = DisplayNameForId(choice.missing, flow) + L" isn't connected";
    else if (choice.kind == CycleChoice::Kind::AlreadyThere)
        r.message = std::wstring(L"No other ") + kind + L" device to switch to";
    else
        r.message = std::wstring(L"No ") + kind + L" devices found";
    if (!choice.missing.empty()) r.spoken = {DisplayNameForId(choice.missing, flow), L"isn't connected"};
    else r.spoken = {r.message};
    return r;
}

App::Result App::SwitchTo(Flow flow, const std::wstring& id) {
    Result r;
    // The id may come from a menu or voice command made before the device
    // was unplugged: check against the system as it is now.
    if (!FindActive(flow, id)) RefreshDevices();
    const std::wstring name = DisplayNameForId(id, flow);
    if (!FindActive(flow, id)) {
        r.outcome = Outcome::Warning;
        r.message = name + L" isn't connected";
        r.spoken = {name, L"isn't connected"};
        return r;
    }
    std::wstring& current = flow == Flow::Output ? m_defaultOutput : m_defaultInput;
    if (id == current) {
        r.outcome = Outcome::Unchanged;
        r.message = L"Already using " + name;
        r.spoken = {name};
        return r;
    }
    const HRESULT hr = m_devices.SetDefault(id, m_settings.switchCommunications);
    if (FAILED(hr)) {
        r.outcome = Outcome::Error;
        r.message = L"Couldn't switch to " + name;
        r.spoken = {L"Couldn't switch to", name};
        return r;
    }
    util::Log(L"Switched %s to %s", flow == Flow::Output ? L"playback" : L"recording", name.c_str());
    current = id;
    bool stoppedListening = false;
    if (flow == Flow::Output) {
        m_highlightOutput = true;
    } else {
        m_highlightInput = true;
        m_devices.ResetInputMeter();
        if (!m_voice.RestartAudio()) {  // keep listening on the microphone just chosen
            util::Log(L"Voice: couldn't listen on the new microphone");
            stoppedListening = true;
        }
    }
    UpdateTray();
    r.outcome = Outcome::Switched;
    // The highlighted row already shows the device; keep the status short.
    r.message = flow == Flow::Output ? L"Playback switched"
                : stoppedListening   ? L"Microphone switched. Couldn't listen on it"
                                     : L"Microphone switched";
    r.spoken = {name};
    return r;
}

App::Result App::Combine(const Result& output, const Result& input) {
    Result r;
    auto worst = [](Outcome a, Outcome b) { return static_cast<int>(a) > static_cast<int>(b) ? a : b; };
    if (output.outcome == Outcome::Switched || input.outcome == Outcome::Switched) {
        r.outcome = (output.outcome == Outcome::Error || input.outcome == Outcome::Error) ? Outcome::Error
                                                                                          : Outcome::Switched;
    } else {
        r.outcome = worst(output.outcome, input.outcome);
    }
    if (output.outcome == Outcome::Switched && input.outcome == Outcome::Switched) {
        r.message = L"Playback and microphone switched";
        r.spoken = output.spoken;
        r.spoken.push_back(L"and");
    } else {
        r.message = output.message + L"  ·  " + input.message;
        r.spoken = output.spoken;
        r.spoken.push_back(L".");
    }
    r.spoken.insert(r.spoken.end(), input.spoken.begin(), input.spoken.end());
    return r;
}

void App::BeginAction(Trigger trigger) {
    // A fresh action from the keyboard/menu starts a fresh overlay; within a
    // voice session switched rows stay highlighted ("switch" then "mic").
    if (trigger != Trigger::Voice && m_session == Session::Idle && !m_overlay.IsVisible()) {
        m_highlightOutput = false;
        m_highlightInput = false;
    }
}

void App::RunCommand(UINT command, Trigger trigger) {
    BeginAction(trigger);
    switch (command) {
        case kCmdOutput:
            Report(SwitchNext(Flow::Output), Chime::Output);
            break;
        case kCmdInput:
            Report(SwitchNext(Flow::Input), Chime::Input);
            break;
        case kCmdBoth: {
            Result output = SwitchNext(Flow::Output);
            Result input = SwitchNext(Flow::Input);
            Report(Combine(output, input), Chime::Both);
            break;
        }
        default:
            break;
    }
}

void App::SelectTarget(const VoiceTarget& target, Trigger trigger) {
    BeginAction(trigger);
    if (!target.outputId.empty() && !target.inputId.empty()) {
        Result output = SwitchTo(Flow::Output, target.outputId);
        Result input = SwitchTo(Flow::Input, target.inputId);
        Report(Combine(output, input), Chime::Both);
    } else if (!target.outputId.empty()) {
        Report(SwitchTo(Flow::Output, target.outputId), Chime::Output);
    } else if (!target.inputId.empty()) {
        Report(SwitchTo(Flow::Input, target.inputId), Chime::Input);
    }
}

void App::Report(const Result& result, Chime chime) {
    OverlayStatus status = OverlayStatus::Warning;
    switch (result.outcome) {
        case Outcome::Switched: status = OverlayStatus::Success; break;
        case Outcome::Unchanged: status = OverlayStatus::Info; break;
        case Outcome::Warning: status = OverlayStatus::Warning; break;
        case Outcome::Error: status = OverlayStatus::Error; break;
    }
    SetStatus(status, result.message);
    ScheduleIdle();

    const bool good = result.outcome == Outcome::Switched || result.outcome == Outcome::Unchanged;
    if (m_settings.sound == SoundMode::Chime)
        m_feedback.Play(good ? chime : Chime::Error);
    else if (m_settings.sound == SoundMode::Speech)
        m_feedback.Speak(result.spoken);

    ShowOverlay(m_session == Session::Idle ? static_cast<UINT>(kResultVisibleMs) : 0);
}

// ---------------------------------------------------------------------------
// Shortcuts and the push-to-talk session
// ---------------------------------------------------------------------------

std::vector<Hotkey> App::RegisterHotkeys(const Settings& settings) {
    UnregisterHotkeys();
    struct Entry {
        int id;
        Hotkey key;
    };
    const Entry entries[] = {
        {kHotkeyHold, settings.holdHotkey}, {kHotkeyOutput, settings.outputHotkey}, {kHotkeyInput, settings.inputHotkey}};
    std::vector<Hotkey> taken;
    std::vector<std::wstring> names;
    for (const Entry& e : entries) {
        if (!e.key.IsSet()) continue;
        if (!TakeHotkey(m_hwnd, e.id, e.key)) {
            util::Log(L"Shortcut %s unavailable (error %u)", e.key.ToConfig().c_str(), GetLastError());
            taken.push_back(e.key);
            names.push_back(e.key.ToDisplay());
        }
    }
    m_hotkeysRegistered = true;
    m_hotkeyError.clear();
    m_holdTaken = std::find(taken.begin(), taken.end(), settings.holdHotkey) != taken.end();
    if (!taken.empty())
        m_hotkeyError = util::Join(names, L", ") + (names.size() == 1 ? L" is" : L" are") +
                        L" already used by Windows or another app.";
    return taken;
}

void App::UnregisterHotkeys() {
    if (!m_hwnd) return;
    for (int id : {kHotkeyHold, kHotkeyOutput, kHotkeyInput}) UnregisterHotKey(m_hwnd, id);
    m_hotkeysRegistered = false;
}

void App::SuspendHotkeys() {
    if (m_session != Session::Idle) EndSession(true);
    UnregisterHotkeys();
}

void App::ResumeHotkeys() {
    // Failures were already reported at startup or when settings were applied.
    if (!m_hotkeysRegistered) RegisterHotkeys(m_settings);
}

void App::OnHoldHotkey() {
    if (m_session == Session::HandsFree || m_session == Session::Lingering) {
        EndSession(true);  // tapping again closes
        return;
    }
    if (m_session == Session::Holding) return;

    RefreshDevices();
    m_session = Session::Holding;
    m_sessionStart = GetTickCount64();
    m_firstKeyPoll = true;
    m_triggerVk = m_settings.holdHotkey.vk;
    m_phraseActive = m_soundActive = false;
    m_highlightOutput = m_highlightInput = false;
    KillTimer(m_hwnd, kTimerIdle);

    // Overlay first, so it appears the instant the key goes down.
    if (m_settings.voiceEnabled)
        SetStatus(OverlayStatus::Listening, ListeningText());
    else
        SetStatus(OverlayStatus::Info, L"Voice commands are off");
    ShowOverlay(0);
    m_messageShownAt = 0;  // the opening status isn't a result to linger on

    if (m_settings.voiceEnabled) {
        // Loading the speech engine or opening a (Bluetooth) microphone can
        // block for a moment, so let the panel start fading in first.
        SetTimer(m_hwnd, kTimerStartListening, kStartListeningDelayMs, nullptr);
    } else {
        SetTimer(m_hwnd, kTimerKeyPoll, 20, nullptr);
    }
}

void App::StartListening() {
    KillTimer(m_hwnd, kTimerStartListening);
    if (m_session != Session::Holding) return;
    m_overlay.Advance();

    bool listening = false;
    if (EnsureVoice(false)) {
        if (m_grammarDirty) RebuildGrammar();
        listening = m_voice.Start();
    }
    if (!listening)
        SetStatus(m_voiceError.empty() ? OverlayStatus::Error : OverlayStatus::Warning,
                  !m_voiceError.empty()        ? m_voiceError
                  : !m_voice.HasCommands() && m_voice.IsReady() ? L"Couldn't set up the voice commands"
                                                                : L"Couldn't open the microphone");
    if (m_overlay.IsVisible()) m_overlay.Update(BuildOverlay());  // level meter on
    m_messageShownAt = 0;
    SetTimer(m_hwnd, kTimerKeyPoll, 20, nullptr);
}

void App::OnKeyPoll() {
    if (m_session != Session::Holding) {
        KillTimer(m_hwnd, kTimerKeyPoll);
        return;
    }
    NoteOwnVoice();
    const ULONGLONG held = GetTickCount64() - m_sessionStart;
    const bool down = (GetAsyncKeyState(static_cast<int>(m_triggerVk)) & 0x8000) != 0;
    // Key already up the first time we look: it was released while the
    // microphone was opening, so it was a tap, however long that took.
    const bool tap = held < kTapMs || (m_firstKeyPoll && !down);
    m_firstKeyPoll = false;
    if (down && held < kMaxHoldMs) return;
    KillTimer(m_hwnd, kTimerKeyPoll);

    if (!m_voice.IsListening()) {
        EndSession(false, tap ? kPeekVisibleMs : 0);
        return;
    }
    if (tap) {
        // A quick tap: keep listening hands-free for a few seconds.
        m_session = Session::HandsFree;
        m_handsFreeDeadline = GetTickCount64() + kHandsFreeMs;
    } else {
        // Released: give a phrase in progress time to finish.
        m_session = Session::Lingering;
        m_lingerStart = GetTickCount64();
    }
    SetTimer(m_hwnd, kTimerSession, 40, nullptr);
}

void App::NoteOwnVoice() {
    if (m_feedback.IsSpeaking()) m_ownVoiceAt = GetTickCount64();
}

void App::OnSessionTick() {
    NoteOwnVoice();
    const ULONGLONG now = GetTickCount64();
    const bool busy = m_phraseActive || m_soundActive;
    if (m_session == Session::Lingering) {
        const ULONGLONG waited = now - m_lingerStart;
        if ((!busy && waited >= kLingerQuietMs) || waited >= kLingerMaxMs) EndSession(false);
    } else if (m_session == Session::HandsFree) {
        if (now >= m_handsFreeDeadline && (!busy || now >= m_handsFreeDeadline + kLingerMaxMs)) EndSession(false);
    } else {
        KillTimer(m_hwnd, kTimerSession);
    }
}

void App::EndSession(bool immediately, UINT minVisibleMs) {
    if (m_hwnd) {
        KillTimer(m_hwnd, kTimerStartListening);
        KillTimer(m_hwnd, kTimerKeyPoll);
        KillTimer(m_hwnd, kTimerSession);
    }
    if (m_session == Session::Idle) return;
    m_session = Session::Idle;
    m_voice.Stop();
    m_phraseActive = m_soundActive = false;
    ScheduleIdle();

    UINT delay = 0;
    if (!immediately) {
        const ULONGLONG now = GetTickCount64();
        if (m_messageShownAt && now - m_messageShownAt < kResultVisibleMs)
            delay = static_cast<UINT>(kResultVisibleMs - (now - m_messageShownAt));
        delay = std::max(delay, minVisibleMs);
        if (!delay) delay = 120;
    }
    if (m_status == OverlayStatus::Listening) {
        // No longer listening: don't say so (the panel may stay up while
        // the mouse is on it).
        m_status = OverlayStatus::None;
        m_statusText.clear();
    }
    m_overlay.Update(BuildOverlay());  // meter off
    if (immediately)
        m_overlay.HideNow();  // closed on purpose, even with the mouse over it
    else
        m_overlay.HideAfter(delay);
}

void App::SetStatus(OverlayStatus status, const std::wstring& text) {
    m_status = status;
    m_statusText = text;
    if (status != OverlayStatus::Listening && status != OverlayStatus::None) m_messageShownAt = GetTickCount64();
    if (m_overlay.IsVisible()) m_overlay.Update(BuildOverlay());
}

std::wstring App::ListeningText() const {
    const std::wstring output = m_settings.outputWords.empty() ? L"switch" : m_settings.outputWords.front();
    std::wstring input = L"mic";
    if (!m_settings.inputWords.empty())
        input = *std::min_element(m_settings.inputWords.begin(), m_settings.inputWords.end(),
                                  [](const std::wstring& a, const std::wstring& b) { return a.size() < b.size(); });
    return L"Listening… say " + Quote(output) + L" or " + Quote(input);
}

std::wstring App::HintText() const {
    if (m_settings.holdHotkey.IsSet() && !m_holdTaken)
        return L"Hold " + m_settings.holdHotkey.ToDisplay() + L" and say " +
               Quote(m_settings.outputWords.empty() ? L"switch" : m_settings.outputWords.front());
    return L"Right-click the tray icon to switch devices";
}

// ---------------------------------------------------------------------------
// Voice
// ---------------------------------------------------------------------------

bool App::EnsureVoice(bool notifyOnError) {
    if (m_voice.IsReady()) return true;
    if (!m_settings.voiceEnabled) return false;
    const ULONGLONG start = GetTickCount64();
    std::wstring error;
    if (!m_voice.Init(m_hwnd, WM_APP_SPEECH, &error)) {
        m_voiceError = error;
        if (notifyOnError) m_tray.Notify(L"Voice commands are unavailable", error, true);
        return false;
    }
    m_voiceError.clear();
    RebuildGrammar();  // a fresh engine has no grammar yet
    util::Log(L"Speech engine loaded in %llu ms", GetTickCount64() - start);
    return true;
}

void App::SetVoiceEnabled(bool enabled) {
    m_settings.voiceEnabled = enabled;
    m_store.Save(m_settings);
    if (enabled) {
        m_voiceError.clear();
        EnsureVoice(true);
    } else {
        if (m_session != Session::Idle) EndSession(true);
        m_voice.Shutdown();  // give the speech engine's memory back
    }
    ScheduleIdle();
}

void App::StartTrayRetry() {
    m_trayRetries = 0;
    if (m_trayRetrying) return;
    m_trayRetrying = true;
    SetTimer(m_hwnd, kTimerTrayRetry, kTrayRetryMs, nullptr);
}

void App::RetryTray() {
    if (m_tray.IsAdded() || m_tray.Readd() || ++m_trayRetries >= kTrayRetries) {
        KillTimer(m_hwnd, kTimerTrayRetry);
        m_trayRetrying = false;
        util::Log(m_tray.IsAdded() ? L"Tray icon added" : L"Tray icon could not be added");
    }
}

void App::ScheduleIdle() {
    if (m_hwnd) SetTimer(m_hwnd, kTimerIdle, kIdleMs, nullptr);
}

void App::OnIdle() {
    if (m_session != Session::Idle || m_settingsWindow || m_overlay.IsVisible() || m_feedback.IsSpeaking()) {
        ScheduleIdle();  // still in use; look again later
        return;
    }
    m_feedback.ReleaseVoice();  // text-to-speech, if "say the device name" is used
    if (m_voice.IsReady()) {
        m_voice.Shutdown();
        util::Log(L"Speech engine released (idle)");
    }
    CoFreeUnusedLibrariesEx(0, 0);
    // Nothing runs until the next key press, so let Windows have the pages
    // back now rather than whenever it gets around to trimming them.
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

void App::RebuildGrammar() {
    if (!m_voice.IsReady()) return;
    std::vector<VoicePhrase> phrases;
    std::vector<std::wstring> used;
    auto add = [&](const std::wstring& raw, UINT id) {
        std::wstring text = util::ToLower(util::Trim(raw));
        if (text.empty() || std::find(used.begin(), used.end(), text) != used.end()) return false;
        used.push_back(text);
        phrases.push_back({text, id});
        return true;
    };
    for (const auto& w : m_settings.outputWords) add(w, kCmdOutput);
    for (const auto& w : m_settings.inputWords) add(w, kCmdInput);
    for (const wchar_t* w : {L"both", L"switch both"}) add(w, kCmdBoth);
    for (const wchar_t* w : {L"cancel", L"never mind", L"close"}) add(w, kCmdCancel);
    for (const wchar_t* w : {L"settings", L"open settings"}) add(w, kCmdSettings);

    // Device names: "headphones" goes straight to that device. Names shared by
    // two devices on the same side are ambiguous and left out.
    struct Named {
        std::wstring outputId, inputId;
        int outputs = 0, inputs = 0;
    };
    std::map<std::wstring, Named> names;
    for (const auto& d : m_outputs) {
        std::wstring n = SpeakableName(DisplayName(d, Flow::Output));
        if (n.empty()) continue;
        names[n].outputId = d.id;
        ++names[n].outputs;
    }
    for (const auto& d : m_inputs) {
        std::wstring n = SpeakableName(DisplayName(d, Flow::Input));
        if (n.empty()) continue;
        names[n].inputId = d.id;
        ++names[n].inputs;
    }
    m_voiceTargets.clear();
    for (const auto& [name, entry] : names) {
        if (entry.outputs > 1 || entry.inputs > 1) continue;
        const UINT id = kCmdDeviceBase + static_cast<UINT>(m_voiceTargets.size());
        if (add(name, id)) m_voiceTargets.push_back({entry.outputId, entry.inputId});
    }

    if (m_voice.SetPhrases(phrases))
        m_grammarDirty = false;
    else
        util::Log(L"Voice: couldn't build the command list");  // tried again next time
}

void App::OnSpeechEvents() {
    for (const VoiceEvent& e : m_voice.TakeEvents()) {
        const bool active = m_session != Session::Idle;
        switch (e.type) {
            case VoiceEvent::Type::PhraseStarted:
                m_phraseActive = true;
                if (active && m_status == OverlayStatus::Warning) SetStatus(OverlayStatus::Listening, ListeningText());
                break;
            case VoiceEvent::Type::SoundStarted:
                m_soundActive = true;
                break;
            case VoiceEvent::Type::SoundEnded:
                m_soundActive = false;
                break;
            case VoiceEvent::Type::Recognized:
                m_phraseActive = false;
                if (active) OnVoiceCommand(e.id, e.startTick);
                break;
            case VoiceEvent::Type::NotUnderstood:
                m_phraseActive = false;
                if (active) {
                    const std::wstring hint = ListeningText();
                    SetStatus(OverlayStatus::Warning,
                              L"Didn't catch that. Try " + hint.substr(hint.find(L"“")));
                }
                break;
            case VoiceEvent::Type::StreamEnded:
                m_phraseActive = m_soundActive = false;
                if (active && FAILED(e.error)) {
                    util::Log(L"Microphone stream failed: 0x%08X", e.error);
                    SetStatus(OverlayStatus::Error, e.error == E_ACCESSDENIED
                                                        ? L"Can't use the microphone. Check Windows privacy settings."
                                                        : L"The microphone stopped. Is it still connected?");
                }
                break;
        }
    }
}

void App::OnVoiceCommand(UINT id, ULONGLONG startTick) {
    // With spoken feedback, the microphone can hear our own voice saying a
    // device name. Never act on that: the engine reports words a moment after
    // they end, so also ignore words that began while we were talking.
    NoteOwnVoice();
    if (m_feedback.IsSpeaking() || (m_ownVoiceAt && startTick <= m_ownVoiceAt + kOwnVoiceTailMs)) {
        util::Log(L"Voice: ignored, it began while AudioSwitch was talking");
        return;
    }
    if (id == kCmdCancel) {
        EndSession(true);
        return;
    }
    if (id == kCmdSettings) {
        EndSession(true);
        OpenSettings();
        return;
    }
    if (id >= kCmdDeviceBase && id - kCmdDeviceBase < m_voiceTargets.size())
        SelectTarget(m_voiceTargets[id - kCmdDeviceBase], Trigger::Voice);
    else
        RunCommand(id, Trigger::Voice);
    // Hands-free: after a switch, a moment for a follow-up command, then
    // close. Follow-ups never reach past a hard limit, so the mic can't stay
    // open by itself.
    if (m_session == Session::HandsFree && m_status == OverlayStatus::Success)
        m_handsFreeDeadline = std::min(GetTickCount64() + kFollowUpMs, m_sessionStart + kHandsFreeMaxMs);
}

// ---------------------------------------------------------------------------
// Tray, menu, settings window
// ---------------------------------------------------------------------------

void App::UpdateTray(bool forceIcon) {
    const AudioDevice* output = FindActive(Flow::Output, m_defaultOutput);
    const AudioDevice* input = FindActive(Flow::Input, m_defaultInput);
    const wchar_t g = output ? GlyphFor(*output, Flow::Output) : glyph::Mute;
    const D2D1_COLOR_F ink = gfx::TaskbarInk();
    const bool sameInk = ink.r == m_trayInk.r && ink.g == m_trayInk.g && ink.b == m_trayInk.b;

    if (forceIcon || !m_trayIcon || g != m_trayGlyph || !sameInk) {
        // Draw at the taskbar's scale. GetDpiForSystem() is fixed at the value
        // the process started with, so it misses later scaling changes.
        UINT dpi = 0;
        if (HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr)) dpi = GetDpiForWindow(taskbar);
        if (!dpi) dpi = GetDpiForSystem();
        const int size = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
        HICON icon = gfx::CreateGlyphIcon(g, size, ink);
        if (!icon) LoadIconMetric(m_instance, MAKEINTRESOURCEW(IDI_APP), LIM_SMALL, &icon);
        HICON old = m_trayIcon;
        m_trayIcon = icon;
        m_trayGlyph = g;
        m_trayInk = ink;
        if (old) {
            m_tray.Update(m_trayIcon, m_trayTip);
            DestroyIcon(old);
        }
    }

    m_trayTip = std::wstring(kAppName) + L"\nPlayback: " +
                (output ? DisplayName(*output, Flow::Output) : std::wstring(L"none")) + L"\nMicrophone: " +
                (input ? DisplayName(*input, Flow::Input) : std::wstring(L"none"));
    m_tray.Update(m_trayIcon, m_trayTip);
    // The shell can drop the icon when it's busy (after sleep, under load).
    if (m_tray.IsWanted() && !m_tray.IsAdded()) StartTrayRetry();
}

void App::ShowTrayMenu(POINT anchor) {
    // One key press can bring both NIN_KEYSELECT and NIN_SELECT.
    if (m_trayMenuOpen) return;
    RefreshDevices();
    // Copies: the lists may change while the menu is open.
    const std::vector<AudioDevice> outputs = m_outputs;
    const std::vector<AudioDevice> inputs = m_inputs;

    HMENU menu = CreatePopupMenu();
    auto header = [&](const wchar_t* text) { AppendMenuW(menu, MF_STRING | MF_DISABLED | MF_GRAYED, 0, text); };
    auto devices = [&](const std::vector<AudioDevice>& list, Flow flow, UINT base, const std::wstring& current) {
        if (list.empty()) AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"No devices");
        for (size_t i = 0; i < list.size() && i < kMenuMaxDevices; ++i) {
            const UINT flags = MF_STRING | (list[i].id == current ? MF_CHECKED : MF_UNCHECKED);
            AppendMenuW(menu, flags, base + static_cast<UINT>(i), MenuText(DisplayName(list[i], flow)).c_str());
        }
    };
    auto withKey = [](const wchar_t* text, const Hotkey& key) {
        return key.IsSet() ? std::wstring(text) + L"\t" + key.ToDisplay() : std::wstring(text);
    };

    header(L"Playback");
    devices(outputs, Flow::Output, kMenuOutputBase, m_defaultOutput);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    header(L"Microphone");
    devices(inputs, Flow::Input, kMenuInputBase, m_defaultInput);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuSwitchOutput, withKey(L"Switch playback", m_settings.outputHotkey).c_str());
    AppendMenuW(menu, MF_STRING, kMenuSwitchInput, withKey(L"Switch microphone", m_settings.inputHotkey).c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (m_settings.voiceEnabled ? MF_CHECKED : 0), kMenuVoice, L"Voice commands");
    AppendMenuW(menu, MF_STRING | (startup::IsEnabled() ? MF_CHECKED : 0), kMenuStartup, L"Start with Windows");
    AppendMenuW(menu, MF_STRING, kMenuSettings, L"Settings…");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuExit, L"Exit");

    // Required for the menu to close when clicking elsewhere.
    SetForegroundWindow(m_hwnd);
    const UINT align = GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
    m_trayMenuOpen = true;
    const UINT command = static_cast<UINT>(TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | align, anchor.x, anchor.y, m_hwnd,
        nullptr));
    m_trayMenuOpen = false;
    PostMessageW(m_hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    if (command >= kMenuOutputBase && command < kMenuOutputBase + outputs.size()) {
        BeginAction(Trigger::Menu);
        Report(SwitchTo(Flow::Output, outputs[command - kMenuOutputBase].id), Chime::Output);
    } else if (command >= kMenuInputBase && command < kMenuInputBase + inputs.size()) {
        BeginAction(Trigger::Menu);
        Report(SwitchTo(Flow::Input, inputs[command - kMenuInputBase].id), Chime::Input);
    } else {
        switch (command) {
            case kMenuSwitchOutput: RunCommand(kCmdOutput, Trigger::Menu); break;
            case kMenuSwitchInput: RunCommand(kCmdInput, Trigger::Menu); break;
            case kMenuVoice: SetVoiceEnabled(!m_settings.voiceEnabled); break;
            case kMenuStartup:
                if (!startup::SetEnabled(!startup::IsEnabled()))
                    m_tray.Notify(kAppName, L"Couldn't change the \"Start with Windows\" setting.", true);
                break;
            case kMenuSettings: OpenSettings(); break;
            case kMenuExit: DestroyWindow(m_hwnd); return;
            default: break;
        }
    }
    if (m_settingsWindow) m_settingsWindow->Refresh();  // voice or startup may have changed
}

void App::OnOverlayAction(OverlayAction action) {
    switch (action) {
        case OverlayAction::SwitchOutput: RunCommand(kCmdOutput, Trigger::Menu); break;
        case OverlayAction::SwitchInput: RunCommand(kCmdInput, Trigger::Menu); break;
        case OverlayAction::OpenSettings:
            if (m_session != Session::Idle) EndSession(true);
            m_overlay.HideNow();
            OpenSettings();
            break;
        default: break;
    }
}

void App::OpenSettings() {
    if (m_settingsWindow) {
        m_settingsWindow->BringToFront();
        return;
    }
    RefreshDevices();
    m_settingsWindow = std::make_unique<SettingsWindow>(*this, m_instance, m_hwnd);
    if (!m_settingsWindow->Open(std::exchange(m_showWelcome, false))) m_settingsWindow.reset();
}

void App::OnRemoteCommand(RemoteCommand command) {
    switch (command) {
        case RemoteCommand::OpenSettings: OpenSettings(); break;
        case RemoteCommand::SwitchOutput: RunCommand(kCmdOutput, Trigger::Remote); break;
        case RemoteCommand::SwitchInput: RunCommand(kCmdInput, Trigger::Remote); break;
        case RemoteCommand::ShowStatus:
            if (m_session != Session::Idle) break;
            RefreshDevices();
            m_highlightOutput = m_highlightInput = false;
            SetStatus(OverlayStatus::Info, HintText());
            ShowOverlay(2500);
            break;
        case RemoteCommand::Exit: DestroyWindow(m_hwnd); break;
        default: break;
    }
}

void App::ShowOverlay(UINT hideAfterMs) {
    if (m_settings.overlay == OverlayMode::Off) return;
    m_overlay.SetPlacement(m_settings.overlay);
    m_overlay.Show(BuildOverlay());
    if (hideAfterMs) m_overlay.HideAfter(hideAfterMs);
}

void App::PreviewSound(SoundMode mode) {
    if (mode == SoundMode::Chime) {
        m_feedback.Play(Chime::Output);
    } else if (mode == SoundMode::Speech) {
        m_feedback.Speak({PreviewPhrase()});
        ScheduleIdle();  // releases the text-to-speech engine later
    }
}

std::wstring App::PreviewPhrase() const {
    const AudioDevice* output = FindActive(Flow::Output, m_defaultOutput);
    return output ? DisplayName(*output, Flow::Output) : std::wstring(L"No playback device");
}

// ---------------------------------------------------------------------------
// The natural voice
// ---------------------------------------------------------------------------

std::wstring App::NaturalVoiceFolder() const {
    // Next to settings.ini when AudioSwitch runs portable, otherwise in
    // %LOCALAPPDATA% (it is a cache: it doesn't belong in a roaming profile).
    const std::wstring& ini = m_store.Path();
    const std::wstring dir = ini.substr(0, ini.find_last_of(L'\\'));
    if (util::EqualsNoCase(dir, util::ExeDirectory())) return dir + L"\\Voice";
    PWSTR local = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) base = local;
    CoTaskMemFree(local);
    if (base.empty()) return dir + L"\\Voice";
    return base + L"\\" + kAppName + L"\\Voice";
}

void App::UpdateNaturalVoice(bool preview) {
    const bool on = m_settings.sound == SoundMode::Speech && m_settings.naturalVoice;
    const bool wasOn = m_naturalVoice.Enabled();
    const std::wstring before = m_naturalVoice.Voice();
    m_naturalVoice.SetVoice(m_settings.naturalVoiceName);
    m_naturalVoice.SetEnabled(on);
    m_naturalVoiceState = m_naturalVoice.GetState();
    if (!on) {
        m_previewNaturalVoice = false;
        return;
    }
    if (wasOn && before == m_naturalVoice.Voice()) return;
    PrepareNaturalVoice();
    // Turned on or another voice chosen in Settings: say the playback
    // device's name in it, now if its clip is ready, otherwise once it is.
    if (preview) m_previewNaturalVoice = true;
    PreviewNaturalVoiceIfReady();
}

void App::PreviewNaturalVoiceIfReady() {
    if (!m_previewNaturalVoice) return;
    const NaturalVoice::State state = m_naturalVoice.GetState();
    if (state == NaturalVoice::State::Downloading) return;
    const bool working = state == NaturalVoice::State::Ready || state == NaturalVoice::State::Preparing;
    if (working && !m_naturalVoice.CanSay({PreviewPhrase()}) && m_naturalVoice.IsRendering()) return;  // coming
    m_previewNaturalVoice = false;
    if (working && m_settingsWindow && m_naturalVoice.CanSay({PreviewPhrase()})) PreviewSound(SoundMode::Speech);
}

bool App::RemoveNaturalVoice() {
    if (m_naturalVoice.Enabled()) return false;
    const bool removed = m_naturalVoice.RemoveFiles();
    m_naturalVoiceState = m_naturalVoice.GetState();
    if (m_settingsWindow) m_settingsWindow->Refresh();
    return removed;
}

void App::PrepareNaturalVoice() {
    if (!m_naturalVoice.Enabled()) return;
    // What Settings plays when the voice changes, on its own so it's ready in
    // about a second; then everything Report() can say, device names first.
    m_naturalVoice.Prepare({PreviewPhrase()});
    std::vector<std::wstring> phrases;
    for (const auto& d : m_outputs) phrases.push_back(DisplayName(d, Flow::Output));
    for (const auto& d : m_inputs) phrases.push_back(DisplayName(d, Flow::Input));
    for (const wchar_t* fixed : {L"and", L"isn't connected", L"Couldn't switch to", L"No playback device",
                                 L"No other playback device to switch to", L"No other recording device to switch to",
                                 L"No playback devices found", L"No recording devices found"})
        phrases.emplace_back(fixed);
    m_naturalVoice.Prepare(phrases);
}

void App::OnNaturalVoiceMessage(WPARAM wp, LPARAM lp) {
    const NaturalVoice::Event event = m_naturalVoice.OnMessage(wp, lp);
    if (event == NaturalVoice::Event::None) return;
    const NaturalVoice::State before = m_naturalVoiceState;
    m_naturalVoiceState = m_naturalVoice.GetState();
    if (before == NaturalVoice::State::Downloading && m_naturalVoiceState != NaturalVoice::State::Downloading &&
        m_naturalVoice.IsInstalled()) {
        PrepareNaturalVoice();  // just installed: render the names
        m_naturalVoiceState = m_naturalVoice.GetState();
    }
    PreviewNaturalVoiceIfReady();
    if (m_settingsWindow) m_settingsWindow->Refresh();
}

bool App::ApplySettings(const Settings& settings, std::wstring& error) {
    // Settings apply on every click, so only a shortcut that was just changed
    // can be refused. One that was already unavailable stays as it is (and
    // HotkeyError() says so) rather than blocking every other change.
    const Hotkey Settings::*slots[] = {&Settings::holdHotkey, &Settings::outputHotkey, &Settings::inputHotkey};
    bool changed[3] = {};
    for (int i = 0; i < 3; ++i) changed[i] = !(settings.*slots[i] == m_settings.*slots[i]);
    for (int i = 0; i < 3; ++i)
        for (int j = i + 1; j < 3; ++j)
            if ((changed[i] || changed[j]) && (settings.*slots[i]).IsSet() && settings.*slots[i] == settings.*slots[j]) {
                error = (settings.*slots[i]).ToDisplay() + L" is used for two different actions.";
                return false;
            }

    if (changed[0] || changed[1] || changed[2] || !m_hotkeysRegistered) {
        for (const Hotkey& key : RegisterHotkeys(settings)) {
            const bool isNew = std::none_of(std::begin(slots), std::end(slots),
                                            [&](auto slot) { return m_settings.*slot == key; });
            if (isNew) {
                error = key.ToDisplay() + L" is already used by Windows or another app.";
                RegisterHotkeys(m_settings);  // put the current shortcuts back
                return false;
            }
        }
    }

    const Settings old = std::exchange(m_settings, settings);
    // Settings apply on every click, so report a failing save once, not every time.
    const bool saved = m_store.Save(m_settings);
    if (!saved && !m_saveFailed)
        m_tray.Notify(L"Couldn't save settings", L"AudioSwitch couldn't write " + m_store.Path(), true);
    m_saveFailed = !saved;

    // Words and nicknames are voice commands. The grammar is rebuilt when
    // listening starts, so nothing loads here unless voice was just turned on.
    if (old.outputWords != settings.outputWords || old.inputWords != settings.inputWords ||
        old.nicknames != settings.nicknames)
        m_grammarDirty = true;
    if (!settings.voiceEnabled) {
        if (m_session != Session::Idle) EndSession(true);
        m_voice.Shutdown();
        m_voiceError.clear();
    } else if (!old.voiceEnabled) {
        m_voiceError.clear();
        EnsureVoice(false);  // Settings shows any problem itself
        ScheduleIdle();
    }
    UpdateNaturalVoice((settings.naturalVoice && !old.naturalVoice) || settings.naturalVoiceName != old.naturalVoiceName);
    if (old.nicknames != settings.nicknames) PrepareNaturalVoice();  // a renamed device says its new name
    m_overlay.SetPlacement(m_settings.overlay);
    UpdateTray(true);
    return true;
}
