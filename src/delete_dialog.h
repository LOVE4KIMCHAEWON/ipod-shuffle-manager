#pragma once

#include <windows.h>
#include <string>
#include <vector>

namespace ipod {

inline constexpr int delete_cancel = -1, delete_back = -2;
int confirm_deletion(HINSTANCE instance, HWND owner, bool chinese, const std::wstring& title,
                     const std::wstring& summary, const std::vector<std::wstring>& options,
                     const std::vector<std::wstring>& details = {}, int initial = 0);

}  // namespace ipod
