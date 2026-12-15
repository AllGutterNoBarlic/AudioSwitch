#include "KittenVoice.h"

#include "Common.h"
#include "Pronounce.h"

#pragma warning(push, 0)
#include <onnxruntime_c_api.h>
#pragma warning(pop)

#include <algorithm>
#include <cmath>
#include <cstring>

namespace voice {

namespace {

constexpr int64_t kEndToken = 10;
constexpr size_t kMaxPhonemes = 350;  // longer text is spoken in pieces
constexpr double kChunkGap = 0.15;    // seconds between pieces
constexpr float kPeak = 0.89f;
constexpr float kLoudness = 0.0891f;  // -21 dBFS: Windows' voice is about -20, the chimes -23
constexpr float kMaxGain = 8.0f;      // quieter than this is near silence, not speech

constexpr VoiceInfo kVoices[] = {
    {L"danny", L"Danny"}, {L"edith", L"Edith"}, {L"eleanor", L"Eleanor"}, {L"grace", L"Grace"},
    {L"iris", L"Iris"},   {L"martha", L"Martha"}, {L"max", L"Max"},     {L"otis", L"Otis"},
    {L"serena", L"Serena"}, {L"vincent", L"Vincent"},
};

std::string Utf8(std::wstring_view text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring Wide(std::string_view text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

bool WriteFileAtomically(const std::wstring& path, std::string_view bytes) {
    const std::wstring temp = path + L".tmp";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                    written == bytes.size();
    CloseHandle(file);
    if (!ok || !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}

std::vector<std::string> Lines(std::string_view text) {
    std::vector<std::string> lines;
    size_t start = 0;
    if (text.size() >= 3 && text.substr(0, 3) == "\xEF\xBB\xBF") start = 3;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string line(text.substr(start, end - start));
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty()) lines.push_back(std::move(line));
        start = end + 1;
    }
    return lines;
}

// ONNX Runtime through its C API, loaded from the voice folder at run time.
class Synthesizer {
public:
    ~Synthesizer() {
        if (m_api) {
            if (m_session) m_api->ReleaseSession(m_session);
            if (m_memory) m_api->ReleaseMemoryInfo(m_memory);
            if (m_env) m_api->ReleaseEnv(m_env);
        }
        // onnxruntime.dll stays loaded: the process exits right after.
    }

    HelperExit Load(const std::wstring& dir, const std::wstring& voice) {
        std::wstring error;
        if (!m_pronouncer.Load(dir, &error)) return HelperExit::TextDataFailed;

        HMODULE runtime = LoadLibraryExW((dir + L"\\onnxruntime.dll").c_str(), nullptr,
                                         LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!runtime) return GetLastError() == ERROR_PROC_NOT_FOUND ? HelperExit::RuntimeTooOld : HelperExit::RuntimeMissing;
        using GetApiBase = const OrtApiBase*(ORT_API_CALL*)();
        const auto getApiBase = reinterpret_cast<GetApiBase>(GetProcAddress(runtime, "OrtGetApiBase"));
        const OrtApiBase* base = getApiBase ? getApiBase() : nullptr;
        m_api = base ? base->GetApi(ORT_API_VERSION) : nullptr;
        if (!m_api) return HelperExit::RuntimeMissing;

        if (!Check(m_api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "AudioSwitch", &m_env))) return HelperExit::ModelFailed;
        OrtSessionOptions* options = nullptr;
        if (!Check(m_api->CreateSessionOptions(&options))) return HelperExit::ModelFailed;
        // A background job: a couple of threads that sleep instead of spinning.
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        const int threads = static_cast<int>(std::clamp<DWORD>(info.dwNumberOfProcessors / 2, 1, 4));
        bool ok = Check(m_api->SetIntraOpNumThreads(options, threads)) &&
                  Check(m_api->SetInterOpNumThreads(options, 1)) &&
                  Check(m_api->AddSessionConfigEntry(options, "session.intra_op.allow_spinning", "0")) &&
                  Check(m_api->AddSessionConfigEntry(options, "session.inter_op.allow_spinning", "0")) &&
                  Check(m_api->SetSessionGraphOptimizationLevel(options, ORT_ENABLE_ALL));
        if (ok) ok = Check(m_api->CreateSession(m_env, (dir + L"\\kitten_tts_2_nano_en.onnx").c_str(), options, &m_session));
        m_api->ReleaseSessionOptions(options);
        if (!ok) return HelperExit::ModelFailed;
        if (!Check(m_api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &m_memory))) return HelperExit::ModelFailed;

        std::string bytes;
        std::string_view npy;
        std::vector<size_t> shape;
        if (!ReadWholeFile(dir + L"\\voices_en.npz", bytes) || !ReadStoredZipMember(bytes, Utf8(voice) + ".npy", npy) ||
            !ParseNpy(npy, m_styles, shape) || shape.size() != 2 || shape[1] != 256 || shape[0] == 0 ||
            m_styles.size() / 256 != shape[0])
            return HelperExit::ModelFailed;
        m_styleRows = shape[0];
        return HelperExit::Ok;
    }

    const Pronouncer& pronouncer() const { return m_pronouncer; }

    // Text to audio at kSampleRate. Empty if there was nothing to say or it failed.
    std::vector<float> Speak(std::wstring_view text) {
        const std::u32string phonemes = m_pronouncer.Phonemes(WideToU32(text));
        std::vector<float> audio;
        bool first = true;
        for (const std::u32string& chunk : Chunks(phonemes)) {
            std::vector<float> wave = RunChunk(chunk, first);
            if (wave.empty()) continue;
            if (!audio.empty()) audio.insert(audio.end(), static_cast<size_t>(kChunkGap * kSampleRate), 0.0f);
            audio.insert(audio.end(), wave.begin(), wave.end());
            first = false;
        }
        return audio;
    }

private:
    bool Check(OrtStatus* status) {
        if (!status) return true;
        m_api->ReleaseStatus(status);
        return false;
    }

    static std::vector<std::u32string> Chunks(std::u32string phonemes) {
        std::vector<std::u32string> chunks;
        while (phonemes.size() > kMaxPhonemes) {
            size_t cut = phonemes.rfind(U' ', kMaxPhonemes - 1);
            if (cut == std::u32string::npos || cut == 0) cut = kMaxPhonemes;
            chunks.push_back(phonemes.substr(0, cut));
            phonemes.erase(0, cut);
            while (!phonemes.empty() && phonemes.front() == U' ') phonemes.erase(0, 1);
        }
        if (!phonemes.empty()) chunks.push_back(phonemes);
        return chunks;
    }

    std::vector<float> RunChunk(const std::u32string& phonemes, bool keepStart) {
        std::vector<int64_t> tokens{0};
        const std::vector<int64_t> ids = m_pronouncer.Tokens(phonemes);
        tokens.insert(tokens.end(), ids.begin(), ids.end());
        tokens.push_back(kEndToken);
        tokens.push_back(0);
        const size_t row = std::min(tokens.size() - 1, m_styleRows - 1);
        std::vector<float> style(m_styles.begin() + static_cast<ptrdiff_t>(row * 256),
                                 m_styles.begin() + static_cast<ptrdiff_t>((row + 1) * 256));
        float speed = 1.0f;

        const int64_t tokenShape[] = {1, static_cast<int64_t>(tokens.size())};
        const int64_t styleShape[] = {1, 256};
        const int64_t speedShape[] = {1};
        OrtValue* inputs[3] = {};
        OrtValue* outputs[2] = {};
        std::vector<float> wave;
        std::vector<int64_t> durations;
        bool ok =
            Check(m_api->CreateTensorWithDataAsOrtValue(m_memory, tokens.data(), tokens.size() * sizeof(int64_t),
                                                        tokenShape, 2, ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &inputs[0])) &&
            Check(m_api->CreateTensorWithDataAsOrtValue(m_memory, style.data(), style.size() * sizeof(float), styleShape,
                                                        2, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &inputs[1])) &&
            Check(m_api->CreateTensorWithDataAsOrtValue(m_memory, &speed, sizeof(float), speedShape, 1,
                                                        ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &inputs[2]));
        const char* inputNames[] = {"input_ids", "style", "speed"};
        const char* outputNames[] = {"waveform", "durations"};
        if (ok) ok = Check(m_api->Run(m_session, nullptr, inputNames, inputs, 3, outputNames, 2, outputs));
        if (ok) ok = Read(outputs[0], ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, wave) &&
                     Read(outputs[1], ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, durations);
        for (OrtValue* v : inputs)
            if (v) m_api->ReleaseValue(v);
        for (OrtValue* v : outputs)
            if (v) m_api->ReleaseValue(v);
        if (!ok || wave.empty()) return {};
        return TrimChunk(std::move(wave), durations, keepStart);
    }

    template <typename T>
    bool Read(OrtValue* value, ONNXTensorElementDataType type, std::vector<T>& out) {
        OrtTensorTypeAndShapeInfo* info = nullptr;
        if (!value || !Check(m_api->GetTensorTypeAndShape(value, &info))) return false;
        ONNXTensorElementDataType actual = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        size_t count = 0;
        const bool ok = Check(m_api->GetTensorElementType(info, &actual)) &&
                        Check(m_api->GetTensorShapeElementCount(info, &count)) && actual == type;
        m_api->ReleaseTensorTypeAndShapeInfo(info);
        void* data = nullptr;
        if (!ok || !Check(m_api->GetTensorMutableData(value, &data)) || (!data && count)) return false;
        out.assign(static_cast<const T*>(data), static_cast<const T*>(data) + count);
        return true;
    }

    Pronouncer m_pronouncer;
    const OrtApi* m_api = nullptr;
    OrtEnv* m_env = nullptr;
    OrtSession* m_session = nullptr;
    OrtMemoryInfo* m_memory = nullptr;
    std::vector<float> m_styles;
    size_t m_styleRows = 0;
};

int RenderClips(const std::wstring& dir, const std::wstring& voice, const std::wstring& requestPath) {
    std::string request;
    const bool haveRequest = ReadWholeFile(requestPath, request);
    DeleteFileW(requestPath.c_str());
    if (!haveRequest || VoiceOrDefault(voice) != voice) return static_cast<int>(HelperExit::BadArguments);

    Synthesizer synth;
    if (const HelperExit loaded = synth.Load(dir, voice); loaded != HelperExit::Ok) return static_cast<int>(loaded);

    const std::wstring clips = dir + L"\\clips\\" + voice;
    CreateDirectoryW((dir + L"\\clips").c_str(), nullptr);
    CreateDirectoryW(clips.c_str(), nullptr);
    for (const std::string& line : Lines(request)) {
        const std::wstring text = Wide(line);
        const std::wstring base = clips + L"\\" + ClipFileName(text);
        if (GetFileAttributesW((base + L".wav").c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        // If this phrase crashes the helper, the app finds this and skips it.
        WriteFileAtomically(base + L".busy", "");
        const std::vector<float> audio = synth.Speak(text);
        if (audio.empty() || !WriteFileAtomically(base + L".wav", MakeWav(ToPcm(audio), kSampleRate)))
            WriteFileAtomically(base + L".fail", "");  // so it isn't tried again
        DeleteFileW((base + L".busy").c_str());
    }
    return static_cast<int>(HelperExit::Ok);
}

int WritePhonemes(const std::wstring& dir, const std::wstring& inPath, const std::wstring& outPath) {
    Pronouncer pronouncer;
    if (!pronouncer.Load(dir, nullptr)) return static_cast<int>(HelperExit::TextDataFailed);
    std::string in;
    if (!ReadWholeFile(inPath, in)) return static_cast<int>(HelperExit::BadArguments);
    std::string out;
    for (const std::string& line : Lines(in)) out += ToUtf8(pronouncer.Phonemes(ToU32(line))) + "\n";
    return WriteFileAtomically(outPath, out) ? 0 : static_cast<int>(HelperExit::BadArguments);
}

}  // namespace

std::span<const VoiceInfo> Voices() {
    return kVoices;
}

std::wstring VoiceOrDefault(std::wstring_view id) {
    for (const VoiceInfo& v : kVoices)
        if (id == v.id) return v.id;
    return kDefaultVoice;
}

const wchar_t* VoiceLabel(std::wstring_view id) {
    for (const VoiceInfo& v : kVoices)
        if (id == v.id) return v.label;
    return L"Martha";
}

std::wstring ClipFileName(std::wstring_view text) {
    // FNV-1a 64 over a version tag and the UTF-8 text.
    uint64_t hash = 0xcbf29ce484222325ULL;
    for (unsigned char c : "v1|" + Utf8(text)) {
        hash ^= c;
        hash *= 0x100000001b3ULL;
    }
    wchar_t name[17];
    swprintf_s(name, L"%016llx", static_cast<unsigned long long>(hash));
    return name;
}

std::string MakeWav(const std::vector<int16_t>& pcm, int sampleRate) {
    const uint32_t dataBytes = static_cast<uint32_t>(pcm.size() * sizeof(int16_t));
    std::string wav;
    wav.reserve(44 + dataBytes);
    auto put32 = [&](uint32_t v) { wav.append(reinterpret_cast<const char*>(&v), 4); };
    auto put16 = [&](uint16_t v) { wav.append(reinterpret_cast<const char*>(&v), 2); };
    wav += "RIFF";
    put32(36 + dataBytes);
    wav += "WAVEfmt ";
    put32(16);
    put16(1);  // PCM
    put16(1);  // mono
    put32(static_cast<uint32_t>(sampleRate));
    put32(static_cast<uint32_t>(sampleRate) * 2);
    put16(2);
    put16(16);
    wav += "data";
    put32(dataBytes);
    wav.append(reinterpret_cast<const char*>(pcm.data()), dataBytes);
    return wav;
}

bool ReadWavPcm(std::string_view bytes, std::vector<int16_t>& pcm, int& sampleRate) {
    if (bytes.size() < 12 || bytes.substr(0, 4) != "RIFF" || bytes.substr(8, 4) != "WAVE") return false;
    bool haveFormat = false;
    for (size_t pos = 12; pos + 8 <= bytes.size();) {
        uint32_t size = 0;
        std::memcpy(&size, bytes.data() + pos + 4, 4);
        const std::string_view id = bytes.substr(pos, 4);
        const size_t body = pos + 8;
        if (size > bytes.size() - body) return false;
        if (id == "fmt " && size >= 16) {
            uint16_t format = 0, channels = 0, bits = 0;
            uint32_t rate = 0;
            std::memcpy(&format, bytes.data() + body, 2);
            std::memcpy(&channels, bytes.data() + body + 2, 2);
            std::memcpy(&rate, bytes.data() + body + 4, 4);
            std::memcpy(&bits, bytes.data() + body + 14, 2);
            if (format != 1 || channels != 1 || bits != 16) return false;
            sampleRate = static_cast<int>(rate);
            haveFormat = true;
        } else if (id == "data" && haveFormat) {
            pcm.resize(size / 2);
            std::memcpy(pcm.data(), bytes.data() + body, pcm.size() * 2);
            return true;
        }
        pos = body + size + (size & 1);
    }
    return false;
}

bool ParseNpy(std::string_view bytes, std::vector<float>& data, std::vector<size_t>& shape) {
    if (bytes.size() < 10 || bytes.substr(0, 6) != "\x93NUMPY") return false;
    const unsigned char major = static_cast<unsigned char>(bytes[6]);
    size_t headerLength = 0, headerStart = 0;
    if (major == 1) {
        headerLength = static_cast<unsigned char>(bytes[8]) | (static_cast<size_t>(static_cast<unsigned char>(bytes[9])) << 8);
        headerStart = 10;
    } else if (major == 2 || major == 3) {
        if (bytes.size() < 12) return false;
        uint32_t length = 0;
        std::memcpy(&length, bytes.data() + 8, 4);
        headerLength = length;
        headerStart = 12;
    } else {
        return false;
    }
    if (headerStart + headerLength > bytes.size()) return false;
    const std::string_view header = bytes.substr(headerStart, headerLength);
    if (header.find("'descr': '<f4'") == std::string_view::npos ||
        header.find("'fortran_order': False") == std::string_view::npos)
        return false;
    const size_t open = header.find("'shape': (");
    if (open == std::string_view::npos) return false;
    shape.clear();
    size_t count = 1;
    constexpr size_t kMax = SIZE_MAX / sizeof(float);
    for (size_t p = open + 10; p < header.size() && header[p] != ')';) {
        if (header[p] >= '0' && header[p] <= '9') {
            size_t value = 0;
            while (p < header.size() && header[p] >= '0' && header[p] <= '9') {
                const size_t digit = static_cast<size_t>(header[p++] - '0');
                if (value > (kMax - digit) / 10) return false;
                value = value * 10 + digit;
            }
            if (value != 0 && count > kMax / value) return false;
            shape.push_back(value);
            count *= value;
        } else {
            ++p;
        }
    }
    const size_t dataStart = headerStart + headerLength;
    if (shape.empty() || count > (bytes.size() - dataStart) / sizeof(float)) return false;
    data.resize(count);
    std::memcpy(data.data(), bytes.data() + dataStart, count * sizeof(float));
    return true;
}

bool ReadStoredZipMember(std::string_view zip, std::string_view name, std::string_view& member) {
    auto u16 = [&](size_t at) {
        return static_cast<uint32_t>(static_cast<unsigned char>(zip[at]) | (static_cast<unsigned char>(zip[at + 1]) << 8));
    };
    auto u32 = [&](size_t at) { return u16(at) | (u16(at + 2) << 16); };
    if (zip.size() < 22) return false;
    // The end-of-archive record: the last 22 bytes, unless a comment follows it.
    size_t end = std::string_view::npos;
    const size_t lowest = zip.size() - 22 > 0xFFFF ? zip.size() - 22 - 0xFFFF : 0;
    for (size_t p = zip.size() - 22;; --p) {
        if (u32(p) == 0x06054b50) {
            end = p;
            break;
        }
        if (p == lowest) break;
    }
    if (end == std::string_view::npos) return false;
    const uint32_t entries = u16(end + 10);
    size_t p = u32(end + 16);
    for (uint32_t i = 0; i < entries; ++i) {
        if (p > zip.size() || zip.size() - p < 46 || u32(p) != 0x02014b50) return false;
        const uint32_t method = u16(p + 10), packed = u32(p + 20), size = u32(p + 24);
        const size_t nameLength = u16(p + 28), extra = u16(p + 30), comment = u16(p + 32), local = u32(p + 42);
        if (zip.size() - p - 46 < nameLength) return false;
        if (zip.substr(p + 46, nameLength) == name) {
            if (method != 0 || packed != size) return false;  // stored only
            if (local > zip.size() || zip.size() - local < 30 || u32(local) != 0x04034b50) return false;
            const size_t start = local + 30 + u16(local + 26) + u16(local + 28);
            if (start > zip.size() || zip.size() - start < size) return false;
            member = zip.substr(start, size);
            return true;
        }
        p += 46 + nameLength + extra + comment;
    }
    return false;
}

std::vector<float> TrimChunk(std::vector<float> w, const std::vector<int64_t>& durations, bool keepStart) {
    for (float& s : w) s = std::isfinite(s) ? std::clamp(s, -1.0f, 1.0f) : 0.0f;
    if (!durations.empty()) {
        int64_t total = 0;
        for (int64_t d : durations) total += std::clamp<int64_t>(d, 0, 1 << 20);  // a damaged model can't overflow it
        const size_t spf = static_cast<size_t>(
            std::max(1.0, std::nearbyint(static_cast<double>(w.size()) / static_cast<double>(std::max<int64_t>(total, 1)))));  // Python round(): half to even
        // Clamped first: durations from a damaged model could overflow.
        auto frames = [&](int64_t d) { return static_cast<size_t>(std::clamp<int64_t>(d - 1, 0, static_cast<int64_t>(w.size()))); };
        const size_t lead = keepStart ? 0 : std::min(frames(durations.front()) * spf, w.size());
        const size_t trail = std::min(frames(durations.back()) * spf, w.size());
        if (lead + trail + spf < w.size()) {
            w.erase(w.end() - static_cast<ptrdiff_t>(trail), w.end());
            w.erase(w.begin(), w.begin() + static_cast<ptrdiff_t>(lead));
        }
    }
    const size_t f = std::min<size_t>(120, w.size() / 8);
    if (f) {
        for (size_t i = 0; i < f; ++i) {
            const float ramp = f == 1 ? 0.0f : static_cast<float>(i) / static_cast<float>(f - 1);  // np.linspace(0, 1, f)
            w[i] *= ramp;
            w[w.size() - f + i] *= 1.0f - ramp;
        }
    }
    return w;
}

float Loudness(const std::vector<float>& audio) {
    constexpr size_t kBlock = kSampleRate / 50;
    std::vector<double> energy;
    for (size_t i = 0; i + kBlock <= audio.size(); i += kBlock) {
        double sum = 0;
        for (size_t j = i; j < i + kBlock; ++j) sum += static_cast<double>(audio[j]) * audio[j];
        energy.push_back(sum / kBlock);
    }
    if (energy.empty()) {  // shorter than a block
        double sum = 0;
        for (float s : audio) sum += static_cast<double>(s) * s;
        return audio.empty() ? 0.0f : static_cast<float>(std::sqrt(sum / static_cast<double>(audio.size())));
    }
    // Blocks within 30 dB of the loudest are speech; the rest are pauses.
    const double gate = *std::max_element(energy.begin(), energy.end()) * 1e-3;
    double sum = 0;
    size_t count = 0;
    for (double e : energy) {
        if (e < gate) continue;
        sum += e;
        ++count;
    }
    return count ? static_cast<float>(std::sqrt(sum / static_cast<double>(count))) : 0.0f;
}

std::vector<int16_t> ToPcm(const std::vector<float>& audio) {
    float peak = 0;
    for (float s : audio) peak = std::max(peak, std::fabs(s));
    const float loudness = Loudness(audio);
    const float gain = peak > 1e-4f && loudness > 1e-5f ? std::min({kLoudness / loudness, kPeak / peak, kMaxGain}) : 1.0f;
    std::vector<int16_t> pcm(audio.size());
    for (size_t i = 0; i < audio.size(); ++i)
        pcm[i] = static_cast<int16_t>(std::lround(std::clamp(audio[i] * gain, -1.0f, 1.0f) * 32767.0f));
    return pcm;
}

int RunHelper(const std::vector<std::wstring>& args) {
    if (args.empty() || (args[0] != L"--voice-render" && args[0] != L"--voice-phonemes")) return -1;
    // Nobody is watching this process: a damaged DLL or a crash must end it,
    // not show a message box that keeps it waiting.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    // It runs in the voice folder: never look for DLLs in the current folder.
    SetDllDirectoryW(L"");
    if (args[0] == L"--voice-render") {
        if (args.size() != 4) return static_cast<int>(HelperExit::BadArguments);
        return RenderClips(args[1], args[2], args[3]);
    }
    if (args[0] == L"--voice-phonemes") {
        if (args.size() != 4) return static_cast<int>(HelperExit::BadArguments);
        return WritePhonemes(args[1], args[2], args[3]);
    }
    return -1;
}

}  // namespace voice
