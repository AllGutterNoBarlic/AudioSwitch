#pragma once

#include "Common.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <span>

// The optional natural voice, from the app's side: downloads it once, keeps a
// folder of pre-rendered clips (one per device name or phrase) and stitches
// clips together when something is said. Rendering happens in a short-lived
// helper process (KittenVoice.h), so the app stays small while it waits.
class NaturalVoice {
public:
    enum class State {
        Off,           // turned off (its files may still be on disk)
        NeedsRuntime,  // the Microsoft Visual C++ runtime isn't installed
        Downloading,
        Preparing,     // installed; rendering the first clips
        Ready,
        Failed,        // see Status()
    };

    // What OnMessage reports back to the app.
    enum class Event { None, StateChanged, ClipsReady };

    // A file the voice needs: downloaded from `url` (`size` bytes, checked
    // against `sha256`), and if `member` is set, taken out of that archive.
    struct Download {
        const wchar_t* name;  // file name in the voice folder
        const wchar_t* url;
        uint64_t size;
        const char* sha256;      // lowercase hex
        const char* member;      // path inside a zip archive, or nullptr
        const char* fileSha256;  // the member's own hash, if known: lets a
                                 // download that starts over keep it
    };
    static std::span<const Download> Downloads();
    static uint64_t DownloadSize();
    // Written last when a download completes: the voice counts as installed
    // only with this file in place, holding this text.
    static const wchar_t* MarkerName();
    static const char* MarkerText();

    NaturalVoice() = default;
    ~NaturalVoice();
    NaturalVoice(const NaturalVoice&) = delete;
    NaturalVoice& operator=(const NaturalVoice&) = delete;

    // `folder` holds the voice and its clips; `hwnd` receives `message`, to be
    // passed to OnMessage.
    void Init(HWND hwnd, UINT message, std::wstring folder);
    // Turning it on downloads the voice the first time. Turning it off stops a
    // download in progress and keeps the files.
    void SetEnabled(bool enabled);
    bool Enabled() const { return m_enabled; }
    State GetState() const;
    // A short line for Settings, whether it reports a problem, and what to
    // do about the problem (empty if there is none).
    std::wstring Status() const;
    bool StatusIsError() const;
    std::wstring Advice() const;
    bool IsInstalled() const;
    bool IsRendering() const { return m_helper != nullptr; }
    const std::wstring& Folder() const { return m_folder; }
    // How much of the download is done, 0 to 1, while downloading.
    double Progress() const;

    // Which of the voices speaks (voice::Voices()). Changing it drops the
    // other voice's clips; Prepare makes the new ones.
    void SetVoice(const std::wstring& voice);
    const std::wstring& Voice() const { return m_voice; }

    // Bytes the voice's files and clips take on disk, and deleting them (only
    // while it's turned off).
    uint64_t FilesSize() const { return m_filesBytes; }
    bool RemoveFiles();

    // Phrases the app may say soon: rendered in the background unless they
    // already have a clip.
    void Prepare(const std::vector<std::wstring>& phrases);
    // One WAV of the phrases' clips, with short pauses between them ("." is a
    // pause between sentences). False if a clip is missing; it is then queued.
    // A sentence of several parts gets a clip of its own the first time, so
    // after that it is spoken in one go.
    bool Assemble(const std::vector<std::wstring>& parts, std::vector<BYTE>& wav, ULONGLONG& milliseconds);
    // Whether Assemble would succeed.
    bool CanSay(const std::vector<std::wstring>& parts) const;
    // The parts as one sentence: {"A", "and", "B"} is "A and B", {"A", ".", "B"} is "A. B".
    static std::wstring Sentence(const std::vector<std::wstring>& parts);

    Event OnMessage(WPARAM wp, LPARAM lp);
    void Shutdown();

    struct Job;  // the download thread's state, shared with that thread

private:

    void StartDownload();
    void FinishDownload();
    void StartHelper();
    void OnHelperExit();
    void StopHelper();
    std::wstring ClipFolder() const;
    std::wstring ClipPath(const std::wstring& phrase, const wchar_t* extension) const;
    bool HasClipOrFailed(const std::wstring& phrase) const;
    bool ReadClip(const std::wstring& phrase, std::vector<int16_t>& pcm);
    void ForEachClipFolder(const std::function<void(const std::wstring&, const std::wstring&)>& action) const;
    void RefreshFilesSize();

    HWND m_hwnd = nullptr;
    UINT m_message = 0;
    std::wstring m_folder;
    bool m_enabled = false;
    bool m_installed = false;
    std::wstring m_voice;
    uint64_t m_filesBytes = 0;
    bool m_needsRuntime = false;
    void Fail(std::wstring error, std::wstring advice);
    std::wstring m_error;   // why it failed (short), or empty
    std::wstring m_advice;  // what to do about it

    std::shared_ptr<Job> m_job;
    std::shared_ptr<Job> m_stoppingJob;  // cancelled, and maybe still running

    std::vector<std::wstring> m_queue;  // phrases waiting for the helper
    std::set<std::wstring> m_pending;   // queued or being rendered
    std::set<std::wstring> m_unsaved;   // rendered, but the clip couldn't be saved
    HANDLE m_helper = nullptr;
    HANDLE m_helperJob = nullptr;  // ends the helper if AudioSwitch ends
    HANDLE m_helperWait = nullptr;
    ULONGLONG m_helperStarted = 0;
    std::vector<std::wstring> m_rendering;
    int m_helperFailures = 0;
    bool m_rendered = false;  // a helper has finished since the voice was installed
};
