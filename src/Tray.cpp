#include "Tray.h"

#include <cwchar>

namespace {
void CopyTruncated(wchar_t* dest, size_t capacity, const std::wstring& text) {
    wcsncpy_s(dest, capacity, text.c_str(), _TRUNCATE);
}
}  // namespace

bool Tray::Add(HWND hwnd, UINT callbackMsg, HICON icon, const std::wstring& tooltip) {
    m_data = {};
    m_data.cbSize = sizeof(m_data);
    m_data.hWnd = hwnd;
    m_data.uID = 1;
    m_data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    m_data.uCallbackMessage = callbackMsg;
    m_data.hIcon = icon;
    CopyTruncated(m_data.szTip, ARRAYSIZE(m_data.szTip), tooltip);
    return Readd();
}

bool Tray::Readd() {
    if (!m_data.hWnd) return false;
    Shell_NotifyIconW(NIM_DELETE, &m_data);  // in case a stale one is left over
    NOTIFYICONDATAW data = m_data;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    m_added = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
    if (m_added) {
        data.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &data);
        if (m_pending) {
            m_pending = false;
            Notify(m_pendingTitle, m_pendingText, m_pendingWarning);
        }
    }
    return m_added;
}

void Tray::Update(HICON icon, const std::wstring& tooltip) {
    m_data.hIcon = icon;
    CopyTruncated(m_data.szTip, ARRAYSIZE(m_data.szTip), tooltip);
    if (!m_added) return;
    NOTIFYICONDATAW data = m_data;
    data.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    if (!Shell_NotifyIconW(NIM_MODIFY, &data)) Readd();
}

void Tray::Remove() {
    if (m_added) Shell_NotifyIconW(NIM_DELETE, &m_data);
    m_added = false;
}

void Tray::Notify(const std::wstring& title, const std::wstring& text, bool warning) {
    if (!m_added) {
        // No icon yet (Explorer still starting): show it once the icon is up.
        m_pending = true;
        m_pendingTitle = title;
        m_pendingText = text;
        m_pendingWarning = warning;
        return;
    }
    NOTIFYICONDATAW data = m_data;
    data.uFlags = NIF_INFO;
    data.dwInfoFlags = (warning ? NIIF_WARNING : NIIF_INFO) | NIIF_RESPECT_QUIET_TIME;
    CopyTruncated(data.szInfoTitle, ARRAYSIZE(data.szInfoTitle), title);
    CopyTruncated(data.szInfo, ARRAYSIZE(data.szInfo), text);
    Shell_NotifyIconW(NIM_MODIFY, &data);
}
