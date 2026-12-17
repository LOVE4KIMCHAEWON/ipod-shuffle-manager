#pragma once

#include "itunes.h"

#include <functional>
#include <map>
#include <set>

namespace ipod {

struct Track {
    fs::path relative;
    Tags tags;
    std::string hash;
    std::uint64_t bytes = 0;  // file size when the track was read
    std::vector<std::string> itunes_ids;
    std::string local_id, revision;
    FileStamp stamp;
    MediaInfo media;
};

struct Playlist {
    fs::path relative;
    std::vector<fs::path> tracks;
    fs::file_time_type modified = fs::file_time_type::min();
};

struct PlaylistMove { fs::path from, to; };
bool in_playlist_folder(const fs::path& item, const fs::path& folder);
fs::path moved_playlist_path(const fs::path& path, const std::vector<PlaylistMove>& moves);

void reorder_playlist_entries(Playlist& playlist, const std::vector<std::size_t>& from,
                              std::size_t destination);

struct ImportReport {
    unsigned added = 0, reused = 0, playlists = 0;
    std::vector<std::string> issues;
    std::size_t playlist_entries = 0;
    std::string text() const;
};

struct Settings {
    fs::path library_root;
    std::string ui_language, voice_language;
    std::vector<std::string> selected;
    fs::path itunes_source;
    bool voice_enabled = true;
    // iPodVoiceOver.dll chosen by the user; relative to the settings folder when inside it.
    fs::path voiceover_kit;
    int sidebar_width = 0;  // Device-independent pixels. Zero uses the default layout.
    bool playlists_collapsed = false;
    std::vector<std::string> collapsed_playlist_folders;
    std::map<std::string, Conversion> conversions;  // by device identity
};

enum class ImportStage { indexing, tracks, playlists };
using ImportProgress = std::function<void(ImportStage, std::size_t completed, std::size_t total)>;

Settings load_settings(const fs::path& file, const fs::path& default_root);
void save_settings(const fs::path& file, const Settings& settings);

class Library {
public:
    explicit Library(fs::path root);
    const fs::path root, music, lists, voices, backups, cache;

    std::vector<Track> tracks(bool save_catalogue = true) const;
    std::vector<Playlist> playlists() const;
    std::vector<fs::path> playlist_folders() const;
    Track track(const fs::path& relative) const;
    Playlist playlist(const fs::path& relative) const;
    void refresh_playlist(Playlist& playlist) const;
    fs::path music_file(const fs::path& relative) const;
    void save_playlist(const Playlist& playlist) const;
    void append_playlist_tracks(const fs::path& playlist, const std::vector<fs::path>& tracks) const;
    Playlist new_playlist(std::string_view name, const fs::path& folder = {}) const;
    Playlist rename_playlist(const Playlist& playlist, std::string_view name) const;
    fs::path new_playlist_folder(std::string_view name, const fs::path& parent = {}) const;
    std::vector<PlaylistMove> rename_playlist_folder(const fs::path& folder, std::string_view name) const;
    std::vector<PlaylistMove> move_playlist_items(const std::vector<fs::path>& items, const fs::path& folder) const;
    std::vector<PlaylistMove> unwrap_playlist_folder(const fs::path& folder) const;
    Track edit_track(const Track& track, const Tags& tags) const;

    ImportReport import_files(const std::vector<fs::path>& files, const fs::path& destination = {});
    ImportReport import_m3u(const fs::path& file);
    ImportReport import_itunes(const SourceLibrary& source, const std::set<std::string>& selected, bool entire,
                               const ImportProgress& progress = {});

private:
    std::map<std::string, fs::path> hashes;
    void index_hashes();
    fs::path import_one(const SourceTrack& track, ImportReport& report);
    void report(const ImportReport& report) const;
};

}  // namespace ipod
