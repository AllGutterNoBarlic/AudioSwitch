#pragma once

#include <string>
#include <string_view>
#include <vector>

// Decides which device "switch" goes to. Pure logic, unit tested.
struct CycleChoice {
    enum class Kind {
        Switch,         // change the default to `target`
        AlreadyThere,   // only one usable device and it is already the default
        NoneAvailable,  // nothing to switch to
    };
    Kind kind = Kind::NoneAvailable;
    std::wstring target;
    // The first device from the user's list that is not connected right now,
    // so the UI can say "Headphones isn't connected" instead of doing nothing.
    std::wstring missing;
};

// cycle:   device ids the user ticked, in order (may include unplugged ones).
//          Empty means "cycle through every active device".
// active:  ids of the devices that are active right now.
// current: id of the current default device (may be empty).
CycleChoice ChooseNextDevice(const std::vector<std::wstring>& cycle, const std::vector<std::wstring>& active,
                             const std::wstring& current);

// Drops the "2- " instance prefix Windows puts on duplicate adapters:
// "2- Arctis Nova 7P" -> "Arctis Nova 7P".
std::wstring CleanAdapterName(std::wstring_view adapter);

// Turns a device name into something a speech grammar can match:
// "Speakers (Realtek(R) Audio)" -> "speakers", "LG ULTRAGEAR 27" -> "lg ultragear 27".
// Returns an empty string if nothing speakable is left.
std::wstring SpeakableName(std::wstring_view displayName);
