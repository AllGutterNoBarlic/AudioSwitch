#pragma once

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace voice {

// KittenTTS's spelling-to-sound model for words no dictionary has: a BART with
// one encoder and one decoder layer (d_model 128, one head), about 750,000
// weights. It runs on the CPU here; one word takes well under a millisecond.
class TinyBart {
public:
    // A safetensors file with the model's float32 weights.
    bool Load(const std::wstring& path);
    bool LoadFromBytes(std::string bytes);

    // Phonemes for a word made of ASCII letters and ' - . (greedy decoding).
    std::u32string Run(std::u32string_view word) const;

private:
    struct Linear {
        const float* w = nullptr;  // [out][in]
        const float* b = nullptr;  // [out]
        int in = 0, out = 0;
    };
    struct Norm {
        const float* w = nullptr;
        const float* b = nullptr;
    };
    struct Attention {
        Linear q, k, v, o;
    };

    const float* Tensor(const std::string& name, size_t count) const;
    bool Bind();
    std::u32string RunChunk(std::u32string_view letters) const;

    std::string m_bytes;  // the whole file: header, then data
    size_t m_dataStart = 0;
    std::unordered_map<std::string, std::pair<size_t, size_t>> m_tensors;  // name -> [begin, end) in the data

    const float* m_shared = nullptr;     // [63][128], also the output layer
    const float* m_logitsBias = nullptr;  // [63]
    const float* m_encPositions = nullptr;
    const float* m_decPositions = nullptr;
    Norm m_encEmbedNorm, m_decEmbedNorm;
    Attention m_encSelf, m_decSelf, m_decCross;
    Norm m_encSelfNorm, m_encFinalNorm, m_decSelfNorm, m_decCrossNorm, m_decFinalNorm;
    Linear m_encFc1, m_encFc2, m_decFc1, m_decFc2;
};

}  // namespace voice
