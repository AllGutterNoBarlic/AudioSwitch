// Ported from misaki's English grapheme-to-phoneme rules (https://github.com/hexgrad/misaki)
// and KittenTTS's text normalisation (https://github.com/KittenML/KittenTTS), both
// Apache-2.0. Translated from Python to C++ and changed for device names; see
// THIRD_PARTY_NOTICES.txt.
#include "Pronounce.h"

#include "Common.h"
#include "KittenVoice.h"
#include "MiniJson.h"
#include "TinyBart.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace voice {

using u32 = std::u32string;
using u32v = std::u32string_view;

// ---------------------------------------------------------------------------
// Text helpers
// ---------------------------------------------------------------------------

std::u32string ToU32(std::string_view s) {
    u32 out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        char32_t cp = 0xFFFD;
        size_t len = 1;
        if (c < 0x80) cp = c;
        else if ((c >> 5) == 0x6 && i + 1 < s.size()) cp = ((c & 0x1Fu) << 6) | (s[i + 1] & 0x3Fu), len = 2;
        else if ((c >> 4) == 0xE && i + 2 < s.size())
            cp = ((c & 0x0Fu) << 12) | ((s[i + 1] & 0x3Fu) << 6) | (s[i + 2] & 0x3Fu), len = 3;
        else if ((c >> 3) == 0x1E && i + 3 < s.size())
            cp = ((c & 0x07u) << 18) | ((s[i + 1] & 0x3Fu) << 12) | ((s[i + 2] & 0x3Fu) << 6) | (s[i + 3] & 0x3Fu),
            len = 4;
        out += cp;
        i += len;
    }
    return out;
}

std::string ToUtf8(std::u32string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char32_t cp : s) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    return out;
}

std::u32string WideToU32(std::wstring_view s) {
    u32 out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        const wchar_t c = s[i];
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
            out += static_cast<char32_t>(0x10000 + ((c - 0xD800) << 10) + (s[i + 1] - 0xDC00));
            ++i;
        } else if (c >= 0xD800 && c <= 0xDFFF) {
            out += U'\xFFFD';  // half a pair: as Windows would show it (and NFKC still works)
        } else {
            out += static_cast<char32_t>(c);
        }
    }
    return out;
}

namespace {

std::wstring ToWide(u32v s) {
    std::wstring out;
    out.reserve(s.size());
    for (char32_t c : s) {
        if (c >= 0x10000) {
            out += static_cast<wchar_t>(0xD800 + ((c - 0x10000) >> 10));
            out += static_cast<wchar_t>(0xDC00 + ((c - 0x10000) & 0x3FF));
        } else {
            out += static_cast<wchar_t>(c);
        }
    }
    return out;
}

WORD CharType(char32_t c) {
    if (c > 0xFFFF) return 0;
    WORD type = 0;
    const wchar_t w = static_cast<wchar_t>(c);
    GetStringTypeW(CT_CTYPE1, &w, 1, &type);
    return type;
}

bool IsLetter(char32_t c) {
    if (c < 0x80) return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    return (CharType(c) & C1_ALPHA) != 0;
}
bool IsUpper(char32_t c) {
    if (c < 0x80) return c >= 'A' && c <= 'Z';
    return (CharType(c) & C1_UPPER) != 0;
}
bool IsLower(char32_t c) {
    if (c < 0x80) return c >= 'a' && c <= 'z';
    return (CharType(c) & C1_LOWER) != 0;
}
bool IsDigit(char32_t c) { return c >= '0' && c <= '9'; }
bool IsWordChar(char32_t c) {
    if (c < 0x80) return IsLetter(c) || IsDigit(c) || c == '_';
    return (CharType(c) & (C1_ALPHA | C1_DIGIT)) != 0;
}
bool IsSpace(char32_t c) {
    if (c < 0x80) return c == ' ' || (c >= 0x09 && c <= 0x0D) || (c >= 0x1C && c <= 0x1F);
    return (CharType(c) & C1_SPACE) != 0;
}

char32_t Lower(char32_t c) {
    if (c < 0x80) return (c >= 'A' && c <= 'Z') ? c + 32 : c;
    if (c > 0xFFFF) return c;
    wchar_t w = static_cast<wchar_t>(c);
    CharLowerBuffW(&w, 1);
    return w;
}
char32_t Upper(char32_t c) {
    if (c < 0x80) return (c >= 'a' && c <= 'z') ? c - 32 : c;
    if (c > 0xFFFF) return c;
    wchar_t w = static_cast<wchar_t>(c);
    CharUpperBuffW(&w, 1);
    return w;
}
u32 Lower(u32v s) {
    u32 out(s);
    for (auto& c : out) c = Lower(c);
    return out;
}
u32 Upper(u32v s) {
    u32 out(s);
    for (auto& c : out) c = Upper(c);
    return out;
}
// Python's str.capitalize(): first character upper case, the rest lower.
u32 Capitalize(u32v s) {
    u32 out = Lower(s);
    if (!out.empty()) out[0] = Upper(out[0]);
    return out;
}
bool IsAlpha(u32v s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char32_t c) { return IsLetter(c); });
}
bool AllDigits(u32v s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char32_t c) { return IsDigit(c); });
}
bool Has(u32v set, char32_t c) { return set.find(c) != u32v::npos; }
bool StartsWith(u32v s, u32v p) { return s.size() >= p.size() && s.substr(0, p.size()) == p; }
bool EndsWith(u32v s, u32v p) { return s.size() >= p.size() && s.substr(s.size() - p.size()) == p; }
u32 Strip(u32v s, u32v chars) {
    size_t a = 0, b = s.size();
    while (a < b && Has(chars, s[a])) ++a;
    while (b > a && Has(chars, s[b - 1])) --b;
    return u32(s.substr(a, b - a));
}
u32 StripSpace(u32v s) {
    size_t a = 0, b = s.size();
    while (a < b && IsSpace(s[a])) ++a;
    while (b > a && IsSpace(s[b - 1])) --b;
    return u32(s.substr(a, b - a));
}
void ReplaceAll(u32& s, u32v from, u32v to) {
    if (from.empty()) return;
    for (size_t p = s.find(from); p != u32::npos; p = s.find(from, p + to.size())) s.replace(p, from.size(), to);
}
u32 Remove(u32v s, u32v chars) {
    u32 out;
    for (char32_t c : s)
        if (!Has(chars, c)) out += c;
    return out;
}

u32 Normalized(u32v s, NORM_FORM form) {
    const std::wstring w = ToWide(s);
    if (w.empty()) return {};
    int size = NormalizeString(form, w.c_str(), static_cast<int>(w.size()), nullptr, 0);
    for (int attempt = 0; attempt < 4 && size > 0; ++attempt) {
        std::wstring out(static_cast<size_t>(size), L'\0');
        const int got = NormalizeString(form, w.c_str(), static_cast<int>(w.size()), out.data(), size);
        if (got > 0) {
            out.resize(static_cast<size_t>(got));
            return WideToU32(out);
        }
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) break;
        size = -got;
    }
    return u32(s);
}

bool ParseInt(u32v digits, long long& out) {
    if (digits.empty() || digits.size() > 18) return false;
    out = 0;
    for (char32_t c : digits) {
        if (!IsDigit(c)) return false;
        out = out * 10 + (c - '0');
    }
    return true;
}

// ---------------------------------------------------------------------------
// Number words (num2words, English)
// ---------------------------------------------------------------------------

const char32_t* const kOnes[] = {U"zero",    U"one",     U"two",       U"three",    U"four",
                                 U"five",    U"six",     U"seven",     U"eight",    U"nine",
                                 U"ten",     U"eleven",  U"twelve",    U"thirteen", U"fourteen",
                                 U"fifteen", U"sixteen", U"seventeen", U"eighteen", U"nineteen"};
const char32_t* const kTens[] = {U"",      U"",      U"twenty",  U"thirty", U"forty",
                                 U"fifty", U"sixty", U"seventy", U"eighty", U"ninety"};

u32 CardinalPositive(unsigned long long n) {
    if (n < 20) return kOnes[n];
    if (n < 100) {
        u32 s = kTens[n / 10];
        if (n % 10) s += U'-' + u32(kOnes[n % 10]);
        return s;
    }
    if (n < 1000) {
        u32 s = CardinalPositive(n / 100) + U" hundred";
        if (n % 100) s += U" and " + CardinalPositive(n % 100);
        return s;
    }
    static const std::pair<unsigned long long, const char32_t*> kScales[] = {
        {1000000000000000000ULL, U"quintillion"}, {1000000000000000ULL, U"quadrillion"},
        {1000000000000ULL, U"trillion"},          {1000000000ULL, U"billion"},
        {1000000ULL, U"million"},                 {1000ULL, U"thousand"}};
    for (const auto& [scale, word] : kScales) {
        if (n < scale) continue;
        u32 s = CardinalPositive(n / scale) + U" " + word;
        const unsigned long long rest = n % scale;
        if (rest) s += (rest < 100 ? U" and " : U", ") + CardinalPositive(rest);
        return s;
    }
    return {};
}

}  // namespace

std::u32string CardinalWords(long long n) {
    if (n < 0) return U"minus " + CardinalPositive(static_cast<unsigned long long>(-(n + 1)) + 1);
    return CardinalPositive(static_cast<unsigned long long>(n));
}

std::u32string OrdinalWords(long long n) {
    u32 words = CardinalWords(n);
    const size_t space = words.rfind(U' ');
    const size_t start = space == u32::npos ? 0 : space + 1;
    const size_t hyphen = words.rfind(U'-');
    const size_t last = (hyphen != u32::npos && hyphen >= start) ? hyphen + 1 : start;
    u32 word = words.substr(last);
    static const std::pair<u32v, u32v> kOrds[] = {
        {U"one", U"first"}, {U"two", U"second"}, {U"three", U"third"}, {U"four", U"fourth"},  {U"five", U"fifth"},
        {U"six", U"sixth"}, {U"seven", U"seventh"}, {U"eight", U"eighth"}, {U"nine", U"ninth"}, {U"twelve", U"twelfth"}};
    bool found = false;
    for (const auto& [card, ord] : kOrds)
        if (word == card) {
            word = ord;
            found = true;
            break;
        }
    if (!found) {
        if (!word.empty() && word.back() == U'y') word = word.substr(0, word.size() - 1) + U"ie";
        word += U"th";
    }
    return words.substr(0, last) + word;
}

std::u32string YearWords(long long n) {
    if (n < 0) return YearWords(-n) + U" BC";
    const long long high = n / 100, low = n % 100;
    if (high == 0 || (high % 10 == 0 && low < 10) || high >= 100) return CardinalWords(n);
    const u32 lowText = low == 0 ? u32(U"hundred") : low < 10 ? U"oh-" + CardinalWords(low) : CardinalWords(low);
    return CardinalWords(high) + U" " + lowText;
}

// ---------------------------------------------------------------------------
// Text normalisation (KittenTTS tts_norm)
// ---------------------------------------------------------------------------

namespace {

bool Boundary(u32v s, size_t p) {
    const bool before = p > 0 && IsWordChar(s[p - 1]);
    const bool after = p < s.size() && IsWordChar(s[p]);
    return before != after;
}

// Calls `next(end)` for each way `\d[\d,]*(?:\.\d+)?` can match at `i`, in the
// order a regex engine tries them, until it returns true. Returns that end, or 0.
template <typename Next>
size_t EachNumberEnd(u32v s, size_t i, Next next) {
    if (i >= s.size() || !IsDigit(s[i])) return 0;
    size_t run = i + 1;
    while (run < s.size() && (IsDigit(s[run]) || s[run] == ',')) ++run;
    for (size_t k = run; k > i; --k) {
        if (k + 1 < s.size() && s[k] == '.' && IsDigit(s[k + 1])) {
            size_t d = k + 1;
            while (d < s.size() && IsDigit(s[d])) ++d;
            for (size_t e = d; e > k + 1; --e)
                if (next(e)) return e;
        }
        if (next(k)) return k;
    }
    return 0;
}

size_t DigitRun(u32v s, size_t i) {
    while (i < s.size() && IsDigit(s[i])) ++i;
    return i;
}

u32 Card(long long n) { return CardinalWords(n); }

// tts_norm's _decimal: "1,234" -> cardinal, "3.5" -> "three point five".
u32 DecimalWords(u32v token) {
    const u32 tok = Remove(token, U",");
    if (std::none_of(tok.begin(), tok.end(), [](char32_t c) { return IsDigit(c); })) return tok;
    long long a = 0;
    const size_t dot = tok.find(U'.');
    if (dot != u32::npos) {
        const u32v whole = u32v(tok).substr(0, dot);
        if (!whole.empty() && !ParseInt(whole, a)) return tok;
        u32 out = Card(a) + U" point";
        for (char32_t c : u32v(tok).substr(dot + 1))
            if (IsDigit(c)) out += U" " + Card(c - '0');
        return out;
    }
    if (!ParseInt(tok, a)) return tok;
    return Card(a);
}

// Replaces matches found by `match(s, i, end, replacement)` scanning left to right.
template <typename Match>
u32 Rewrite(u32v s, Match match) {
    u32 out;
    size_t i = 0;
    while (i < s.size()) {
        size_t end = 0;
        u32 replacement;
        if (match(s, i, end, replacement) && end > i) {
            out += replacement;
            i = end;
        } else {
            out += s[i++];
        }
    }
    return out;
}

u32 Versions(u32v s) {
    return Rewrite(s, [](u32v t, size_t i, size_t& end, u32& rep) {
        if (!IsDigit(t[i]) || !Boundary(t, i)) return false;
        size_t a = DigitRun(t, i);
        if (a >= t.size() || t[a] != '.') return false;
        size_t b = DigitRun(t, a + 1);
        if (b == a + 1 || b >= t.size() || t[b] != '.') return false;
        size_t c = DigitRun(t, b + 1);
        if (c == b + 1 || !Boundary(t, c)) return false;
        long long x, y, z;
        if (!ParseInt(t.substr(i, a - i), x) || !ParseInt(t.substr(a + 1, b - a - 1), y) ||
            !ParseInt(t.substr(b + 1, c - b - 1), z))
            return false;
        rep = Card(x) + U" point " + Card(y) + U" point " + Card(z);
        end = c;
        return true;
    });
}

u32 Fractions(u32v s) {
    return Rewrite(s, [](u32v t, size_t i, size_t& end, u32& rep) {
        if (!IsDigit(t[i]) || !Boundary(t, i)) return false;
        const size_t a = DigitRun(t, i);
        if (a - i > 3 || a >= t.size() || t[a] != '/') return false;
        const size_t b = DigitRun(t, a + 1);
        if (b == a + 1 || b - a - 1 > 3 || !Boundary(t, b)) return false;
        long long x, y;
        ParseInt(t.substr(i, a - i), x);
        ParseInt(t.substr(a + 1, b - a - 1), y);
        static const struct { long long a, b; const char32_t* text; } kFractions[] = {
            {1, 2, U"a half"},  {1, 3, U"a third"},          {2, 3, U"two thirds"},
            {1, 4, U"a quarter"}, {3, 4, U"three quarters"}, {1, 8, U"an eighth"}};
        for (const auto& f : kFractions)
            if (f.a == x && f.b == y) {
                rep = f.text;
                end = b;
                return true;
            }
        if (y == 0) return false;
        rep = Card(x) + U" " + OrdinalWords(y) + (x != 1 ? U"s" : U"");
        end = b;
        return true;
    });
}

u32 Magnitudes(u32v s) {
    return Rewrite(s, [](u32v t, size_t i, size_t& end, u32& rep) {
        if (!IsDigit(t[i]) || !Boundary(t, i)) return false;
        size_t numberEnd = 0, letter = 0;
        EachNumberEnd(t, i, [&](size_t e) {
            size_t p = e;
            while (p < t.size() && IsSpace(t[p])) ++p;
            // Not K: in a device name "4K" is a resolution, said "four K".
            if (p < t.size() && Has(U"MBT", t[p]) && Boundary(t, p + 1)) {
                numberEnd = e;
                letter = p;
                return true;
            }
            return false;
        });
        if (!numberEnd) return false;
        static const std::pair<char32_t, const char32_t*> kMag[] = {
            {U'M', U"million"}, {U'B', U"billion"}, {U'T', U"trillion"}};
        for (const auto& [c, word] : kMag)
            if (t[letter] == c) rep = DecimalWords(t.substr(i, numberEnd - i)) + U" " + word;
        end = letter + 1;
        return true;
    });
}

u32 Units(u32v s) {
    static const std::pair<u32v, u32v> kUnits[] = {
        {U"km", U"kilometres"},   {U"mi", U"miles"},          {U"cm", U"centimetres"},
        {U"mm", U"millimetres"},  {U"kg", U"kilograms"},      {U"lb", U"pounds"},
        {U"lbs", U"pounds"},      {U"oz", U"ounces"},         {U"ml", U"millilitres"},
        {U"l", U"litres"},        {U"ft", U"feet"},           {U"in", U"inches"},
        {U"hr", U"hours"},        {U"hrs", U"hours"},         {U"min", U"minutes"},
        {U"mins", U"minutes"},    {U"sec", U"seconds"},       {U"secs", U"seconds"},
        {U"ms", U"milliseconds"}, {U"gb", U"gigabytes"},      {U"mb", U"megabytes"},
        {U"kb", U"kilobytes"},    {U"tb", U"terabytes"},      {U"hz", U"hertz"},
        {U"khz", U"kilohertz"},   {U"mhz", U"megahertz"},     {U"ghz", U"gigahertz"},
        {U"kw", U"kilowatts"},    {U"mph", U"miles per hour"}, {U"kph", U"kilometres per hour"},
        {U"ch", U"channel"}};  // not in Kitten: "5.1ch" surround sound
    // Units that are also words ("Line 2 In"): only in lower case.
    static const u32v kLowerOnly[] = {U"in", U"l", U"mi", U"min", U"ms"};
    // The regex alternation lists units longest first (a stable sort by length).
    static const std::vector<std::pair<u32v, u32v>> sorted = [] {
        std::vector<std::pair<u32v, u32v>> v(std::begin(kUnits), std::end(kUnits));
        std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
        return v;
    }();
    return Rewrite(s, [](u32v t, size_t i, size_t& end, u32& rep) {
        if (!IsDigit(t[i]) || !Boundary(t, i)) return false;
        size_t numberEnd = 0;
        u32v unitWord;
        size_t unitEnd = 0;
        EachNumberEnd(t, i, [&](size_t e) {
            for (int space = 1; space >= 0; --space) {
                size_t p = e;
                if (space) {
                    if (p < t.size() && IsSpace(t[p])) ++p;
                    else continue;
                }
                for (const auto& [unit, word] : sorted) {
                    if (p + unit.size() > t.size()) continue;
                    const u32v written = t.substr(p, unit.size());
                    if (Lower(written) != unit) continue;
                    if (written != unit && std::find(std::begin(kLowerOnly), std::end(kLowerOnly), unit) != std::end(kLowerOnly))
                        continue;
                    if (!Boundary(t, p + unit.size())) continue;
                    numberEnd = e;
                    unitWord = word;
                    unitEnd = p + unit.size();
                    return true;
                }
            }
            return false;
        });
        if (!numberEnd) return false;
        const u32v number = t.substr(i, numberEnd - i);
        u32 word(unitWord);
        const u32 plain = Remove(number, U",");
        if ((plain == U"1" || plain == U"1.0") && !word.empty() && word.back() == U's')
            word = Strip(word, U"s");  // rstrip("s"): only the end
        rep = DecimalWords(number) + U" " + word;
        end = unitEnd;
        return true;
    });
}

u32 Ordinals(u32v s) {
    return Rewrite(s, [](u32v t, size_t i, size_t& end, u32& rep) {
        if (!IsDigit(t[i]) || !Boundary(t, i)) return false;
        const size_t a = DigitRun(t, i);
        if (a + 2 > t.size()) return false;
        const u32 suffix = Lower(t.substr(a, 2));
        if (suffix != U"st" && suffix != U"nd" && suffix != U"rd" && suffix != U"th") return false;
        if (!Boundary(t, a + 2)) return false;
        long long n;
        if (!ParseInt(t.substr(i, a - i), n)) return false;
        rep = OrdinalWords(n);
        end = a + 2;
        return true;
    });
}

u32 Ranges(u32v s) {
    return Rewrite(s, [](u32v t, size_t i, size_t& end, u32& rep) {
        if (!IsDigit(t[i]) || !Boundary(t, i)) return false;
        const size_t a = DigitRun(t, i);
        size_t p = a;
        if (p < t.size() && IsSpace(t[p])) ++p;
        if (p >= t.size() || !Has(U"-–—", t[p])) return false;
        ++p;
        if (p < t.size() && IsSpace(t[p])) ++p;
        const size_t b = DigitRun(t, p);
        if (b == p || !Boundary(t, b)) return false;
        long long x, y;
        if (!ParseInt(t.substr(i, a - i), x) || !ParseInt(t.substr(p, b - p), y)) return false;
        rep = Card(x) + U" to " + Card(y);
        end = b;
        return true;
    });
}

u32 Numbers(u32v s) {
    // A minus sign before a digit, not inside a word or after a dot.
    u32 t;
    for (size_t i = 0; i < s.size(); ++i) {
        if ((s[i] == '-' || s[i] == U'−') && i + 1 < s.size() && IsDigit(s[i + 1]) &&
            (i == 0 || (!IsWordChar(s[i - 1]) && s[i - 1] != '.')))
            t += U"minus ";
        else
            t += s[i];
    }
    return Rewrite(t, [](u32v x, size_t i, size_t& end, u32& rep) {
        if (!IsDigit(x[i]) || !Boundary(x, i)) return false;
        // Not in Kitten: a decimal run into a word ("7.1Surround") is still a
        // decimal, not "seven. 1Surround".
        auto glued = [&](size_t e2) {
            return e2 < x.size() && IsLetter(x[e2]) && x.substr(i, e2 - i).find(U'.') != u32v::npos;
        };
        size_t e = EachNumberEnd(x, i, glued);
        const bool spaceAfter = e != 0;
        if (!e) e = EachNumberEnd(x, i, [&](size_t e2) { return Boundary(x, e2); });
        if (!e) return false;
        const u32v token = x.substr(i, e - i);
        long long n = 0;
        if (token.size() == 4 && AllDigits(token) && ParseInt(token, n) && n >= 1100 && n <= 2099)
            rep = YearWords(n);
        else
            rep = DecimalWords(token);
        if (spaceAfter) rep += U' ';
        end = e;
        return true;
    });
}

}  // namespace

std::u32string NormalizeText(std::u32string_view text) {
    u32 s = Normalized(text, NormalizationKC);
    ReplaceAll(s, U"’", U"'");
    ReplaceAll(s, U"‘", U"'");
    ReplaceAll(s, U"“", U"\"");
    ReplaceAll(s, U"”", U"\"");
    ReplaceAll(s, U"—", U" - ");
    ReplaceAll(s, U"–", U"-");
    ReplaceAll(s, U"…", U"...");
    // "vs" / "vs." -> versus
    s = Rewrite(s, [](u32v t, size_t i, size_t& end, u32& rep) {
        if (i + 2 > t.size() || !Boundary(t, i) || Lower(t.substr(i, 2)) != U"vs") return false;
        if (i + 3 <= t.size() && t[i + 2] == '.' && Boundary(t, i + 3)) end = i + 3;
        else if (Boundary(t, i + 2)) end = i + 2;
        else return false;
        rep = U"versus";
        return true;
    });
    s = Versions(s);
    s = Fractions(s);
    s = Magnitudes(s);
    s = Units(s);
    s = Ordinals(s);
    s = Ranges(s);
    static const std::pair<u32v, u32v> kSymbols[] = {
        {U"%", U" percent "},  {U"&", U" and "},       {U"@", U" at "},          {U"+", U" plus "},
        {U"=", U" equals "},   {U"×", U" times "}, {U"÷", U" divided by "}, {U"<", U" less than "},
        {U">", U" greater than "}, {U"~", U" about "}, {U"°", U" degrees "}, {U"€", U" euros "},
        {U"£", U" pounds "}, {U"¥", U" yen "}, {U"©", U" copyright "}, {U"™", U" trademark "},
        {U"§", U" section "}};
    for (const auto& [from, to] : kSymbols) ReplaceAll(s, from, to);
    s = Numbers(s);
    for (auto& c : s) {
        if (c == ':') c = ',';
        else if (Has(U"_*`^|\\/[]{}<>", c)) c = ' ';
    }
    // No space before . , ! ? ; and one after them.
    u32 t;
    for (size_t i = 0; i < s.size(); ++i) {
        if (IsSpace(s[i])) {
            size_t j = i;
            while (j < s.size() && IsSpace(s[j])) ++j;
            if (j < s.size() && Has(U".,!?;", s[j])) {
                i = j - 1;
                continue;
            }
        }
        t += s[i];
        if (Has(U".,!?;", s[i]) && i + 1 < s.size() && !IsSpace(s[i + 1]) && !Has(U"\"',.!?;", s[i + 1])) t += U' ';
    }
    // Collapse runs of whitespace.
    u32 out;
    for (size_t i = 0; i < t.size(); ++i) {
        if (IsSpace(t[i]) && i + 1 < t.size() && IsSpace(t[i + 1])) {
            size_t j = i;
            while (j < t.size() && IsSpace(t[j])) ++j;
            out += U' ';
            i = j - 1;
            continue;
        }
        out += t[i];
    }
    return StripSpace(out);
}

// ---------------------------------------------------------------------------
// misaki: subtokens and stress
// ---------------------------------------------------------------------------

namespace {

bool IsApostrophe(char32_t c) { return c == '\'' || c == U'‘' || c == U'’'; }

// One iteration of (?:\d?[,.]?\d) at p; returns its end or p if none.
size_t NumberPiece(u32v w, size_t p) {
    const size_t n = w.size();
    if (p < n && IsDigit(w[p])) {
        if (p + 2 < n && (w[p + 1] == ',' || w[p + 1] == '.') && IsDigit(w[p + 2])) return p + 3;
        if (p + 1 < n && IsDigit(w[p + 1])) return p + 2;
    }
    if (p + 1 < n && (w[p] == ',' || w[p] == '.') && IsDigit(w[p + 1])) return p + 2;
    if (p < n && IsDigit(w[p])) return p + 1;
    return p;
}

}  // namespace

std::vector<std::u32string> Subtokenize(std::u32string_view w) {
    std::vector<u32> out;
    const size_t n = w.size();
    size_t i = 0;
    while (i < n) {
        // ^['‘’]+
        if (i == 0 && IsApostrophe(w[0])) {
            size_t j = 0;
            while (j < n && IsApostrophe(w[j])) ++j;
            if (j == n) {  // also what ['‘’]+$ would take
                out.emplace_back(w);
                break;
            }
            out.emplace_back(w.substr(0, j));
            i = j;
            continue;
        }
        // \p{Lu}(?=\p{Lu}\p{Ll})
        if (IsUpper(w[i]) && i + 2 < n && IsUpper(w[i + 1]) && IsLower(w[i + 2])) {
            out.emplace_back(w.substr(i, 1));
            ++i;
            continue;
        }
        // (?:^-)?(?:\d?[,.]?\d)+
        {
            const size_t start = (i == 0 && w[0] == '-') ? 1 : i;
            size_t p = start;
            for (size_t q = NumberPiece(w, p); q > p; q = NumberPiece(w, p)) p = q;
            if (p > start) {
                out.emplace_back(w.substr(i, p - i));
                i = p;
                continue;
            }
        }
        // [-_]+
        if (w[i] == '-' || w[i] == '_') {
            size_t j = i;
            while (j < n && (w[j] == '-' || w[j] == '_')) ++j;
            out.emplace_back(w.substr(i, j - i));
            i = j;
            continue;
        }
        // ['‘’]{2,}
        if (IsApostrophe(w[i]) && i + 1 < n && IsApostrophe(w[i + 1])) {
            size_t j = i;
            while (j < n && IsApostrophe(w[j])) ++j;
            out.emplace_back(w.substr(i, j - i));
            i = j;
            continue;
        }
        // \p{L}*?(?:['‘’]\p{L})*?\p{Ll}(?=\p{Lu}): the shortest camelCase piece
        {
            size_t found = 0;
            for (size_t k = 0; i + k < n && !found; ++k) {
                if (k > 0 && !IsLetter(w[i + k - 1])) break;
                for (size_t m = 0;; ++m) {
                    const size_t pairStart = i + k + 2 * m;
                    if (m > 0 && !(IsApostrophe(w[pairStart - 2]) && IsLetter(w[pairStart - 1]))) break;
                    if (pairStart + 1 < n && IsLower(w[pairStart]) && IsUpper(w[pairStart + 1])) {
                        found = pairStart + 1;
                        break;
                    }
                    if (pairStart + 2 > n) break;
                }
            }
            if (found) {
                out.emplace_back(w.substr(i, found - i));
                i = found;
                continue;
            }
        }
        // \p{L}+(?:['‘’]\p{L})*
        if (IsLetter(w[i])) {
            size_t j = i;
            while (j < n && IsLetter(w[j])) ++j;
            while (j + 1 < n && IsApostrophe(w[j]) && IsLetter(w[j + 1])) j += 2;
            out.emplace_back(w.substr(i, j - i));
            i = j;
            continue;
        }
        // [^-_\p{L}'‘’\d]
        if (!IsApostrophe(w[i]) && !IsDigit(w[i])) {
            out.emplace_back(w.substr(i, 1));
            ++i;
            continue;
        }
        // ['‘’]+$
        if (IsApostrophe(w[i])) {
            size_t j = i;
            while (j < n && IsApostrophe(w[j])) ++j;
            if (j == n) {
                out.emplace_back(w.substr(i));
                break;
            }
        }
        ++i;  // nothing matches here: findall skips the character
    }
    return out;
}

namespace {

constexpr char32_t kPrimary = U'ˈ';    // ˈ
constexpr char32_t kSecondary = U'ˌ';  // ˌ
constexpr u32v kVowels = U"AIOQWYaiuæɑɒɔəɛɜɪʊʌᵻ";
constexpr u32v kConsonants = U"bdfhjklmnpstvwzðŋɡɹɾʃʒʤʧθ";
constexpr u32v kDiphthongs = U"AIOQWYʤʧ";
constexpr u32v kUsTaus = U"AIOWYiuæɑəɛɪɹʊʌ";
constexpr u32v kPuncts = U";:,.!?—…\"“”";
constexpr u32v kNonQuotePuncts = U";:,.!?—…";
constexpr u32v kSubtokenJunks = U"',-._‘’/";

bool HasStress(u32v ps) { return Has(ps, kPrimary) || Has(ps, kSecondary); }
bool HasVowel(u32v ps) {
    return std::any_of(ps.begin(), ps.end(), [](char32_t c) { return Has(kVowels, c); });
}

// Moves each stress mark to just before the vowel at or after it.
u32 Restress(u32v ps) {
    std::vector<std::pair<double, char32_t>> items;
    for (size_t i = 0; i < ps.size(); ++i) items.emplace_back(static_cast<double>(i), ps[i]);
    for (size_t i = 0; i < ps.size(); ++i) {
        if (ps[i] != kPrimary && ps[i] != kSecondary) continue;
        size_t j = i;
        while (j < ps.size() && !Has(kVowels, ps[j])) ++j;
        if (j < ps.size()) items[i].first = static_cast<double>(j) - 0.5;
    }
    std::sort(items.begin(), items.end());
    u32 out;
    for (const auto& item : items) out += item.second;
    return out;
}

int StressWeight(u32v ps) {
    int w = 0;
    for (char32_t c : ps) w += Has(kDiphthongs, c) ? 2 : 1;
    return w;
}

}  // namespace

std::u32string ApplyStress(std::u32string_view psv, std::optional<double> stress) {
    u32 ps(psv);
    if (!stress) return ps;
    const double s = *stress;
    if (s < -1) return Remove(ps, U"ˈˌ");
    if (s == -1 || ((s == 0 || s == -0.5) && Has(ps, kPrimary))) {
        ps = Remove(ps, U"ˌ");
        std::replace(ps.begin(), ps.end(), kPrimary, kSecondary);
        return ps;
    }
    if ((s == 0 || s == 0.5 || s == 1) && !HasStress(ps)) {
        if (!HasVowel(ps)) return ps;
        return Restress(u32(1, kSecondary) + ps);
    }
    if (s >= 1 && !Has(ps, kPrimary) && Has(ps, kSecondary)) {
        std::replace(ps.begin(), ps.end(), kSecondary, kPrimary);
        return ps;
    }
    if (s > 1 && !HasStress(ps)) {
        if (!HasVowel(ps)) return ps;
        return Restress(u32(1, kPrimary) + ps);
    }
    return ps;
}

// ---------------------------------------------------------------------------
// The pronouncer
// ---------------------------------------------------------------------------

namespace {

using Lexicon = Pronouncer::Lexicon;
using Entry = Pronouncer::Entry;
using Phon = std::optional<u32>;

struct Token {
    u32 text;
    std::string tag;
    u32 whitespace;
    Phon phonemes;
    Phon alias;
    bool isHead = true;
    bool prespace = false;
};

struct Context {
    std::optional<bool> futureVowel;
    bool futureTo = false;
};

bool InLexiconOrds(char32_t c) { return c == '\'' || c == '-' || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
bool AllLexiconOrds(u32v s) { return std::all_of(s.begin(), s.end(), InLexiconOrds); }

std::string ParentTag(const std::string& tag) {
    if (tag.rfind("VB", 0) == 0) return "VERB";
    if (tag.rfind("NN", 0) == 0) return "NOUN";
    if (tag.rfind("ADV", 0) == 0 || tag.rfind("RB", 0) == 0) return "ADV";
    if (tag.rfind("ADJ", 0) == 0 || tag.rfind("JJ", 0) == 0) return "ADJ";
    return tag;
}

bool ReadEntries(std::string_view text, Lexicon& out, bool grow) {
    json::Value doc;
    if (!json::Parse(text, doc) || !doc.IsObject()) return false;
    Lexicon d;
    d.reserve(doc.object.size() * 2);
    for (auto& [key, value] : doc.object) {
        Entry e;
        if (value.IsString()) {
            e.text = ToU32(value.string);
        } else if (value.IsObject()) {
            e.tagged = true;
            for (auto& [tag, v] : value.object)
                e.tags.emplace_back(tag, v.IsString() ? Phon(ToU32(v.string)) : std::nullopt);
        } else {
            continue;
        }
        d.emplace(ToU32(key), std::move(e));
    }
    if (grow) {
        // misaki's grow_dictionary: "monitor" also answers for "Monitor", and back.
        Lexicon extra;
        for (const auto& [k, v] : d) {
            if (k.size() < 2) continue;
            const u32 lower = Lower(k);
            if (k == lower) {
                const u32 cap = Capitalize(k);
                if (k != cap) extra.emplace(cap, v);
            } else if (k == Capitalize(lower)) {
                extra.emplace(lower, v);
            }
        }
        for (auto& [k, v] : extra) d.emplace(k, std::move(v));  // existing keys win
    }
    out = std::move(d);
    return true;
}

}  // namespace

struct Pronouncer::Impl {
    Lexicon golds, silvers;
    std::unordered_map<u32, u32> cmu;
    std::unordered_map<char32_t, int64_t> vocab;
    std::unique_ptr<TinyBart> bart;

    // ----- dictionary values -----

    static Phon Value(const Entry& e, const std::string& tag) {
        if (!e.tagged) return e.text;
        for (const auto& [t, v] : e.tags)
            if (t == tag) return v;
        for (const auto& [t, v] : e.tags)
            if (t == "DEFAULT") return v;
        return std::nullopt;
    }
    static bool HasTag(const Entry& e, const std::string& tag) {
        return std::any_of(e.tags.begin(), e.tags.end(), [&](const auto& p) { return p.first == tag; });
    }
    Phon Gold(u32v word) const {
        const auto it = golds.find(u32(word));
        if (it == golds.end()) return std::nullopt;
        return Value(it->second, "DEFAULT");
    }
    bool InGolds(u32v w) const { return golds.count(u32(w)) != 0; }
    bool InSilvers(u32v w) const { return silvers.count(u32(w)) != 0; }

    // ----- misaki Lexicon -----

    std::optional<std::pair<u32, int>> GetNNP(u32v word) const {
        u32 ps;
        for (char32_t c : word) {
            if (!IsLetter(c)) continue;
            const Phon letter = Gold(u32(1, Upper(c)));
            if (!letter) return std::nullopt;
            ps += *letter;
        }
        ps = ApplyStress(ps, 0.0);
        const size_t last = ps.rfind(kSecondary);
        if (last != u32::npos) ps[last] = kPrimary;
        return std::make_pair(ps, 3);
    }

    static bool IsSymbol(u32v w) { return w == U"%" || w == U"&" || w == U"+" || w == U"@"; }
    static u32v SymbolWord(u32v w) {
        if (w == U"%") return U"percent";
        if (w == U"&") return U"and";
        if (w == U"+") return U"plus";
        return U"at";
    }

    bool IsKnown(u32v word) const {
        if (InGolds(word) || IsSymbol(word) || InSilvers(word)) return true;
        if (!IsAlpha(word) || !AllLexiconOrds(word)) return false;
        if (word.size() == 1) return true;
        if (word == Upper(word) && InGolds(Lower(word))) return true;
        return word.substr(1) == Upper(word.substr(1));
    }

    Phon Lookup(u32 word, std::string tag, std::optional<double> stress, const Context* ctx) const {
        bool isNNP = false;
        if (word == Upper(word) && !InGolds(word)) {
            word = Lower(word);
            isNNP = tag == "NNP";
        }
        const Entry* entry = nullptr;
        if (auto it = golds.find(word); it != golds.end()) entry = &it->second;
        if (!entry && !isNNP)
            if (auto it = silvers.find(word); it != silvers.end()) entry = &it->second;
        Phon ps;
        if (entry) {
            if (entry->tagged) {
                if (ctx && !ctx->futureVowel && HasTag(*entry, "None")) tag = "None";
                else if (!HasTag(*entry, tag)) tag = ParentTag(tag);
                ps = Value(*entry, tag);
            } else {
                ps = entry->text;
            }
        }
        if (!ps || (isNNP && !Has(*ps, kPrimary))) {
            if (auto nnp = GetNNP(word)) return nnp->first;
        }
        if (!ps) return std::nullopt;
        return ApplyStress(*ps, stress);
    }

    Phon SpecialCase(const u32& word, const std::string& tag, std::optional<double> stress, const Context& ctx) const {
        if (IsSymbol(word)) return Lookup(u32(SymbolWord(word)), "", std::nullopt, &ctx);
        {
            const u32 inner = Strip(word, U".");
            const u32 letters = Remove(word, U".");
            if (Has(inner, U'.') && IsAlpha(letters)) {
                size_t longest = 0, run = 0;
                for (char32_t c : word) {
                    if (c == '.') run = 0;
                    else longest = std::max(longest, ++run);
                }
                if (longest < 3) {
                    if (auto nnp = GetNNP(word)) return nnp->first;
                    return std::nullopt;
                }
            }
        }
        if (word == U"a" || word == U"A") return tag == "DT" ? u32(U"ɐ") : u32(U"ˈA");
        if (word == U"am" || word == U"Am" || word == U"AM") {
            if (tag.rfind("NN", 0) == 0) {
                if (auto nnp = GetNNP(word)) return nnp->first;
                return std::nullopt;
            }
            if (!ctx.futureVowel || word != U"am" || (stress && *stress > 0)) return Gold(U"am");
            return u32(U"ɐm");
        }
        if (word == U"an" || word == U"An" || word == U"AN") {
            if (word == U"AN" && tag.rfind("NN", 0) == 0) {
                if (auto nnp = GetNNP(word)) return nnp->first;
                return std::nullopt;
            }
            return u32(U"ɐn");
        }
        if (word == U"I" && tag == "PRP") return u32(U"ˌI");
        if ((word == U"by" || word == U"By" || word == U"BY") && ParentTag(tag) == "ADV") return u32(U"bˈI");
        if (word == U"to" || word == U"To" || (word == U"TO" && (tag == "TO" || tag == "IN"))) {
            if (!ctx.futureVowel) return Gold(U"to");
            return *ctx.futureVowel ? u32(U"tʊ") : u32(U"tə");
        }
        if (word == U"in" || word == U"In" || (word == U"IN" && tag != "NNP")) {
            const bool stressed = !ctx.futureVowel || tag != "IN";
            return (stressed ? u32(1, kPrimary) : u32()) + U"ɪn";
        }
        if (word == U"the" || word == U"The" || (word == U"THE" && tag == "DT"))
            return (ctx.futureVowel && *ctx.futureVowel) ? u32(U"ði") : u32(U"ðə");
        if (tag == "IN" && (Lower(word) == U"vs" || Lower(word) == U"vs."))
            return Lookup(U"versus", "", std::nullopt, &ctx);
        if (word == U"used" || word == U"Used" || word == U"USED") {
            const auto it = golds.find(U"used");
            if (it == golds.end()) return std::nullopt;
            if ((tag == "VBD" || tag == "JJ") && ctx.futureTo) return Value(it->second, "VBD");
            return Value(it->second, "DEFAULT");
        }
        return std::nullopt;
    }

    static u32 S(const u32& stem) {
        if (stem.empty()) return stem;
        if (Has(U"ptkfθ", stem.back())) return stem + U"s";
        if (Has(U"szʃʒʧʤ", stem.back())) return stem + U"ᵻz";
        return stem + U"z";
    }
    static u32 Ed(const u32& stem) {
        if (stem.empty()) return stem;
        if (Has(U"pkfθʃsʧ", stem.back())) return stem + U"t";
        if (stem.back() == 'd') return stem + U"ᵻd";
        if (stem.back() != 't') return stem + U"d";
        if (stem.size() < 2) return stem + U"ɪd";
        if (Has(kUsTaus, stem[stem.size() - 2])) return stem.substr(0, stem.size() - 1) + U"ɾᵻd";
        return stem + U"ᵻd";
    }
    static Phon Ing(const u32& stem) {
        if (stem.empty()) return std::nullopt;
        if (stem.size() > 1 && stem.back() == 't' && Has(kUsTaus, stem[stem.size() - 2]))
            return stem.substr(0, stem.size() - 1) + U"ɾɪŋ";
        return stem + U"ɪŋ";
    }

    Phon StemS(const u32& word, const std::string& tag, std::optional<double> stress, const Context* ctx) const {
        if (word.size() < 3 || word.back() != 's') return std::nullopt;
        u32 stem;
        if (!EndsWith(word, U"ss") && IsKnown(u32v(word).substr(0, word.size() - 1))) {
            stem = word.substr(0, word.size() - 1);
        } else if ((EndsWith(word, U"'s") || (word.size() > 4 && EndsWith(word, U"es") && !EndsWith(word, U"ies"))) &&
                   IsKnown(u32v(word).substr(0, word.size() - 2))) {
            stem = word.substr(0, word.size() - 2);
        } else if (word.size() > 4 && EndsWith(word, U"ies") && IsKnown(word.substr(0, word.size() - 3) + U"y")) {
            stem = word.substr(0, word.size() - 3) + U"y";
        } else {
            return std::nullopt;
        }
        const Phon ps = Lookup(stem, tag, stress, ctx);
        if (!ps) return std::nullopt;
        return S(*ps);
    }

    Phon StemEd(const u32& word, const std::string& tag, std::optional<double> stress, const Context* ctx) const {
        if (word.size() < 4 || word.back() != 'd') return std::nullopt;
        u32 stem;
        if (!EndsWith(word, U"dd") && IsKnown(u32v(word).substr(0, word.size() - 1)))
            stem = word.substr(0, word.size() - 1);
        else if (word.size() > 4 && EndsWith(word, U"ed") && !EndsWith(word, U"eed") &&
                 IsKnown(u32v(word).substr(0, word.size() - 2)))
            stem = word.substr(0, word.size() - 2);
        else
            return std::nullopt;
        const Phon ps = Lookup(stem, tag, stress, ctx);
        if (!ps) return std::nullopt;
        return Ed(*ps);
    }

    Phon StemIng(const u32& word, const std::string& tag, std::optional<double> stress, const Context* ctx) const {
        if (word.size() < 5 || !EndsWith(word, U"ing")) return std::nullopt;
        u32 stem;
        const u32 base = word.substr(0, word.size() - 3);
        auto doubled = [&] {
            // ([bcdgklmnprstvxz])\1ing$ or cking$
            if (EndsWith(word, U"cking")) return true;
            const size_t n = word.size();
            return n >= 5 && word[n - 4] == word[n - 5] && Has(U"bcdgklmnprstvxz", word[n - 4]);
        };
        if (word.size() > 5 && IsKnown(base)) stem = base;
        else if (IsKnown(base + U"e")) stem = base + U"e";
        else if (word.size() > 5 && doubled() && IsKnown(u32v(word).substr(0, word.size() - 4)))
            stem = word.substr(0, word.size() - 4);
        else
            return std::nullopt;
        const Phon ps = Lookup(stem, tag, stress, ctx);
        if (!ps) return std::nullopt;
        return Ing(*ps);
    }

    Phon GetWord(u32 word, const std::string& tag, std::optional<double> stress, const Context& ctx) const {
        if (Phon ps = SpecialCase(word, tag, stress, ctx)) return ps;
        const u32 wl = Lower(word);
        if (word.size() > 1 && IsAlpha(Remove(word, U"'")) && word != wl && (tag != "NNP" || word.size() > 7) &&
            !InGolds(word) && !InSilvers(word) &&
            (word == Upper(word) || u32v(word).substr(1) == Lower(u32v(word).substr(1))) &&
            (InGolds(wl) || InSilvers(wl) || StemS(wl, tag, stress, &ctx) || StemEd(wl, tag, stress, &ctx) ||
             StemIng(wl, tag, stress, &ctx)))
            word = wl;
        if (IsKnown(word)) return Lookup(word, tag, stress, &ctx);
        if (EndsWith(word, U"s'") && IsKnown(word.substr(0, word.size() - 2) + U"'s"))
            return Lookup(word.substr(0, word.size() - 2) + U"'s", tag, stress, &ctx);
        if (EndsWith(word, U"'") && IsKnown(u32v(word).substr(0, word.size() - 1)))
            return Lookup(word.substr(0, word.size() - 1), tag, stress, &ctx);
        if (Phon s = StemS(word, tag, stress, &ctx)) return s;
        if (Phon ed = StemEd(word, tag, stress, &ctx)) return ed;
        if (Phon ing = StemIng(word, tag, stress ? stress : std::optional<double>(0.5), &ctx)) return ing;
        return std::nullopt;
    }

    static bool IsNumber(u32v word, bool isHead) {
        if (std::none_of(word.begin(), word.end(), [](char32_t c) { return IsDigit(c); })) return false;
        static const u32v kSuffixes[] = {U"ing", U"'d", U"ed", U"'s", U"st", U"nd", U"rd", U"th", U"s"};
        for (u32v s : kSuffixes)
            if (EndsWith(word, s)) {
                word = word.substr(0, word.size() - s.size());
                break;
            }
        for (size_t i = 0; i < word.size(); ++i) {
            const char32_t c = word[i];
            if (!(IsDigit(c) || c == ',' || c == '.' || (isHead && i == 0 && c == '-'))) return false;
        }
        return true;
    }

    Phon GetNumber(u32 word, bool isHead) const {
        u32 suffix;
        {
            size_t p = word.size();
            while (p > 0 && ((word[p - 1] >= 'a' && word[p - 1] <= 'z') || word[p - 1] == '\'')) --p;
            suffix = word.substr(p);
            word = word.substr(0, p);
        }
        std::vector<u32> result;
        auto look = [&](u32v w, std::optional<double> stress) {
            const Phon ps = Lookup(u32(w), "", stress, nullptr);
            result.push_back(ps ? *ps : u32());
        };
        if (!word.empty() && word[0] == '-') {
            look(U"minus", std::nullopt);
            word = word.substr(1);
        }
        auto extend = [&](const u32& words) {
            // re.split(r'[^a-z]+'): the words, empty pieces included
            size_t start = 0;
            for (size_t i = 0; i <= words.size(); ++i) {
                if (i < words.size() && words[i] >= 'a' && words[i] <= 'z') continue;
                if (i < words.size() && i > start) {
                    // inside a run of separators
                }
                const u32 w = words.substr(start, i - start);
                if (i == words.size() || !(words[i] >= 'a' && words[i] <= 'z')) {
                    if (w != U"and") look(w, w == U"point" ? std::optional<double>(-2) : std::nullopt);
                    size_t j = i;
                    while (j < words.size() && !(words[j] >= 'a' && words[j] <= 'z')) ++j;
                    if (j == words.size() && i < words.size()) {
                        // trailing separators produce one more (empty) piece
                        look(U"", std::nullopt);
                    }
                    start = j;
                    i = j == words.size() ? words.size() : j - 1;
                    if (j == words.size()) break;
                }
            }
        };
        auto extendNumber = [&](u32v digits) {
            long long n = 0;
            if (ParseInt(Remove(digits, U","), n)) extend(CardinalWords(n));
        };
        const bool ordinal = suffix == U"st" || suffix == U"nd" || suffix == U"rd" || suffix == U"th";
        long long n = 0;
        if (AllDigits(word) && ordinal && ParseInt(word, n)) {
            extend(OrdinalWords(n));
        } else if (result.empty() && word.size() == 4 && AllDigits(word) && ParseInt(word, n)) {
            extend(YearWords(n));
        } else if (!isHead && !Has(word, U'.')) {
            const u32 num = Remove(word, U",");
            if (num.empty()) return std::nullopt;
            if (num[0] == '0' || num.size() > 3) {
                for (char32_t c : num) extendNumber(u32(1, c));
            } else if (num.size() == 3 && !EndsWith(num, U"00")) {
                extendNumber(num.substr(0, 1));
                if (num[1] == '0') {
                    look(U"O", -2.0);
                    extendNumber(num.substr(2, 1));
                } else {
                    extendNumber(num.substr(1));
                }
            } else {
                extendNumber(num);
            }
        } else if (std::count(word.begin(), word.end(), U'.') > 1 || !isHead) {
            const u32 plain = Remove(word, U",");
            size_t start = 0;
            while (start <= plain.size()) {
                size_t dot = plain.find(U'.', start);
                if (dot == u32::npos) dot = plain.size();
                const u32 part = plain.substr(start, dot - start);
                if (!part.empty()) {
                    const bool spell =
                        part[0] == '0' ||
                        (part.size() != 2 && std::any_of(part.begin() + 1, part.end(), [](char32_t c) { return c != '0'; }));
                    if (spell)
                        for (char32_t c : part) extendNumber(u32(1, c));
                    else
                        extendNumber(part);
                }
                start = dot + 1;
            }
        } else {
            const u32 plain = Remove(word, U",");
            if (!Has(plain, U'.')) {
                if (!ParseInt(plain, n)) return std::nullopt;
                extend(ordinal ? OrdinalWords(n) : CardinalWords(n));
            } else {
                // A decimal: "point" then the digits one by one.
                const size_t dot = plain.find(U'.');
                u32 words;
                if (dot == 0) {
                    words = U"point";
                } else {
                    if (!ParseInt(u32v(plain).substr(0, dot), n)) return std::nullopt;
                    words = CardinalWords(n) + U" point";
                }
                for (char32_t c : u32v(plain).substr(dot + 1))
                    if (IsDigit(c)) words += U" " + CardinalWords(c - '0');
                extend(words);
            }
        }
        if (result.empty()) return std::nullopt;
        u32 ps;
        for (size_t i = 0; i < result.size(); ++i) {
            if (i) ps += U' ';
            ps += result[i];
        }
        if (suffix == U"s" || suffix == U"'s") return S(ps);
        if (suffix == U"ed" || suffix == U"'d") return Ed(ps);
        if (suffix == U"ing") return Ing(ps);
        return ps;
    }

    Phon LexiconCall(const Token& tk, const Context& ctx) const {
        u32 word = tk.alias ? *tk.alias : tk.text;
        std::replace(word.begin(), word.end(), U'‘', U'\'');
        std::replace(word.begin(), word.end(), U'’', U'\'');
        std::optional<double> stress;
        if (word != Lower(word)) stress = word == Upper(word) ? 2.0 : 0.5;
        if (Phon ps = GetWord(word, tk.tag, stress, ctx)) return ps;
        if (IsNumber(word, tk.isHead)) return GetNumber(word, tk.isHead);
        return std::nullopt;
    }

    // ----- KittenTTS's fallback: CMUdict, then the BART -----

    Phon Cmu(const u32& word) const {
        const u32 w = Lower(word);
        if (auto it = cmu.find(w); it != cmu.end()) return it->second;
        if (EndsWith(w, U"'s"))
            if (auto it = cmu.find(w.substr(0, w.size() - 2)); it != cmu.end()) return S(it->second);
        return std::nullopt;
    }

    u32 FallbackWord(const u32& word) const {
        Phon ps = Cmu(word);
        if (!ps && Has(word, U'-')) {
            u32 out;
            size_t start = 0;
            while (start <= word.size()) {
                size_t dash = word.find(U'-', start);
                if (dash == u32::npos) dash = word.size();
                if (dash > start) {
                    if (!out.empty()) out += U' ';
                    out += FallbackWord(word.substr(start, dash - start));
                }
                start = dash + 1;
            }
            return out;
        }
        if (ps && !ps->empty()) return *ps;
        if (!bart) return {};
        u32 guess = bart->Run(word);
        std::replace(guess.begin(), guess.end(), U'ɾ', U'T');
        std::replace(guess.begin(), guess.end(), U'ʔ', U't');
        return guess;
    }

    Phon Fallback(const Token& tk) const {
        static const std::pair<char32_t, u32v> kTranslit[] = {
            {U'ø', U"o"},  {U'Ø', U"O"},  {U'ß', U"ss"}, {U'æ', U"ae"}, {U'Æ', U"AE"},
            {U'œ', U"oe"}, {U'Œ', U"OE"}, {U'ł', U"l"},  {U'Ł', U"L"},  {U'đ', U"d"},
            {U'Đ', U"D"},  {U'’', U"'"}};
        u32 t;
        for (char32_t c : tk.text) {
            bool replaced = false;
            for (const auto& [from, to] : kTranslit)
                if (c == from) {
                    t += to;
                    replaced = true;
                    break;
                }
            if (!replaced) t += c;
        }
        t = Normalized(t, NormalizationKD);
        u32 plain;
        for (char32_t c : t) {
            const bool combining = (c >= 0x300 && c <= 0x36F) || (c >= 0x1AB0 && c <= 0x1AFF) ||
                                   (c >= 0x1DC0 && c <= 0x1DFF) || (c >= 0x20D0 && c <= 0x20FF) ||
                                   (c >= 0xFE20 && c <= 0xFE2F);
            if (!combining) plain += c;
        }
        static const u32v kDigits[] = {U"zero", U"one", U"two",   U"three", U"four",
                                       U"five", U"six", U"seven", U"eight", U"nine"};
        auto isGrapheme = [](char32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || Has(U"'-.", c); };
        std::vector<u32> out;
        for (size_t i = 0; i < plain.size();) {
            if (IsDigit(plain[i])) {
                size_t j = i;
                u32 piece;
                while (j < plain.size() && IsDigit(plain[j])) {
                    if (!piece.empty()) piece += U' ';
                    piece += FallbackWord(u32(kDigits[plain[j] - '0']));
                    ++j;
                }
                out.push_back(piece);
                i = j;
            } else if (isGrapheme(plain[i])) {
                size_t j = i;
                while (j < plain.size() && isGrapheme(plain[j])) ++j;
                const u32 letters = Strip(u32v(plain).substr(i, j - i), U"'-.");
                if (!letters.empty()) out.push_back(FallbackWord(letters));
                i = j;
            } else {
                ++i;  // something it can't say
            }
        }
        u32 ps;
        for (const auto& p : out) {
            if (p.empty()) continue;
            if (!ps.empty()) ps += U' ';
            ps += p;
        }
        if (ps.empty()) return std::nullopt;
        return ps;
    }

    // ----- misaki G2P -----

    static std::string PunctTag(char32_t c, bool opening) {
        switch (c) {
            case '(': case '[': case '{': return "-LRB-";
            case ')': case ']': case '}': return "-RRB-";
            case ',': return ",";
            case '.': case '!': case '?': case U'…': return ".";
            case ':': case ';': return ":";
            case '"': case '\'': return opening ? "``" : "''";
            case U'“': case U'‘': return "``";
            case U'”': case U'’': return "''";
            case '-': return "HYPH";
            default: return "NFP";
        }
    }

    // spaCy's tag for a word, as it comes out for device names: proper nouns
    // mostly, and the usual small words.
    static std::string WordTag(const u32& w, bool last) {
        if (std::any_of(w.begin(), w.end(), [](char32_t c) { return IsDigit(c); }) &&
            std::all_of(w.begin(), w.end(), [](char32_t c) { return IsDigit(c) || c == ',' || c == '.'; }))
            return "CD";
        static const std::pair<u32v, const char*> kSmall[] = {
            {U"and", "CC"},  {U"or", "CC"},   {U"but", "CC"},   {U"plus", "CC"},  {U"to", "TO"},
            {U"of", "IN"},   {U"in", "IN"},   {U"on", "IN"},    {U"at", "IN"},    {U"for", "IN"},
            {U"with", "IN"}, {U"from", "IN"}, {U"by", "IN"},    {U"into", "IN"},  {U"via", "IN"},
            {U"the", "DT"},  {U"a", "DT"},    {U"an", "DT"},    {U"no", "DT"},    {U"this", "DT"},
            {U"that", "DT"}, {U"my", "PRP$"}, {U"your", "PRP$"}, {U"our", "PRP$"}, {U"their", "PRP$"},
            {U"his", "PRP$"}, {U"her", "PRP$"}, {U"out", "RP"}, {U"off", "RP"},   {U"up", "RP"}};
        const u32 lower = Lower(w);
        const bool title = w == Capitalize(w);
        if (w == lower || title) {
            for (const auto& [word, tag] : kSmall)
                if (lower == word) {
                    if (lower == U"a" && title && last) return "NNP";  // "Speaker A"
                    return tag;
                }
        }
        if (w == lower) {
            static const u32v kNumberWords[] = {
                U"zero",    U"one",     U"two",       U"three",    U"four",     U"five",     U"six",
                U"seven",   U"eight",   U"nine",      U"ten",      U"eleven",   U"twelve",   U"thirteen",
                U"fourteen", U"fifteen", U"sixteen",  U"seventeen", U"eighteen", U"nineteen", U"twenty",
                U"thirty",  U"forty",   U"fifty",     U"sixty",    U"seventy",  U"eighty",   U"ninety",
                U"hundred", U"thousand", U"million",  U"billion",  U"trillion"};
            for (u32v n : kNumberWords)
                if (lower == n) return "CD";
            return "NN";
        }
        return "NNP";
    }

    static std::vector<Token> SpacyTokens(u32v text) {
        std::vector<Token> tokens;
        static constexpr u32v kPrefix = U"([{\"“‘'¿¡«";
        static constexpr u32v kSuffix = U")]}\"”’'.,!?:;…»";
        std::vector<std::pair<u32, bool>> chunks;  // text, space after
        for (size_t i = 0; i < text.size();) {
            if (IsSpace(text[i])) {
                ++i;
                continue;
            }
            size_t j = i;
            while (j < text.size() && !IsSpace(text[j])) ++j;
            chunks.emplace_back(u32(text.substr(i, j - i)), j < text.size());
            i = j;
        }
        for (size_t c = 0; c < chunks.size(); ++c) {
            const u32& chunk = chunks[c].first;
            const u32 space = chunks[c].second ? u32(U" ") : u32();
            size_t a = 0, b = chunk.size();
            std::vector<Token> pre, suf;
            while (b - a > 1 && Has(kPrefix, chunk[a])) {
                pre.push_back({u32(1, chunk[a]), PunctTag(chunk[a], true), U""});
                ++a;
            }
            while (b - a > 1 && Has(kSuffix, chunk[b - 1])) {
                suf.insert(suf.begin(), Token{u32(1, chunk[b - 1]), PunctTag(chunk[b - 1], false), U""});
                --b;
            }
            for (auto& t : pre) tokens.push_back(t);
            const u32 middle = chunk.substr(a, b - a);
            Token word{middle, "", suf.empty() ? space : u32()};
            if (middle.size() == 1 && (Has(kPrefix, middle[0]) || Has(kSuffix, middle[0]) || middle[0] == '-'))
                word.tag = PunctTag(middle[0], c + 1 < chunks.size());
            else
                word.tag = WordTag(middle, c + 1 == chunks.size());
            tokens.push_back(word);
            for (size_t k = 0; k < suf.size(); ++k) {
                if (k + 1 == suf.size()) suf[k].whitespace = space;
                tokens.push_back(suf[k]);
            }
        }
        return tokens;
    }

    using Word = std::vector<Token>;  // one token, or a group with no spaces between

    static bool IsPunctTag(const std::string& tag) {
        static const char* const kTags[] = {".", ",", "-LRB-", "-RRB-", "``", "\"\"", "''", ":", "$", "#", "NFP"};
        return std::any_of(std::begin(kTags), std::end(kTags), [&](const char* t) { return tag == t; });
    }

    // misaki's retokenize: subtokens, grouped while no space separates them.
    // `single[i]` says whether words[i] stands alone (not a list).
    static void Retokenize(const std::vector<Token>& tokens, std::vector<Word>& words, std::vector<bool>& single) {
        for (const Token& token : tokens) {
            std::vector<Token> tks;
            if (!token.alias && !token.phonemes) {
                for (const u32& t : Subtokenize(token.text)) tks.push_back({t, token.tag, U""});
            } else {
                tks.push_back(token);
            }
            if (tks.empty()) continue;
            tks.back().whitespace = token.whitespace;
            for (size_t j = 0; j < tks.size(); ++j) {
                Token& tk = tks[j];
                if (tk.alias || tk.phonemes) {
                } else if (tk.tag == ":" && (tk.text == U"-" || tk.text == U"–")) {
                    tk.phonemes = U"—";
                } else if (IsPunctTag(tk.tag) &&
                           !std::all_of(tk.text.begin(), tk.text.end(), [](char32_t c) {
                               const char32_t l = Lower(c);
                               return l >= 'a' && l <= 'z';
                           })) {
                    if (tk.tag == "-LRB-") tk.phonemes = U"(";
                    else if (tk.tag == "-RRB-") tk.phonemes = U")";
                    else if (tk.tag == "``") tk.phonemes = U"“";
                    else if (tk.tag == "\"\"" || tk.tag == "''") tk.phonemes = U"”";
                    else {
                        u32 p;
                        for (char32_t c : tk.text)
                            if (Has(kPuncts, c)) p += c;
                        tk.phonemes = p;
                    }
                } else if (j > 0 && j + 1 < tks.size() && tk.text == U"2" && !tks[j - 1].text.empty() &&
                           !tks[j + 1].text.empty() && IsLetter(tks[j - 1].text.back()) &&
                           IsLetter(tks[j + 1].text.front())) {
                    tk.alias = U"to";
                }
                if (tk.alias || tk.phonemes) {
                    words.push_back({tk});
                    single.push_back(true);
                } else if (!words.empty() && !single.back() && words.back().back().whitespace.empty()) {
                    tk.isHead = false;
                    words.back().push_back(tk);
                } else {
                    words.push_back({tk});
                    single.push_back(!tk.whitespace.empty());
                }
            }
        }
        for (size_t i = 0; i < words.size(); ++i)
            if (words[i].size() == 1) single[i] = true;
    }

    static Token Merge(const std::vector<Token>& tokens, size_t from, size_t to, const Phon& unk) {
        Token m;
        for (size_t i = from; i < to; ++i) {
            m.text += tokens[i].text;
            if (i + 1 < to) m.text += tokens[i].whitespace;
        }
        int best = -1;
        for (size_t i = from; i < to; ++i) {
            int weight = 0;
            for (char32_t c : tokens[i].text) weight += c == Lower(c) ? 1 : 2;
            if (weight > best) {
                best = weight;
                m.tag = tokens[i].tag;
            }
        }
        m.whitespace = tokens[to - 1].whitespace;
        if (unk) {
            u32 ps;
            for (size_t i = from; i < to; ++i) {
                const Token& tk = tokens[i];
                if (tk.prespace && !ps.empty() && !IsSpace(ps.back()) && tk.phonemes && !tk.phonemes->empty()) ps += U' ';
                ps += tk.phonemes ? *tk.phonemes : *unk;
            }
            m.phonemes = ps;
        }
        m.isHead = tokens[from].isHead;
        m.prespace = tokens[from].prespace;
        return m;
    }

    static Context TokenContext(const Context& ctx, const Phon& ps, const Token& token) {
        Context next;
        next.futureVowel = ctx.futureVowel;
        if (ps && !ps->empty()) {
            for (char32_t c : *ps) {
                if (Has(kVowels, c) || Has(kConsonants, c) || Has(kNonQuotePuncts, c)) {
                    next.futureVowel = Has(kNonQuotePuncts, c) ? std::nullopt : std::optional<bool>(Has(kVowels, c));
                    break;
                }
            }
        }
        next.futureTo = token.text == U"to" || token.text == U"To" ||
                        (token.text == U"TO" && (token.tag == "TO" || token.tag == "IN"));
        return next;
    }

    static void ResolveTokens(std::vector<Token>& tokens) {
        u32 text;
        for (size_t i = 0; i < tokens.size(); ++i) {
            text += tokens[i].text;
            if (i + 1 < tokens.size()) text += tokens[i].whitespace;
        }
        std::set<int> kinds;
        for (char32_t c : text)
            if (!Has(kSubtokenJunks, c)) kinds.insert(IsLetter(c) ? 0 : IsDigit(c) ? 1 : 2);
        const bool prespace = Has(text, U' ') || Has(text, U'/') || kinds.size() > 1;
        for (size_t i = 0; i < tokens.size(); ++i) {
            Token& tk = tokens[i];
            if (!tk.phonemes) {
                if (i + 1 == tokens.size() && tk.text.size() == 1 && Has(kNonQuotePuncts, tk.text[0]))
                    tk.phonemes = tk.text;
                else if (std::all_of(tk.text.begin(), tk.text.end(), [](char32_t c) { return Has(kSubtokenJunks, c); }))
                    tk.phonemes = U"";
            } else if (i > 0) {
                tk.prespace = prespace;
            }
        }
        if (prespace) return;
        struct Index {
            bool primary;
            int weight;
            size_t i;
            bool operator<(const Index& o) const {
                if (primary != o.primary) return !primary;
                if (weight != o.weight) return weight < o.weight;
                return i < o.i;
            }
        };
        std::vector<Index> indices;
        for (size_t i = 0; i < tokens.size(); ++i)
            if (tokens[i].phonemes && !tokens[i].phonemes->empty())
                indices.push_back({Has(*tokens[i].phonemes, kPrimary), StressWeight(*tokens[i].phonemes), i});
        if (indices.size() == 2 && tokens[indices[0].i].text.size() == 1) {
            Token& tk = tokens[indices[1].i];
            tk.phonemes = ApplyStress(*tk.phonemes, -0.5);
            return;
        }
        size_t primaries = 0;
        for (const auto& x : indices) primaries += x.primary ? 1 : 0;
        if (indices.size() < 2 || primaries <= (indices.size() + 1) / 2) return;
        std::sort(indices.begin(), indices.end());
        indices.resize(indices.size() / 2);
        for (const auto& x : indices) tokens[x.i].phonemes = ApplyStress(*tokens[x.i].phonemes, -0.5);
    }

    u32 Misaki(u32v text) const {
        const std::vector<Token> tokens = SpacyTokens(StripSpace(text));
        std::vector<Word> words;
        std::vector<bool> single;
        Retokenize(tokens, words, single);
        Context ctx;
        for (size_t idx = words.size(); idx-- > 0;) {
            Word& w = words[idx];
            if (single[idx]) {
                Token& tk = w[0];
                if (!tk.phonemes) tk.phonemes = LexiconCall(tk, ctx);
                if (!tk.phonemes) tk.phonemes = Fallback(tk);
                ctx = TokenContext(ctx, tk.phonemes, tk);
                continue;
            }
            size_t left = 0, right = w.size();
            bool shouldFallback = false;
            while (left < right) {
                const bool blocked = std::any_of(w.begin() + static_cast<ptrdiff_t>(left),
                                                 w.begin() + static_cast<ptrdiff_t>(right),
                                                 [](const Token& t) { return t.alias || t.phonemes; });
                Phon ps;
                Token merged;
                if (!blocked) {
                    merged = Merge(w, left, right, std::nullopt);
                    ps = LexiconCall(merged, ctx);
                }
                if (ps) {
                    w[left].phonemes = ps;
                    for (size_t x = left + 1; x < right; ++x) w[x].phonemes = U"";
                    ctx = TokenContext(ctx, ps, merged);
                    right = left;
                    left = 0;
                } else if (left + 1 < right) {
                    ++left;
                } else {
                    --right;
                    Token& tk = w[right];
                    if (!tk.phonemes) {
                        if (std::all_of(tk.text.begin(), tk.text.end(), [](char32_t c) { return Has(kSubtokenJunks, c); })) {
                            tk.phonemes = U"";
                        } else {
                            shouldFallback = true;
                            break;
                        }
                    }
                    left = 0;
                }
            }
            if (shouldFallback) {
                const Token merged = Merge(w, 0, w.size(), std::nullopt);
                w[0].phonemes = Fallback(merged);
                for (size_t x = 1; x < w.size(); ++x) w[x].phonemes = U"";
            } else {
                ResolveTokens(w);
            }
        }
        u32 result;
        for (size_t idx = 0; idx < words.size(); ++idx) {
            Token tk = single[idx] ? words[idx][0] : Merge(words[idx], 0, words[idx].size(), u32());
            u32 ps = tk.phonemes ? *tk.phonemes : u32();
            std::replace(ps.begin(), ps.end(), U'ɾ', U'T');
            std::replace(ps.begin(), ps.end(), U'ʔ', U't');
            result += ps + tk.whitespace;
        }
        return result;
    }
};

Pronouncer::Pronouncer() : m(std::make_unique<Impl>()) {}
Pronouncer::~Pronouncer() = default;

bool ReadWholeFile(const std::wstring& path, std::string& out) {
    out.clear();
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(file, &size) && size.QuadPart < (1LL << 31);
    if (ok) {
        out.resize(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        size_t done = 0;
        while (ok && done < out.size()) {
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(out.size() - done, 1 << 24));
            ok = ReadFile(file, out.data() + done, chunk, &read, nullptr) && read > 0;
            done += read;
        }
    }
    CloseHandle(file);
    return ok;
}

static bool LoadVocab(std::string_view text, std::unordered_map<char32_t, int64_t>& vocab) {
    json::Value doc;
    if (!json::Parse(text, doc) || !doc.IsObject()) return false;
    vocab.clear();
    for (const auto& [key, value] : doc.object) {
        const u32 symbol = ToU32(key);
        // English uses the v1 symbol set: without U+0289 (ʉ).
        if (symbol.size() == 1 && value.IsNumber() && symbol[0] != U'ʉ')
            vocab[symbol[0]] = static_cast<int64_t>(value.number);
    }
    return !vocab.empty();
}

static bool LoadCmu(std::string_view text, std::unordered_map<u32, u32>& cmu) {
    json::Value doc;
    if (!json::Parse(text, doc) || !doc.IsObject()) return false;
    cmu.clear();
    cmu.reserve(doc.object.size());
    for (const auto& [key, value] : doc.object)
        if (value.IsString()) cmu.emplace(ToU32(key), ToU32(value.string));
    return true;
}

bool Pronouncer::LoadFromText(std::string_view gold, std::string_view silver, std::string_view cmu,
                              std::string_view vocab) {
    return ReadEntries(gold, m->golds, true) && ReadEntries(silver, m->silvers, true) && LoadCmu(cmu, m->cmu) &&
           LoadVocab(vocab, m->vocab);
}

bool Pronouncer::Load(const std::wstring& dir, std::wstring* error) {
    auto fail = [&](const wchar_t* file) {
        if (error) *error = std::wstring(L"Couldn't read ") + file;
        return false;
    };
    std::string text;
    if (!ReadWholeFile(dir + L"\\us_gold.json", text) || !ReadEntries(text, m->golds, true)) return fail(L"us_gold.json");
    if (!ReadWholeFile(dir + L"\\us_silver.json", text) || !ReadEntries(text, m->silvers, true))
        return fail(L"us_silver.json");
    if (!ReadWholeFile(dir + L"\\cmu_misaki_us.json", text) || !LoadCmu(text, m->cmu)) return fail(L"cmu_misaki_us.json");
    if (!ReadWholeFile(dir + L"\\vocab.json", text) || !LoadVocab(text, m->vocab)) return fail(L"vocab.json");
    m->bart = std::make_unique<TinyBart>();
    if (!m->bart->Load(dir + L"\\g2p_bart.safetensors")) {
        m->bart.reset();
        return fail(L"g2p_bart.safetensors");
    }
    return true;
}

std::u32string Pronouncer::Phonemes(std::u32string_view text) const {
    u32 ps = StripSpace(m->Misaki(NormalizeText(text)));
    // KittenTTS's FOLD table (only a few of its entries can occur in English).
    static const std::pair<char32_t, u32v> kFold[] = {
        {U'̪', U""}, {U'̩', U""}, {U'̍', U""}, {U'̯', U""}, {U'ɭ', U"l"},
        {U'ɫ', U"l"}, {U'ɵ', U"ø"}, {U'ε', U"ɛ"}, {U'\u0005', U""}, {U'\u0006', U""},
        {U'\u0007', U""}, {U'\u0008', U""}, {U'{', U""}, {U'}', U""}, {U'[', U""}, {U']', U""},
        {U'¿', U""}, {U'¡', U""}, {U' ', U" "}};
    u32 folded;
    for (char32_t c : ps) {
        bool done = false;
        for (const auto& [from, to] : kFold)
            if (c == from) {
                folded += to;
                done = true;
                break;
            }
        if (!done) folded += c;
    }
    u32 out;
    for (char32_t c : folded)
        if (m->vocab.count(c)) out += c;
    return out;
}

std::vector<int64_t> Pronouncer::Tokens(std::u32string_view phonemes) const {
    std::vector<int64_t> ids;
    for (char32_t c : phonemes) {
        if (auto it = m->vocab.find(c); it != m->vocab.end()) ids.push_back(it->second);
        else if (c == '(' || c == ')')
            if (auto comma = m->vocab.find(U','); comma != m->vocab.end()) ids.push_back(comma->second);
    }
    return ids;
}

}  // namespace voice
