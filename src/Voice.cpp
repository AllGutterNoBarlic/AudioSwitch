#include "Voice.h"

#include "Util.h"

#include <sperror.h>

#ifdef AUDIOSWITCH_DEMO

// Demo builds have no speech engine and never open a microphone: words are
// heard on a script instead (see Demo.h).
#include "Demo.h"

Voice::~Voice() {
    Shutdown();
}

bool Voice::Init(HWND notifyWnd, UINT notifyMsg, std::wstring*) {
    return demo::VoiceInit(notifyWnd, notifyMsg);
}

bool Voice::InitWithStream(HWND notifyWnd, UINT notifyMsg, IUnknown*, std::wstring*) {
    return demo::VoiceInit(notifyWnd, notifyMsg);
}

void Voice::Shutdown() {
    m_listening = false;
    demo::VoiceShutdown();
}

bool Voice::IsReady() const {
    return demo::VoiceReady();
}

bool Voice::SetPhrases(const std::vector<VoicePhrase>& phrases) {
    demo::VoiceSetPhrases(phrases);
    return true;
}

bool Voice::Start() {
    m_listening = true;
    demo::VoiceStart();
    return true;
}

void Voice::Stop() {
    m_listening = false;
    demo::VoiceStop();
}

bool Voice::RestartAudio() {
    return true;
}

std::vector<VoiceEvent> Voice::TakeEvents() {
    return demo::VoiceTakeEvents();
}

#else

namespace {

// Same as sphelper.h's SpClearEvent, without pulling in that header.
void ClearEvent(SPEVENT& ev) {
    if (!ev.lParam) return;
    switch (ev.elParamType) {
        case SPET_LPARAM_IS_OBJECT:
        case SPET_LPARAM_IS_TOKEN:
            reinterpret_cast<IUnknown*>(ev.lParam)->Release();
            break;
        case SPET_LPARAM_IS_POINTER:
        case SPET_LPARAM_IS_STRING:
            CoTaskMemFree(reinterpret_cast<void*>(ev.lParam));
            break;
        default:
            break;
    }
    ev.lParam = 0;
}

HRESULT DefaultRecognizerToken(ISpObjectToken** token) {
    ComPtr<ISpObjectTokenCategory> category;
    HRESULT hr = CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&category));
    if (FAILED(hr)) return hr;
    hr = category->SetId(SPCAT_RECOGNIZERS, FALSE);
    if (FAILED(hr)) return hr;
    LPWSTR id = nullptr;
    hr = category->GetDefaultTokenId(&id);
    if (FAILED(hr) || !id) return FAILED(hr) ? hr : SPERR_NOT_FOUND;
    ComPtr<ISpObjectToken> result;
    hr = CoCreateInstance(CLSID_SpObjectToken, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&result));
    if (SUCCEEDED(hr)) hr = result->SetId(nullptr, id, FALSE);
    CoTaskMemFree(id);
    if (SUCCEEDED(hr)) *token = result.Detach();
    return hr;
}

std::wstring TokenName(ISpObjectToken* token) {
    LPWSTR name = nullptr;
    std::wstring out;
    if (SUCCEEDED(token->GetStringValue(nullptr, &name)) && name) {
        out = name;
        CoTaskMemFree(name);
    }
    return out;
}

}  // namespace

Voice::~Voice() {
    Shutdown();
}

bool Voice::IsReady() const {
    return m_context != nullptr;
}

bool Voice::Init(HWND notifyWnd, UINT notifyMsg, std::wstring* error) {
    return Create(notifyWnd, notifyMsg, nullptr, error);
}

bool Voice::InitWithStream(HWND notifyWnd, UINT notifyMsg, IUnknown* stream, std::wstring* error) {
    return Create(notifyWnd, notifyMsg, stream, error);
}

bool Voice::Create(HWND notifyWnd, UINT notifyMsg, IUnknown* stream, std::wstring* error) {
    Shutdown();
    auto fail = [&](const wchar_t* message, HRESULT hr) {
        util::Log(L"Voice: %s (0x%08X)", message, hr);
        if (error) *error = message;
        Shutdown();
        return false;
    };

    HRESULT hr = CoCreateInstance(CLSID_SpInprocRecognizer, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&m_recognizer));
    if (FAILED(hr)) return fail(L"Windows speech recognition is not available on this PC.", hr);

    ComPtr<ISpObjectToken> engine;
    hr = DefaultRecognizerToken(&engine);
    if (FAILED(hr)) return fail(L"No speech recognizer is installed. Add a speech language in Windows Settings.", hr);
    m_engineName = TokenName(engine.Get());
    hr = m_recognizer->SetRecognizer(engine.Get());
    if (FAILED(hr)) return fail(L"The speech recognizer could not be loaded.", hr);

    if (stream) {
        m_fixedInput = true;
        hr = m_recognizer->SetInput(stream, TRUE);
        if (FAILED(hr)) return fail(L"Could not read the audio stream.", hr);
    } else if (!UseDefaultMicrophone()) {
        return fail(L"Could not set up microphone input.", E_FAIL);
    }

    hr = m_recognizer->CreateRecoContext(&m_context);
    if (FAILED(hr)) return fail(L"The speech recognizer could not start.", hr);

    // Stay off (microphone closed) until Start().
    m_recognizer->SetRecoState(SPRST_INACTIVE);

    const ULONGLONG interest = SPFEI(SPEI_RECOGNITION) | SPFEI(SPEI_FALSE_RECOGNITION) | SPFEI(SPEI_PHRASE_START) |
                               SPFEI(SPEI_SOUND_START) | SPFEI(SPEI_SOUND_END) | SPFEI(SPEI_END_SR_STREAM);
    m_context->SetInterest(interest, interest);
    hr = m_context->SetNotifyWindowMessage(notifyWnd, notifyMsg, 0, 0);
    if (FAILED(hr)) return fail(L"The speech recognizer could not start.", hr);

    // Answer quickly once speech stops: commands are short and unambiguous.
    ComPtr<ISpProperties> props;
    if (SUCCEEDED(m_recognizer.As(&props))) {
        props->SetPropertyNum(L"ResponseSpeed", 120);
        props->SetPropertyNum(L"ComplexResponseSpeed", 300);
    }

    util::Log(L"Voice ready: %s", m_engineName.c_str());
    return true;
}

void Voice::Shutdown() {
    if (m_recognizer && m_listening) m_recognizer->SetRecoState(SPRST_INACTIVE_WITH_PURGE);
    m_listening = false;
    if (m_context) m_context->SetNotifySink(nullptr);
    m_grammar.Reset();
    m_context.Reset();
    m_recognizer.Reset();
    m_fixedInput = false;
}

bool Voice::UseDefaultMicrophone() {
    // A fresh SpMMAudioIn opens the wave mapper, which follows whatever the
    // default recording device is at the moment it opens.
    ComPtr<ISpAudio> audio;
    HRESULT hr = CoCreateInstance(CLSID_SpMMAudioIn, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&audio));
    if (SUCCEEDED(hr)) hr = m_recognizer->SetInput(audio.Get(), TRUE);
    if (FAILED(hr)) util::Log(L"Voice: microphone input failed (0x%08X)", hr);
    return SUCCEEDED(hr);
}

bool Voice::SetPhrases(const std::vector<VoicePhrase>& phrases) {
    if (!m_context) return false;
    if (m_grammar) {
        m_grammar->SetRuleState(nullptr, nullptr, SPRS_INACTIVE);
        m_grammar.Reset();
    }

    ComPtr<ISpRecoGrammar> grammar;
    HRESULT hr = m_context->CreateGrammar(1, &grammar);
    if (FAILED(hr)) return false;

    SPSTATEHANDLE rule = nullptr;
    hr = grammar->GetRule(L"command", 1, SPRAF_TopLevel | SPRAF_Active | SPRAF_Dynamic, TRUE, &rule);
    if (FAILED(hr)) return false;

    size_t added = 0;
    for (const auto& phrase : phrases) {
        if (phrase.text.empty()) continue;
        SPPROPERTYINFO prop = {};
        prop.pszName = L"cmd";
        prop.ulId = phrase.id;
        prop.vValue.vt = VT_UI4;
        prop.vValue.ulVal = phrase.id;
        hr = grammar->AddWordTransition(rule, nullptr, phrase.text.c_str(), L" ", SPWT_LEXICAL, 1.0f, &prop);
        if (SUCCEEDED(hr))
            ++added;
        else
            util::Log(L"Voice: can't add phrase \"%s\" (0x%08X)", phrase.text.c_str(), hr);
    }
    if (!added) return false;

    hr = grammar->Commit(0);
    if (SUCCEEDED(hr)) hr = grammar->SetRuleState(nullptr, nullptr, SPRS_ACTIVE);
    if (FAILED(hr)) {
        util::Log(L"Voice: grammar commit failed (0x%08X)", hr);
        return false;
    }
    m_grammar = grammar;
    return true;
}

bool Voice::Start() {
    if (!m_context || !m_grammar) return false;
    if (m_listening) return true;
    if (!m_fixedInput) UseDefaultMicrophone();
    HRESULT hr = m_recognizer->SetRecoState(SPRST_ACTIVE);
    if (FAILED(hr)) util::Log(L"Voice: start failed (0x%08X)", hr);
    m_listening = SUCCEEDED(hr);
    return m_listening;
}

void Voice::Stop() {
    if (!m_recognizer || !m_listening) return;
    m_recognizer->SetRecoState(SPRST_INACTIVE_WITH_PURGE);
    m_listening = false;
}

bool Voice::RestartAudio() {
    if (!m_listening || m_fixedInput) return true;
    m_recognizer->SetRecoState(SPRST_INACTIVE_WITH_PURGE);
    UseDefaultMicrophone();
    HRESULT hr = m_recognizer->SetRecoState(SPRST_ACTIVE);
    m_listening = SUCCEEDED(hr);
    return m_listening;
}

std::vector<VoiceEvent> Voice::TakeEvents() {
    std::vector<VoiceEvent> out;
    if (!m_context) return out;
    for (;;) {
        SPEVENT ev = {};
        ULONG fetched = 0;
        if (FAILED(m_context->GetEvents(1, &ev, &fetched)) || fetched == 0) break;
        switch (ev.eEventId) {
            case SPEI_RECOGNITION:
                if (ev.elParamType == SPET_LPARAM_IS_OBJECT && ev.lParam)
                    HandleRecognition(reinterpret_cast<ISpRecoResult*>(ev.lParam), out);
                break;
            case SPEI_FALSE_RECOGNITION:
                out.push_back({VoiceEvent::Type::NotUnderstood});
                break;
            case SPEI_PHRASE_START:
                out.push_back({VoiceEvent::Type::PhraseStarted});
                break;
            case SPEI_SOUND_START:
                out.push_back({VoiceEvent::Type::SoundStarted});
                break;
            case SPEI_SOUND_END:
                out.push_back({VoiceEvent::Type::SoundEnded});
                break;
            case SPEI_END_SR_STREAM: {
                VoiceEvent e{VoiceEvent::Type::StreamEnded};
                e.error = static_cast<HRESULT>(ev.lParam);
                out.push_back(e);
                break;
            }
            default:
                break;
        }
        ClearEvent(ev);
    }
    return out;
}

void Voice::HandleRecognition(ISpRecoResult* result, std::vector<VoiceEvent>& out) {
    SPPHRASE* phrase = nullptr;
    if (FAILED(result->GetPhrase(&phrase)) || !phrase) return;

    VoiceEvent e{VoiceEvent::Type::Recognized};
    if (const SPPHRASEPROPERTY* prop = phrase->pProperties)
        e.id = prop->vValue.vt == VT_UI4 ? prop->vValue.ulVal : prop->ulId;
    e.confidence = phrase->Rule.SREngineConfidence;
    const signed char level = phrase->Rule.Confidence;
    CoTaskMemFree(phrase);

    // When the words began, to tell them apart from our own voice. SAPI gives
    // a 32-bit tick count; widen it relative to now.
    SPRECORESULTTIMES times = {};
    const ULONGLONG now = GetTickCount64();
    e.startTick = now;
    if (SUCCEEDED(result->GetResultTimes(&times)) && times.dwTickCount) {
        const DWORD ago = static_cast<DWORD>(now) - times.dwTickCount;
        if (ago < 60000) e.startTick = now - ago;
    }

    LPWSTR text = nullptr;
    if (SUCCEEDED(result->GetText(static_cast<ULONG>(SP_GETWHOLEPHRASE), static_cast<ULONG>(SP_GETWHOLEPHRASE), TRUE, &text, nullptr)) && text) {
        e.text = text;
        CoTaskMemFree(text);
    }
    util::Log(L"Voice: heard \"%s\" id=%u confidence=%.2f level=%d", e.text.c_str(), e.id, e.confidence, level);

    // The engine already rejects poor matches as false recognitions; a
    // low-confidence match on top of a weak engine score is usually noise.
    if (e.id == 0 || (level == SP_LOW_CONFIDENCE && e.confidence < 0.25f)) {
        out.push_back({VoiceEvent::Type::NotUnderstood});
        return;
    }
    out.push_back(std::move(e));
}

#endif  // AUDIOSWITCH_DEMO
