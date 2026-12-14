// AudioSwitch tests. Console app: returns 0 when everything passes.
//   AudioSwitchTests.exe            unit tests + speech recognition tests
//   AudioSwitchTests.exe --no-voice unit tests only (e.g. on CI without a speech engine)

#include "DeviceCycle.h"
#include "Feedback.h"
#include "Hotkey.h"
#include "Settings.h"
#include "Util.h"
#include "Voice.h"

#include <cstdio>
#include <cstring>

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                \
    do {                                                                           \
        ++g_checks;                                                                \
        if (!(cond)) {                                                             \
            ++g_failures;                                                          \
            std::printf("  FAILED: %s  (%s:%d)\n", #cond, __FILE__, __LINE__);     \
        }                                                                          \
    } while (0)

#define CHECK_EQ(a, b) CHECK((a) == (b))

void TestHotkeys() {
    std::printf("hotkeys\n");
    Hotkey hk{MOD_WIN | MOD_SHIFT, 'A'};
    CHECK(hk.ToConfig() == L"Win+Shift+A");
    CHECK(Hotkey::FromConfig(L"Win+Shift+A") == hk);
    CHECK(Hotkey::FromConfig(L" shift + win + a ") == hk);

    for (Hotkey h : {Hotkey{MOD_CONTROL | MOD_ALT, VK_F12}, Hotkey{0, VK_PAUSE}, Hotkey{MOD_CONTROL, VK_SPACE},
                     Hotkey{MOD_ALT | MOD_SHIFT, VK_NUMPAD7}, Hotkey{MOD_WIN, VK_OEM_3}, Hotkey{MOD_CONTROL, VK_F24},
                     Hotkey{MOD_CONTROL, '7'}, Hotkey{MOD_CONTROL, 0xB3}}) {
        CHECK(Hotkey::FromConfig(h.ToConfig()) == h);
    }

    CHECK(!Hotkey::FromConfig(L"").IsSet());
    CHECK(!Hotkey::FromConfig(L"Ctrl+Alt").IsSet());
    CHECK(!Hotkey::FromConfig(L"Ctrl+Banana").IsSet());
    CHECK(!Hotkey::FromConfig(L"A+Ctrl").IsSet());
    CHECK(!Hotkey::FromConfig(L"F25").IsSet());
    CHECK(Hotkey::FromConfig(L"F1").vk == VK_F1);
    CHECK(Hotkey::FromConfig(L"ctrl+f").vk == 'F');
    CHECK(Hotkey{}.ToDisplay() == L"None");
    CHECK((Hotkey{MOD_WIN | MOD_SHIFT, 'A'}.ToDisplay() == L"Win + Shift + A"));
    CHECK(Hotkey::UsableWithoutModifier(VK_F13));
    CHECK(!Hotkey::UsableWithoutModifier('A'));
    CHECK(Hotkey::IsModifierKey(VK_LWIN));
    CHECK(Hotkey::IsAllowed(MOD_WIN | MOD_SHIFT, 'A'));
    CHECK(Hotkey::IsAllowed(MOD_CONTROL, '1'));
    CHECK(Hotkey::IsAllowed(0, VK_F13));
    CHECK(Hotkey::IsAllowed(MOD_SHIFT, VK_F9));
    CHECK(!Hotkey::IsAllowed(0, 'A'));
    CHECK(!Hotkey::IsAllowed(MOD_SHIFT, 'A'));    // would break capital letters
    CHECK(!Hotkey::IsAllowed(MOD_SHIFT, VK_TAB));  // would break Shift+Tab
    CHECK(!Hotkey::IsAllowed(MOD_CONTROL, VK_SHIFT));
}

void TestCycle() {
    std::printf("device cycling\n");
    using K = CycleChoice::Kind;
    const std::vector<std::wstring> active = {L"a", L"b", L"c"};

    // Two ticked devices toggle.
    auto r = ChooseNextDevice({L"a", L"b"}, active, L"a");
    CHECK(r.kind == K::Switch && r.target == L"b");
    r = ChooseNextDevice({L"a", L"b"}, active, L"b");
    CHECK(r.kind == K::Switch && r.target == L"a");
    // Current default not in the list: go to the first ticked one.
    r = ChooseNextDevice({L"a", L"b"}, active, L"c");
    CHECK(r.kind == K::Switch && r.target == L"a");
    // Nothing ticked: cycle through everything, wrapping around.
    r = ChooseNextDevice({}, active, L"c");
    CHECK(r.kind == K::Switch && r.target == L"a");
    r = ChooseNextDevice({}, active, L"a");
    CHECK(r.kind == K::Switch && r.target == L"b");
    // One ticked device unplugged: report it.
    r = ChooseNextDevice({L"x", L"a"}, active, L"a");
    CHECK(r.kind == K::AlreadyThere && r.missing == L"x");
    r = ChooseNextDevice({L"x", L"a"}, active, L"b");
    CHECK(r.kind == K::Switch && r.target == L"a" && r.missing == L"x");
    // Everything ticked is unplugged.
    r = ChooseNextDevice({L"x", L"y"}, active, L"a");
    CHECK(r.kind == K::NoneAvailable && r.missing == L"x");
    // No devices at all.
    r = ChooseNextDevice({}, {}, L"");
    CHECK(r.kind == K::NoneAvailable);
    // Only one device in the system.
    r = ChooseNextDevice({}, {L"a"}, L"a");
    CHECK(r.kind == K::AlreadyThere);
    // No current default (e.g. right after unplugging).
    r = ChooseNextDevice({L"a", L"b"}, active, L"");
    CHECK(r.kind == K::Switch && r.target == L"a");
    // Duplicate ids in a hand-edited file don't break cycling.
    r = ChooseNextDevice({L"a", L"a", L"b"}, active, L"a");
    CHECK(r.kind == K::Switch && r.target == L"b");
}

void TestSpeakableNames() {
    std::printf("speakable names\n");
    CHECK(SpeakableName(L"Speakers (Realtek(R) Audio)") == L"speakers");
    CHECK(SpeakableName(L"LG ULTRAGEAR 27") == L"lg ultragear 27");
    CHECK(SpeakableName(L"Headset-Earphone") == L"headset earphone");
    CHECK(SpeakableName(L"  Desk mic!  ") == L"desk mic");
    CHECK(SpeakableName(L"(2- USB Audio)") == L"");
    CHECK(SpeakableName(L"2") == L"");
    CHECK(SpeakableName(L"") == L"");

    CHECK(CleanAdapterName(L"2- Arctis Nova 7P") == L"Arctis Nova 7P");
    CHECK(CleanAdapterName(L"12- USB Audio") == L"USB Audio");
    CHECK(CleanAdapterName(L"Realtek(R) Audio") == L"Realtek(R) Audio");
    CHECK(CleanAdapterName(L"7.1 Surround") == L"7.1 Surround");
    CHECK(CleanAdapterName(L"3-") == L"3-");
    CHECK(CleanAdapterName(L"") == L"");
}

void TestUtil() {
    std::printf("string helpers\n");
    auto parts = util::Split(L" a, b ,,c ", L',');
    CHECK(parts.size() == 3 && parts[0] == L"a" && parts[1] == L"b" && parts[2] == L"c");
    CHECK(util::Join(parts, L"|") == L"a|b|c");
    CHECK(util::Trim(L"  x  ") == L"x");
    CHECK(util::ToLower(L"MiCrOpHoNe") == L"microphone");
    CHECK(util::EqualsNoCase(L"Shift", L"SHIFT"));
}

void TestSettingsRoundTrip() {
    std::printf("settings file\n");
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    std::wstring path = std::wstring(temp) + L"AudioSwitchTests-settings.ini";
    DeleteFileW(path.c_str());

    SettingsStore store(path);
    CHECK(!store.Exists());
    Settings defaults = store.Load();
    CHECK(defaults.holdHotkey == (Hotkey{MOD_WIN | MOD_SHIFT, 'A'}));
    CHECK(defaults.voiceEnabled);

    Settings s;
    s.holdHotkey = {MOD_CONTROL | MOD_ALT, VK_F9};
    s.outputHotkey = {};
    s.inputHotkey = {MOD_WIN, VK_F8};
    s.outputCycle = {L"{0.0.0.00000000}.{aaaa}", L"{0.0.0.00000000}.{bbbb}"};
    s.inputCycle = {L"{0.0.1.00000000}.{cccc}"};
    s.nicknames[L"{0.0.0.00000000}.{aaaa}"] = L"Kopfhörer é中";  // non-ASCII must survive
    s.voiceEnabled = false;
    s.outputWords = {L"flip", L"swap it"};
    s.inputWords = {L"mic"};
    s.sound = SoundMode::Speech;
    s.overlay = OverlayMode::Top;
    s.switchCommunications = false;
    CHECK(store.Save(s));
    CHECK(store.Exists());

    Settings l = store.Load();
    CHECK(l.holdHotkey == s.holdHotkey);
    CHECK(!l.outputHotkey.IsSet());
    CHECK(l.inputHotkey == s.inputHotkey);
    CHECK(l.outputCycle == s.outputCycle);
    CHECK(l.inputCycle == s.inputCycle);
    CHECK(l.nicknames == s.nicknames);
    CHECK(l.voiceEnabled == false);
    CHECK(l.outputWords == s.outputWords);
    CHECK(l.inputWords == s.inputWords);
    CHECK(l.sound == SoundMode::Speech);
    CHECK(l.overlay == OverlayMode::Top);
    CHECK(l.switchCommunications == false);

    // A cleared hold shortcut stays cleared (it is not replaced by the default).
    s.holdHotkey = {};
    CHECK(store.Save(s));
    CHECK(!store.Load().holdHotkey.IsSet());

    // A hand-edited hold shortcut that can't be read falls back to the default.
    const std::wstring text = L"\xFEFF[Shortcuts]\r\nHold=Ctrl+Banana\r\n";
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(file != INVALID_HANDLE_VALUE);
    DWORD written = 0;
    WriteFile(file, text.data(), static_cast<DWORD>(text.size() * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(file);
    CHECK(store.Load().holdHotkey == defaults.holdHotkey);
    DeleteFileW(path.c_str());
}

void TestChimes() {
    std::printf("chimes\n");
    for (Chime c : {Chime::Output, Chime::Input, Chime::Both, Chime::Error}) {
        auto wav = Feedback::Synthesize(c);
        CHECK(wav.size() > 44 + 4410);  // header + at least 50 ms
        CHECK(std::memcmp(wav.data(), "RIFF", 4) == 0 && std::memcmp(wav.data() + 8, "WAVE", 4) == 0);
        uint32_t dataSize = 0;
        std::memcpy(&dataSize, wav.data() + 40, 4);
        CHECK(dataSize == wav.size() - 44);
    }
}

// ---------------------------------------------------------------------------
// Speech: synthesize phrases with Windows' text-to-speech into WAV files and
// feed them to the recognizer exactly as the app configures it.
// ---------------------------------------------------------------------------

constexpr UINT WM_TEST_SPEECH = WM_APP + 50;

bool SynthesizeWav(const std::wstring& path, const std::wstring& text) {
    ComPtr<ISpVoice> voice;
    ComPtr<ISpStream> stream;
    if (FAILED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&voice)))) return false;
    if (FAILED(CoCreateInstance(CLSID_SpStream, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&stream)))) return false;
    WAVEFORMATEX fmt = {WAVE_FORMAT_PCM, 1, 16000, 32000, 2, 16, 0};
    if (FAILED(stream->BindToFile(path.c_str(), SPFM_CREATE_ALWAYS, &SPDFID_WaveFormatEx, &fmt, SPFEI_ALL_EVENTS)))
        return false;
    voice->SetOutput(stream.Get(), TRUE);
    std::wstring xml = L"<silence msec=\"400\"/>" + text + L"<silence msec=\"800\"/>";
    HRESULT hr = voice->Speak(xml.c_str(), SPF_IS_XML, nullptr);
    stream->Close();
    return SUCCEEDED(hr);
}

struct RecognitionOutcome {
    bool ok = false;
    std::vector<VoiceEvent> events;
};

RecognitionOutcome RecognizeWav(HWND hwnd, const std::wstring& path, const std::vector<VoicePhrase>& phrases) {
    RecognitionOutcome outcome;
    ComPtr<ISpStream> stream;
    if (FAILED(CoCreateInstance(CLSID_SpStream, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&stream)))) return outcome;
    if (FAILED(stream->BindToFile(path.c_str(), SPFM_OPEN_READONLY, nullptr, nullptr, SPFEI_ALL_EVENTS)))
        return outcome;

    Voice voice;
    std::wstring error;
    if (!voice.InitWithStream(hwnd, WM_TEST_SPEECH, stream.Get(), &error)) {
        std::wprintf(L"  voice init failed: %s\n", error.c_str());
        return outcome;
    }
    if (!voice.SetPhrases(phrases)) {
        std::printf("  SetPhrases failed\n");
        return outcome;
    }
    if (!voice.Start()) {
        std::printf("  Start failed\n");
        return outcome;
    }

    const ULONGLONG deadline = GetTickCount64() + 15000;
    bool ended = false;
    while (!ended && GetTickCount64() < deadline) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            DispatchMessageW(&msg);
        }
        for (auto& e : voice.TakeEvents()) {
            util::Log(L"  event %d id=%u err=0x%08X", static_cast<int>(e.type), e.id, e.error);
            if (e.type == VoiceEvent::Type::StreamEnded) ended = true;
            outcome.events.push_back(std::move(e));
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
    }
    voice.Shutdown();
    outcome.ok = ended;
    return outcome;
}

UINT RecognizedId(const RecognitionOutcome& o) {
    for (const auto& e : o.events)
        if (e.type == VoiceEvent::Type::Recognized) return e.id;
    return 0;
}

void TestVoice() {
    std::printf("speech recognition (text-to-speech into the recognizer)\n");
    HWND hwnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);

    const std::vector<VoicePhrase> phrases = {
        {L"switch", 1}, {L"swap", 1}, {L"output", 1}, {L"switch output", 1},
        {L"microphone", 2}, {L"mic", 2}, {L"input", 2}, {L"switch microphone", 2}, {L"switch mic", 2},
        {L"both", 3}, {L"switch both", 3},
        {L"cancel", 4}, {L"never mind", 4},
        {L"headphones", 1000}, {L"speakers", 1001},
    };

    struct Case {
        const wchar_t* say;
        UINT expect;  // 0: must not trigger a command
    };
    const Case cases[] = {
        {L"switch", 1},        {L"switch output", 1}, {L"microphone", 2}, {L"mic", 2},
        {L"switch microphone", 2}, {L"both", 3},      {L"cancel", 4},     {L"headphones", 1000},
        {L"speakers", 1001},
        {L"what is the weather going to be like tomorrow afternoon", 0},
    };

    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    int index = 0;
    for (const Case& c : cases) {
        std::wstring path = std::wstring(temp) + L"AudioSwitchTests-" + std::to_wstring(index++) + L".wav";
        if (!SynthesizeWav(path, c.say)) {
            std::printf("  (skipped: text-to-speech unavailable)\n");
            break;
        }
        RecognitionOutcome o = RecognizeWav(hwnd, path, phrases);
        DeleteFileW(path.c_str());
        CHECK(o.ok);
        UINT got = RecognizedId(o);
        std::wprintf(L"  \"%s\" -> %u\n", c.say, got);
        CHECK_EQ(got, c.expect);
    }
    DestroyWindow(hwnd);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    bool voice = true;
    for (int i = 1; i < argc; ++i) {
        if (std::wcscmp(argv[i], L"--no-voice") == 0) voice = false;
        if (std::wcscmp(argv[i], L"--log") == 0) {
            wchar_t log[MAX_PATH];
            GetTempPathW(MAX_PATH, log);
            wcscat_s(log, L"AudioSwitchTests.log");
            DeleteFileW(log);
            util::SetLogFile(log);
        }
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    TestUtil();
    TestHotkeys();
    TestCycle();
    TestSpeakableNames();
    TestSettingsRoundTrip();
    TestChimes();
    if (voice) TestVoice();
    CoUninitialize();

    std::printf("\n%d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
