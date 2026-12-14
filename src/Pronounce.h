#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Text -> phonemes for the natural voice (KittenTTS 2 nano). A C++ port of
// the English front end the model was trained with: KittenTTS's text
// normalisation, misaki's dictionary lookups (github.com/hexgrad/misaki), then
// CMUdict and a small BART for the words neither dictionary has. misaki tags
// words with spaCy; here a few rules stand in, which is close for the short,
// noun-heavy text a device name is.
namespace voice {

std::u32string ToU32(std::string_view utf8);
std::string ToUtf8(std::u32string_view text);
std::u32string WideToU32(std::wstring_view text);

// English number words exactly as the num2words package writes them.
std::u32string CardinalWords(long long n);
std::u32string OrdinalWords(long long n);
std::u32string YearWords(long long n);

// KittenTTS's tts_norm, for the cases that come up in device names:
// numbers, versions, units, ordinals, ranges and symbols.
std::u32string NormalizeText(std::u32string_view text);

// misaki's split of a word into parts it looks up ("SplitCam" -> Split, Cam).
std::vector<std::u32string> Subtokenize(std::u32string_view word);

// misaki's stress adjustment (ˈ primary, ˌ secondary).
std::u32string ApplyStress(std::u32string_view ps, std::optional<double> stress);

class TinyBart;

class Pronouncer {
public:
    Pronouncer();
    ~Pronouncer();
    Pronouncer(const Pronouncer&) = delete;
    Pronouncer& operator=(const Pronouncer&) = delete;

    // us_gold.json, us_silver.json, cmu_misaki_us.json, g2p_bart.safetensors
    // and vocab.json from `dir`.
    bool Load(const std::wstring& dir, std::wstring* error);
    // For tests: dictionaries from JSON text, and no BART.
    bool LoadFromText(std::string_view gold, std::string_view silver, std::string_view cmu, std::string_view vocab);

    // What the model is asked to say: phonemes, only symbols it knows.
    std::u32string Phonemes(std::u32string_view text) const;
    // The model's ids for those phonemes (without its start and end tokens).
    std::vector<int64_t> Tokens(std::u32string_view phonemes) const;

    // A dictionary value: one pronunciation, or one per part of speech.
    struct Entry {
        std::u32string text;
        std::vector<std::pair<std::string, std::optional<std::u32string>>> tags;
        bool tagged = false;
    };
    using Lexicon = std::unordered_map<std::u32string, Entry>;

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

}  // namespace voice
