#pragma once

#include <windows.h>
#include <string>

namespace ipod {

enum class Notice { info, warning, error };

// Message box in the app's visual language: an icon, a heading, optional wrapped body
// text and pill buttons. Without a cancel label only the primary button is shown.
// Returns true when the primary button is chosen.
bool notice(HINSTANCE instance, HWND owner, Notice kind, const std::wstring& caption, const std::wstring& heading,
            const std::wstring& body, const std::wstring& primary, const std::wstring& cancel = {});

}  // namespace ipod
