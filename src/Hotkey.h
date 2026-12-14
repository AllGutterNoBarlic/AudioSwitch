#pragma once

#include "Common.h"

// A global keyboard shortcut: MOD_* flags plus a virtual-key code.
struct Hotkey {
    UINT mods = 0;  // MOD_WIN | MOD_CONTROL | MOD_ALT | MOD_SHIFT
    UINT vk = 0;

    bool IsSet() const { return vk != 0; }
    bool operator==(const Hotkey& other) const { return mods == other.mods && vk == other.vk; }

    // Stable English form for the settings file, e.g. "Win+Shift+A".
    std::wstring ToConfig() const;
    // Readable, keyboard-layout aware form for the UI, e.g. "Win + Shift + A".
    std::wstring ToDisplay() const;
    // The same as separate keys: {"Win", "Shift", "A"}.
    std::vector<std::wstring> DisplayParts() const;
    static std::vector<std::wstring> ModifierNames(UINT mods);
    // Parses ToConfig() output. Returns an unset hotkey for empty or invalid text.
    static Hotkey FromConfig(std::wstring_view text);

    static bool IsModifierKey(UINT vk);
    // Keys that are fine as a shortcut on their own (F1-F24, Pause...).
    // Letters, digits and the like need a modifier or they would stop typing.
    static bool UsableWithoutModifier(UINT vk);
    // Whether a shortcut is safe to take over system-wide: it needs Ctrl, Alt
    // or Win, unless the key is one of those above.
    static bool IsAllowed(UINT mods, UINT vk);
};
