#include "Demo.h"

#include "Util.h"

#include <cmath>
#include <utility>

namespace demo {
namespace {

struct FakeDevice {
    const wchar_t* id;
    const wchar_t* name;
    const wchar_t* adapter;
    EndpointFormFactor formFactor;
};

// In the order AudioDevices sorts them (by name).
constexpr FakeDevice kOutputs[] = {
    {L"{0.0.0.00000000}.{demo-headphones}", L"Headphones", L"Wireless Headset", Headphones},
    {L"{0.0.0.00000000}.{demo-monitor}", L"Monitor", L"Display Audio", DigitalAudioDisplayDevice},
    {L"{0.0.0.00000000}.{demo-speakers}", L"Speakers", L"High Definition Audio Device", Speakers},
};
constexpr FakeDevice kInputs[] = {
    {L"{0.0.1.00000000}.{demo-headset-mic}", L"Headset Microphone", L"Wireless Headset", Headset},
    {L"{0.0.1.00000000}.{demo-microphone}", L"Microphone", L"USB Microphone", Microphone},
    {L"{0.0.1.00000000}.{demo-webcam}", L"Webcam", L"USB Camera", Microphone},
};

std::wstring g_default[2] = {kOutputs[0].id, kInputs[0].id};
HWND g_devicesWnd = nullptr;
UINT g_devicesMsg = 0;

AudioDevice ToDevice(const FakeDevice& f) {
    AudioDevice d;
    d.id = f.id;
    d.name = f.name;
    d.adapter = f.adapter;
    d.fullName = std::wstring(f.name) + L" (" + f.adapter + L")";
    d.formFactor = static_cast<UINT>(f.formFactor);
    d.state = DEVICE_STATE_ACTIVE;
    return d;
}

const FakeDevice* Find(const std::wstring& id, Flow* flow = nullptr) {
    for (const auto& f : kOutputs)
        if (id == f.id) {
            if (flow) *flow = Flow::Output;
            return &f;
        }
    for (const auto& f : kInputs)
        if (id == f.id) {
            if (flow) *flow = Flow::Input;
            return &f;
        }
    return nullptr;
}

double NowMs() {
    static LARGE_INTEGER frequency = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
}

std::wstring Env(const wchar_t* name) {
    wchar_t value[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(name, value, ARRAYSIZE(value));
    return n && n < ARRAYSIZE(value) ? std::wstring(value, n) : std::wstring();
}

// ---------------------------------------------------------------------------
// Frames and marks, for the GIFs
// ---------------------------------------------------------------------------

const std::wstring& FramesDir() {
    static const std::wstring dir = Env(L"AUDIOSWITCH_DEMO_FRAMES");
    return dir;
}

void AppendIndex(const std::wstring& line) {
    const std::wstring path = FramesDir() + L"\\frames.csv";
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    std::string utf8;
    for (wchar_t c : line + L"\r\n") utf8 += static_cast<char>(c < 0x80 ? c : '?');
    DWORD written = 0;
    WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(file);
}

void Mark(const std::wstring& what) {
    if (!FramesDir().empty()) AppendIndex(util::Printf(L"mark,%.1f,%s", NowMs(), what.c_str()));
}

// ---------------------------------------------------------------------------
// Scripted voice
// ---------------------------------------------------------------------------

constexpr double kWordMs = 450.0;       // how long a word takes to say
constexpr double kPhraseAfterMs = 80.0; // the engine notices words
constexpr double kResultAfterMs = 600.0;

struct Word {
    std::wstring text;
    double start = 0.0;  // absolute, NowMs()
    int stage = 0;       // events sent so far
};

HWND g_voiceWnd = nullptr;
UINT g_voiceMsg = 0;
bool g_voiceReady = false;
std::vector<VoicePhrase> g_phrases;
std::vector<VoiceEvent> g_events;
std::vector<Word> g_words;
UINT_PTR g_voiceTimer = 0;

void Emit(VoiceEvent e) {
    g_events.push_back(std::move(e));
    PostMessageW(g_voiceWnd, g_voiceMsg, 0, 0);
}

void CALLBACK OnVoiceTimer(HWND, UINT, UINT_PTR, DWORD) {
    const double now = NowMs();
    bool pending = false;
    for (Word& w : g_words) {
        if (w.stage == 0 && now >= w.start) {
            Mark(L"say," + w.text);
            Emit({VoiceEvent::Type::SoundStarted});
            w.stage = 1;
        }
        if (w.stage == 1 && now >= w.start + kPhraseAfterMs) {
            Emit({VoiceEvent::Type::PhraseStarted});
            w.stage = 2;
        }
        if (w.stage == 2 && now >= w.start + kWordMs) {
            Mark(L"said," + w.text);
            Emit({VoiceEvent::Type::SoundEnded});
            w.stage = 3;
        }
        if (w.stage == 3 && now >= w.start + kResultAfterMs) {
            VoiceEvent e{VoiceEvent::Type::NotUnderstood};
            for (const VoicePhrase& p : g_phrases)
                if (util::EqualsNoCase(p.text, w.text)) {
                    e = {VoiceEvent::Type::Recognized, p.id, p.text, 0.9f};
                    break;
                }
            Emit(e);
            w.stage = 4;
        }
        pending = pending || w.stage < 4;
    }
    if (!pending) {
        KillTimer(nullptr, g_voiceTimer);
        g_voiceTimer = 0;
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Devices
// ---------------------------------------------------------------------------

void WatchDevices(HWND notifyWnd, UINT notifyMsg) {
    g_devicesWnd = notifyWnd;
    g_devicesMsg = notifyMsg;
}

std::vector<AudioDevice> Devices(Flow flow) {
    std::vector<AudioDevice> out;
    if (flow == Flow::Output)
        for (const auto& f : kOutputs) out.push_back(ToDevice(f));
    else
        for (const auto& f : kInputs) out.push_back(ToDevice(f));
    return out;
}

bool Device(const std::wstring& id, AudioDevice& out) {
    const FakeDevice* f = Find(id);
    if (!f) return false;
    out = ToDevice(*f);
    return true;
}

std::wstring DefaultId(Flow flow) {
    return g_default[flow == Flow::Output ? 0 : 1];
}

HRESULT SetDefault(const std::wstring& id) {
    Flow flow = Flow::Output;
    if (!Find(id, &flow)) return E_INVALIDARG;
    g_default[flow == Flow::Output ? 0 : 1] = id;
    if (g_devicesWnd) PostMessageW(g_devicesWnd, g_devicesMsg, 0, 0);  // as Windows would
    return S_OK;
}

float InputPeak() {
    // A quiet room, and a voice while a scripted word is being said.
    const double now = NowMs();
    for (const Word& w : g_words) {
        const double p = (now - w.start) / kWordMs;
        if (p < 0.0 || p >= 1.0) continue;
        const double envelope = std::sqrt(std::sin(p * 3.14159265));
        const double syllables = 0.55 + 0.45 * std::fabs(std::sin(now / 45.0));
        return static_cast<float>(0.02 + 0.30 * envelope * syllables);
    }
    return 0.002f;
}

// ---------------------------------------------------------------------------
// Voice
// ---------------------------------------------------------------------------

bool VoiceInit(HWND notifyWnd, UINT notifyMsg) {
    g_voiceWnd = notifyWnd;
    g_voiceMsg = notifyMsg;
    g_voiceReady = true;
    return true;
}

void VoiceShutdown() {
    VoiceStop();
    g_voiceReady = false;
    g_phrases.clear();
}

bool VoiceReady() {
    return g_voiceReady;
}

void VoiceSetPhrases(const std::vector<VoicePhrase>& phrases) {
    g_phrases = phrases;
}

void VoiceStart() {
    VoiceStop();
    const double start = NowMs();
    for (const std::wstring& item : util::Split(Env(L"AUDIOSWITCH_DEMO_SAY"), L',')) {
        const size_t at = item.find(L'@');
        Word w;
        w.text = util::Trim(item.substr(0, at));
        w.start = start + (at == std::wstring::npos ? 1000.0 : _wtof(item.c_str() + at + 1));
        if (!w.text.empty()) g_words.push_back(std::move(w));
    }
    Mark(L"listen");
    if (!g_words.empty()) g_voiceTimer = SetTimer(nullptr, 0, 10, OnVoiceTimer);
}

void VoiceStop() {
    if (g_voiceTimer) KillTimer(nullptr, g_voiceTimer);
    g_voiceTimer = 0;
    g_words.clear();
    g_events.clear();
}

std::vector<VoiceEvent> VoiceTakeEvents() {
    return std::exchange(g_events, {});
}

// ---------------------------------------------------------------------------
// The panel
// ---------------------------------------------------------------------------

UINT OverlayDpi(UINT monitorDpi) {
    const int dpi = _wtoi(Env(L"AUDIOSWITCH_DEMO_DPI").c_str());
    return dpi >= 96 && dpi <= 480 ? static_cast<UINT>(dpi) : monitorDpi;
}

bool OverlayFrame(const BYTE* bits, int width, int height, float opacity, int slide) {
    if (FramesDir().empty() || !bits) return false;
    static int count = 0;
    const std::wstring name = util::Printf(L"%05d.bgra", ++count);
    HANDLE file = CreateFileW((FramesDir() + L"\\" + name).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return true;
    DWORD written = 0;
    WriteFile(file, bits, static_cast<DWORD>(width) * static_cast<DWORD>(height) * 4, &written, nullptr);
    CloseHandle(file);
    AppendIndex(util::Printf(L"frame,%.1f,%s,%d,%d,%.4f,%d", NowMs(), name.c_str(), width, height, opacity, slide));
    return true;
}

}  // namespace demo
