#pragma once

#include "core.h"

namespace ipod {

struct SourceTrack {
    std::string id;
    std::string persistent_id;
    fs::path path;
    Tags tags;
    bool protected_media = false;
};

struct SourceList {
    std::string id, parent, name;
    std::vector<std::string> tracks;
    bool folder = false, smart = false, unsupported = false;
    // iTunes "distinguished kind": non-zero for built-in lists such as Music, Movies or Downloaded.
    unsigned kind = 0;
};

struct SourceLibrary {
    std::vector<SourceTrack> tracks;
    std::vector<SourceList> playlists;
};

SourceLibrary read_itunes(const fs::path& path);
std::vector<fs::path> itunes_library_candidates(const fs::path& remembered);

}  // namespace ipod
