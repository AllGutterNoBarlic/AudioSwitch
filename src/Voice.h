#pragma once

#include "Common.h"

#include <sapi.h>

struct VoicePhrase {
    std::wstring text;  // one or more words, e.g. "switch microphone"
    UINT id = 0;        // returned in VoiceEvent::id when recognised
};

struct VoiceEvent {
    enum class Type {
        Recognized,     // id, text, confidence
        NotUnderstood,  // speech that matched nothing well enough
        PhraseStarted,  // the engine started hearing words
        SoundStarted,
        SoundEnded,
        StreamEnded,    // error holds the reason if the microphone failed
    };
    Type type = Type::NotUnderstood;
    UINT id = 0;
    std::wstring text;
    float confidence = 0.0f;
    HRESULT error = S_OK;
    ULONGLONG startTick = 0;  // Recognized: GetTickCount64() when the words began
};

// Command-and-control speech recognition on Windows' built-in offline engine
// (SAPI). Only listens between Start() and Stop(); the microphone is closed
// the rest of the time.
class Voice {
public:
    Voice() = default;
    ~Voice();
    Voice(const Voice&) = delete;
    Voice& operator=(const Voice&) = delete;

    // notifyWnd gets notifyMsg whenever TakeEvents() has something.
    bool Init(HWND notifyWnd, UINT notifyMsg, std::wstring* error);
    // Test hook: recognise from a stream (e.g. a WAV file) instead of a mic.
    bool InitWithStream(HWND notifyWnd, UINT notifyMsg, IUnknown* stream, std::wstring* error);
    void Shutdown();

    bool IsReady() const;
    bool IsListening() const { return m_listening; }
    bool HasCommands() const { return m_grammar != nullptr; }
    std::wstring EngineName() const { return m_engineName; }

    bool SetPhrases(const std::vector<VoicePhrase>& phrases);
    bool Start();         // opens the current default microphone and listens
    void Stop();          // stops listening and closes the microphone
    bool RestartAudio();  // reopen on the current default microphone if listening

    std::vector<VoiceEvent> TakeEvents();

private:
    bool Create(HWND notifyWnd, UINT notifyMsg, IUnknown* stream, std::wstring* error);
    bool UseDefaultMicrophone();
    void HandleRecognition(ISpRecoResult* result, std::vector<VoiceEvent>& out);

    ComPtr<ISpRecognizer> m_recognizer;
    ComPtr<ISpRecoContext> m_context;
    ComPtr<ISpRecoGrammar> m_grammar;
    std::wstring m_engineName;
    bool m_listening = false;
    bool m_fixedInput = false;
};
