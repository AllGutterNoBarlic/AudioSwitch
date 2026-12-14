#include "SettingsAccessibility.h"

#include <oleacc.h>

#include <cmath>

// UIAutomationCore.dll is delay-loaded (see CMakeLists.txt): it is only
// mapped once a screen reader or another UI Automation client asks for the
// Settings window, so the app pays nothing for this the rest of the time.

namespace {

// oleacc.h declares these but only oleacc.lib defines them; spelled out here
// so the app doesn't link oleacc.dll for two GUIDs.
constexpr GUID kAccPropServices = {0xb5f8350b, 0x0548, 0x48b1, {0xa6, 0xee, 0x88, 0xbd, 0x00, 0xb4, 0xa5, 0xe7}};
constexpr GUID kAccName = {0x608d3df8, 0x8128, 0x4aa7, {0xa4, 0x28, 0xf5, 0x5e, 0x49, 0x26, 0x72, 0x91}};

HRESULT Bool(VARIANT* out, bool value) {
    out->vt = VT_BOOL;
    out->boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
    return S_OK;
}

HRESULT Int(VARIANT* out, long value) {
    out->vt = VT_I4;
    out->lVal = value;
    return S_OK;
}

HRESULT String(VARIANT* out, const std::wstring& value) {
    if (value.empty()) return S_OK;  // VT_EMPTY: not set
    out->bstrVal = SysAllocString(value.c_str());
    if (!out->bstrVal) return E_OUTOFMEMORY;
    out->vt = VT_BSTR;
    return S_OK;
}

}  // namespace

ComPtr<IRawElementProviderSimple> SettingsElement::Create(std::shared_ptr<SettingsWindow*> link,
                                                          const Target& target, const std::wstring& key) {
    ComPtr<IRawElementProviderSimple> out;
    out.Attach(
        static_cast<IRawElementProviderSimple*>(new (std::nothrow) SettingsElement(std::move(link), target, key)));
    return out;
}

SettingsWindow* SettingsElement::Window() const {
    SettingsWindow* window = *m_link;
    if (!window || !window->m_hwnd) return nullptr;
    if (IsRoot()) return window;
    if (!m_key.empty()) {
        const Target where = window->A11yResolve(m_target, m_key);
        if (where.kind == SettingsWindow::Kind::None) return nullptr;  // the device is gone
        m_target = where;
    }
    return window->A11yExists(m_target) ? window : nullptr;
}

void SettingsElement::Act(SettingsWindow* window, const std::function<void()>& action) {
    const bool watch = window->m_a11yRoot && UiaClientsAreListening();
    SettingsWindow::A11yState before;
    if (watch) before = window->CaptureA11yState(m_target);
    const std::shared_ptr<SettingsWindow*> link = m_link;
    action();
    if (watch && *link == window && window->m_hwnd) window->RaiseA11yEvents(before);
}

HRESULT SettingsElement::AsFragment(SettingsWindow* window, const Target& target, IRawElementProviderFragment** out) {
    *out = nullptr;
    ComPtr<IRawElementProviderSimple> simple = window->A11yProvider(target);
    if (!simple) return E_OUTOFMEMORY;
    return simple->QueryInterface(IID_PPV_ARGS(out));
}

// --- IUnknown ---------------------------------------------------------------

IFACEMETHODIMP SettingsElement::QueryInterface(REFIID riid, void** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple))
        *out = static_cast<IRawElementProviderSimple*>(this);
    else if (riid == __uuidof(IRawElementProviderFragment))
        *out = static_cast<IRawElementProviderFragment*>(this);
    else if (riid == __uuidof(IRawElementProviderFragmentRoot) && IsRoot())
        *out = static_cast<IRawElementProviderFragmentRoot*>(this);
    else if (riid == __uuidof(IInvokeProvider))
        *out = static_cast<IInvokeProvider*>(this);
    else if (riid == __uuidof(IToggleProvider))
        *out = static_cast<IToggleProvider*>(this);
    else if (riid == __uuidof(IValueProvider))
        *out = static_cast<IValueProvider*>(this);
    else if (riid == __uuidof(ISelectionItemProvider))
        *out = static_cast<ISelectionItemProvider*>(this);
    else if (riid == __uuidof(ISelectionProvider))
        *out = static_cast<ISelectionProvider*>(this);
    else
        return E_NOINTERFACE;
    AddRef();
    return S_OK;
}

IFACEMETHODIMP_(ULONG) SettingsElement::AddRef() {
    return ++m_refs;
}

IFACEMETHODIMP_(ULONG) SettingsElement::Release() {
    const ULONG refs = --m_refs;
    if (refs == 0) delete this;
    return refs;
}

// --- IRawElementProviderSimple ------------------------------------------------

IFACEMETHODIMP SettingsElement::get_ProviderOptions(ProviderOptions* out) {
    if (!out) return E_POINTER;
    // COM threading: calls arrive on the window's own (STA) thread, never
    // alongside painting or input handling.
    *out = static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
    return S_OK;
}

IFACEMETHODIMP SettingsElement::GetPatternProvider(PATTERNID pattern, IUnknown** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    if (IsRoot()) return S_OK;
    const SettingsWindow::A11yInfo info = window->Describe(m_target);
    IUnknown* provider = nullptr;
    if (pattern == UIA_InvokePatternId && info.invoke)
        provider = static_cast<IInvokeProvider*>(this);
    else if (pattern == UIA_TogglePatternId && info.toggle >= 0)
        provider = static_cast<IToggleProvider*>(this);
    else if (pattern == UIA_ValuePatternId && info.hasValue)
        provider = static_cast<IValueProvider*>(this);
    else if (pattern == UIA_SelectionItemPatternId && info.selected >= 0)
        provider = static_cast<ISelectionItemProvider*>(this);
    else if (pattern == UIA_SelectionPatternId && info.selectionContainer)
        provider = static_cast<ISelectionProvider*>(this);
    if (provider) {
        provider->AddRef();
        *out = provider;
    }
    return S_OK;
}

IFACEMETHODIMP SettingsElement::GetPropertyValue(PROPERTYID property, VARIANT* out) {
    if (!out) return E_POINTER;
    VariantInit(out);
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    if (IsRoot()) return S_OK;  // the window's own provider (from its HWND) answers

    const SettingsWindow::A11yInfo info = window->Describe(m_target);
    switch (property) {
        case UIA_ControlTypePropertyId:
            return Int(out, info.controlType);
        case UIA_NamePropertyId:
            return String(out, info.name);
        case UIA_HelpTextPropertyId:
            return String(out, info.help);
        case UIA_LocalizedControlTypePropertyId:
            return String(out, info.localizedType);
        case UIA_AutomationIdPropertyId: {
            // By Kind. Segmented controls were "Choice" first; the voice menu came later.
            static const wchar_t* const kinds[] = {L"",       L"Device", L"Rename",  L"Shortcut", L"Toggle", L"Words",
                                                   L"Choice", L"Link",   L"Close",   L"Heading",  L"Text",   L"Picker"};
            const size_t kind = static_cast<size_t>(m_target.kind);
            std::wstring id = kind < std::size(kinds) ? kinds[kind] : L"Item";
            id += L"." + std::to_wstring(m_target.a) + L"." +
                  (m_key.empty() ? std::to_wstring(m_target.b) : std::to_wstring(KeyHash()));
            return String(out, id);
        }
        case UIA_IsEnabledPropertyId:
            return Bool(out, info.enabled);
        case UIA_IsKeyboardFocusablePropertyId:
            return Bool(out, info.focusable);
        case UIA_HasKeyboardFocusPropertyId:
            return Bool(out, ::GetFocus() == window->m_hwnd && window->A11yFocus() == m_target);
        case UIA_IsOffscreenPropertyId: {
            const RECT r = window->A11yScreenRect(m_target);
            RECT client = {};
            GetClientRect(window->m_hwnd, &client);
            MapWindowPoints(window->m_hwnd, nullptr, reinterpret_cast<POINT*>(&client), 2);
            RECT visible = {};
            return Bool(out, !IntersectRect(&visible, &r, &client) || IsIconic(window->m_hwnd));
        }
        case UIA_IsPasswordPropertyId:
            return Bool(out, false);
        case UIA_HeadingLevelPropertyId:
            return info.headingLevel ? Int(out, info.headingLevel) : S_OK;
        default:
            return S_OK;
    }
}

IFACEMETHODIMP SettingsElement::get_HostRawElementProvider(IRawElementProviderSimple** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (!IsRoot()) return S_OK;
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    return UiaHostProviderFromHwnd(window->m_hwnd, out);
}

// --- IRawElementProviderFragment ------------------------------------------------

IFACEMETHODIMP SettingsElement::Navigate(NavigateDirection direction, IRawElementProviderFragment** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;

    switch (direction) {
        case NavigateDirection_Parent:
            if (IsRoot()) return S_OK;  // UIA continues to the window's parent itself
            return AsFragment(window, window->A11yParent(m_target), out);
        case NavigateDirection_FirstChild:
        case NavigateDirection_LastChild: {
            const auto children = window->A11yChildren(m_target);
            if (children.empty()) return S_OK;
            return AsFragment(window, direction == NavigateDirection_FirstChild ? children.front() : children.back(),
                              out);
        }
        case NavigateDirection_NextSibling:
        case NavigateDirection_PreviousSibling: {
            if (IsRoot()) return S_OK;
            const auto siblings = window->A11yChildren(window->A11yParent(m_target));
            auto it = std::find(siblings.begin(), siblings.end(), m_target);
            if (it == siblings.end()) return S_OK;
            if (direction == NavigateDirection_NextSibling) {
                if (++it == siblings.end()) return S_OK;
            } else {
                if (it == siblings.begin()) return S_OK;
                --it;
            }
            return AsFragment(window, *it, out);
        }
        default:
            return S_OK;
    }
}

IFACEMETHODIMP SettingsElement::GetRuntimeId(SAFEARRAY** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (IsRoot()) return S_OK;  // the HWND provider supplies the window's id
    if (!Window()) return UIA_E_ELEMENTNOTAVAILABLE;
    // A device keeps its id when its row moves; other parts are fixed.
    const int ids[] = {UiaAppendRuntimeId, static_cast<int>(m_target.kind), m_target.a,
                       m_key.empty() ? m_target.b + 1 : KeyHash()};
    SAFEARRAY* array = SafeArrayCreateVector(VT_I4, 0, static_cast<ULONG>(std::size(ids)));
    if (!array) return E_OUTOFMEMORY;
    for (LONG i = 0; i < static_cast<LONG>(std::size(ids)); ++i) {
        int value = ids[i];
        SafeArrayPutElement(array, &i, &value);
    }
    *out = array;
    return S_OK;
}

IFACEMETHODIMP SettingsElement::get_BoundingRectangle(UiaRect* out) {
    if (!out) return E_POINTER;
    *out = {};
    if (IsRoot()) return S_OK;  // the HWND provider supplies the window's
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    const RECT r = window->A11yScreenRect(m_target);
    *out = {static_cast<double>(r.left), static_cast<double>(r.top), static_cast<double>(r.right - r.left),
            static_cast<double>(r.bottom - r.top)};
    return S_OK;
}

IFACEMETHODIMP SettingsElement::GetEmbeddedFragmentRoots(SAFEARRAY** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    return S_OK;
}

IFACEMETHODIMP SettingsElement::SetFocus() {
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    if (!IsRoot()) Act(window, [&] { window->A11ySetFocus(m_target); });
    return S_OK;
}

IFACEMETHODIMP SettingsElement::get_FragmentRoot(IRawElementProviderFragmentRoot** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    ComPtr<IRawElementProviderSimple> root = window->A11yProvider({});
    return root ? root->QueryInterface(IID_PPV_ARGS(out)) : E_OUTOFMEMORY;
}

// --- IRawElementProviderFragmentRoot --------------------------------------------

IFACEMETHODIMP SettingsElement::ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    POINT pt = {static_cast<LONG>(std::lround(x)), static_cast<LONG>(std::lround(y))};
    ScreenToClient(window->m_hwnd, &pt);
    window->EnsureLayout();
    Target target = window->HitTest(pt.x, pt.y);
    if (target.kind == SettingsWindow::Kind::Rename) target.kind = SettingsWindow::Kind::Device;
    if (target.kind == SettingsWindow::Kind::None) return S_OK;  // the window itself
    return AsFragment(window, target, out);
}

IFACEMETHODIMP SettingsElement::GetFocus(IRawElementProviderFragment** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    const Target focus = window->A11yFocus();
    if (focus.kind == SettingsWindow::Kind::None || !window->A11yExists(focus)) return S_OK;
    return AsFragment(window, focus, out);
}

// --- Control patterns -------------------------------------------------------------

IFACEMETHODIMP SettingsElement::Invoke() {
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    if (!window->Describe(m_target).enabled) return UIA_E_ELEMENTNOTENABLED;
    window->A11yQueueActivate(m_target, m_key);
    return S_OK;
}

IFACEMETHODIMP SettingsElement::Toggle() {
    return Invoke();
}

IFACEMETHODIMP SettingsElement::get_ToggleState(ToggleState* out) {
    if (!out) return E_POINTER;
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    *out = window->Describe(m_target).toggle > 0 ? ToggleState_On : ToggleState_Off;
    return S_OK;
}

IFACEMETHODIMP SettingsElement::SetValue(LPCWSTR value) {
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    const SettingsWindow::A11yInfo info = window->Describe(m_target);
    if (!info.enabled) return UIA_E_ELEMENTNOTENABLED;
    if (info.readOnly) return UIA_E_INVALIDOPERATION;
    bool ok = false;
    Act(window, [&] { ok = window->A11ySetValue(m_target, value ? value : L""); });
    return ok ? S_OK : UIA_E_INVALIDOPERATION;
}

IFACEMETHODIMP SettingsElement::get_Value(BSTR* out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    *out = SysAllocString(window->Describe(m_target).value.c_str());
    return *out ? S_OK : E_OUTOFMEMORY;
}

IFACEMETHODIMP SettingsElement::get_IsReadOnly(BOOL* out) {
    if (!out) return E_POINTER;
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    *out = window->Describe(m_target).readOnly ? TRUE : FALSE;
    return S_OK;
}

IFACEMETHODIMP SettingsElement::Select() {
    return Invoke();
}

IFACEMETHODIMP SettingsElement::AddToSelection() {
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    // Only one option can be chosen: adding the chosen one is a no-op.
    return window->Describe(m_target).selected > 0 ? S_OK : UIA_E_INVALIDOPERATION;
}

IFACEMETHODIMP SettingsElement::RemoveFromSelection() {
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    return window->Describe(m_target).selected > 0 ? UIA_E_INVALIDOPERATION : S_OK;
}

IFACEMETHODIMP SettingsElement::get_IsSelected(BOOL* out) {
    if (!out) return E_POINTER;
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    *out = window->Describe(m_target).selected > 0 ? TRUE : FALSE;
    return S_OK;
}

IFACEMETHODIMP SettingsElement::get_SelectionContainer(IRawElementProviderSimple** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    *out = window->A11yProvider(window->A11yParent(m_target)).Detach();
    return S_OK;
}

IFACEMETHODIMP SettingsElement::GetSelection(SAFEARRAY** out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    SettingsWindow* window = Window();
    if (!window) return UIA_E_ELEMENTNOTAVAILABLE;
    // The chosen option: whichever child says it's selected.
    for (const Target& option : window->A11yChildren(m_target)) {
        if (window->Describe(option).selected <= 0) continue;
        ComPtr<IRawElementProviderSimple> provider = window->A11yProvider(option);
        SAFEARRAY* array = SafeArrayCreateVector(VT_UNKNOWN, 0, 1);
        if (!array || !provider) {
            if (array) SafeArrayDestroy(array);
            return E_OUTOFMEMORY;
        }
        LONG index = 0;
        const HRESULT hr = SafeArrayPutElement(array, &index, provider.Get());  // adds its own reference
        if (FAILED(hr)) {
            SafeArrayDestroy(array);
            return hr;
        }
        *out = array;
        return S_OK;
    }
    *out = SafeArrayCreateVector(VT_UNKNOWN, 0, 0);
    return *out ? S_OK : E_OUTOFMEMORY;
}

IFACEMETHODIMP SettingsElement::get_CanSelectMultiple(BOOL* out) {
    if (!out) return E_POINTER;
    *out = FALSE;
    return Window() ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
}

IFACEMETHODIMP SettingsElement::get_IsSelectionRequired(BOOL* out) {
    if (!out) return E_POINTER;
    *out = TRUE;
    return Window() ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
}

// --- Helpers ----------------------------------------------------------------------

void SetAccessibleName(HWND hwnd, const std::wstring& name) {
    ComPtr<IAccPropServices> services;
    if (SUCCEEDED(CoCreateInstance(kAccPropServices, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&services))))
        services->SetHwndPropStr(hwnd, static_cast<DWORD>(OBJID_CLIENT), CHILDID_SELF, kAccName, name.c_str());
}

void ClearAccessibleName(HWND hwnd) {
    ComPtr<IAccPropServices> services;
    MSAAPROPID props[] = {kAccName};
    if (SUCCEEDED(CoCreateInstance(kAccPropServices, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&services))))
        services->ClearHwndProps(hwnd, static_cast<DWORD>(OBJID_CLIENT), CHILDID_SELF, props,
                                 static_cast<int>(std::size(props)));
}

bool ScreenReaderRunning() {
    BOOL running = FALSE;
    return SystemParametersInfoW(SPI_GETSCREENREADER, 0, &running, 0) && running;
}

void AnnounceNotice(IRawElementProviderSimple* provider, const std::wstring& text, int source) {
    // Windows 10 1709 and later; looked up so older versions just stay quiet.
    using RaiseNotification =
        HRESULT(WINAPI*)(IRawElementProviderSimple*, NotificationKind, NotificationProcessing, BSTR, BSTR);
    static const auto raise = [] {
        HMODULE core = GetModuleHandleW(L"UIAutomationCore.dll");
        return core ? reinterpret_cast<RaiseNotification>(GetProcAddress(core, "UiaRaiseNotificationEvent")) : nullptr;
    }();
    if (!raise || !provider || text.empty()) return;
    BSTR message = SysAllocString(text.c_str());
    BSTR activity = SysAllocString((L"AudioSwitch.Settings.Notice." + std::to_wstring(source)).c_str());
    if (message && activity)
        raise(provider, NotificationKind_Other, NotificationProcessing_ImportantMostRecent, message, activity);
    SysFreeString(message);
    SysFreeString(activity);
}
