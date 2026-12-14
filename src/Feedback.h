#pragma once

#include "Common.h"

#include <sapi.h>

enum class Chime { Output, Input, Both, Error };

// Audible confirmation: short synthesized chimes (no sound files to ship) or
// the device name spoken with Windows' built-in voice.
class Feedback {
public:
    Feedback() = default;
    ~Feedback();
    Feedback(const Feedback&) = delete;
    Feedback& operator=(const Feedback&) = delete;

    void Play(Chime chime);
    void Speak(const std::wstring& text);
    bool IsSpeaking() const;
    void ReleaseVoice();  // frees the text-to-speech engine unless it is talking
    void Shutdown();

    // A complete WAV file (RIFF header + 16-bit mono PCM). Exposed for tests.
    static std::vector<BYTE> Synthesize(Chime chime);

private:
    std::vector<BYTE> m_wavs[4];
    ComPtr<ISpVoice> m_voice;
};
