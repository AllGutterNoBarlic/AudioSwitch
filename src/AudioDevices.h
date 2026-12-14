#pragma once

#include "Common.h"

#include <endpointvolume.h>
#include <mmdeviceapi.h>

enum class Flow { Output, Input };

struct AudioDevice {
    std::wstring id;
    std::wstring name;      // endpoint description, e.g. "Headphones"
    std::wstring adapter;   // e.g. "Realtek(R) Audio"
    std::wstring fullName;  // e.g. "Headphones (Realtek(R) Audio)"
    UINT formFactor = 0;    // EndpointFormFactor
    DWORD state = 0;        // DEVICE_STATE_*

    bool IsActive() const { return state == DEVICE_STATE_ACTIVE; }
};

class AudioDevices {
public:
    AudioDevices() = default;
    ~AudioDevices();
    AudioDevices(const AudioDevices&) = delete;
    AudioDevices& operator=(const AudioDevices&) = delete;

    // notifyWnd receives notifyMsg (posted, possibly many times in a burst)
    // whenever devices are added, removed, renamed or the default changes.
    HRESULT Init(HWND notifyWnd, UINT notifyMsg);
    void Shutdown();

    std::vector<AudioDevice> GetActive(Flow flow) const;
    // Looks a device up in any state (unplugged, disabled...).
    bool GetDevice(const std::wstring& id, AudioDevice& out) const;
    std::wstring GetDefaultId(Flow flow) const;

    // Makes `id` the default for console + multimedia and optionally the
    // communications role too.
    HRESULT SetDefault(const std::wstring& id, bool includeCommunications) const;

    // Peak level (0..1) of the default recording device. Cheap; used for the
    // overlay's level meter while listening.
    float GetInputPeak();
    void ResetInputMeter() { m_meter.Reset(); }

private:
    ComPtr<IMMDeviceEnumerator> m_enumerator;
    ComPtr<IMMNotificationClient> m_client;
    ComPtr<IAudioMeterInformation> m_meter;
};
