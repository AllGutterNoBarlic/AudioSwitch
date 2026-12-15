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

// The running instance's window. It may still be creating it.
HWND FindRunningInstance() {
    for (int attempt = 0; attempt < 40; ++attempt) {
        if (HWND hwnd = FindWindowW(kMainWindowClass, nullptr)) return hwnd;
        Sleep(50);
    }
    return nullptr;
}

// Hands the command to the instance that is already running. False if that
// instance is closing: it has no window, or it ends just after.
bool ForwardToRunningInstance(const LaunchOptions& options) {
    HWND hwnd = FindRunningInstance();
    if (!hwnd) return false;
    RemoteCommand command = options.command;
    // Started twice at sign-in: nothing to pass on. Launched again by hand: show Settings.
    if (command == RemoteCommand::None && !options.startup) command = RemoteCommand::OpenSettings;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (command != RemoteCommand::None) {
        AllowSetForegroundWindow(pid);  // so Settings can come to the front
        PostMessageW(hwnd, WM_APP_COMMAND, static_cast<WPARAM>(command), 0);
    }
    bool running = true;
    if (process) {
        // "--exit" returns once it has closed, so a script can start a new
        // copy next. Anything else makes sure it isn't closing: a start just
        // after an "--exit" then takes its place.
        const bool exit = command == RemoteCommand::Exit;
        const DWORD wait = WaitForSingleObject(process, exit ? 10000 : 1000);
        running = exit || wait != WAIT_OBJECT_0;
        CloseHandle(process);
    }
    return running;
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

    HANDLE mutex = nullptr;
    for (int attempt = 0;; ++attempt) {
        mutex = CreateMutexW(nullptr, FALSE, kMutexName);
        const DWORD mutexError = GetLastError();
        // ACCESS_DENIED: it exists but belongs to an instance running as administrator.
        if (!(mutex && mutexError == ERROR_ALREADY_EXISTS) && !(!mutex && mutexError == ERROR_ACCESS_DENIED)) break;
        if (mutex) CloseHandle(mutex);
        mutex = nullptr;
        if (ForwardToRunningInstance(options)) return 0;
        // No window: the other instance is closing and keeps the lock until it
        // has. Wait for it to go, then take its place.
        if (attempt == 3) return 0;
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
