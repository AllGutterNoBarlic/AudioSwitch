#include "Hotkey.h"

#include "Util.h"

#include <cwchar>
#include <cwctype>

namespace {

struct NamedKey {
    UINT vk;
    const wchar_t* config;   // settings-file name
    const wchar_t* display;  // UI name (nullptr: ask the keyboard layout)
};

constexpr NamedKey kNamedKeys[] = {
    {VK_SPACE, L"Space", L"Space"},
    {VK_TAB, L"Tab", L"Tab"},
    {VK_RETURN, L"Enter", L"Enter"},
    {VK_BACK, L"Backspace", L"Backspace"},
    {VK_ESCAPE, L"Esc", L"Esc"},
    {VK_PAUSE, L"Pause", L"Pause"},
    {VK_SCROLL, L"ScrollLock", L"Scroll Lock"},
    {VK_INSERT, L"Insert", L"Insert"},
    {VK_DELETE, L"Delete", L"Delete"},
    {VK_HOME, L"Home", L"Home"},
    {VK_END, L"End", L"End"},
    {VK_PRIOR, L"PageUp", L"Page Up"},
    {VK_NEXT, L"PageDown", L"Page Down"},
    {VK_LEFT, L"Left", L"Left"},
    {VK_RIGHT, L"Right", L"Right"},
    {VK_UP, L"Up", L"Up"},
    {VK_DOWN, L"Down", L"Down"},
    {VK_MULTIPLY, L"NumpadMultiply", L"Num *"},
    {VK_ADD, L"NumpadAdd", L"Num +"},
    {VK_SUBTRACT, L"NumpadSubtract", L"Num -"},
    {VK_DECIMAL, L"NumpadDecimal", L"Num ."},
    {VK_DIVIDE, L"NumpadDivide", L"Num /"},
    {VK_OEM_1, L"Semicolon", nullptr},
    {VK_OEM_PLUS, L"Equals", nullptr},
    {VK_OEM_COMMA, L"Comma", nullptr},
    {VK_OEM_MINUS, L"Minus", nullptr},
    {VK_OEM_PERIOD, L"Period", nullptr},
    {VK_OEM_2, L"Slash", nullptr},
    {VK_OEM_3, L"Backtick", nullptr},
    {VK_OEM_4, L"LeftBracket", nullptr},
    {VK_OEM_5, L"Backslash", nullptr},
    {VK_OEM_6, L"RightBracket", nullptr},
    {VK_OEM_7, L"Quote", nullptr},
    {VK_OEM_102, L"Oem102", nullptr},
};

const NamedKey* FindNamed(UINT vk) {
    for (const auto& k : kNamedKeys)
        if (k.vk == vk) return &k;
    return nullptr;
}

std::wstring KeyConfigName(UINT vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::wstring(1, static_cast<wchar_t>(vk));
    if (vk >= VK_F1 && vk <= VK_F24) return L"F" + std::to_wstring(vk - VK_F1 + 1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return L"Numpad" + std::to_wstring(vk - VK_NUMPAD0);
    if (const NamedKey* k = FindNamed(vk)) return k->config;
    return util::Printf(L"0x%02X", vk);
}

std::wstring KeyDisplayName(UINT vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::wstring(1, static_cast<wchar_t>(vk));
    if (vk >= VK_F1 && vk <= VK_F24) return L"F" + std::to_wstring(vk - VK_F1 + 1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return L"Num " + std::to_wstring(vk - VK_NUMPAD0);
    const NamedKey* named = FindNamed(vk);
    if (named && named->display) return named->display;
    // Punctuation: ask the active keyboard layout what the key is labelled.
    UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    if (scan) {
        wchar_t buf[64] = {};
        if (GetKeyNameTextW(static_cast<LONG>(scan << 16), buf, ARRAYSIZE(buf)) > 0) return buf;
    }
    return named ? named->config : util::Printf(L"Key 0x%02X", vk);
}

UINT ParseKey(const std::wstring& token) {
    if (token.size() == 1) {
        wchar_t c = static_cast<wchar_t>(towupper(token[0]));
        if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) return c;
    }
    if ((token[0] == L'F' || token[0] == L'f') && token.size() <= 3) {
        int n = _wtoi(token.c_str() + 1);
        if (n >= 1 && n <= 24 && std::to_wstring(n) == token.substr(1)) return VK_F1 + n - 1;
    }
    if (token.size() == 7 && util::EqualsNoCase(token.substr(0, 6), L"Numpad") && iswdigit(token[6]))
        return VK_NUMPAD0 + (token[6] - L'0');
    for (const auto& k : kNamedKeys)
        if (util::EqualsNoCase(token, k.config)) return k.vk;
    if (token.size() > 2 && token[0] == L'0' && (token[1] == L'x' || token[1] == L'X')) {
        unsigned long v = wcstoul(token.c_str() + 2, nullptr, 16);
        if (v > 0 && v < 0xFF) return static_cast<UINT>(v);
    }
    return 0;
}

}  // namespace

bool Hotkey::IsModifierKey(UINT vk) {
    switch (vk) {
        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
        case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
        case VK_MENU: case VK_LMENU: case VK_RMENU:
        case VK_LWIN: case VK_RWIN:
            return true;
        default:
            return false;
    }
}

bool Hotkey::UsableWithoutModifier(UINT vk) {
    return (vk >= VK_F1 && vk <= VK_F24) || vk == VK_PAUSE || vk == VK_SCROLL || vk == VK_INSERT;
}

bool Hotkey::IsAllowed(UINT mods, UINT vk) {
    if (vk == 0 || IsModifierKey(vk)) return false;
    // Shift alone isn't enough: Shift+A would stop capital A working everywhere.
    return (mods & (MOD_WIN | MOD_CONTROL | MOD_ALT)) != 0 || UsableWithoutModifier(vk);
}

std::wstring Hotkey::ToConfig() const {
    if (!IsSet()) return {};
    std::wstring s;
    if (mods & MOD_WIN) s += L"Win+";
    if (mods & MOD_CONTROL) s += L"Ctrl+";
    if (mods & MOD_ALT) s += L"Alt+";
    if (mods & MOD_SHIFT) s += L"Shift+";
    return s + KeyConfigName(vk);
}

std::wstring Hotkey::ToDisplay() const {
    if (!IsSet()) return L"None";
    return util::Join(DisplayParts(), L" + ");
}

std::vector<std::wstring> Hotkey::ModifierNames(UINT mods) {
    std::vector<std::wstring> parts;
    if (mods & MOD_WIN) parts.push_back(L"Win");
    if (mods & MOD_CONTROL) parts.push_back(L"Ctrl");
    if (mods & MOD_ALT) parts.push_back(L"Alt");
    if (mods & MOD_SHIFT) parts.push_back(L"Shift");
    return parts;
}

std::vector<std::wstring> Hotkey::DisplayParts() const {
    if (!IsSet()) return {};
    std::vector<std::wstring> parts = ModifierNames(mods);
    parts.push_back(KeyDisplayName(vk));
    return parts;
}

Hotkey Hotkey::FromConfig(std::wstring_view text) {
    Hotkey hk;
    auto tokens = util::Split(text, L'+');
    // "Ctrl++" style (plus key) isn't supported: Equals/NumpadAdd are named.
    for (size_t i = 0; i < tokens.size(); ++i) {
        const std::wstring& t = tokens[i];
        if (util::EqualsNoCase(t, L"Win") || util::EqualsNoCase(t, L"Windows")) {
            hk.mods |= MOD_WIN;
        } else if (util::EqualsNoCase(t, L"Ctrl") || util::EqualsNoCase(t, L"Control")) {
            hk.mods |= MOD_CONTROL;
        } else if (util::EqualsNoCase(t, L"Alt")) {
            hk.mods |= MOD_ALT;
        } else if (util::EqualsNoCase(t, L"Shift")) {
            hk.mods |= MOD_SHIFT;
        } else if (i == tokens.size() - 1) {
            hk.vk = ParseKey(t);
        } else {
            return {};  // a key name in the middle: not something we wrote
        }
    }
    if (!hk.vk) return {};
    return hk;
}
