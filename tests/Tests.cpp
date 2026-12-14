// AudioSwitch tests. Console app: returns 0 when everything passes.
//   AudioSwitchTests.exe            unit tests + speech recognition tests
//   AudioSwitchTests.exe --no-voice unit tests only (e.g. on CI without a speech engine)

#include "DeviceCycle.h"
#include "Feedback.h"
#include "Hotkey.h"
#include "KittenVoice.h"
#include "MiniJson.h"
#include "NaturalVoice.h"
#include "Pronounce.h"
#include "Settings.h"
#include "Util.h"
#include "Voice.h"

#include <cstdio>
#include <cstring>
#include <optional>

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                \
    do {                                                                           \
        ++g_checks;                                                                \
        if (!(cond)) {                                                             \
            ++g_failures;                                                          \
            std::printf("  FAILED: %s  (%s:%d)\n", #cond, __FILE__, __LINE__);     \
        }                                                                          \
    } while (0)

#define CHECK_EQ(a, b) CHECK((a) == (b))

void TestHotkeys() {
    std::printf("hotkeys\n");
    Hotkey hk{MOD_WIN | MOD_SHIFT, 'A'};
    CHECK(hk.ToConfig() == L"Win+Shift+A");
    CHECK(Hotkey::FromConfig(L"Win+Shift+A") == hk);
    CHECK(Hotkey::FromConfig(L" shift + win + a ") == hk);

    for (Hotkey h : {Hotkey{MOD_CONTROL | MOD_ALT, VK_F12}, Hotkey{0, VK_PAUSE}, Hotkey{MOD_CONTROL, VK_SPACE},
                     Hotkey{MOD_ALT | MOD_SHIFT, VK_NUMPAD7}, Hotkey{MOD_WIN, VK_OEM_3}, Hotkey{MOD_CONTROL, VK_F24},
                     Hotkey{MOD_CONTROL, '7'}, Hotkey{MOD_CONTROL, 0xB3}}) {
        CHECK(Hotkey::FromConfig(h.ToConfig()) == h);
    }

    CHECK(!Hotkey::FromConfig(L"").IsSet());
    CHECK(!Hotkey::FromConfig(L"Ctrl+Alt").IsSet());
    CHECK(!Hotkey::FromConfig(L"Ctrl+Banana").IsSet());
    CHECK(!Hotkey::FromConfig(L"A+Ctrl").IsSet());
    CHECK(!Hotkey::FromConfig(L"F25").IsSet());
    CHECK(Hotkey::FromConfig(L"F1").vk == VK_F1);
    CHECK(Hotkey::FromConfig(L"ctrl+f").vk == 'F');
    CHECK(Hotkey{}.ToDisplay() == L"None");
    CHECK((Hotkey{MOD_WIN | MOD_SHIFT, 'A'}.ToDisplay() == L"Win + Shift + A"));
    CHECK(Hotkey::UsableWithoutModifier(VK_F13));
    CHECK(!Hotkey::UsableWithoutModifier('A'));
    CHECK(Hotkey::IsModifierKey(VK_LWIN));
    CHECK(Hotkey::IsAllowed(MOD_WIN | MOD_SHIFT, 'A'));
    CHECK(Hotkey::IsAllowed(MOD_CONTROL, '1'));
    CHECK(Hotkey::IsAllowed(0, VK_F13));
    CHECK(Hotkey::IsAllowed(MOD_SHIFT, VK_F9));
    CHECK(!Hotkey::IsAllowed(0, 'A'));
    CHECK(!Hotkey::IsAllowed(MOD_SHIFT, 'A'));    // would break capital letters
    CHECK(!Hotkey::IsAllowed(MOD_SHIFT, VK_TAB));  // would break Shift+Tab
    CHECK(!Hotkey::IsAllowed(MOD_CONTROL, VK_SHIFT));
}

void TestCycle() {
    std::printf("device cycling\n");
    using K = CycleChoice::Kind;
    const std::vector<std::wstring> active = {L"a", L"b", L"c"};

    // Two ticked devices toggle.
    auto r = ChooseNextDevice({L"a", L"b"}, active, L"a");
    CHECK(r.kind == K::Switch && r.target == L"b");
    r = ChooseNextDevice({L"a", L"b"}, active, L"b");
    CHECK(r.kind == K::Switch && r.target == L"a");
    // Current default not in the list: go to the first ticked one.
    r = ChooseNextDevice({L"a", L"b"}, active, L"c");
    CHECK(r.kind == K::Switch && r.target == L"a");
    // Nothing ticked: cycle through everything, wrapping around.
    r = ChooseNextDevice({}, active, L"c");
    CHECK(r.kind == K::Switch && r.target == L"a");
    r = ChooseNextDevice({}, active, L"a");
    CHECK(r.kind == K::Switch && r.target == L"b");
    // One ticked device unplugged: report it.
    r = ChooseNextDevice({L"x", L"a"}, active, L"a");
    CHECK(r.kind == K::AlreadyThere && r.missing == L"x");
    r = ChooseNextDevice({L"x", L"a"}, active, L"b");
    CHECK(r.kind == K::Switch && r.target == L"a" && r.missing == L"x");
    // Everything ticked is unplugged.
    r = ChooseNextDevice({L"x", L"y"}, active, L"a");
    CHECK(r.kind == K::NoneAvailable && r.missing == L"x");
    // No devices at all.
    r = ChooseNextDevice({}, {}, L"");
    CHECK(r.kind == K::NoneAvailable);
    // Only one device in the system.
    r = ChooseNextDevice({}, {L"a"}, L"a");
    CHECK(r.kind == K::AlreadyThere);
    // No current default (e.g. right after unplugging).
    r = ChooseNextDevice({L"a", L"b"}, active, L"");
    CHECK(r.kind == K::Switch && r.target == L"a");
    // Duplicate ids in a hand-edited file don't break cycling.
    r = ChooseNextDevice({L"a", L"a", L"b"}, active, L"a");
    CHECK(r.kind == K::Switch && r.target == L"b");
}

void TestSpeakableNames() {
    std::printf("speakable names\n");
    CHECK(SpeakableName(L"Speakers (Realtek(R) Audio)") == L"speakers");
    CHECK(SpeakableName(L"LG ULTRAGEAR 27") == L"lg ultragear 27");
    CHECK(SpeakableName(L"Headset-Earphone") == L"headset earphone");
    CHECK(SpeakableName(L"  Desk mic!  ") == L"desk mic");
    CHECK(SpeakableName(L"(2- USB Audio)") == L"");
    CHECK(SpeakableName(L"2") == L"");
    CHECK(SpeakableName(L"") == L"");

    CHECK(CleanAdapterName(L"2- Arctis Nova 7P") == L"Arctis Nova 7P");
    CHECK(CleanAdapterName(L"12- USB Audio") == L"USB Audio");
    CHECK(CleanAdapterName(L"Realtek(R) Audio") == L"Realtek(R) Audio");
    CHECK(CleanAdapterName(L"7.1 Surround") == L"7.1 Surround");
    CHECK(CleanAdapterName(L"3-") == L"3-");
    CHECK(CleanAdapterName(L"") == L"");
}

void TestUtil() {
    std::printf("string helpers\n");
    auto parts = util::Split(L" a, b ,,c ", L',');
    CHECK(parts.size() == 3 && parts[0] == L"a" && parts[1] == L"b" && parts[2] == L"c");
    CHECK(util::Join(parts, L"|") == L"a|b|c");
    CHECK(util::Trim(L"  x  ") == L"x");
    CHECK(util::ToLower(L"MiCrOpHoNe") == L"microphone");
    CHECK(util::EqualsNoCase(L"Shift", L"SHIFT"));
}

void TestSettingsRoundTrip() {
    std::printf("settings file\n");
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    std::wstring path = std::wstring(temp) + L"AudioSwitchTests-settings.ini";
    DeleteFileW(path.c_str());

    SettingsStore store(path);
    CHECK(!store.Exists());
    Settings defaults = store.Load();
    CHECK(defaults.holdHotkey == (Hotkey{MOD_WIN | MOD_SHIFT, 'A'}));
    CHECK(defaults.voiceEnabled);
    CHECK(!defaults.naturalVoice);

    Settings s;
    s.holdHotkey = {MOD_CONTROL | MOD_ALT, VK_F9};
    s.outputHotkey = {};
    s.inputHotkey = {MOD_WIN, VK_F8};
    s.outputCycle = {L"{0.0.0.00000000}.{aaaa}", L"{0.0.0.00000000}.{bbbb}"};
    s.inputCycle = {L"{0.0.1.00000000}.{cccc}"};
    s.nicknames[L"{0.0.0.00000000}.{aaaa}"] = L"Kopfhörer é中";  // non-ASCII must survive
    s.voiceEnabled = false;
    s.outputWords = {L"flip", L"swap it"};
    s.inputWords = {L"mic"};
    s.sound = SoundMode::Speech;
    s.overlay = OverlayMode::Top;
    s.switchCommunications = false;
    s.naturalVoice = true;
    CHECK(store.Save(s));
    CHECK(store.Exists());

    Settings l = store.Load();
    CHECK(l.holdHotkey == s.holdHotkey);
    CHECK(!l.outputHotkey.IsSet());
    CHECK(l.inputHotkey == s.inputHotkey);
    CHECK(l.outputCycle == s.outputCycle);
    CHECK(l.inputCycle == s.inputCycle);
    CHECK(l.nicknames == s.nicknames);
    CHECK(l.voiceEnabled == false);
    CHECK(l.outputWords == s.outputWords);
    CHECK(l.inputWords == s.inputWords);
    CHECK(l.sound == SoundMode::Speech);
    CHECK(l.overlay == OverlayMode::Top);
    CHECK(l.switchCommunications == false);
    CHECK(l.naturalVoice);

    // A cleared hold shortcut stays cleared (it is not replaced by the default).
    s.holdHotkey = {};
    CHECK(store.Save(s));
    CHECK(!store.Load().holdHotkey.IsSet());

    // A hand-edited hold shortcut that can't be read falls back to the default.
    const std::wstring text = L"\xFEFF[Shortcuts]\r\nHold=Ctrl+Banana\r\n";
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(file != INVALID_HANDLE_VALUE);
    DWORD written = 0;
    WriteFile(file, text.data(), static_cast<DWORD>(text.size() * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(file);
    CHECK(store.Load().holdHotkey == defaults.holdHotkey);
    DeleteFileW(path.c_str());
}

void TestChimes() {
    std::printf("chimes\n");
    for (Chime c : {Chime::Output, Chime::Input, Chime::Both, Chime::Error}) {
        auto wav = Feedback::Synthesize(c);
        CHECK(wav.size() > 44 + 4410);  // header + at least 50 ms
        CHECK(std::memcmp(wav.data(), "RIFF", 4) == 0 && std::memcmp(wav.data() + 8, "WAVE", 4) == 0);
        uint32_t dataSize = 0;
        std::memcpy(&dataSize, wav.data() + 40, 4);
        CHECK(dataSize == wav.size() - 44);
    }
}

// ---------------------------------------------------------------------------
// The natural voice. Expected values come from the Python originals this
// code ports (num2words, KittenTTS's tts_norm, misaki).
// ---------------------------------------------------------------------------

void TestNumberWords() {
    std::printf("number words\n");
    struct Case {
        long long n;
        const char* words;
    };
    const Case cardinal[] = {
        {0, "zero"},
        {7, "seven"},
        {13, "thirteen"},
        {21, "twenty-one"},
        {40, "forty"},
        {99, "ninety-nine"},
        {100, "one hundred"},
        {101, "one hundred and one"},
        {115, "one hundred and fifteen"},
        {999, "nine hundred and ninety-nine"},
        {1000, "one thousand"},
        {1001, "one thousand and one"},
        {1010, "one thousand and ten"},
        {1100, "one thousand, one hundred"},
        {2020, "two thousand and twenty"},
        {12345, "twelve thousand, three hundred and forty-five"},
        {100000, "one hundred thousand"},
        {1000000, "one million"},
        {1000001, "one million and one"},
        {1234567, "one million, two hundred and thirty-four thousand, five hundred and sixty-seven"},
        {1000000000, "one billion"},
        {-5, "minus five"},
    };
    for (const Case& c : cardinal) CHECK(voice::ToUtf8(voice::CardinalWords(c.n)) == c.words);
    const Case ordinal[] = {
        {0, "zeroth"},
        {7, "seventh"},
        {13, "thirteenth"},
        {21, "twenty-first"},
        {40, "fortieth"},
        {99, "ninety-ninth"},
        {100, "one hundredth"},
        {101, "one hundred and first"},
        {115, "one hundred and fifteenth"},
        {999, "nine hundred and ninety-ninth"},
        {1000, "one thousandth"},
        {1001, "one thousand and first"},
        {1010, "one thousand and tenth"},
        {1100, "one thousand, one hundredth"},
        {2020, "two thousand and twentieth"},
        {12345, "twelve thousand, three hundred and forty-fifth"},
        {100000, "one hundred thousandth"},
        {1000000, "one millionth"},
        {1000001, "one million and first"},
        {1234567, "one million, two hundred and thirty-four thousand, five hundred and sixty-seventh"},
        {1000000000, "one billionth"},
    };
    for (const Case& c : ordinal) CHECK(voice::ToUtf8(voice::OrdinalWords(c.n)) == c.words);
    const Case year[] = {
        {1066, "ten sixty-six"},
        {1900, "nineteen hundred"},
        {1905, "nineteen oh-five"},
        {1999, "nineteen ninety-nine"},
        {2000, "two thousand"},
        {2005, "two thousand and five"},
        {2010, "twenty ten"},
        {2024, "twenty twenty-four"},
        {2100, "twenty-one hundred"},
        {10, "ten"},
        {950, "nine fifty"},
    };
    for (const Case& c : year) CHECK(voice::ToUtf8(voice::YearWords(c.n)) == c.words);
}

void TestTextNormalization() {
    std::printf("text normalization\n");
    const std::pair<const char*, const char*> cases[] = {
        {"Speakers (2- High Definition Audio)", "Speakers (two- High Definition Audio)"},
        {"LG 27GL850 v1.2.3", "LG 27GL850 v1. two point three"},
        {"3/4 of 1/2", "three quarters of a half"},
        {"5.1 surround 7.1ch", "five point one surround seven. 1ch"},
        {"2.4GHz dongle", "two point four gigahertz dongle"},
        {"1st 2nd 3rd 4th 21st", "first second third fourth twenty-first"},
        {"10-20 Hz", "ten-twenty hertz"},
        {"vs. the 1980s", "versus. the 1980s"},
        {"USB 3.0 & HDMI", "USB three point zero and HDMI"},
        {"Echo: Dot", "Echo, Dot"},
        {"100% volume", "one hundred percent volume"},
        {"1,234 items", "one thousand, two hundred and thirty-four items"},
        {"3.5mm jack", "three point five millimetres jack"},
        {"1 km", "one kilometre"},
        {"2K monitor", "two thousand monitor"},
        {"-3 dB", "minus three dB"},
        {"Mic [Front]", "Mic Front"},
        {"café “quoted” — dash", "café \"quoted\" - dash"},
        {"x 2024 year", "x twenty twenty-four year"},
        {"50.5M", "fifty point five million"},
    };
    for (const auto& [text, expected] : cases) {
        const std::string got = voice::ToUtf8(voice::NormalizeText(voice::ToU32(text)));
        CHECK(got == expected);
        if (got != expected) std::printf("    %s -> %s\n", text, got.c_str());
    }
}

void TestPronunciationRules() {
    std::printf("pronunciation rules\n");
    const std::pair<const char*, std::vector<const char*>> words[] = {
        {"SplitCam", {"Split", "Cam"}},
        {"LC49G95T", {"LC", "49", "G", "95", "T"}},
        {"AT2020USB", {"AT", "2020", "USB"}},
        {"Buds2", {"Buds", "2"}},
        {"Realtek(R", {"Realtek", "(", "R"}},
        {"it's", {"it's"}},
        {"USB-C", {"USB", "-", "C"}},
        {"3.5mm", {"3.5", "mm"}},
        {"'90s", {"'", "90", "s"}},
        {"MacBook", {"Mac", "Book"}},
        {"iPhone", {"i", "Phone"}},
        {"HDMI", {"HDMI"}},
        {"x_y", {"x", "_", "y"}},
        {"a--b", {"a", "--", "b"}},
    };
    for (const auto& [word, parts] : words) {
        std::vector<std::string> got;
        for (const auto& p : voice::Subtokenize(voice::ToU32(word))) got.push_back(voice::ToUtf8(p));
        CHECK(got == std::vector<std::string>(parts.begin(), parts.end()));
    }
    struct Stress {
        const char* phonemes;
        std::optional<double> stress;
        const char* expected;
    };
    const Stress stresses[] = {
        {"kˈæt", std::optional<double>(0.0), "kˌæt"},
        {"kæt", std::optional<double>(0.0), "kˌæt"},
        {"kæt", std::optional<double>(2.0), "kˈæt"},
        {"kˈæt", std::optional<double>(-1.0), "kˌæt"},
        {"kˌætˈɪŋ", std::optional<double>(-2.0), "kætɪŋ"},
        {"ˌæt", std::optional<double>(1.0), "ˈæt"},
        {"bʊk", std::optional<double>(0.5), "bˌʊk"},
        {"sts", std::optional<double>(2.0), "sts"},
        {"kˈæt", std::nullopt, "kˈæt"},
    };
    for (const Stress& s : stresses) CHECK(voice::ToUtf8(voice::ApplyStress(voice::ToU32(s.phonemes), s.stress)) == s.expected);

    // The whole pipeline on tiny dictionaries: a plural by rule, letters
    // spelled out, a digit read as a word.
    voice::Pronouncer p;
    const char* gold = R"({"speaker": "spˈikəɹ", "L": "ˈɛl", "C": "sˈi", "two": "tˈu", "and": "ænd", "head": "hˈɛd",
                           "set": "sˈɛt", "headset": "hˈɛdsˌɛt"})";
    const char* vocab = R"({" ": 16, "s": 61, "p": 58, "ˈ": 156, "i": 51, "k": 53, "ə": 83, "ɹ": 123, "z": 68,
                            "ɛ": 86, "l": 54, "t": 62, "u": 63, "æ": 72, "n": 56, "d": 46, "h": 50, "ˌ": 157})";
    CHECK(p.LoadFromText(gold, "{}", R"({"klipsch": "klˈɪpʃ"})", vocab));
    CHECK(voice::ToUtf8(p.Phonemes(U"Speakers")) == "spˈikəɹz");
    CHECK(voice::ToUtf8(p.Phonemes(U"LC2")) == "ˌɛlsˈi tˈu");
    CHECK(voice::ToUtf8(p.Phonemes(U"Headset and Speakers")) == "hˈɛdsˌɛt ænd spˈikəɹz");
    // CMUdict answers for a word misaki lacks; symbols the model lacks (ɪ, ʃ here) are dropped.
    CHECK(voice::ToUtf8(p.Phonemes(U"Klipsch")) == "klˈp");
    CHECK((p.Tokens(U"ˈɛl") == std::vector<int64_t>{156, 86, 54}));
}

void TestVoiceFiles() {
    std::printf("voice files\n");
    json::Value doc;
    // JSON escapes in a plain string: MSVC decodes backslash-u even inside raw strings.
    CHECK(json::Parse("{\"a\": [1, 2.5, -3e2], \"b\": {\"c\": null, \"d\": true}, \"e\": \"x\\u00e9\\ud83d\\ude00\\n\"}",
                      doc));
    CHECK(doc.Find("a") && doc.Find("a")->array.size() == 3 && doc.Find("a")->array[2].number == -300);
    CHECK(doc.Find("b") && doc.Find("b")->Find("c") && doc.Find("b")->Find("c")->IsNull());
    CHECK(doc.Find("e") && doc.Find("e")->string == "x\xC3\xA9\xF0\x9F\x98\x80\n");
    CHECK(!json::Parse(R"({"a": 1,})", doc));
    CHECK(!json::Parse(R"({"a": 1} x)", doc));

    const std::vector<int16_t> pcm = {0, 1000, -1000, 32767, -32768};
    std::vector<int16_t> back;
    int rate = 0;
    CHECK(voice::ReadWavPcm(voice::MakeWav(pcm, 24000), back, rate) && back == pcm && rate == 24000);
    CHECK(!voice::ReadWavPcm("RIFF....WAVEjunk", back, rate));

    // A float32 array as numpy writes it.
    auto makeNpy = [](const char* shapeText, const std::vector<float>& values) {
        std::string header = std::string("{'descr': '<f4', 'fortran_order': False, 'shape': ") + shapeText + ", }";
        while ((10 + header.size() + 1) % 64) header += ' ';
        header += '\n';
        std::string npy = std::string("\x93NUMPY\x01\x00", 8);
        npy += static_cast<char>(header.size() & 0xFF);
        npy += static_cast<char>(header.size() >> 8);
        npy += header;
        npy.append(reinterpret_cast<const char*>(values.data()), values.size() * sizeof(float));
        return npy;
    };
    const std::string npy = makeNpy("(2, 3)", {1, 2, 3, 4, 5, 6.5f});
    std::vector<float> data;
    std::vector<size_t> shape;
    CHECK(voice::ParseNpy(npy, data, shape) && shape == (std::vector<size_t>{2, 3}) && data.size() == 6 && data[5] == 6.5f);
    CHECK(!voice::ParseNpy(npy.substr(0, npy.size() - 4), data, shape));
    // A shape whose size overflows: (2^56 + 1) * 256 floats wraps to 256.
    CHECK(voice::ParseNpy(makeNpy("(1, 256)", std::vector<float>(256)), data, shape) && data.size() == 256);
    CHECK(!voice::ParseNpy(makeNpy("(72057594037927937, 256)", std::vector<float>(256)), data, shape));
    CHECK(!voice::ParseNpy(makeNpy("(99999999999999999999999, 1)", std::vector<float>(256)), data, shape));

    // Model output: the end token's frames are cut, the edges fade.
    std::vector<float> wave(1000, 0.5f);
    wave[10] = 3.0f;  // out of range: clipped
    const std::vector<float> trimmed = voice::TrimChunk(wave, {2, 3, 5}, true);  // 100 samples a frame
    CHECK(trimmed.size() == 600);
    CHECK(trimmed.front() == 0.0f && trimmed.back() == 0.0f && trimmed[300] == 0.5f);
    CHECK(voice::TrimChunk(wave, {2, 3, 5}, false).size() == 500);
    const std::vector<int16_t> loud = voice::ToPcm({0.1f, -0.5f});
    CHECK(loud.size() == 2 && loud[1] == -29163);  // peak scaled to 0.89

    CHECK(voice::ClipFileName(L"Speakers") == L"8512e196411e6bfa");
    CHECK(voice::ClipFileName(L"Arctis Nova 7P") == L"8e177bbf465e8add");
    CHECK(voice::ClipFileName(L"Café Ü") == L"34a972e5a687d459");
}

void TestNaturalVoiceClips() {
    std::printf("natural voice clips\n");
    CHECK(Feedback::JoinSpoken({L"Speakers", L"and", L"Headset"}) == L"Speakers and Headset");
    CHECK(Feedback::JoinSpoken({L"Couldn't switch to", L"Speakers", L".", L"Headset"}) ==
          L"Couldn't switch to Speakers. Headset");
    CHECK(Feedback::JoinSpoken({L"", L"."}) == L"");

    uint64_t total = 0;
    for (const NaturalVoice::Download& d : NaturalVoice::Downloads()) {
        total += d.size;
        CHECK(std::wstring_view(d.url).substr(0, 8) == L"https://");
        CHECK(std::strlen(d.sha256) == 64);
        CHECK(!d.fileSha256 || (d.member && std::strlen(d.fileSha256) == 64));
    }
    CHECK(total == NaturalVoice::DownloadSize() && total > 40000000);

    // An installed voice folder with three clips.
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring folder = std::wstring(temp) + L"AudioSwitchTests-voice";
    const std::wstring clips = folder + L"\\clips";
    CreateDirectoryW(folder.c_str(), nullptr);
    CreateDirectoryW(clips.c_str(), nullptr);
    auto write = [](const std::wstring& path, const std::string& bytes) {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD written = 0;
        WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
        CloseHandle(file);
    };
    for (const NaturalVoice::Download& d : NaturalVoice::Downloads()) write(folder + L"\\" + d.name, "x");
    write(folder + L"\\" + NaturalVoice::MarkerName(), NaturalVoice::MarkerText());
    write(clips + L"\\" + voice::ClipFileName(L"Speakers") + L".wav", voice::MakeWav(std::vector<int16_t>(2400, 7), 24000));
    write(clips + L"\\" + voice::ClipFileName(L"and") + L".wav", voice::MakeWav(std::vector<int16_t>(1200, 7), 24000));
    write(clips + L"\\" + voice::ClipFileName(L"Headset") + L".wav", voice::MakeWav(std::vector<int16_t>(2400, 7), 24000));
    const std::wstring broken = clips + L"\\" + voice::ClipFileName(L"Broken") + L".fail";
    write(broken, "");

    {
        NaturalVoice natural;
        natural.Init(nullptr, 0, folder);
        CHECK(natural.IsInstalled());
        CHECK(natural.GetState() == NaturalVoice::State::Off);
        natural.SetEnabled(true);
        CHECK(GetFileAttributesW(broken.c_str()) == INVALID_FILE_ATTRIBUTES);  // turning it on retries failures
        write(broken, "");
        if (natural.GetState() == NaturalVoice::State::NeedsRuntime) {
            std::printf("  (no Visual C++ runtime here: clip assembly not tested)\n");
        } else {
            CHECK(natural.GetState() == NaturalVoice::State::Ready);
            std::vector<BYTE> wav;
            ULONGLONG ms = 0;
            std::vector<int16_t> samples;
            int rate = 0;
            CHECK(natural.Assemble({L"Speakers", L"and", L"Headset"}, wav, ms));
            CHECK(voice::ReadWavPcm(std::string(wav.begin(), wav.end()), samples, rate));
            CHECK(samples.size() == 2400 + 1440 + 1200 + 1440 + 2400 && ms == samples.size() / 24);
            CHECK(natural.Assemble({L"Speakers", L".", L"Headset"}, wav, ms));
            CHECK(voice::ReadWavPcm(std::string(wav.begin(), wav.end()), samples, rate));
            CHECK(samples.size() == 2400 + 7200 + 2400);
            // A phrase that failed to render isn't tried again: Windows' voice says it.
            CHECK(!natural.Assemble({L"Broken"}, wav, ms));
            CHECK(!natural.IsRendering());
        }
        natural.SetEnabled(false);
        CHECK(natural.GetState() == NaturalVoice::State::Off);
        natural.Shutdown();
    }
    DeleteFileW((folder + L"\\" + NaturalVoice::MarkerName()).c_str());
    NaturalVoice missing;
    missing.Init(nullptr, 0, folder);
    CHECK(!missing.IsInstalled());

    // Clean up.
    for (const NaturalVoice::Download& d : NaturalVoice::Downloads()) DeleteFileW((folder + L"\\" + d.name).c_str());
    for (const wchar_t* name : {L"Speakers", L"and", L"Headset"})
        DeleteFileW((clips + L"\\" + voice::ClipFileName(name) + L".wav").c_str());
    DeleteFileW(broken.c_str());
    RemoveDirectoryW(clips.c_str());
    RemoveDirectoryW(folder.c_str());
}

// ---------------------------------------------------------------------------
// Speech: synthesize phrases with Windows' text-to-speech into WAV files and
// feed them to the recognizer exactly as the app configures it.
// ---------------------------------------------------------------------------

constexpr UINT WM_TEST_SPEECH = WM_APP + 50;

bool SynthesizeWav(const std::wstring& path, const std::wstring& text) {
    ComPtr<ISpVoice> voice;
    ComPtr<ISpStream> stream;
    if (FAILED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&voice)))) return false;
    if (FAILED(CoCreateInstance(CLSID_SpStream, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&stream)))) return false;
    WAVEFORMATEX fmt = {WAVE_FORMAT_PCM, 1, 16000, 32000, 2, 16, 0};
    if (FAILED(stream->BindToFile(path.c_str(), SPFM_CREATE_ALWAYS, &SPDFID_WaveFormatEx, &fmt, SPFEI_ALL_EVENTS)))
        return false;
    voice->SetOutput(stream.Get(), TRUE);
    std::wstring xml = L"<silence msec=\"400\"/>" + text + L"<silence msec=\"800\"/>";
    HRESULT hr = voice->Speak(xml.c_str(), SPF_IS_XML, nullptr);
    stream->Close();
    return SUCCEEDED(hr);
}

struct RecognitionOutcome {
    bool ok = false;
    std::vector<VoiceEvent> events;
};

RecognitionOutcome RecognizeWav(HWND hwnd, const std::wstring& path, const std::vector<VoicePhrase>& phrases) {
    RecognitionOutcome outcome;
    ComPtr<ISpStream> stream;
    if (FAILED(CoCreateInstance(CLSID_SpStream, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&stream)))) return outcome;
    if (FAILED(stream->BindToFile(path.c_str(), SPFM_OPEN_READONLY, nullptr, nullptr, SPFEI_ALL_EVENTS)))
        return outcome;

    Voice voice;
    std::wstring error;
    if (!voice.InitWithStream(hwnd, WM_TEST_SPEECH, stream.Get(), &error)) {
        std::wprintf(L"  voice init failed: %s\n", error.c_str());
        return outcome;
    }
    if (!voice.SetPhrases(phrases)) {
        std::printf("  SetPhrases failed\n");
        return outcome;
    }
    if (!voice.Start()) {
        std::printf("  Start failed\n");
        return outcome;
    }

    const ULONGLONG deadline = GetTickCount64() + 15000;
    bool ended = false;
    while (!ended && GetTickCount64() < deadline) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            DispatchMessageW(&msg);
        }
        for (auto& e : voice.TakeEvents()) {
            util::Log(L"  event %d id=%u err=0x%08X", static_cast<int>(e.type), e.id, e.error);
            if (e.type == VoiceEvent::Type::StreamEnded) ended = true;
            outcome.events.push_back(std::move(e));
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
    }
    voice.Shutdown();
    outcome.ok = ended;
    return outcome;
}

UINT RecognizedId(const RecognitionOutcome& o) {
    for (const auto& e : o.events)
        if (e.type == VoiceEvent::Type::Recognized) return e.id;
    return 0;
}

void TestVoice() {
    std::printf("speech recognition (text-to-speech into the recognizer)\n");
    HWND hwnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);

    const std::vector<VoicePhrase> phrases = {
        {L"switch", 1}, {L"swap", 1}, {L"output", 1}, {L"switch output", 1},
        {L"microphone", 2}, {L"mic", 2}, {L"input", 2}, {L"switch microphone", 2}, {L"switch mic", 2},
        {L"both", 3}, {L"switch both", 3},
        {L"cancel", 4}, {L"never mind", 4},
        {L"headphones", 1000}, {L"speakers", 1001},
    };

    struct Case {
        const wchar_t* say;
        UINT expect;  // 0: must not trigger a command
    };
    const Case cases[] = {
        {L"switch", 1},        {L"switch output", 1}, {L"microphone", 2}, {L"mic", 2},
        {L"switch microphone", 2}, {L"both", 3},      {L"cancel", 4},     {L"headphones", 1000},
        {L"speakers", 1001},
        {L"what is the weather going to be like tomorrow afternoon", 0},
    };

    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    int index = 0;
    for (const Case& c : cases) {
        std::wstring path = std::wstring(temp) + L"AudioSwitchTests-" + std::to_wstring(index++) + L".wav";
        if (!SynthesizeWav(path, c.say)) {
            std::printf("  (skipped: text-to-speech unavailable)\n");
            break;
        }
        RecognitionOutcome o = RecognizeWav(hwnd, path, phrases);
        DeleteFileW(path.c_str());
        CHECK(o.ok);
        UINT got = RecognizedId(o);
        std::wprintf(L"  \"%s\" -> %u\n", c.say, got);
        CHECK_EQ(got, c.expect);
    }
    DestroyWindow(hwnd);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    bool voice = true;
    for (int i = 1; i < argc; ++i) {
        if (std::wcscmp(argv[i], L"--no-voice") == 0) voice = false;
        if (std::wcscmp(argv[i], L"--log") == 0) {
            wchar_t log[MAX_PATH];
            GetTempPathW(MAX_PATH, log);
            wcscat_s(log, L"AudioSwitchTests.log");
            DeleteFileW(log);
            util::SetLogFile(log);
        }
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    TestUtil();
    TestHotkeys();
    TestCycle();
    TestSpeakableNames();
    TestSettingsRoundTrip();
    TestChimes();
    TestNumberWords();
    TestTextNormalization();
    TestPronunciationRules();
    TestVoiceFiles();
    TestNaturalVoiceClips();
    if (voice) TestVoice();
    CoUninitialize();

    std::printf("\n%d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
