#pragma once

#include "Common.h"
#include "Hotkey.h"

#include <map>

enum class SoundMode { Chime, Speech, Off };
enum class OverlayMode { Bottom, Top, Off };

struct Settings {
    // Hold to show the overlay and listen for a voice command.
    Hotkey holdHotkey{MOD_WIN | MOD_SHIFT, 'A'};
    // Optional instant switches, no voice involved.
    Hotkey outputHotkey;
    Hotkey inputHotkey;

    // Device ids to cycle through, in order. Empty = every active device.
    std::vector<std::wstring> outputCycle;
    std::vector<std::wstring> inputCycle;
    // Device id -> name the user prefers (shown, spoken and recognised).
    std::map<std::wstring, std::wstring> nicknames;

    bool voiceEnabled = true;
    std::vector<std::wstring> outputWords = DefaultOutputWords();
    std::vector<std::wstring> inputWords = DefaultInputWords();

    SoundMode sound = SoundMode::Chime;
    // Say names with the downloaded natural voice instead of Windows' voice.
    bool naturalVoice = false;
    std::wstring naturalVoiceName = L"martha";  // one of voice::Voices()
    OverlayMode overlay = OverlayMode::Bottom;
    bool switchCommunications = true;

    static std::vector<std::wstring> DefaultOutputWords() { return {L"switch", L"swap", L"output", L"switch output"}; }
    static std::vector<std::wstring> DefaultInputWords() {
        return {L"microphone", L"mic", L"input", L"switch microphone", L"switch mic"};
    }
};

// Reads and writes settings.ini. Portable mode: if settings.ini sits next to
// the exe it is used; otherwise %APPDATA%\AudioSwitch\settings.ini.
class SettingsStore {
public:
    SettingsStore();
    explicit SettingsStore(std::wstring path) : m_path(std::move(path)) {}
    const std::wstring& Path() const { return m_path; }
    bool Exists() const;
    Settings Load() const;
    bool Save(const Settings& settings) const;

private:
    std::wstring m_path;
};

// "Start with Windows" through HKCU\...\CurrentVersion\Run.
namespace startup {
bool IsEnabled();
bool SetEnabled(bool enabled);
// If enabled but registered for a different exe path (the exe was moved),
// point it at this exe.
void RepairPath();
}  // namespace startup
