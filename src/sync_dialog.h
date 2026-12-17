#pragma once

#include "sync.h"

#include <windows.h>
#include <cstdint>
#include <string>

namespace ipod {

// "921 MB" below one gigabyte, "1.20 GB" above (decimal units, as Windows Explorer's
// device pages and the shuffle packaging use).
std::wstring size_text(std::uint64_t bytes);
// Marketing capacity, e.g. 2,016,387,072 bytes is a "2 GB" shuffle.
std::wstring capacity_text(std::uint64_t bytes);

// Shows the pre-sync review (changes, playlists, final storage and issues) and returns
// true when the user chooses to apply it.
bool review_sync(HINSTANCE instance, HWND owner, const SyncPlan& plan, bool chinese);

}  // namespace ipod
