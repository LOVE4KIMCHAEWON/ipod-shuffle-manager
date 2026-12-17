#pragma once

#include "library.h"
#include <windows.h>

namespace ipod {

std::vector<fs::path> pick_library_tracks(HINSTANCE instance, HWND owner,
                                          const std::vector<Track>& tracks, bool chinese);

}  // namespace ipod
