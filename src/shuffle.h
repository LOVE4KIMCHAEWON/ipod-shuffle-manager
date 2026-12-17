#pragma once

#include "core.h"

#include <set>

namespace ipod {

struct DeviceTrack {
    std::uint64_t id = 0;
    fs::path relative;
    Tags tags;
    MediaInfo media;
    std::uint32_t bytes = 0;
    Bytes original;
    std::uint32_t modified_mac = 0;  // Modification time recorded by iTunes, seconds since 1904.
    // The album and artist numbers of the iTunesDB track record (mhit +0x120 and +0x1E0).
    // iTunes writes the same values to iTunesSD (rths +312 and +336) for every track.
    std::uint32_t album_link = 0, artist_link = 0;
    // Mac seconds in local time: the date the track joined the device (mhit +0x68, repeated in
    // its playlist items at mhip +0x1C) and the file's date (mhit +0x20). Zero means unknown.
    std::uint32_t added_mac = 0, file_mac = 0;
    // The iTunesDB record carries the gapless fields (mhit +0xB8 to +0xC8), as every record
    // iTunes writes does. Records of releases before December 2026 left them zero.
    bool db_timing = false;
};

struct DeviceList {
    std::uint64_t id = 0;
    std::string name;
    std::vector<std::uint64_t> tracks;
    bool master = false;
};

// The track table order is the iTunesDB track order. The master list in this model follows that
// table, as the iTunesDB master does; make_sd derives the iTunesSD master order from it.
struct Shuffle {
    std::vector<DeviceTrack> tracks;
    std::vector<DeviceList> lists;
    Bytes sd_header;
    std::uint64_t db_library_id = 0, db_master_id = 0;
    bool voiceover = true;
    // Mac seconds, local time, of this write: the date of new tracks and playlists.
    std::uint32_t now_mac = 0;
};

// One VoiceOverDB entry: a song (SSRT) or a playlist (SSLP) and the phrase iTunes hashes for it.
// A record holding the hash of phrase or of alternative is current.
struct VoiceItem {
    std::uint64_t id = 0;
    bool playlist = false;
    std::string phrase, alternative;
};
// FNV-1, 64 bit: the phrase hash of VoiceOverDB records.
std::uint64_t phrase_hash(std::string_view text);
// iTunes' update of Speakable/VoiceOverDB (research/device-behavior/VOICEOVERDB.md): records of
// removed songs and playlists are deleted; an item without a current record gets one, with an
// empty text and the language code that language() returns (a negative value means the file's
// default language, which playlists always take); every other record stays byte for byte,
// stale ones included. Returns previous unchanged when its layout is not the one verified.
Bytes update_voiceover_db(const Bytes& previous, const std::set<std::uint64_t>& removed_tracks,
                          const std::set<std::uint64_t>& removed_lists, const std::vector<VoiceItem>& items,
                          const std::function<int(const VoiceItem&)>& language);
// The VoiceOverDB language code of an engine language identifier (en_US, zh_CN, ...), as iTunes
// wrote it for songs: 0 English, 7 Chinese, 20 Japanese, 21 Korean. Other languages have not
// been observed and return -1.
int voiceover_language_code(std::string_view language);

Shuffle read_sd(const Bytes& data);
Bytes make_sd(const Shuffle& shuffle);
Bytes make_itunes_db(const Shuffle& shuffle, std::uint64_t library_id);
Bytes append_itunes_db(const Bytes& previous, const std::vector<DeviceTrack>& additions, std::uint32_t now_mac = 0);
// Full playlist sync on a database written by iTunes. Keeps the header, the auxiliary
// sections (album list, smart lists, Genius identifier), unchanged track records and the
// settings of retained playlists; rewrites the track table, the playlist members and the
// album list for `desired`. Throws for layouts it has not been validated against.
Bytes rebuild_itunes_db(const Bytes& previous, const Shuffle& desired);
// Reads track metadata, list names and the album and artist numbers from iTunesDB into a model
// read from iTunesSD. With verify_membership it also checks that both databases agree.
void read_itunes_db(const Bytes& data, Shuffle& shuffle, bool verify_membership = false);
// The iTunesSD order of All Songs as iTunes writes it: longest stop time first, equal times in
// table order.
std::vector<std::uint64_t> playback_master(const std::vector<DeviceTrack>& tracks);
// The iTunesPState that iTunes writes with every database: the volume word kept, the play
// position cleared. Unknown layouts are returned unchanged.
Bytes reset_play_state(const Bytes& previous);
Shuffle inspect_shuffle(const fs::path& root);
std::string voice_path(std::uint64_t id, bool playlist);

}  // namespace ipod
