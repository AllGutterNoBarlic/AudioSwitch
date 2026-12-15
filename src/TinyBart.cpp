// Runs KittenTTS's spelling-to-sound model (https://github.com/KittenML/KittenTTS,
// Apache-2.0). Translated from Python to C++; see THIRD_PARTY_NOTICES.txt.
#include "TinyBart.h"

#include "KittenVoice.h"
#include "MiniJson.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace voice {

namespace {

constexpr int kModel = 128;
constexpr int kFfn = 1024;
constexpr int kVocab = 63;
constexpr int kPositions = 66;     // 64 positions, offset by 2 as BART's learned positions are
constexpr int kPositionOffset = 2;
constexpr int kMaxLength = 64;     // generate(max_length=64)
constexpr int kStart = 1, kEnd = 2;

// The model's alphabets (its config.json): an id is the index of its character.
constexpr std::u32string_view kGraphemes = U"____AIOWYbdfhijklmnpstuvwz'-.BCDEFGHJKLMNPQRSTUVXZacegoqrxy";
constexpr std::u32string_view kPhonemes =
    U"____AIOWYbdfhijklmnpstuvwzæðŋɑɔəɛɜɡɪɹɾʃ"
    U"ʊʌʒʔʤʧˈˌθᵊᵻ";

using Vec = std::vector<float>;

void Apply(const float* w, const float* b, int in, int out, const float* x, float* y) {
    for (int o = 0; o < out; ++o) {
        const float* row = w + static_cast<size_t>(o) * in;
        double sum = b ? b[o] : 0.0;
        for (int i = 0; i < in; ++i) sum += static_cast<double>(row[i]) * x[i];
        y[o] = static_cast<float>(sum);
    }
}

void LayerNorm(float* x, const float* w, const float* b) {
    double mean = 0;
    for (int i = 0; i < kModel; ++i) mean += x[i];
    mean /= kModel;
    double var = 0;
    for (int i = 0; i < kModel; ++i) var += (x[i] - mean) * (x[i] - mean);
    var /= kModel;
    const double inv = 1.0 / std::sqrt(var + 1e-5);
    for (int i = 0; i < kModel; ++i) x[i] = static_cast<float>((x[i] - mean) * inv * w[i] + b[i]);
}

float Gelu(float x) { return static_cast<float>(0.5 * x * (1.0 + std::erf(x / std::sqrt(2.0)))); }

}  // namespace

bool TinyBart::Load(const std::wstring& path) {
    std::string bytes;
    return ReadWholeFile(path, bytes) && LoadFromBytes(std::move(bytes));
}

bool TinyBart::LoadFromBytes(std::string bytes) {
    m_bytes = std::move(bytes);
    m_tensors.clear();
    if (m_bytes.size() < 8) return false;
    uint64_t headerSize = 0;
    std::memcpy(&headerSize, m_bytes.data(), 8);
    if (headerSize > m_bytes.size() - 8) return false;
    json::Value header;
    if (!json::Parse(std::string_view(m_bytes).substr(8, static_cast<size_t>(headerSize)), header) || !header.IsObject())
        return false;
    m_dataStart = 8 + static_cast<size_t>(headerSize);
    for (const auto& [name, info] : header.object) {
        if (name == "__metadata__") continue;
        const json::Value* dtype = info.Find("dtype");
        const json::Value* offsets = info.Find("data_offsets");
        if (!dtype || dtype->string != "F32" || !offsets || offsets->array.size() != 2) continue;
        // Checked before the cast: a negative or huge double isn't a size_t.
        const json::Value& first = offsets->array[0];
        const json::Value& last = offsets->array[1];
        if (!first.IsNumber() || !last.IsNumber() || !(first.number >= 0 && last.number <= 1e15)) return false;
        const size_t begin = static_cast<size_t>(first.number);
        const size_t end = static_cast<size_t>(last.number);
        if (begin > end || end > m_bytes.size() - m_dataStart || begin % 4) return false;
        m_tensors[name] = {begin, end};
    }
    return Bind();
}

const float* TinyBart::Tensor(const std::string& name, size_t count) const {
    const auto it = m_tensors.find(name);
    if (it == m_tensors.end() || it->second.second - it->second.first != count * sizeof(float)) return nullptr;
    // Read in place: Bind() checks that every tensor starts on a 4-byte boundary.
    return reinterpret_cast<const float*>(m_bytes.data() + m_dataStart + it->second.first);
}

bool TinyBart::Bind() {
    if (m_dataStart % 4) {
        // Unaligned floats: move the data so it starts on a 4-byte boundary.
        const size_t pad = 4 - m_dataStart % 4;
        m_bytes.insert(m_dataStart, pad, '\0');
        m_dataStart += pad;
    }
    bool ok = true;
    auto get = [&](const std::string& name, size_t count) {
        const float* p = Tensor(name, count);
        if (!p) ok = false;
        return p;
    };
    auto linear = [&](const std::string& name, int in, int out) {
        Linear l;
        l.w = get(name + ".weight", static_cast<size_t>(in) * out);
        l.b = get(name + ".bias", static_cast<size_t>(out));
        l.in = in;
        l.out = out;
        return l;
    };
    auto norm = [&](const std::string& name) { return Norm{get(name + ".weight", kModel), get(name + ".bias", kModel)}; };
    auto attention = [&](const std::string& name) {
        return Attention{linear(name + ".q_proj", kModel, kModel), linear(name + ".k_proj", kModel, kModel),
                         linear(name + ".v_proj", kModel, kModel), linear(name + ".out_proj", kModel, kModel)};
    };
    m_shared = get("model.shared.weight", static_cast<size_t>(kVocab) * kModel);
    m_logitsBias = get("final_logits_bias", kVocab);
    m_encPositions = get("model.encoder.embed_positions.weight", static_cast<size_t>(kPositions) * kModel);
    m_decPositions = get("model.decoder.embed_positions.weight", static_cast<size_t>(kPositions) * kModel);
    m_encEmbedNorm = norm("model.encoder.layernorm_embedding");
    m_decEmbedNorm = norm("model.decoder.layernorm_embedding");
    const std::string enc = "model.encoder.layers.0.", dec = "model.decoder.layers.0.";
    m_encSelf = attention(enc + "self_attn");
    m_encSelfNorm = norm(enc + "self_attn_layer_norm");
    m_encFc1 = linear(enc + "fc1", kModel, kFfn);
    m_encFc2 = linear(enc + "fc2", kFfn, kModel);
    m_encFinalNorm = norm(enc + "final_layer_norm");
    m_decSelf = attention(dec + "self_attn");
    m_decSelfNorm = norm(dec + "self_attn_layer_norm");
    m_decCross = attention(dec + "encoder_attn");
    m_decCrossNorm = norm(dec + "encoder_attn_layer_norm");
    m_decFc1 = linear(dec + "fc1", kModel, kFfn);
    m_decFc2 = linear(dec + "fc2", kFfn, kModel);
    m_decFinalNorm = norm(dec + "final_layer_norm");
    return ok;
}

std::u32string TinyBart::Run(std::u32string_view word) const {
    std::u32string out;
    constexpr size_t kStep = kMaxLength - 2;  // room for <s> and </s>
    for (size_t i = 0; i < word.size(); i += kStep) out += RunChunk(word.substr(i, kStep));
    return out;
}

std::u32string TinyBart::RunChunk(std::u32string_view letters) const {
    if (!m_shared) return {};
    std::vector<int> ids{kStart};
    for (char32_t c : letters) {
        const size_t id = kGraphemes.find(c, 4);
        if (id == std::u32string_view::npos) return {};
        ids.push_back(static_cast<int>(id));
    }
    ids.push_back(kEnd);
    const int n = static_cast<int>(ids.size());
    const float scale = 1.0f / std::sqrt(static_cast<float>(kModel));

    auto linear = [](const Linear& l, const float* x, float* y) { Apply(l.w, l.b, l.in, l.out, x, y); };
    // Feed-forward block with its residual and norm, in place.
    auto feedForward = [&](float* h, const Linear& fc1, const Linear& fc2, const Norm& norm) {
        Vec mid(kFfn), y(kModel);
        linear(fc1, h, mid.data());
        for (float& v : mid) v = Gelu(v);
        linear(fc2, mid.data(), y.data());
        for (int i = 0; i < kModel; ++i) h[i] += y[i];
        LayerNorm(h, norm.w, norm.b);
    };
    // One query against keys and values; adds the projected result to h.
    auto attend = [&](const Attention& a, float* h, const float* query, const Vec& keys, const Vec& values, int count) {
        Vec q(kModel), scores(static_cast<size_t>(count)), mixed(kModel, 0.0f), y(kModel);
        linear(a.q, query, q.data());
        float best = -INFINITY;
        for (int j = 0; j < count; ++j) {
            double dot = 0;
            for (int i = 0; i < kModel; ++i) dot += static_cast<double>(q[i]) * keys[static_cast<size_t>(j) * kModel + i];
            scores[j] = static_cast<float>(dot) * scale;
            best = std::max(best, scores[j]);
        }
        double total = 0;
        for (float& s : scores) total += (s = std::exp(s - best));
        for (int j = 0; j < count; ++j) {
            const float weight = static_cast<float>(scores[j] / total);
            for (int i = 0; i < kModel; ++i) mixed[i] += weight * values[static_cast<size_t>(j) * kModel + i];
        }
        linear(a.o, mixed.data(), y.data());
        for (int i = 0; i < kModel; ++i) h[i] += y[i];
    };

    // Encoder: embeddings + positions, norm, then the layer (post-norm).
    Vec hidden(static_cast<size_t>(n) * kModel);
    for (int t = 0; t < n; ++t) {
        float* h = &hidden[static_cast<size_t>(t) * kModel];
        const float* e = m_shared + static_cast<size_t>(ids[t]) * kModel;
        const float* p = m_encPositions + static_cast<size_t>(t + kPositionOffset) * kModel;
        for (int i = 0; i < kModel; ++i) h[i] = e[i] + p[i];
        LayerNorm(h, m_encEmbedNorm.w, m_encEmbedNorm.b);
    }
    Vec keys(hidden.size()), values(hidden.size());
    for (int t = 0; t < n; ++t) {
        linear(m_encSelf.k, &hidden[static_cast<size_t>(t) * kModel], &keys[static_cast<size_t>(t) * kModel]);
        linear(m_encSelf.v, &hidden[static_cast<size_t>(t) * kModel], &values[static_cast<size_t>(t) * kModel]);
    }
    Vec encoded = hidden;
    for (int t = 0; t < n; ++t) {
        float* h = &encoded[static_cast<size_t>(t) * kModel];
        attend(m_encSelf, h, &hidden[static_cast<size_t>(t) * kModel], keys, values, n);
        LayerNorm(h, m_encSelfNorm.w, m_encSelfNorm.b);
        feedForward(h, m_encFc1, m_encFc2, m_encFinalNorm);
    }

    // Cross-attention keys and values come from the encoder once.
    Vec crossKeys(encoded.size()), crossValues(encoded.size());
    for (int t = 0; t < n; ++t) {
        linear(m_decCross.k, &encoded[static_cast<size_t>(t) * kModel], &crossKeys[static_cast<size_t>(t) * kModel]);
        linear(m_decCross.v, &encoded[static_cast<size_t>(t) * kModel], &crossValues[static_cast<size_t>(t) * kModel]);
    }

    // Decoder, greedy, one token at a time with its self-attention keys cached.
    Vec selfKeys, selfValues;
    std::u32string out;
    int token = kStart;
    for (int length = 1; length < kMaxLength; ++length) {
        const int t = length - 1;
        Vec x(kModel), h(kModel);
        const float* e = m_shared + static_cast<size_t>(token) * kModel;
        const float* p = m_decPositions + static_cast<size_t>(t + kPositionOffset) * kModel;
        for (int i = 0; i < kModel; ++i) x[i] = e[i] + p[i];
        LayerNorm(x.data(), m_decEmbedNorm.w, m_decEmbedNorm.b);
        selfKeys.resize(selfKeys.size() + kModel);
        selfValues.resize(selfValues.size() + kModel);
        linear(m_decSelf.k, x.data(), &selfKeys[static_cast<size_t>(t) * kModel]);
        linear(m_decSelf.v, x.data(), &selfValues[static_cast<size_t>(t) * kModel]);
        h = x;
        attend(m_decSelf, h.data(), x.data(), selfKeys, selfValues, t + 1);
        LayerNorm(h.data(), m_decSelfNorm.w, m_decSelfNorm.b);
        const Vec query = h;
        attend(m_decCross, h.data(), query.data(), crossKeys, crossValues, n);
        LayerNorm(h.data(), m_decCrossNorm.w, m_decCrossNorm.b);
        feedForward(h.data(), m_decFc1, m_decFc2, m_decFinalNorm);

        int next = kEnd;
        if (length + 1 < kMaxLength) {  // the last step is forced to </s>
            float best = -INFINITY;
            for (int v = 0; v < kVocab; ++v) {
                double logit = m_logitsBias[v];
                const float* row = m_shared + static_cast<size_t>(v) * kModel;
                for (int i = 0; i < kModel; ++i) logit += static_cast<double>(row[i]) * h[i];
                if (logit > best) {
                    best = static_cast<float>(logit);
                    next = v;
                }
            }
        }
        if (next == kEnd) break;
        if (next > 3 && static_cast<size_t>(next) < kPhonemes.size()) out += kPhonemes[static_cast<size_t>(next)];
        token = next;
    }
    return out;
}

}  // namespace voice
