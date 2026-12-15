#pragma once

#include "Common.h"

namespace util {

std::wstring Trim(std::wstring_view s);
std::wstring ToLower(std::wstring_view s);
bool EqualsNoCase(std::wstring_view a, std::wstring_view b);

// Splits on `sep`, trims each part and drops empty parts.
std::vector<std::wstring> Split(std::wstring_view s, wchar_t sep);
std::wstring Join(const std::vector<std::wstring>& parts, std::wstring_view sep);

std::wstring Printf(_Printf_format_string_ const wchar_t* fmt, ...);

std::wstring ExePath();
// Running as administrator (an elevated token).
bool IsElevated();
std::wstring ExeDirectory();

// Debug log. Always goes to OutputDebugString; also to a file once
// SetLogFile() has been called (AudioSwitch.exe --log).
void SetLogFile(const std::wstring& path);
void Log(_Printf_format_string_ const wchar_t* fmt, ...);

}  // namespace util
