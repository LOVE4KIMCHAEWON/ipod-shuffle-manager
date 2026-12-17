#pragma once

#include "sync.h"
#include "json/json.hpp"

namespace ipod {
using Json = nlohmann::json;
inline constexpr auto sd_path = "iPod_Control/iTunes/iTunesSD";
inline constexpr auto db_path = "iPod_Control/iTunes/iTunesDB";
inline constexpr auto stats_path = "iPod_Control/iTunes/iTunesStats";
inline constexpr auto pstate_path = "iPod_Control/iTunes/iTunesPState";
inline constexpr auto voice_db_path = "iPod_Control/Speakable/VoiceOverDB";
inline constexpr auto encoder_name = "windows-aac-lc/2";

struct SyncSong {
    Track track;
    std::map<unsigned, std::uint64_t> cached_aac;
};
struct SyncCatalogue {
    std::map<std::string, SyncSong> songs;
    std::map<std::string, std::uint64_t> cached_voice;
};
struct Binding {
    std::string local, revision, voice, encoder;
    unsigned kbps = 0;
    FileStamp audio, speech;
};
struct DeviceInventory {
    Device device;
    Shuffle contents;
    Bytes sd, db, stats, pstate, voice;
    std::map<std::string, FileStamp> files;
    // Every file name in the song folders, as path keys, so a new song never takes the name of
    // a file the databases do not list.
    std::set<std::string> music_names;
    std::vector<fs::path> music_dirs;
    std::map<std::uint64_t, Binding> bindings;
    std::map<std::string, std::uint64_t> lists;
    std::map<std::uint64_t, std::pair<std::string, FileStamp>> list_voices;
    std::map<std::string, Binding> legacy;
    bool associated = false;
};
struct SyncState {
    InventoryPtr initial;
    CataloguePtr catalogue;
    std::map<std::string, std::uint64_t> speech_sizes;
    std::map<std::uint64_t, Binding> bindings;
    std::map<std::string, std::uint64_t> lists;
    std::map<std::uint64_t, std::pair<std::string, FileStamp>> list_voices;
    std::map<std::uint64_t, fs::path> paths;
};
void require_managed(const fs::path&);
void require_idle(const Device&);
FileStamp device_stamp(const fs::path&);
fs::path sync_root(const Library&, const Device&);
void save_bindings(const Library&, const SyncPlan&);
std::vector<const Change*> execution_order(const std::vector<Change>&, bool low_space);
bool delete_before_write(const Change&, bool low_space);
bool database_file(const fs::path&);
void report_stage(const SyncProgress*, SyncStage, std::size_t, std::size_t, std::uint64_t = 0, std::uint64_t = 0);
}  // namespace ipod
