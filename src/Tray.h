#pragma once

#include "Common.h"

#include <shellapi.h>

// The notification-area icon.
class Tray {
public:
    Tray() = default;
    ~Tray() { Remove(); }
    Tray(const Tray&) = delete;
    Tray& operator=(const Tray&) = delete;

    bool Add(HWND hwnd, UINT callbackMsg, HICON icon, const std::wstring& tooltip);
    void Update(HICON icon, const std::wstring& tooltip);
    void Remove();
    // Explorer restarted ("TaskbarCreated"): put the icon back.
    bool Readd();
    // A Windows notification (toast) from the tray icon.
    void Notify(const std::wstring& title, const std::wstring& text, bool warning = false);
    bool IsAdded() const { return m_added; }
    bool IsWanted() const { return m_data.hWnd != nullptr; }  // Add() was called

private:
    NOTIFYICONDATAW m_data = {};
    bool m_added = false;
    bool m_pending = false;  // a notification waiting for the icon
    bool m_pendingWarning = false;
    std::wstring m_pendingTitle, m_pendingText;
};
