#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <wrl/client.h>

#include <string>
#include <string_view>
#include <vector>

using Microsoft::WRL::ComPtr;

#ifdef AUDIOSWITCH_DEV_INSTANCE
// A developer build that runs next to an everyday copy, with its own settings
// folder, startup entry and single-instance lock (cmake -DAUDIOSWITCH_DEV_INSTANCE=ON).
#define AUDIOSWITCH_INSTANCE_SUFFIX L".Dev"
inline constexpr wchar_t kAppName[] = L"AudioSwitch Dev";
#else
#define AUDIOSWITCH_INSTANCE_SUFFIX L""
inline constexpr wchar_t kAppName[] = L"AudioSwitch";
#endif

// Window class of the hidden main window. A second instance finds the first
// one through it, so keep it stable across versions.
inline constexpr wchar_t kMainWindowClass[] = L"AudioSwitch.Main.7C1F3A" AUDIOSWITCH_INSTANCE_SUFFIX;

// Private window messages.
inline constexpr UINT WM_APP_TRAY = WM_APP + 1;      // tray icon callback
inline constexpr UINT WM_APP_DEVICES = WM_APP + 2;   // audio endpoints changed (posted from an MMDevice thread)
inline constexpr UINT WM_APP_SPEECH = WM_APP + 3;    // SAPI has events queued
inline constexpr UINT WM_APP_COMMAND = WM_APP + 4;   // wParam = RemoteCommand, from a second instance
inline constexpr UINT WM_APP_INIT_VOICE = WM_APP + 5;
inline constexpr UINT WM_APP_SETTINGS_CLOSED = WM_APP + 6;
inline constexpr UINT WM_APP_NATURAL_VOICE = WM_APP + 7;  // from NaturalVoice's download thread and helper

// Commands a second instance (or a Stream Deck / macro tool) can send through
// the command line: AudioSwitch.exe --switch-output
enum class RemoteCommand : WPARAM {
    None = 0,
    OpenSettings,
    SwitchOutput,
    SwitchInput,
    ShowStatus,
    Exit,
};
