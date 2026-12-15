#include "DeviceCycle.h"

#include "Util.h"

#include <algorithm>
#include <cwctype>

namespace {
bool Contains(const std::vector<std::wstring>& list, const std::wstring& value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}
}  // namespace

CycleChoice ChooseNextDevice(const std::vector<std::wstring>& cycle, const std::vector<std::wstring>& active,
                             const std::wstring& current) {
    CycleChoice choice;

    std::vector<std::wstring> candidates;
    if (cycle.empty()) {
        candidates = active;
    } else {
        for (const auto& id : cycle) {
            if (Contains(active, id)) {
                if (!Contains(candidates, id)) candidates.push_back(id);
            } else if (choice.missing.empty()) {
                choice.missing = id;
            }
        }
    }

    if (candidates.empty()) {
        choice.kind = CycleChoice::Kind::NoneAvailable;
        return choice;
    }

    auto it = std::find(candidates.begin(), candidates.end(), current);
    if (it == candidates.end()) {
        // The current default isn't one of the chosen devices: go to the first.
        choice.kind = CycleChoice::Kind::Switch;
        choice.target = candidates.front();
        return choice;
    }
    if (candidates.size() == 1) {
        choice.kind = CycleChoice::Kind::AlreadyThere;
        choice.target = current;
        return choice;
    }
    ++it;
    choice.kind = CycleChoice::Kind::Switch;
    choice.target = it == candidates.end() ? candidates.front() : *it;
    return choice;
}

std::wstring CleanAdapterName(std::wstring_view adapter) {
    std::wstring name = util::Trim(adapter);
    size_t digits = 0;
    while (digits < name.size() && std::iswdigit(name[digits])) ++digits;
    if (digits > 0 && digits + 2 < name.size() && name[digits] == L'-' && name[digits + 1] == L' ')
        return util::Trim(std::wstring_view(name).substr(digits + 1));
    return name;
}

std::wstring SpeakableName(std::wstring_view displayName) {
    // Drop anything in parentheses: "(Realtek(R) Audio)", "(2- USB Audio)".
    std::wstring stripped;
    int depth = 0;
    for (wchar_t c : displayName) {
        if (c == L'(') {
            ++depth;
        } else if (c == L')') {
            if (depth > 0) --depth;
        } else if (depth == 0) {
            stripped += c;
        }
    }

    // Keep letters and digits; everything else separates words.
    std::wstring out;
    bool pendingSpace = false;
    for (wchar_t c : stripped) {
        if (std::iswalnum(c)) {
            if (pendingSpace && !out.empty()) out += L' ';
            pendingSpace = false;
            out += c;
        } else {
            pendingSpace = true;
        }
    }
    out = util::ToLower(out);
    if (out.size() > 40) return {};  // long names recognise badly; better not to offer them
    // A name made only of digits ("2") is not something people say.
    if (std::all_of(out.begin(), out.end(), [](wchar_t c) { return std::iswdigit(c) || c == L' '; })) return {};
    return out;
}
