#include "AudioDevices.h"

#include "PolicyConfig.h"
#include "Util.h"

#include <algorithm>

#ifdef AUDIOSWITCH_DEMO

// Demo builds show made-up devices and never change the PC's (see Demo.h).
#include "Demo.h"

AudioDevices::~AudioDevices() = default;

HRESULT AudioDevices::Init(HWND notifyWnd, UINT notifyMsg) {
    demo::WatchDevices(notifyWnd, notifyMsg);
    return S_OK;
}

void AudioDevices::Shutdown() {
    demo::WatchDevices(nullptr, 0);
}

std::vector<AudioDevice> AudioDevices::GetActive(Flow flow) const {
    return demo::Devices(flow);
}

bool AudioDevices::GetDevice(const std::wstring& id, AudioDevice& out) const {
    return demo::Device(id, out);
}

std::wstring AudioDevices::GetDefaultId(Flow flow) const {
    return demo::DefaultId(flow);
}

HRESULT AudioDevices::SetDefault(const std::wstring& id, bool) const {
    return demo::SetDefault(id);
}

float AudioDevices::GetInputPeak() {
    return demo::InputPeak();
}

#else

namespace {

// Property keys, spelled out so this file needs no INITGUID tricks.
constexpr PROPERTYKEY kDeviceDesc = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 2};
constexpr PROPERTYKEY kDeviceFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
constexpr PROPERTYKEY kInterfaceFriendlyName = {
    {0x026e516e, 0xb814, 0x414b, {0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22}}, 2};
constexpr PROPERTYKEY kFormFactor = {{0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 0};

bool SameKey(const PROPERTYKEY& a, const PROPERTYKEY& b) {
    return a.pid == b.pid && IsEqualGUID(a.fmtid, b.fmtid);
}

EDataFlow ToDataFlow(Flow flow) {
    return flow == Flow::Output ? eRender : eCapture;
}

std::wstring ReadString(IPropertyStore* props, const PROPERTYKEY& key) {
    PROPVARIANT value;
    PropVariantInit(&value);
    std::wstring out;
    if (SUCCEEDED(props->GetValue(key, &value)) && value.vt == VT_LPWSTR && value.pwszVal) out = value.pwszVal;
    PropVariantClear(&value);
    return out;
}

bool ReadDevice(IMMDevice* device, AudioDevice& out) {
    LPWSTR id = nullptr;
    if (FAILED(device->GetId(&id)) || !id) return false;
    out = AudioDevice{};
    out.id = id;
    CoTaskMemFree(id);
    device->GetState(&out.state);

    ComPtr<IPropertyStore> props;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props))) {
        out.name = util::Trim(ReadString(props.Get(), kDeviceDesc));
        out.adapter = util::Trim(ReadString(props.Get(), kInterfaceFriendlyName));
        out.fullName = util::Trim(ReadString(props.Get(), kDeviceFriendlyName));
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(props->GetValue(kFormFactor, &value)) && value.vt == VT_UI4) out.formFactor = value.ulVal;
        PropVariantClear(&value);
    }
    if (out.name.empty()) out.name = out.fullName;
    if (out.fullName.empty()) out.fullName = out.name;
    if (out.name.empty()) out.name = out.fullName = L"Unknown device";
    return true;
}

// Receives endpoint notifications on an MMDevice worker thread. It must not
// call back into the enumerator from there, so it only posts a message.
class NotificationClient final : public IMMNotificationClient {
public:
    NotificationClient(HWND hwnd, UINT msg) : m_hwnd(hwnd), m_msg(msg) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&m_refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG refs = InterlockedDecrement(&m_refs);
        if (refs == 0) delete this;
        return refs;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
            *ppv = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow, ERole role, LPCWSTR) override {
        return role == eConsole ? Notify() : S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY key) override {
        // This fires constantly for unrelated properties; only names matter here.
        if (SameKey(key, kDeviceDesc) || SameKey(key, kDeviceFriendlyName) || SameKey(key, kInterfaceFriendlyName))
            return Notify();
        return S_OK;
    }

private:
    HRESULT Notify() {
        PostMessageW(m_hwnd, m_msg, 0, 0);
        return S_OK;
    }

    LONG m_refs = 1;
    HWND m_hwnd;
    UINT m_msg;
};

}  // namespace

AudioDevices::~AudioDevices() {
    Shutdown();
}

HRESULT AudioDevices::Init(HWND notifyWnd, UINT notifyMsg) {
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&m_enumerator));
    if (FAILED(hr)) {
        util::Log(L"MMDeviceEnumerator failed: 0x%08X", hr);
        return hr;
    }
    if (notifyWnd) {
        ComPtr<IMMNotificationClient> client;
        client.Attach(new NotificationClient(notifyWnd, notifyMsg));
        hr = m_enumerator->RegisterEndpointNotificationCallback(client.Get());
        if (SUCCEEDED(hr))
            m_client = client;
        else
            util::Log(L"RegisterEndpointNotificationCallback failed: 0x%08X", hr);
    }
    return S_OK;
}

void AudioDevices::Shutdown() {
    m_meter.Reset();
    if (m_enumerator && m_client) m_enumerator->UnregisterEndpointNotificationCallback(m_client.Get());
    m_client.Reset();
    m_enumerator.Reset();
}

std::vector<AudioDevice> AudioDevices::GetActive(Flow flow) const {
    std::vector<AudioDevice> devices;
    if (!m_enumerator) return devices;
    ComPtr<IMMDeviceCollection> collection;
    if (FAILED(m_enumerator->EnumAudioEndpoints(ToDataFlow(flow), DEVICE_STATE_ACTIVE, &collection))) return devices;
    UINT count = 0;
    collection->GetCount(&count);
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        AudioDevice info;
        if (SUCCEEDED(collection->Item(i, &device)) && ReadDevice(device.Get(), info)) devices.push_back(std::move(info));
    }
    // Stable, predictable order for menus and for cycling through everything.
    std::sort(devices.begin(), devices.end(), [](const AudioDevice& a, const AudioDevice& b) {
        int c = CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE, a.name.c_str(), -1, b.name.c_str(), -1,
                                nullptr, nullptr, 0);
        if (c != CSTR_EQUAL) return c == CSTR_LESS_THAN;
        if (a.adapter != b.adapter) return a.adapter < b.adapter;
        return a.id < b.id;
    });
    return devices;
}

bool AudioDevices::GetDevice(const std::wstring& id, AudioDevice& out) const {
    if (!m_enumerator || id.empty()) return false;
    ComPtr<IMMDevice> device;
    if (FAILED(m_enumerator->GetDevice(id.c_str(), &device))) return false;
    return ReadDevice(device.Get(), out);
}

std::wstring AudioDevices::GetDefaultId(Flow flow) const {
    if (!m_enumerator) return {};
    ComPtr<IMMDevice> device;
    if (FAILED(m_enumerator->GetDefaultAudioEndpoint(ToDataFlow(flow), eConsole, &device))) return {};
    LPWSTR id = nullptr;
    std::wstring out;
    if (SUCCEEDED(device->GetId(&id)) && id) {
        out = id;
        CoTaskMemFree(id);
    }
    return out;
}

HRESULT AudioDevices::SetDefault(const std::wstring& id, bool includeCommunications) const {
    ComPtr<IPolicyConfig> policy;
    HRESULT hr = CoCreateInstance(__uuidof(CPolicyConfigClient), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&policy));
    if (FAILED(hr)) {
        util::Log(L"PolicyConfig unavailable: 0x%08X", hr);
        return hr;
    }
    hr = policy->SetDefaultEndpoint(id.c_str(), eConsole);
    if (FAILED(hr)) {
        util::Log(L"SetDefaultEndpoint failed: 0x%08X", hr);
        return hr;
    }
    // The device is the default now. If another role refuses, say so in the
    // log but don't report the switch as failed.
    if (FAILED(hr = policy->SetDefaultEndpoint(id.c_str(), eMultimedia)))
        util::Log(L"SetDefaultEndpoint (multimedia) failed: 0x%08X", hr);
    if (includeCommunications && FAILED(hr = policy->SetDefaultEndpoint(id.c_str(), eCommunications)))
        util::Log(L"SetDefaultEndpoint (communications) failed: 0x%08X", hr);
    return S_OK;
}

float AudioDevices::GetInputPeak() {
    if (!m_enumerator) return 0.0f;
    if (!m_meter) {
        ComPtr<IMMDevice> device;
        if (FAILED(m_enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &device))) return 0.0f;
        if (FAILED(device->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(m_meter.GetAddressOf()))))
            return 0.0f;
    }
    float peak = 0.0f;
    if (FAILED(m_meter->GetPeakValue(&peak))) {
        m_meter.Reset();
        return 0.0f;
    }
    return std::clamp(peak, 0.0f, 1.0f);
}

#endif  // AUDIOSWITCH_DEMO
