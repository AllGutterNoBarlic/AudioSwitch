#include "Settings.h"

#include "KittenVoice.h"
#include "Util.h"

#include <shlobj.h>

#include <algorithm>

namespace {

constexpr wchar_t kFileName[] = L"settings.ini";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kApprovedKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";

bool FileExists(const std::wstring& path) {
    DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring AppDataDirectory() {
    PWSTR folder = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_CREATE, nullptr, &folder))) {
        out = std::wstring(folder) + L"\\" + kAppName;
    }
    CoTaskMemFree(folder);
    return out;
}

class IniReader {
public:
    explicit IniReader(const std::wstring& path) : m_path(path) {}

    std::wstring Str(const wchar_t* section, const wchar_t* key, const wchar_t* fallback = L"") const {
        std::wstring buf(4096, L'\0');
        DWORD n = GetPrivateProfileStringW(section, key, fallback, buf.data(), static_cast<DWORD>(buf.size()),
                                           m_path.c_str());
        buf.resize(n);
        return util::Trim(buf);
    }

    bool Has(const wchar_t* section, const wchar_t* key) const {
        wchar_t buf[8];
        // A sentinel that can never be a real value tells "missing" from "empty".
        GetPrivateProfileStringW(section, key, L"\x01", buf, ARRAYSIZE(buf), m_path.c_str());
        return buf[0] != L'\x01';
    }

    bool Bool(const wchar_t* section, const wchar_t* key, bool fallback) const {
        std::wstring v = util::ToLower(Str(section, key));
        if (v == L"1" || v == L"true" || v == L"yes" || v == L"on") return true;
        if (v == L"0" || v == L"false" || v == L"no" || v == L"off") return false;
        return fallback;
    }

    std::vector<std::pair<std::wstring, std::wstring>> Section(const wchar_t* section) const {
        std::vector<std::pair<std::wstring, std::wstring>> entries;
        std::wstring buf(32768, L'\0');
        DWORD n = GetPrivateProfileSectionW(section, buf.data(), static_cast<DWORD>(buf.size()), m_path.c_str());
        size_t pos = 0;
        while (pos < n) {
            std::wstring line(buf.c_str() + pos);
            pos += line.size() + 1;
            if (line.empty()) break;
            size_t eq = line.find(L'=');
            if (eq == std::wstring::npos || line[0] == L';') continue;
            std::wstring key = util::Trim(std::wstring_view(line).substr(0, eq));
            std::wstring value = util::Trim(std::wstring_view(line).substr(eq + 1));
            if (!key.empty()) entries.emplace_back(std::move(key), std::move(value));
        }
        return entries;
    }

private:
    std::wstring m_path;
};

std::wstring ToString(SoundMode mode) {
    switch (mode) {
        case SoundMode::Speech: return L"speech";
        case SoundMode::Off: return L"off";
        default: return L"chime";
    }
}

std::wstring ToString(OverlayMode mode) {
    switch (mode) {
        case OverlayMode::Top: return L"top";
        case OverlayMode::Off: return L"off";
        default: return L"bottom";
    }
}

std::vector<std::wstring> NormalizeWords(const std::vector<std::wstring>& words) {
    std::vector<std::wstring> out;
    for (const auto& w : words) {
        std::wstring n = util::ToLower(util::Trim(w));
        if (!n.empty() && std::find(out.begin(), out.end(), n) == out.end()) out.push_back(n);
    }
    return out;
}

// Nicknames may contain anything but line breaks; keys are device ids.
std::wstring Sanitize(std::wstring s) {
    for (auto& c : s)
        if (c == L'\r' || c == L'\n') c = L' ';
    return util::Trim(s);
}

std::wstring ExpectedRunCommand() {
    return L"\"" + util::ExePath() + L"\" --startup";
}

std::wstring ReadRunValue() {
    wchar_t buf[2048];
    DWORD size = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kAppName, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
        return {};
    return buf;
}

}  // namespace

SettingsStore::SettingsStore() {
    std::wstring portable = util::ExeDirectory() + L"\\" + kFileName;
    if (FileExists(portable)) {
        m_path = portable;
        return;
    }
    std::wstring dir = AppDataDirectory();
    if (dir.empty()) dir = util::ExeDirectory();
    m_path = dir + L"\\" + kFileName;
}

bool SettingsStore::Exists() const {
    return FileExists(m_path);
}

Settings SettingsStore::Load() const {
    Settings s;
    if (!Exists()) return s;
    IniReader ini(m_path);

    // "Hold=" (empty) means the user cleared it; a value we can't read keeps
    // the default rather than silently leaving no way to open the panel.
    if (ini.Has(L"Shortcuts", L"Hold")) {
        const std::wstring text = util::Trim(ini.Str(L"Shortcuts", L"Hold"));
        const Hotkey parsed = Hotkey::FromConfig(text);
        if (text.empty() || (parsed.IsSet() && Hotkey::IsAllowed(parsed.mods, parsed.vk))) s.holdHotkey = parsed;
        else util::Log(L"Settings: can't use Hold=%s, using %s", text.c_str(), s.holdHotkey.ToConfig().c_str());
    }
    s.outputHotkey = Hotkey::FromConfig(ini.Str(L"Shortcuts", L"SwitchPlayback"));
    s.inputHotkey = Hotkey::FromConfig(ini.Str(L"Shortcuts", L"SwitchMicrophone"));
    // A hand-edited file gets the same rules as Settings: a bare letter would
    // stop that key typing in every app, and one key can't do two things.
    auto check = [](Hotkey& key, const wchar_t* name, std::initializer_list<const Hotkey*> taken) {
        if (!key.IsSet()) return;
        bool ok = Hotkey::IsAllowed(key.mods, key.vk);
        for (const Hotkey* other : taken) ok = ok && !(key == *other);
        if (ok) return;
        util::Log(L"Settings: can't use %s=%s", name, key.ToConfig().c_str());
        key = {};
    };
    check(s.outputHotkey, L"SwitchPlayback", {&s.holdHotkey});
    check(s.inputHotkey, L"SwitchMicrophone", {&s.holdHotkey, &s.outputHotkey});

    s.outputCycle = util::Split(ini.Str(L"Devices", L"Playback"), L'|');
    s.inputCycle = util::Split(ini.Str(L"Devices", L"Recording"), L'|');

    s.voiceEnabled = ini.Bool(L"Voice", L"Enabled", true);
    auto outWords = NormalizeWords(util::Split(ini.Str(L"Voice", L"PlaybackWords"), L','));
    auto inWords = NormalizeWords(util::Split(ini.Str(L"Voice", L"MicrophoneWords"), L','));
    if (!outWords.empty()) s.outputWords = outWords;
    if (!inWords.empty()) s.inputWords = inWords;

    std::wstring sound = util::ToLower(ini.Str(L"Feedback", L"Sound"));
    if (sound == L"speech") s.sound = SoundMode::Speech;
    else if (sound == L"off") s.sound = SoundMode::Off;
    s.naturalVoice = ini.Bool(L"Feedback", L"NaturalVoice", false);
    s.naturalVoiceName = voice::VoiceOrDefault(util::ToLower(util::Trim(ini.Str(L"Feedback", L"NaturalVoiceName"))));

    std::wstring overlay = util::ToLower(ini.Str(L"Feedback", L"Overlay"));
    if (overlay == L"top") s.overlay = OverlayMode::Top;
    else if (overlay == L"off") s.overlay = OverlayMode::Off;

    s.switchCommunications = ini.Bool(L"Feedback", L"SwitchCommunications", true);

    for (auto& [id, name] : ini.Section(L"Nicknames")) {
        std::wstring nick = Sanitize(name);
        if (!nick.empty()) s.nicknames[id] = nick;
    }
    return s;
}

bool SettingsStore::Save(const Settings& s) const {
    std::wstring text;
    text += L"; AudioSwitch settings. Edit with the Settings window, or here while AudioSwitch is closed.\r\n";
    text += L"\r\n[Shortcuts]\r\n";
    text += L"Hold=" + s.holdHotkey.ToConfig() + L"\r\n";
    text += L"SwitchPlayback=" + s.outputHotkey.ToConfig() + L"\r\n";
    text += L"SwitchMicrophone=" + s.inputHotkey.ToConfig() + L"\r\n";
    text += L"\r\n[Devices]\r\n";
    text += L"Playback=" + util::Join(s.outputCycle, L"|") + L"\r\n";
    text += L"Recording=" + util::Join(s.inputCycle, L"|") + L"\r\n";
    text += L"\r\n[Voice]\r\n";
    text += std::wstring(L"Enabled=") + (s.voiceEnabled ? L"1" : L"0") + L"\r\n";
    text += L"PlaybackWords=" + Sanitize(util::Join(s.outputWords, L", ")) + L"\r\n";
    text += L"MicrophoneWords=" + Sanitize(util::Join(s.inputWords, L", ")) + L"\r\n";
    text += L"\r\n[Feedback]\r\n";
    text += L"Sound=" + ToString(s.sound) + L"\r\n";
    text += std::wstring(L"NaturalVoice=") + (s.naturalVoice ? L"1" : L"0") + L"\r\n";
    text += L"NaturalVoiceName=" + s.naturalVoiceName + L"\r\n";
    text += L"Overlay=" + ToString(s.overlay) + L"\r\n";
    text += std::wstring(L"SwitchCommunications=") + (s.switchCommunications ? L"1" : L"0") + L"\r\n";
    text += L"\r\n[Nicknames]\r\n";
    for (const auto& [id, name] : s.nicknames) {
        std::wstring nick = Sanitize(name);
        if (!nick.empty()) text += id + L"=" + nick + L"\r\n";
    }

    size_t slash = m_path.find_last_of(L'\\');
    if (slash != std::wstring::npos) CreateDirectoryW(m_path.substr(0, slash).c_str(), nullptr);

    // Write UTF-16 with a BOM (the profile APIs then read Unicode names), to a
    // temp file first so a crash mid-write can't leave a half-written file.
    std::wstring temp = m_path + L".tmp";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        util::Log(L"Can't write %s (error %u)", temp.c_str(), GetLastError());
        return false;
    }
    const wchar_t bom = 0xFEFF;
    DWORD written = 0;
    bool ok = WriteFile(file, &bom, sizeof(bom), &written, nullptr) &&
              WriteFile(file, text.data(), static_cast<DWORD>(text.size() * sizeof(wchar_t)), &written, nullptr) &&
              FlushFileBuffers(file);
    CloseHandle(file);
    if (ok) ok = MoveFileExW(temp.c_str(), m_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) {
        util::Log(L"Saving settings failed (error %u)", GetLastError());
        DeleteFileW(temp.c_str());
    }
    return ok;
}

namespace startup {

bool IsEnabled() {
    if (ReadRunValue().empty()) return false;
    // Task Manager's "Disable" keeps the Run value but flags it here.
    BYTE data[12] = {};
    DWORD size = sizeof(data);
    if (RegGetValueW(HKEY_CURRENT_USER, kApprovedKey, kAppName, RRF_RT_REG_BINARY, nullptr, data, &size) ==
            ERROR_SUCCESS &&
        size > 0) {
        return (data[0] & 1) == 0;
    }
    return true;
}

bool SetEnabled(bool enabled) {
    if (enabled) {
        std::wstring command = ExpectedRunCommand();
        LSTATUS st = RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kAppName, REG_SZ, command.c_str(),
                                     static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
        // Clear a "disabled in Task Manager" flag so the user's choice here wins.
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kApprovedKey, kAppName);
        return st == ERROR_SUCCESS;
    }
    LSTATUS st = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kAppName);
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kApprovedKey, kAppName);
    return st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND;
}

void RepairPath() {
    std::wstring current = ReadRunValue();
    if (!current.empty() && !util::EqualsNoCase(current, ExpectedRunCommand())) {
        std::wstring command = ExpectedRunCommand();
        RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kAppName, REG_SZ, command.c_str(),
                        static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    }
}

}  // namespace startup
