#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The natural voice's speech engine: KittenTTS 2 nano (English, voice "Martha")
// run through ONNX Runtime. It lives in a helper process (the same exe started
// with --voice-render) that turns phrases into short WAV clips and exits, so
// the app itself never loads the 15 MB runtime or the model.
namespace voice {

inline constexpr int kSampleRate = 24000;
inline constexpr wchar_t kVoiceName[] = L"martha";

// Reads a whole file. False if it can't.
bool ReadWholeFile(const std::wstring& path, std::string& out);

// Where a phrase's clip lives inside the clips folder, by a hash of its text.
std::wstring ClipFileName(std::wstring_view text);

// 16-bit mono PCM in a WAV file.
std::string MakeWav(const std::vector<int16_t>& pcm, int sampleRate);
// The samples of a WAV file MakeWav wrote (16-bit mono). False otherwise.
bool ReadWavPcm(std::string_view bytes, std::vector<int16_t>& pcm, int& sampleRate);

// A float32 array saved by numpy (.npy).
bool ParseNpy(std::string_view bytes, std::vector<float>& data, std::vector<size_t>& shape);

// KittenTTS's finishing touches on one chunk of model output: clip, cut the
// end token's frames, 5 ms fades.
std::vector<float> TrimChunk(std::vector<float> wave, const std::vector<int64_t>& durations, bool keepStart);
// Scales to a 0.89 peak and converts to 16-bit.
std::vector<int16_t> ToPcm(const std::vector<float>& audio);

// Exit codes of the helper process.
enum class HelperExit : int {
    Ok = 0,
    BadArguments = 2,
    RuntimeMissing = 3,    // onnxruntime.dll didn't load: its files or the VC++ runtime are missing
    RuntimeTooOld = 4,     // the VC++ runtime is older than onnxruntime.dll needs
    ModelFailed = 5,       // the model or voice didn't load
    TextDataFailed = 6,    // a pronunciation file didn't load
};

// Runs the helper modes; `args` are the arguments after the exe path.
//   --voice-render <voice folder> <request file>   one phrase per line (UTF-8)
//   --voice-phonemes <voice folder> <in> <out>       phonemes per line, for tests
// Returns the process exit code, or -1 if `args` isn't a helper command.
int RunHelper(const std::vector<std::wstring>& args);

}  // namespace voice
