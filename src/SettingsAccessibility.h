#pragma once

#include "SettingsWindow.h"

#include <UIAutomation.h>

#include <atomic>

// What screen readers (Narrator, NVDA, JAWS) see of the Settings window: a
// UI Automation provider for the window itself (target kind None) or one of
// its parts. It holds only a link to the window, so once the window or the
// part is gone every call fails cleanly with UIA_E_ELEMENTNOTAVAILABLE.
class SettingsElement final : public IRawElementProviderSimple,
                              public IRawElementProviderFragment,
                              public IRawElementProviderFragmentRoot,
                              public IInvokeProvider,
                              public IToggleProvider,
                              public IValueProvider,
                              public ISelectionItemProvider {
public:
    using Target = SettingsWindow::Target;
    static ComPtr<IRawElementProviderSimple> Create(std::shared_ptr<SettingsWindow*> link, const Target& target);

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** out) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    // IRawElementProviderSimple
    IFACEMETHODIMP get_ProviderOptions(ProviderOptions* out) override;
    IFACEMETHODIMP GetPatternProvider(PATTERNID pattern, IUnknown** out) override;
    IFACEMETHODIMP GetPropertyValue(PROPERTYID property, VARIANT* out) override;
    IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** out) override;

    // IRawElementProviderFragment
    IFACEMETHODIMP Navigate(NavigateDirection direction, IRawElementProviderFragment** out) override;
    IFACEMETHODIMP GetRuntimeId(SAFEARRAY** out) override;
    IFACEMETHODIMP get_BoundingRectangle(UiaRect* out) override;
    IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** out) override;
    IFACEMETHODIMP SetFocus() override;
    IFACEMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** out) override;

    // IRawElementProviderFragmentRoot (the window only)
    IFACEMETHODIMP ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** out) override;
    IFACEMETHODIMP GetFocus(IRawElementProviderFragment** out) override;

    // Control patterns, offered per element by GetPatternProvider
    IFACEMETHODIMP Invoke() override;
    IFACEMETHODIMP Toggle() override;
    IFACEMETHODIMP get_ToggleState(ToggleState* out) override;
    IFACEMETHODIMP SetValue(LPCWSTR value) override;
    IFACEMETHODIMP get_Value(BSTR* out) override;
    IFACEMETHODIMP get_IsReadOnly(BOOL* out) override;
    IFACEMETHODIMP Select() override;
    IFACEMETHODIMP AddToSelection() override;
    IFACEMETHODIMP RemoveFromSelection() override;
    IFACEMETHODIMP get_IsSelected(BOOL* out) override;
    IFACEMETHODIMP get_SelectionContainer(IRawElementProviderSimple** out) override;

private:
    SettingsElement(std::shared_ptr<SettingsWindow*> link, const Target& target)
        : m_link(std::move(link)), m_target(target) {}
    ~SettingsElement() = default;

    bool IsRoot() const { return m_target.kind == SettingsWindow::Kind::None; }
    // The window, or null when it or this part of it is gone.
    SettingsWindow* Window() const;
    static HRESULT AsFragment(SettingsWindow* window, const Target& target, IRawElementProviderFragment** out);
    // Carries out a screen reader's request, then tells it what changed (as
    // the window does after keyboard and mouse input).
    void Act(SettingsWindow* window, const std::function<void()>& action);

    std::atomic<ULONG> m_refs{1};
    std::shared_ptr<SettingsWindow*> m_link;
    Target m_target;
};

// Names a native child control (the inline text box) for screen readers.
void SetAccessibleName(HWND hwnd, const std::wstring& name);
void ClearAccessibleName(HWND hwnd);
// Has a screen reader announce `text` (an error or hint that appeared).
void AnnounceNotice(IRawElementProviderSimple* provider, const std::wstring& text);
