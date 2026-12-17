#pragma once

#include "library.h"

namespace ipod {

struct DeleteEntry { std::size_t index; fs::path track; };
struct DeleteRequest {
    std::vector<fs::path> playlists;
    fs::path folder;
    fs::path entry_list;
    std::vector<DeleteEntry> entries;
    std::vector<fs::path> music;
};

enum class DeleteMusic { keep, unshared, all };

struct DeleteTrack {
    fs::path relative;
    std::string title;
    std::uint64_t bytes = 0;
    fs::file_time_type modified = fs::file_time_type::min();
    bool present = false;
    std::vector<fs::path> other_playlists;
};

struct DeletePlan {
    DeleteRequest request;
    std::vector<Playlist> snapshot;
    std::set<std::string> lists_to_delete;
    // The normalized managed path is the track identity used by the M3U8 library.
    std::map<std::string, DeleteTrack> tracks;
    std::size_t shared = 0, present = 0, other_playlists = 0;
    std::uint64_t bytes = 0;
};

struct DeleteReport {
    std::set<std::string> playlists, music;
    std::set<std::size_t> entries;
    std::vector<std::string> issues;
};

DeletePlan plan_delete(const Library& library, DeleteRequest request);
bool deletes_music(const DeleteTrack& track, DeleteMusic choice);
DeleteReport execute_delete(const Library& library, const DeletePlan& plan, DeleteMusic choice);

}  // namespace ipod
