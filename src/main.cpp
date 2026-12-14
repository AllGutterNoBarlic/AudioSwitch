// AudioSwitch: switch the default playback / recording device with a
// shortcut and your voice. Entry point: argument parsing and single-instance
// handling; everything else lives in App.

#include "App.h"
#include "KittenVoice.h"
#include "Util.h"
#include "Version.h"

#include <commctrl.h>
#include <shellapi.h>

namespace {

constexpr wchar_t kMutexName[] = L"Local\\AudioSwitch.SingleInstance.7C1F3A" AUDIOSWITCH_INSTANCE_SUFFIX;

constexpr wchar_t kUsage[] =
    L"AudioSwitch " AUDIOSWITCH_VERSION_WSTR L"\n\n"
    L"Runs in the notification area. Options:\n\n"
    L"  --switch-output\tSwitch to the next playback device\n"
    L"  --switch-input\tSwitch to the next microphone\n"
    L"  --show\t\tShow the panel with the current devices\n"
    L"  --settings\t\tOpen Settings\n"
    L"  --exit\t\tClose the running AudioSwitch\n"
    L"  --log\t\tWrite a log to %TEMP%\\AudioSwitch.log (when starting it)\n\n"
    L"The switch options work well with macro keys and Stream Deck buttons.";

bool ParseArgs(LaunchOptions& options) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool ok = true;
    for (int i = 1; argv && i < argc; ++i) {
        const std::wstring arg = util::ToLower(argv[i]);
        if (arg == L"--startup") options.startup = true;
        else if (arg == L"--log") options.log = true;
        else if (arg == L"--settings") options.command = RemoteCommand::OpenSettings;
        else if (arg == L"--switch-output") options.command = RemoteCommand::SwitchOutput;
        else if (arg == L"--switch-input") options.command = RemoteCommand::SwitchInput;
        else if (arg == L"--show") options.command = RemoteCommand::ShowStatus;
        else if (arg == L"--exit") options.command = RemoteCommand::Exit;
        else ok = false;
    }
    LocalFree(argv);
    return ok;
}

// Hands the command to the instance that is already running.
void ForwardToRunningInstance(const LaunchOptions& options) {
    RemoteCommand command = options.command;
    if (command == RemoteCommand::None) {
        if (options.startup) return;            // started twice at sign-in: nothing to do
        command = RemoteCommand::OpenSettings;  // launched again by hand: show Settings
    }
    // The first instance may still be creating its window.
    for (int attempt = 0; attempt < 40; ++attempt) {
        if (HWND hwnd = FindWindowW(kMainWindowClass, nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            AllowSetForegroundWindow(pid);  // so Settings can come to the front
            PostMessageW(hwnd, WM_APP_COMMAND, static_cast<WPARAM>(command), 0);
            return;
        }
        Sleep(50);
    }
}

}  // namespace

int APIENTRY wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ LPWSTR, _In_ int) {
    HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0);

    // The natural voice's helper: the app starts its own exe to render speech
    // clips, so the speech engine never loads into the app itself.
    {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        std::vector<std::wstring> args;
        for (int i = 1; argv && i < argc; ++i) args.emplace_back(argv[i]);
        LocalFree(argv);
        if (const int helper = voice::RunHelper(args); helper >= 0) return helper;
    }

    LaunchOptions options;
    if (!ParseArgs(options)) {
        MessageBoxW(nullptr, kUsage, kAppName, MB_OK | MB_ICONINFORMATION);
        return 2;
    }

    HANDLE mutex = CreateMutexW(nullptr, FALSE, kMutexName);
    const DWORD mutexError = GetLastError();
    // ACCESS_DENIED: it exists but belongs to an instance running as administrator.
    if ((mutex && mutexError == ERROR_ALREADY_EXISTS) || (!mutex && mutexError == ERROR_ACCESS_DENIED)) {
        ForwardToRunningInstance(options);
        if (mutex) CloseHandle(mutex);
        return 0;
    }
    if (options.command == RemoteCommand::Exit) {
        if (mutex) CloseHandle(mutex);
        return 0;  // nothing running to close
    }

    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) {
        MessageBoxW(nullptr, L"AudioSwitch couldn't start (COM initialization failed).", kAppName, MB_ICONERROR);
        return 1;
    }
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    int result = 0;
    {
        App app;
        result = app.Run(instance, options);
    }

    CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return result;
}
