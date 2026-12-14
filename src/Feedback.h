#pragma once

#include "Common.h"

#include <sapi.h>

enum class Chime { Output, Input, Both, Error };

class NaturalVoice;

// Audible confirmation: short synthesized chimes (no sound files to ship) or
// the device name spoken, by the natural voice's clips when it has them and
// by Windows' built-in voice otherwise.
class Feedback {
public:
    Feedback() = default;
    ~Feedback();
    Feedback(const Feedback&) = delete;
    Feedback& operator=(const Feedback&) = delete;

    void Play(Chime chime);
    // Says the parts in order: device names and short phrases, each of which
    // the natural voice keeps as a clip. "." between parts ends a sentence.
    void Speak(const std::vector<std::wstring>& parts);
    bool IsSpeaking() const;
    void SetNaturalVoice(NaturalVoice* voice) { m_natural = voice; }
    void ReleaseVoice();  // frees the text-to-speech engine unless it is talking
    void Shutdown();

    // A complete WAV file (RIFF header + 16-bit mono PCM). Exposed for tests.
    static std::vector<BYTE> Synthesize(Chime chime);
    // The parts as one sentence for Windows' voice: "A", "and", "B" -> "A and B";
    // "A", ".", "B" -> "A. B". Exposed for tests.
    static std::wstring JoinSpoken(const std::vector<std::wstring>& parts);

private:
    void StopClip();

    std::vector<BYTE> m_wavs[4];
    ComPtr<ISpVoice> m_voice;
    NaturalVoice* m_natural = nullptr;
    std::vector<BYTE> m_clip;          // what winmm is playing now
    std::vector<BYTE> m_previousClip;  // freed one clip later, in case winmm still reads it
    ULONGLONG m_clipEndsAt = 0;
};
