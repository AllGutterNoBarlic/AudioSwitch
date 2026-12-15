#include "NaturalVoice.h"

#include "KittenVoice.h"
#include "Util.h"
#include "Version.h"

#include <bcrypt.h>
#include <shlobj.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <thread>

namespace {

// Written last when a download completes; change it to make everyone download again.
constexpr wchar_t kMarkerName[] = L"voice.txt";
constexpr char kMarkerText[] = "KittenTTS 2 nano (English, int8) and its ten voices. Delete this folder to remove it.\r\n";

constexpr WPARAM kDownloadProgress = 1;
constexpr WPARAM kDownloadDone = 2;
constexpr WPARAM kHelperDone = 3;

constexpr size_t kMaxPhrasesPerRun = 64;
constexpr size_t kMaxPhraseLength = 200;
// Waits before trying a failed download again: a dropped Wi-Fi connection
// or a busy server usually recovers within a minute.
constexpr DWORD kRetryDelaysMs[] = {5000, 15000, 45000};
// A helper that runs this long is stuck (a run takes seconds), and is stopped.
constexpr DWORD kHelperTimeoutMs = 5 * 60 * 1000;
constexpr DWORD kHelperTimedOut = WAIT_TIMEOUT;  // its exit code then
constexpr DWORD kTickSlackMs = 1000;              // GetTickCount64 moves in 16 ms steps

// A phrase as the helper gets it: one line, trimmed.
std::wstring CleanPhrase(std::wstring phrase) {
    std::replace(phrase.begin(), phrase.end(), L'\r', L' ');
    std::replace(phrase.begin(), phrase.end(), L'\n', L' ');
    return util::Trim(phrase);
}
constexpr int kGapSamples = voice::kSampleRate * 6 / 100;       // between parts
constexpr int kSentenceSamples = voice::kSampleRate * 30 / 100;  // at a "."

#define KITTEN_URL L"https://huggingface.co/KittenML/kitten-tts-2-nano/resolve/0843ae614780b04e4260c91b601e374c4b81250d/"
#define MISAKI_URL L"https://raw.githubusercontent.com/hexgrad/misaki/e820629b96334db28227df37f280e4836d46fadb/misaki/data/"

std::wstring Wide(std::string_view text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::string Utf8(std::wstring_view text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

bool Exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool WriteWholeFile(const std::wstring& path, std::string_view bytes) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                    written == bytes.size();
    CloseHandle(file);
    return ok;
}

// Deletes a folder this class made, and everything in it. A link to a
// folder elsewhere is removed, not followed.
void DeleteTree(const std::wstring& dir) {
    const DWORD attributes = GetFileAttributesW(dir.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return;
    if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        RemoveDirectoryW(dir.c_str());
        return;
    }
    WIN32_FIND_DATAW found;
    HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &found);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = found.cFileName;
            if (name == L"." || name == L"..") continue;
            const std::wstring path = dir + L"\\" + name;
            if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                DeleteTree(path);
            else if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                RemoveDirectoryW(path.c_str());
            else
                DeleteFileW(path.c_str());
        } while (FindNextFileW(find, &found));
        FindClose(find);
    }
    RemoveDirectoryW(dir.c_str());
}

// Deletes files or folders in `dir` whose names match `pattern`.
void DeleteMatching(const std::wstring& dir, const wchar_t* pattern) {
    WIN32_FIND_DATAW found;
    HANDLE find = FindFirstFileW((dir + L"\\" + pattern).c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring path = dir + L"\\" + found.cFileName;
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) DeleteTree(path);
        else DeleteFileW(path.c_str());
    } while (FindNextFileW(find, &found));
    FindClose(find);
}

// onnxruntime.dll needs Microsoft's C++ runtime, which most PCs have from
// some other app but a fresh Windows install doesn't.
bool HasVcRuntime() {
    wchar_t system[MAX_PATH] = {};
    if (!GetSystemDirectoryW(system, MAX_PATH)) return false;
    const wchar_t* const dlls[] = {L"msvcp140.dll", L"msvcp140_1.dll", L"vcruntime140.dll",
#if defined(_M_X64)
                                   L"vcruntime140_1.dll"
#endif
    };
    for (const wchar_t* dll : dlls)
        if (!Exists(std::wstring(system) + L"\\" + dll)) return false;
    return true;
}

std::wstring Megabytes(uint64_t bytes) {
    return util::Printf(L"%llu MB", static_cast<unsigned long long>((bytes + 500000) / 1000000));
}

}  // namespace

// ---------------------------------------------------------------------------
// What to download
// ---------------------------------------------------------------------------

namespace {

// Plain constants, so the table outlives a download thread still running
// while the app exits.
constexpr NaturalVoice::Download kDownloads[] = {
    // ONNX Runtime 1.23.2 (MIT): only onnxruntime.dll is kept.
#if defined(_M_ARM64)
    {L"onnxruntime.dll",
     L"https://github.com/microsoft/onnxruntime/releases/download/v1.23.2/onnxruntime-win-arm64-1.23.2.zip", 78932411,
     "1cfe88b6435df3b5fb0e9f6bd7d6f5df1e887b6174de7f6e2a47bab956f3f168",
     "onnxruntime-win-arm64-1.23.2/lib/onnxruntime.dll", nullptr},
#else
    // The Python package carries the same DLL in a sixth of the official zip's size.
    {L"onnxruntime.dll",
     L"https://files.pythonhosted.org/packages/c0/b4/569d298f9fc4d286c11c45e85d9ffa9e877af12ace98af8cab52396e8f46/"
     L"onnxruntime-1.23.2-cp312-cp312-win_amd64.whl",
     13470528, "25de5214923ce941a3523739d34a520aac30f21e631de53bba9174dc9c004435", "onnxruntime/capi/onnxruntime.dll",
     "462ea8e85b881b26388c595f96b1b9b39e57565aa4725fe29136695c1ead179f"},
#endif
    // KittenTTS 2 nano (Apache-2.0), pinned to one revision.
    {L"kitten_tts_2_nano_en.onnx", KITTEN_URL L"kitten_tts_2_nano_en.onnx", 17364795,
     "3a63a18b3f5cb1dbd99d7f53cb60fdb995e23a21e98d21f9f32d378668dab98e", nullptr, nullptr},
    {L"voices_en.npz", KITTEN_URL L"voices_en.npz", 5224846,
     "8dd673489b0130f23dd32d8c8b7cd49cf454cad029eaa6f0cd8c0f386c374e3e", nullptr, nullptr},
    {L"vocab.json", KITTEN_URL L"vocab.json", 1313, "f96ba7baac25095152c28d9d23bca33685cd7411aad802f9fb1c9a3d2b06d046",
     nullptr, nullptr},
    {L"cmu_misaki_us.json", KITTEN_URL L"g2p/cmu_misaki_us.json", 3418388,
     "ae564e1a76df3501058a5ec99d135d016759c9475042fb6c3811374daee1ef04", nullptr, nullptr},
    {L"g2p_bart.safetensors", KITTEN_URL L"g2p/g2p_bart_en_us/model.safetensors", 3011692,
     "dc4a02e62d4fcb4bb4097ecf00db89b8e1a12a549a52ab6adfbba220b80a55c5", nullptr, nullptr},
    // misaki's pronunciation dictionaries (Apache-2.0).
    {L"us_gold.json", MISAKI_URL L"us_gold.json", 3000469,
     "dc414872a49a28ae6c141463d502fd945f3b2fde040484fdc47d00cc4612686f", nullptr, nullptr},
    {L"us_silver.json", MISAKI_URL L"us_silver.json", 3099517,
     "de8f67be911bb6c659187b4a65fd966b6a30e56350e0f790d763210b053ac475", nullptr, nullptr},
};

}  // namespace

std::span<const NaturalVoice::Download> NaturalVoice::Downloads() {
    return kDownloads;
}

const wchar_t* NaturalVoice::MarkerName() {
    return kMarkerName;
}

const char* NaturalVoice::MarkerText() {
    return kMarkerText;
}

uint64_t NaturalVoice::DownloadSize() {
    uint64_t total = 0;
    for (const Download& d : Downloads()) total += d.size;
    return total;
}

// ---------------------------------------------------------------------------
// The download thread
// ---------------------------------------------------------------------------

struct NaturalVoice::Job {
    HWND hwnd = nullptr;
    UINT message = 0;
    std::wstring folder;
    std::atomic<bool> cancel{false};
    std::atomic<uint64_t> bytes{0};
    std::atomic<bool> retrying{false};  // waiting to try again after a failure
    std::atomic<bool> finished{false};
    std::atomic<bool> exited{false};  // the thread is done with the folder, cancelled or not
    std::shared_ptr<Job> previous;    // a cancelled download to wait for
    bool ok = false;  // set before `finished`
    std::wstring error;
};

namespace {

class Sha256 {
public:
    Sha256() {
        if (BCryptOpenAlgorithmProvider(&m_algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0)
            BCryptCreateHash(m_algorithm, &m_hash, nullptr, 0, nullptr, 0, 0);
    }
    ~Sha256() {
        if (m_hash) BCryptDestroyHash(m_hash);
        if (m_algorithm) BCryptCloseAlgorithmProvider(m_algorithm, 0);
    }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;
    bool Add(const void* data, DWORD size) {
        return m_hash && BCryptHashData(m_hash, static_cast<PUCHAR>(const_cast<void*>(data)), size, 0) == 0;
    }
    std::string Hex() {
        UCHAR digest[32];
        if (!m_hash || BCryptFinishHash(m_hash, digest, sizeof(digest), 0) != 0) return {};
        std::string hex;
        for (UCHAR b : digest) {
            static const char kDigits[] = "0123456789abcdef";
            hex += kDigits[b >> 4];
            hex += kDigits[b & 15];
        }
        return hex;
    }

private:
    BCRYPT_ALG_HANDLE m_algorithm = nullptr;
    BCRYPT_HASH_HANDLE m_hash = nullptr;
};

// The SHA-256 of a file, or empty if it can't be read.
std::string HashFile(const std::wstring& path, const NaturalVoice::Job& job) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    Sha256 sha;
    std::vector<BYTE> buffer(1 << 16);
    DWORD read = 0;
    bool ok = true;
    while (ok && !job.cancel && ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr) && read)
        ok = sha.Add(buffer.data(), read);
    CloseHandle(file);
    return ok && !job.cancel ? sha.Hex() : std::string();
}

// Whether a good copy of `d` is already in place, from a download that was
// stopped or a voice found damaged.
bool AlreadyHave(const NaturalVoice::Download& d, const std::wstring& path, const NaturalVoice::Job& job) {
    const char* expected = d.member ? d.fileSha256 : d.sha256;
    if (!expected) return false;
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return false;
    if (!d.member && ((static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow) != d.size) return false;
    return HashFile(path, job) == expected;
}

struct Internet {
    HINTERNET h = nullptr;
    ~Internet() {
        if (h) WinHttpCloseHandle(h);
    }
};

// Downloads `d` to `path`, checking its size and hash. `done` is how many
// bytes earlier files took, for progress. `transient` says whether trying
// again may help.
bool Fetch(const NaturalVoice::Download& d, const std::wstring& path, NaturalVoice::Job& job, uint64_t done,
           std::wstring& error, bool& transient) {
    transient = false;
    wchar_t host[256] = {}, urlPath[2048] = {};
    URL_COMPONENTS parts = {sizeof(parts)};
    parts.lpszHostName = host;
    parts.dwHostNameLength = ARRAYSIZE(host);
    parts.lpszUrlPath = urlPath;
    parts.dwUrlPathLength = ARRAYSIZE(urlPath);
    if (!WinHttpCrackUrl(d.url, 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS) {
        error = L"Bad download address";
        return false;
    }
    Internet session{WinHttpOpen(L"AudioSwitch/" AUDIOSWITCH_VERSION_WSTR, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.h) {
        error = L"Couldn't connect";
        return false;
    }
    WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 30000);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;  // Windows 10 before TLS 1.3 support
        WinHttpSetOption(session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }
    Internet connection{WinHttpConnect(session.h, host, parts.nPort, 0)};
    Internet request{connection.h ? WinHttpOpenRequest(connection.h, L"GET", urlPath, nullptr, WINHTTP_NO_REFERER,
                                                       WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                  : nullptr};
    if (!request.h || !WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        error = L"Couldn't connect";
        transient = true;
        util::Log(L"Natural voice: request for %s failed (%lu)", d.url, GetLastError());
        return false;
    }
    DWORD status = 0, statusSize = sizeof(status);
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    if (status != 200) {
        error = util::Printf(L"The server answered %lu", status);
        transient = status >= 500 || status == 408 || status == 429;
        util::Log(L"Natural voice: %s answered %lu", d.url, status);
        return false;
    }

    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = L"Couldn't save it";
        return false;
    }
    Sha256 sha;
    std::vector<BYTE> buffer(1 << 16);
    uint64_t received = 0;
    bool ok = true;
    while (ok) {
        if (job.cancel) {
            ok = false;
            break;
        }
        DWORD read = 0;
        if (!WinHttpReadData(request.h, buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
            error = L"The connection dropped";
            transient = true;
            ok = false;
            break;
        }
        if (read == 0) break;
        received += read;
        DWORD written = 0;
        if (received > d.size) {
            error = L"The download was damaged";
            transient = true;
            ok = false;
        } else if (!WriteFile(file, buffer.data(), read, &written, nullptr) || written != read) {
            error = L"Couldn't save it (is the disk full?)";
            ok = false;
        } else {
            sha.Add(buffer.data(), read);
            const uint64_t before = job.bytes.exchange(done + received);
            // About every megabyte: enough for a progress line.
            if ((before >> 20) != ((done + received) >> 20)) PostMessageW(job.hwnd, job.message, kDownloadProgress, 0);
        }
    }
    CloseHandle(file);
    if (ok && (received != d.size || sha.Hex() != d.sha256)) {
        error = L"The download was damaged";
        transient = true;
        util::Log(L"Natural voice: %s didn't match its checksum", d.url);
        ok = false;
    }
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

// Takes one file out of a zip archive with Windows' own tar.exe.
bool Extract(const std::wstring& archive, const char* member, const std::wstring& dir, NaturalVoice::Job& job) {
    wchar_t system[MAX_PATH] = {};
    GetSystemDirectoryW(system, MAX_PATH);
    const std::wstring tar = std::wstring(system) + L"\\tar.exe";
    std::wstring command = L"\"" + tar + L"\" -xf \"" + archive + L"\" -C \"" + dir + L"\" \"" + Wide(member) + L"\"";
    STARTUPINFOW si = {sizeof(si)};
    si.dwFlags = STARTF_FORCEOFFFEEDBACK;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(tar.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                        nullptr, dir.c_str(), &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    DWORD exitCode = 1;
    while (WaitForSingleObject(pi.hProcess, 200) == WAIT_TIMEOUT) {
        if (job.cancel) {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 5000);
            break;
        }
    }
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    return exitCode == 0 && !job.cancel;
}

void RunDownload(std::shared_ptr<NaturalVoice::Job> job) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    // Turned off and on quickly: let the first download let go of the files
    // (even if this one is cancelled too, so the last to exit is the last).
    while (job->previous && !job->previous->exited) Sleep(100);
    job->previous.reset();
    const std::wstring temp = job->folder + util::Printf(L"\\download-%llu", GetTickCount64());
    std::wstring error;
    bool ok = SHCreateDirectoryExW(nullptr, job->folder.c_str(), nullptr) == ERROR_SUCCESS || Exists(job->folder);
    ok = ok && CreateDirectoryW(temp.c_str(), nullptr);
    if (!ok) error = L"Couldn't create its folder";
    uint64_t done = 0;
    for (const NaturalVoice::Download& d : NaturalVoice::Downloads()) {
        if (!ok || job->cancel) break;
        const std::wstring final = job->folder + L"\\" + d.name;
        const std::wstring saved = temp + L"\\" + d.name + L".download";
        if (AlreadyHave(d, final, *job)) {
            done += d.size;
            job->bytes = done;
            continue;
        }
        for (size_t attempt = 0;; ++attempt) {
            bool transient = false;
            error.clear();
            ok = Fetch(d, saved, *job, done, error, transient);
            if (ok || job->cancel || !transient || attempt == std::size(kRetryDelaysMs)) break;
            util::Log(L"Natural voice: %s; trying again", error.c_str());
            job->bytes = done;
            job->retrying = true;
            PostMessageW(job->hwnd, job->message, kDownloadProgress, 0);
            for (DWORD waited = 0; waited < kRetryDelaysMs[attempt] && !job->cancel; waited += 200) Sleep(200);
            job->retrying = false;
        }
        if (ok && d.member) {
            ok = Extract(saved, d.member, temp, *job);
            DeleteFileW(saved.c_str());
            std::wstring extracted = temp + L"\\" + Wide(d.member);
            std::replace(extracted.begin(), extracted.end(), L'/', L'\\');
            ok = ok && MoveFileExW(extracted.c_str(), final.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
            if (!ok && !job->cancel && error.empty()) error = L"Couldn't unpack it";
        } else if (ok) {
            ok = MoveFileExW(saved.c_str(), final.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
            if (!ok) error = L"Couldn't save it";
        }
        done += d.size;
        job->bytes = done;
    }
    if (ok && !job->cancel) ok = WriteWholeFile(job->folder + L"\\" + kMarkerName, kMarkerText);
    DeleteTree(temp);
    if (!job->cancel) {
        job->ok = ok;
        job->error = ok ? std::wstring() : (error.empty() ? std::wstring(L"Download failed") : error);
        job->finished = true;
    }
    job->exited = true;
    PostMessageW(job->hwnd, job->message, kDownloadDone, 0);
}

}  // namespace

// ---------------------------------------------------------------------------
// NaturalVoice
// ---------------------------------------------------------------------------

NaturalVoice::~NaturalVoice() {
    Shutdown();
    if (m_helperJob) CloseHandle(m_helperJob);
}

void NaturalVoice::Init(HWND hwnd, UINT message, std::wstring folder) {
    m_hwnd = hwnd;
    m_message = message;
    m_folder = std::move(folder);
    if (m_voice.empty()) m_voice = voice::kDefaultVoice;
    m_installed = IsInstalled();
    // Leftovers from a session that ended mid-download or mid-render.
    if (Exists(m_folder)) {
        DeleteMatching(m_folder, L"download-*");
        DeleteMatching(m_folder + L"\\clips", L"request-*.txt");
        ForEachClipFolder([](const std::wstring& dir, const std::wstring&) {
            DeleteMatching(dir, L"*.tmp");
            DeleteMatching(dir, L"*.busy");
        });
    }
    RefreshFilesSize();
}

std::wstring NaturalVoice::ClipFolder() const {
    return m_folder + L"\\clips\\" + m_voice;
}

// Calls `action` with each voice's clip folder and the voice's name. Only
// the voices' own folders: anything else in clips\ isn't this class's.
void NaturalVoice::ForEachClipFolder(const std::function<void(const std::wstring&, const std::wstring&)>& action) const {
    if (m_folder.empty()) return;
    for (const voice::VoiceInfo& v : voice::Voices()) {
        const std::wstring dir = m_folder + L"\\clips\\" + v.id;
        const DWORD attributes = GetFileAttributesW(dir.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY)) action(dir, v.id);
    }
}

namespace {

uint64_t FolderBytes(const std::wstring& dir) {
    uint64_t total = 0;
    WIN32_FIND_DATAW found;
    HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) return 0;
    do {
        const std::wstring name = found.cFileName;
        if (name == L"." || name == L"..") continue;
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) total += FolderBytes(dir + L"\\" + name);
        } else {
            total += (static_cast<uint64_t>(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
        }
    } while (FindNextFileW(find, &found));
    FindClose(find);
    return total;
}

}  // namespace

void NaturalVoice::RefreshFilesSize() {
    m_filesBytes = m_folder.empty() ? 0 : FolderBytes(m_folder);
}

bool NaturalVoice::RemoveFiles() {
    if (m_enabled || m_folder.empty()) return false;
    if (m_stoppingJob && !m_stoppingJob->exited) return false;  // a cancelled download is still letting go
    // Only what this class puts there: a portable copy's Voice folder sits
    // next to the user's own files.
    for (const Download& d : Downloads()) DeleteFileW((m_folder + L"\\" + d.name).c_str());
    DeleteFileW((m_folder + L"\\" + kMarkerName).c_str());
    DeleteMatching(m_folder, L"download-*");
    ForEachClipFolder([](const std::wstring& dir, const std::wstring&) { DeleteTree(dir); });
    DeleteMatching(m_folder + L"\\clips", L"request-*.txt");
    RemoveDirectoryW((m_folder + L"\\clips").c_str());
    RemoveDirectoryW(m_folder.c_str());
    m_installed = false;
    m_rendered = false;
    m_error.clear();
    m_advice.clear();
    RefreshFilesSize();
    util::Log(L"Natural voice: removed its files (%llu bytes left)", static_cast<unsigned long long>(m_filesBytes));
    return m_filesBytes == 0;
}

void NaturalVoice::SetVoice(const std::wstring& voice) {
    const std::wstring id = voice::VoiceOrDefault(voice);
    if (id == m_voice) return;
    m_voice = id;
    StopHelper();
    m_queue.clear();
    m_pending.clear();
    m_unsaved.clear();
    m_rendered = false;
    // One voice's clips at a time: the others are made again if chosen.
    if (!m_folder.empty())
        ForEachClipFolder([&](const std::wstring& dir, const std::wstring& name) {
            if (name != m_voice) DeleteTree(dir);
        });
    RefreshFilesSize();
}

double NaturalVoice::Progress() const {
    if (!m_job) return 0;
    return std::min(1.0, static_cast<double>(m_job->bytes.load()) / static_cast<double>(DownloadSize()));
}

bool NaturalVoice::IsInstalled() const {
    std::string marker;
    if (m_folder.empty() || !voice::ReadWholeFile(m_folder + L"\\" + kMarkerName, marker) || marker != kMarkerText)
        return false;
    for (const Download& d : Downloads())
        if (!Exists(m_folder + L"\\" + d.name)) return false;
    return true;
}

void NaturalVoice::SetEnabled(bool enabled) {
    if (enabled == m_enabled) return;
    m_enabled = enabled;
    if (!enabled) {
        if (m_job) {
            m_job->cancel = true;
            m_stoppingJob = std::move(m_job);
        }
        StopHelper();
        m_queue.clear();
        m_pending.clear();
        RefreshFilesSize();
        return;
    }
    // Turning it on again is how to retry after a problem, phrases that
    // failed to render included.
    m_error.clear();
    m_advice.clear();
    m_helperFailures = 0;
    m_unsaved.clear();
    if (Exists(m_folder))
        ForEachClipFolder([](const std::wstring& dir, const std::wstring&) { DeleteMatching(dir, L"*.fail"); });
    m_installed = IsInstalled();
    m_needsRuntime = !HasVcRuntime();
    if (m_installed || m_needsRuntime || m_job) return;
    StartDownload();
}

void NaturalVoice::StartDownload() {
    m_job = std::make_shared<Job>();
    m_job->hwnd = m_hwnd;
    m_job->message = m_message;
    m_job->folder = m_folder;
    if (m_stoppingJob && !m_stoppingJob->exited) m_job->previous = m_stoppingJob;
    util::Log(L"Natural voice: installing to %s (up to %s to download)", m_folder.c_str(), Megabytes(DownloadSize()).c_str());
    try {
        std::thread(RunDownload, m_job).detach();
    } catch (...) {
        m_job.reset();
        Fail(L"Couldn't start the download", L"Turn Natural voice off and on to try again.");
    }
}

void NaturalVoice::FinishDownload() {
    if (!m_job || !m_job->finished) return;
    const bool ok = m_job->ok;
    const std::wstring error = m_job->error;
    m_job.reset();
    if (ok && IsInstalled()) {
        util::Log(L"Natural voice: installed");
        m_installed = true;
        m_rendered = false;
        ForEachClipFolder([](const std::wstring& dir, const std::wstring&) { DeleteMatching(dir, L"*.fail"); });
        RefreshFilesSize();
    } else {
        util::Log(L"Natural voice: download failed: %s", error.c_str());
        std::wstring reason = error;
        if (reason.size() > 1 && iswupper(reason[0]) && iswlower(reason[1])) reason[0] = towlower(reason[0]);
        Fail(L"Download failed: " + reason, L"Turn Natural voice off and on to try again.");
    }
}

NaturalVoice::State NaturalVoice::GetState() const {
    if (!m_enabled) return State::Off;
    if (m_needsRuntime) return State::NeedsRuntime;
    if (!m_error.empty()) return State::Failed;
    if (m_job) return State::Downloading;
    if (!m_installed) return State::Failed;
    if (m_helper && !m_rendered) return State::Preparing;
    return State::Ready;
}

std::wstring NaturalVoice::Status() const {
    switch (GetState()) {
        case State::Off:
            if (m_installed) return L"An AI voice that runs on this PC, offline";
            return L"An AI voice that runs on this PC (" + Megabytes(DownloadSize()) + L" download)";
        case State::NeedsRuntime:
            return L"Needs the Microsoft Visual C++ Redistributable";
        case State::Downloading: {
            if (m_job && m_job->retrying) return L"Download interrupted. Trying again…";
            const uint64_t done = m_job ? m_job->bytes.load() : 0;
            const std::wstring total = Megabytes(DownloadSize());
            return L"Downloading… " + std::to_wstring(done / 1000000) + L" of " + total;
        }
        case State::Preparing:
            return L"Getting ready…";
        case State::Ready:
            return L"An AI voice that runs on this PC, offline";
        case State::Failed:
        default:
            return m_error.empty() ? std::wstring(L"Not installed") : m_error;
    }
}

std::wstring NaturalVoice::Advice() const {
    switch (GetState()) {
        case State::NeedsRuntime:
            return L"The natural voice needs the Microsoft Visual C++ Redistributable, free from Microsoft. "
                   L"Install it, then turn Natural voice off and on.";
        case State::Failed:
            return m_advice.empty() ? std::wstring(L"Turn Natural voice off and on to download it.") : m_advice;
        default:
            return {};
    }
}

void NaturalVoice::Fail(std::wstring error, std::wstring advice) {
    util::Log(L"Natural voice: %s", error.c_str());
    m_error = std::move(error);
    m_advice = std::move(advice);
}

bool NaturalVoice::StatusIsError() const {
    const State state = GetState();
    return state == State::NeedsRuntime || state == State::Failed;
}

std::wstring NaturalVoice::ClipPath(const std::wstring& phrase, const wchar_t* extension) const {
    return ClipFolder() + L"\\" + voice::ClipFileName(CleanPhrase(phrase)) + extension;
}

bool NaturalVoice::HasClipOrFailed(const std::wstring& phrase) const {
    return Exists(ClipPath(phrase, L".wav")) || Exists(ClipPath(phrase, L".fail")) ||
           m_unsaved.count(CleanPhrase(phrase));
}

void NaturalVoice::Prepare(const std::vector<std::wstring>& phrases) {
    if (!m_enabled || !m_installed || !m_error.empty() || m_needsRuntime) return;
    for (const std::wstring& raw : phrases) {
        const std::wstring phrase = CleanPhrase(raw);
        if (phrase.empty() || phrase == L"." || phrase.size() > kMaxPhraseLength || m_pending.count(phrase)) continue;
        if (HasClipOrFailed(phrase)) continue;
        m_pending.insert(phrase);
        m_queue.push_back(phrase);
    }
    StartHelper();
}

namespace {

bool IsElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation = {};
    DWORD size = 0;
    const bool elevated =
        GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) && elevation.TokenIsElevated;
    CloseHandle(token);
    return elevated;
}

}  // namespace

void NaturalVoice::StartHelper() {
    if (m_helper || m_queue.empty()) return;
    // The helper loads onnxruntime.dll from the voice folder, which any program
    // you run can write to. As administrator, that would hand them admin rights.
    if (IsElevated()) {
        for (const std::wstring& phrase : m_queue) m_pending.erase(phrase);
        m_queue.clear();
        Fail(L"Not while running as administrator", L"Start AudioSwitch normally to use the natural voice.");
        PostMessageW(m_hwnd, m_message, 0, 0);
        return;
    }
    // If AudioSwitch ends, even by a crash, Windows ends the helper with it.
    if (!m_helperJob && (m_helperJob = CreateJobObjectW(nullptr, nullptr)) != nullptr) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(m_helperJob, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
            CloseHandle(m_helperJob);
            m_helperJob = nullptr;
        }
    }
    const std::wstring clips = m_folder + L"\\clips";
    CreateDirectoryW(clips.c_str(), nullptr);
    CreateDirectoryW(ClipFolder().c_str(), nullptr);
    const size_t count = std::min(m_queue.size(), kMaxPhrasesPerRun);
    m_rendering.assign(m_queue.begin(), m_queue.begin() + static_cast<ptrdiff_t>(count));
    m_queue.erase(m_queue.begin(), m_queue.begin() + static_cast<ptrdiff_t>(count));
    std::string request;
    for (const std::wstring& phrase : m_rendering) request += Utf8(phrase) + "\n";
    const std::wstring requestPath = clips + util::Printf(L"\\request-%lu-%llu.txt", GetCurrentProcessId(), GetTickCount64());
    const std::wstring exe = util::ExePath();
    std::wstring command =
        L"\"" + exe + L"\" --voice-render \"" + m_folder + L"\" " + m_voice + L" \"" + requestPath + L"\"";
    STARTUPINFOW si = {sizeof(si)};
    si.dwFlags = STARTF_FORCEOFFFEEDBACK;  // no "working in background" cursor
    PROCESS_INFORMATION pi = {};
    if (!WriteWholeFile(requestPath, request) ||
        !CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE,
                        BELOW_NORMAL_PRIORITY_CLASS | CREATE_SUSPENDED, nullptr, m_folder.c_str(), &si, &pi)) {
        util::Log(L"Natural voice: couldn't start the helper (%lu)", GetLastError());
        DeleteFileW(requestPath.c_str());
        for (const std::wstring& phrase : m_rendering) m_pending.erase(phrase);
        m_rendering.clear();
        Fail(L"Couldn't start the voice", L"Turn Natural voice off and on to try again.");
        PostMessageW(m_hwnd, m_message, 0, 0);
        return;
    }
    if (m_helperJob && !AssignProcessToJobObject(m_helperJob, pi.hProcess))
        util::Log(L"Natural voice: couldn't tie the helper to AudioSwitch (%lu)", GetLastError());
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    m_helper = pi.hProcess;
    m_helperStarted = GetTickCount64();
    // Called when it exits, or when it has run too long.
    const bool waiting = RegisterWaitForSingleObject(
        &m_helperWait, m_helper,
        [](void* context, BOOLEAN) {  // on a thread pool thread: only posts
            const auto* self = static_cast<const NaturalVoice*>(context);
            PostMessageW(self->m_hwnd, self->m_message, kHelperDone, 0);
        },
        this, kHelperTimeoutMs, WT_EXECUTEONLYONCE);
    if (!waiting) {
        m_helperWait = nullptr;
        StopHelper();
        Fail(L"Couldn't start the voice", L"Turn Natural voice off and on to try again.");
        PostMessageW(m_hwnd, m_message, 0, 0);
        return;
    }
    util::Log(L"Natural voice: rendering %zu clip(s)", m_rendering.size());
}

void NaturalVoice::OnHelperExit() {
    if (!m_helper) return;
    if (WaitForSingleObject(m_helper, 0) != WAIT_OBJECT_0) {
        // Still running: either this message is from an earlier helper, or
        // this one is stuck.
        if (GetTickCount64() - m_helperStarted < kHelperTimeoutMs - kTickSlackMs) return;
        util::Log(L"Natural voice: the helper is stuck; stopping it");
        TerminateProcess(m_helper, kHelperTimedOut);
        WaitForSingleObject(m_helper, 5000);
    }
    DWORD code = 0;
    GetExitCodeProcess(m_helper, &code);
    if (m_helperWait) UnregisterWaitEx(m_helperWait, INVALID_HANDLE_VALUE);  // before the handle closes
    m_helperWait = nullptr;
    CloseHandle(m_helper);
    m_helper = nullptr;
    const std::vector<std::wstring> rendering = std::move(m_rendering);
    m_rendering.clear();
    for (const std::wstring& phrase : rendering) m_pending.erase(phrase);
    util::Log(L"Natural voice: helper finished (%lu)", code);
    RefreshFilesSize();

    auto damaged = [&](const wchar_t* error, const wchar_t* advice) {
        // Make "turn it on again" download a fresh copy.
        DeleteFileW((m_folder + L"\\" + kMarkerName).c_str());
        m_installed = false;
        Fail(error, advice);
    };
    switch (static_cast<voice::HelperExit>(code)) {
        case voice::HelperExit::Ok:
            m_helperFailures = 0;
            m_rendered = true;
            // A clip it couldn't save (a full disk, a read-only folder) isn't
            // asked for again this session: Windows' voice says it.
            for (const std::wstring& phrase : rendering)
                if (!HasClipOrFailed(phrase)) {
                    util::Log(L"Natural voice: couldn't save the clip for \"%s\"", phrase.c_str());
                    m_unsaved.insert(phrase);
                }
            break;
        case voice::HelperExit::RuntimeMissing:
            damaged(L"Couldn't load the voice",
                    L"Turn Natural voice off and on to download it again. If that doesn't help, install the "
                    L"Microsoft Visual C++ Redistributable.");
            break;
        case voice::HelperExit::RuntimeTooOld:
            Fail(L"Needs a newer Microsoft Visual C++ Redistributable",
                 L"Install the latest Microsoft Visual C++ Redistributable, then turn Natural voice off and on.");
            break;
        case voice::HelperExit::ModelFailed:
        case voice::HelperExit::TextDataFailed:
            damaged(L"Its files are damaged", L"Turn Natural voice off and on to download them again.");
            break;
        case voice::HelperExit::BadArguments:
        default: {
            // It crashed or got stuck. The helper marks the phrase it's on,
            // so that one phrase is given up on and the rest go again.
            bool progress = false;
            std::vector<std::wstring> retry;
            for (const std::wstring& phrase : rendering) {
                const std::wstring busy = ClipPath(phrase, L".busy");
                if (Exists(busy)) {
                    util::Log(L"Natural voice: couldn't render \"%s\"", phrase.c_str());
                    MoveFileExW(busy.c_str(), ClipPath(phrase, L".fail").c_str(), MOVEFILE_REPLACE_EXISTING);
                    progress = true;  // the voice loaded; that one phrase is the trouble
                } else if (Exists(ClipPath(phrase, L".wav"))) {
                    progress = true;
                } else if (!Exists(ClipPath(phrase, L".fail"))) {
                    retry.push_back(phrase);
                }
            }
            if (progress) {
                m_helperFailures = 0;
                m_rendered = true;
            } else if (++m_helperFailures >= 3) {
                Fail(util::Printf(L"Stopped working (error 0x%lX)", code),
                     L"Windows' voice speaks for now. Turn Natural voice off and on to try again.");
                break;
            }
            for (const std::wstring& phrase : retry) m_pending.insert(phrase);
            m_queue.insert(m_queue.begin(), retry.begin(), retry.end());
            break;
        }
    }
    if (!m_error.empty()) {
        m_queue.clear();
        m_pending.clear();
        return;
    }
    StartHelper();
}

void NaturalVoice::StopHelper() {
    if (m_helperWait) UnregisterWaitEx(m_helperWait, INVALID_HANDLE_VALUE);  // waits for a callback in progress
    m_helperWait = nullptr;
    if (m_helper) {
        TerminateProcess(m_helper, 1);
        WaitForSingleObject(m_helper, 2000);
        CloseHandle(m_helper);
        m_helper = nullptr;
    }
    for (const std::wstring& phrase : m_rendering) {
        DeleteFileW(ClipPath(phrase, L".busy").c_str());  // stopped, not failed
        m_pending.erase(phrase);
    }
    m_rendering.clear();
}

NaturalVoice::Event NaturalVoice::OnMessage(WPARAM wp, LPARAM) {
    switch (wp) {
        case kDownloadProgress:
            return m_job ? Event::StateChanged : Event::None;
        case kDownloadDone:
            if (m_stoppingJob && m_stoppingJob->exited) {  // a cancelled download has let go of its files
                m_stoppingJob.reset();
                RefreshFilesSize();
                if (!m_job) return Event::StateChanged;
            }
            if (!m_job || !m_job->finished) return Event::None;
            FinishDownload();
            return Event::StateChanged;
        case kHelperDone:
            OnHelperExit();
            return m_error.empty() ? Event::ClipsReady : Event::StateChanged;
        default:
            return Event::StateChanged;
    }
}

std::wstring NaturalVoice::Sentence(const std::vector<std::wstring>& parts) {
    std::wstring text;
    for (const std::wstring& raw : parts) {
        const std::wstring part = util::Trim(raw);
        if (part.empty()) continue;
        if (part == L".") {
            if (!text.empty() && text.back() != L'.') text += L'.';
            continue;
        }
        if (!text.empty()) text += L' ';
        text += part;
    }
    return text;
}

namespace {

// The parts that are words, not pauses.
size_t CountWords(const std::vector<std::wstring>& parts) {
    size_t words = 0;
    for (const std::wstring& raw : parts) {
        const std::wstring part = util::Trim(raw);
        if (!part.empty() && part != L".") ++words;
    }
    return words;
}

}  // namespace

bool NaturalVoice::ReadClip(const std::wstring& phrase, std::vector<int16_t>& pcm) {
    std::string bytes;
    int rate = 0;
    const std::wstring path = ClipPath(phrase, L".wav");
    if (!voice::ReadWholeFile(path, bytes)) return false;
    if (voice::ReadWavPcm(bytes, pcm, rate) && rate == voice::kSampleRate) return true;
    DeleteFileW(path.c_str());  // damaged: make it again
    return false;
}

bool NaturalVoice::CanSay(const std::vector<std::wstring>& parts) const {
    if (GetState() != State::Ready && GetState() != State::Preparing) return false;
    const std::wstring sentence = Sentence(parts);
    if (sentence.empty()) return false;
    if (CountWords(parts) > 1 && Exists(ClipPath(sentence, L".wav"))) return true;
    for (const std::wstring& raw : parts) {
        const std::wstring part = util::Trim(raw);
        if (!part.empty() && part != L"." && !Exists(ClipPath(part, L".wav"))) return false;
    }
    return true;
}

bool NaturalVoice::Assemble(const std::vector<std::wstring>& parts, std::vector<BYTE>& wav, ULONGLONG& milliseconds) {
    if (GetState() != State::Ready && GetState() != State::Preparing) return false;
    std::vector<int16_t> pcm;
    // Several parts read as one sentence once it has a clip of its own:
    // clips joined end to end restart their intonation at every join.
    std::wstring sentence;
    if (CountWords(parts) > 1) {
        sentence = Sentence(parts);
        if (sentence.size() > kMaxPhraseLength) sentence.clear();
    }
    if (sentence.empty() || !ReadClip(sentence, pcm)) {
        pcm.clear();
        std::vector<std::wstring> missing;
        bool pause = false;  // a sentence pause is due before the next part
        for (const std::wstring& raw : parts) {
            const std::wstring part = util::Trim(raw);
            if (part == L".") {
                pause = true;
                continue;
            }
            if (part.empty()) continue;
            std::vector<int16_t> clip;
            if (!ReadClip(part, clip)) {
                missing.push_back(part);
                continue;
            }
            if (!pcm.empty()) pcm.insert(pcm.end(), static_cast<size_t>(pause ? kSentenceSamples : kGapSamples), 0);
            pause = false;
            pcm.insert(pcm.end(), clip.begin(), clip.end());
        }
        // The parts first, so the next time can at least be joined.
        if (!sentence.empty()) missing.push_back(sentence);
        Prepare(missing);
        if (missing.size() > (sentence.empty() ? 0u : 1u)) return false;
    }
    if (pcm.empty()) return false;
    const std::string file = voice::MakeWav(pcm, voice::kSampleRate);
    wav.assign(file.begin(), file.end());
    milliseconds = pcm.size() * 1000 / voice::kSampleRate;
    return true;
}

void NaturalVoice::Shutdown() {
    if (m_job) {
        m_job->cancel = true;  // the thread cleans up after itself
        m_job.reset();
    }
    StopHelper();
    m_queue.clear();
    m_pending.clear();
}
