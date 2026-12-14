#include "Feedback.h"

#include "NaturalVoice.h"
#include "Util.h"

#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

struct Tone {
    float frequency;  // Hz
    float start;      // seconds
    float length;     // seconds
    float amplitude;  // 0..1
};

constexpr int kSampleRate = 44100;
constexpr float kPi = 3.14159265358979f;

std::vector<BYTE> Render(std::initializer_list<Tone> tones) {
    float total = 0.0f;
    for (const Tone& t : tones) total = std::max(total, t.start + t.length);
    const size_t frames = static_cast<size_t>((total + 0.02f) * kSampleRate);
    std::vector<float> mix(frames, 0.0f);

    for (const Tone& t : tones) {
        const size_t first = static_cast<size_t>(t.start * kSampleRate);
        const size_t count = static_cast<size_t>(t.length * kSampleRate);
        for (size_t i = 0; i < count && first + i < frames; ++i) {
            const float s = static_cast<float>(i) / kSampleRate;
            // Soft mallet: 4 ms attack, exponential decay, a little overtone.
            const float attack = 0.004f;
            float env = s < attack ? s / attack : std::exp(-(s - attack) * 11.0f);
            const float tail = t.length - s;
            if (tail < 0.03f) env *= std::max(0.0f, tail / 0.03f);  // no click at the end
            const float w = 2.0f * kPi * t.frequency * s;
            const float v = std::sin(w) + 0.22f * std::sin(2.0f * w) + 0.06f * std::sin(3.0f * w);
            mix[first + i] += v * env * t.amplitude;
        }
    }

    const uint32_t dataBytes = static_cast<uint32_t>(frames * sizeof(int16_t));
    std::vector<BYTE> wav(44 + dataBytes);
    BYTE* p = wav.data();
    auto put32 = [&](uint32_t v) { std::memcpy(p, &v, 4); p += 4; };
    auto put16 = [&](uint16_t v) { std::memcpy(p, &v, 2); p += 2; };
    auto tag = [&](const char* s) { std::memcpy(p, s, 4); p += 4; };
    tag("RIFF"); put32(36 + dataBytes); tag("WAVE");
    tag("fmt "); put32(16); put16(1); put16(1); put32(kSampleRate); put32(kSampleRate * 2); put16(2); put16(16);
    tag("data"); put32(dataBytes);
    for (float v : mix) {
        const int sample = static_cast<int>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
        put16(static_cast<uint16_t>(static_cast<int16_t>(sample)));
    }
    return wav;
}

}  // namespace

Feedback::~Feedback() {
    Shutdown();
}

std::vector<BYTE> Feedback::Synthesize(Chime chime) {
    switch (chime) {
        case Chime::Output:  // rising fifth, G5 -> D6
            return Render({{783.99f, 0.0f, 0.30f, 0.20f}, {1174.66f, 0.075f, 0.36f, 0.20f}});
        case Chime::Input:  // lower rising fourth, E5 -> A5
            return Render({{659.25f, 0.0f, 0.30f, 0.21f}, {880.00f, 0.075f, 0.36f, 0.21f}});
        case Chime::Both:  // G5 -> D6 -> G6
            return Render({{783.99f, 0.0f, 0.28f, 0.17f}, {1174.66f, 0.07f, 0.28f, 0.17f}, {1567.98f, 0.14f, 0.38f, 0.15f}});
        case Chime::Error:  // falling, A4 -> F4
        default:
            return Render({{440.0f, 0.0f, 0.22f, 0.22f}, {349.23f, 0.11f, 0.30f, 0.22f}});
    }
}

void Feedback::Play(Chime chime) {
    m_clipEndsAt = 0;  // a chime replaces a clip that is playing
    auto& wav = m_wavs[static_cast<int>(chime)];
    if (wav.empty()) wav = Synthesize(chime);
    // Each chime keeps its own buffer, so a new chime never overwrites one
    // that winmm may still be reading. A fresh PlaySound opens the default
    // device as it is now, so the chime comes out of the device just chosen.
    PlaySoundW(reinterpret_cast<LPCWSTR>(wav.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

std::wstring Feedback::JoinSpoken(const std::vector<std::wstring>& parts) {
    std::wstring text;
    for (const std::wstring& raw : parts) {
        const std::wstring part = util::Trim(raw);
        if (part.empty()) continue;
        if (part == L".") {
            if (!text.empty() && text.back() != L'.') text += L'.';
            continue;
        }
        if (!text.empty()) text += L' ';
        text += part;
    }
    return text;
}

void Feedback::StopClip() {
    if (m_clipEndsAt == 0) return;
    m_clipEndsAt = 0;
    PlaySoundW(nullptr, nullptr, 0);
}

void Feedback::Speak(const std::vector<std::wstring>& parts) {
    std::vector<BYTE> wav;
    ULONGLONG milliseconds = 0;
    if (m_natural && m_natural->Assemble(parts, wav, milliseconds)) {
        if (m_voice) m_voice->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr);
        // Stop the current sound before its buffer changes hands.
        PlaySoundW(nullptr, nullptr, 0);
        m_previousClip = std::move(m_clip);
        m_clip = std::move(wav);
        // A fresh PlaySound opens the default device as it is now, so the
        // name comes out of the device just chosen.
        PlaySoundW(reinterpret_cast<LPCWSTR>(m_clip.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
        m_clipEndsAt = GetTickCount64() + milliseconds + 150;
        return;
    }
    const std::wstring text = JoinSpoken(parts);
    if (text.empty()) return;
    StopClip();
    if (!m_voice) {
        if (FAILED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_voice)))) {
            util::Log(L"Text-to-speech unavailable; playing a chime instead");
            Play(Chime::Output);
            return;
        }
        m_voice->SetRate(1);
    }
    // Rebind to the default device every time: it may have just changed.
    m_voice->SetOutput(nullptr, TRUE);
    m_voice->Speak(text.c_str(), SPF_ASYNC | SPF_PURGEBEFORESPEAK | SPF_IS_NOT_XML, nullptr);
}

bool Feedback::IsSpeaking() const {
    if (m_clipEndsAt && GetTickCount64() < m_clipEndsAt) return true;
    if (!m_voice) return false;
    SPVOICESTATUS status = {};
    return SUCCEEDED(m_voice->GetStatus(&status, nullptr)) && status.dwRunningState == SPRS_IS_SPEAKING;
}

void Feedback::ReleaseVoice() {
    if (m_voice && !IsSpeaking()) m_voice.Reset();
}

void Feedback::Shutdown() {
    PlaySoundW(nullptr, nullptr, 0);
    m_clipEndsAt = 0;
    if (m_voice) {
        m_voice->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr);
        m_voice.Reset();
    }
}
