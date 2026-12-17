#pragma once

#include "itunes.h"
#include <windows.h>
#include <set>

namespace ipod {
struct ItunesSelection {
    std::set<std::string> playlists;
    bool entire = false, browse = false;
};

ItunesSelection select_itunes_playlists(HINSTANCE instance, HWND owner, const SourceLibrary& source,
                                       const fs::path& file, bool chinese);
}
