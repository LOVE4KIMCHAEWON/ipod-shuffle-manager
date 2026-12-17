#include "shuffle.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <map>
#include <numeric>
#include <random>
#include <set>

namespace ipod {
namespace {
constexpr unsigned track_record = 372, list_record = 44, sd_version = 0x02010001;

void require(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

Bytes record(std::string_view tag, unsigned header) {
    Bytes result(header, 0);
    set_tag(result, 0, tag);
    set_le(result, 4, header);
    return result;
}

void append(Bytes& target, const Bytes& source) { target.insert(target.end(), source.begin(), source.end()); }

std::string slash_path(const fs::path& relative) {
    const auto path = relative.generic_u8string();
    require(path.size() <= 254 && lower(path).rfind("ipod_control/music/", 0) == 0 && !relative.has_root_path(),
            "Invalid shuffle music path");
    for (const auto& part : relative) require(part != "." && part != ".." && part.wstring().find(L':') == std::wstring::npos,
                                             "Unsafe shuffle music path");
    return '/' + path;
}

std::string path_from_track(View v) {
    auto path = v.str(24, 256);
    const auto end = path.find('\0');
    require(end != path.npos, "Unterminated iTunesSD filename");
    path.resize(end);
    require(!path.empty() && path.front() == '/', "Invalid iTunesSD filename");
    const auto p = fs::u8path(path.substr(1));
    slash_path(p);
    return path.substr(1);
}

void text_record(Bytes& dst, unsigned property, std::string_view value) {
    if (value.empty()) return;
    auto mhod = record("mhod", 24);
    set_le(mhod, 12, property);
    const auto w = wide(value);
    add_le(mhod, 1);
    add_le(mhod, w.size() * 2);
    add_le(mhod, 1);
    add_le(mhod, 0);
    for (auto c : w) add_le(mhod, c, 2);
    set_le(mhod, 8, mhod.size());
    append(dst, mhod);
    set_le(dst, 12, View(dst).u32(12) + 1);
}

std::string db_text(View mhod) {
    if (mhod.size < 40) return {};
    const auto enc = mhod.u32(24), n = mhod.u32(28);
    if (enc == 1) return utf16le(mhod.slice(40, n));
    if (enc == 2) return mhod.str(40, n);
    return {};
}

template<class Field>
std::size_t db_children(View parent, std::size_t start, unsigned n, Field field) {
    for (unsigned i = 0; i < n; ++i) {
        require(parent.is(start, "mhod"), "Invalid iTunesDB metadata record");
        const auto size = parent.u32(start + 8);
        require(size >= 24, "Invalid iTunesDB metadata size");
        field(parent.slice(start, size));
        start += size;
    }
    return start;
}

Bytes section(unsigned kind, std::string_view tag, unsigned count, const Bytes& entries) {
    auto result = record("mhsd", 96);
    set_le(result, 12, kind);
    auto list = record(tag, 92);
    set_le(list, 8, count);
    append(result, list);
    append(result, entries);
    set_le(result, 8, result.size());
    return result;
}

// What a new track record takes from the database it joins.
struct TrackContext {
    std::uint64_t library = 0;  // mhbd +0x24, repeated in mhit +0x124 and mhyp +0x3C
    // mhod 6. iTunes writes it in the computer's language ("AAC 音频文件"), so a database's own
    // records are the template.
    std::string aac_kind = "AAC audio file", mp3_kind = "MPEG audio file";
    std::uint32_t now = 0;
};

std::uint64_t playable_samples(const MediaInfo& media) {
    return media.samples ? media.samples : std::uint64_t(media.milliseconds) * media.rate / 1000;
}

// A track record as iTunes 12.13 writes one for a new song (research/device-behavior,
// DIFF-A1-F2.md, R6). Constant words are the values on every new record of that kind.
Bytes db_track(const DeviceTrack& t, unsigned numeric_id, const TrackContext& c) {
    const bool mp3 = t.media.kind == 1;
    auto r = record("mhit", 624);
    set_le(r, 0x10, numeric_id); set_le(r, 0x14, 1);
    set_le(r, 0x18, mp3 ? 0x4d503320 : 0x4d344120);
    r[0x1F] = mp3 ? 1 : 0;
    set_le(r, 0x20, t.file_mac);
    set_le(r, 0x24, t.bytes); set_le(r, 0x28, t.media.milliseconds);
    set_le(r, 0x2C, t.tags.track); set_le(r, 0x38, t.media.bitrate); set_le(r, 0x3C, t.media.rate << 16);
    set_le(r, 0x5C, t.tags.disc);
    set_le(r, 0x68, t.added_mac ? t.added_mac : c.now);
    set_le(r, 0x70, t.id, 8);
    set_le(r, 0x7C, 0xffff0000u);
    const float rate = float(t.media.rate);
    std::uint32_t rate_bits = 0;
    std::memcpy(&rate_bits, &rate, 4);
    set_le(r, 0x88, rate_bits);
    set_le(r, 0x90, mp3 ? 0xc : 0x1000033);
    set_le(r, 0xA4, 2);
    set_le(r, 0xA8, t.id, 8);
    set_le(r, 0xB0, mp3 ? 0x10000 : 0x20000);
    set_le(r, 0xB8, t.media.pregap); set_le(r, 0xBC, playable_samples(t.media), 8); set_le(r, 0xC8, t.media.postgap);
    set_le(r, 0xCC, 0x2000003); set_le(r, 0xD0, 1); set_le(r, 0x100, 1);
    set_le(r, 0x124, c.library, 8); set_le(r, 0x12C, t.bytes);
    set_le(r, 0x134, 0x80808080u); set_le(r, 0x138, 0x8080); set_le(r, 0x168, 0x20);
    if (!mp3) set_le(r, 0x194, 0x100);
    // iTunes numbers a new track in steps of four and records the number two above it here.
    set_le(r, 0x1F4, numeric_id + 2); set_le(r, 0x20C, 2);
    auto path = slash_path(t.relative);
    std::replace(path.begin(), path.end(), '/', ':');
    // iTunes writes a string only for a tag the song has, in this order: title, artist, album,
    // kind, path (every record in its databases on the owner's shuffle).
    // text_record leaves out an empty string.
    text_record(r, 1, t.tags.title); text_record(r, 4, t.tags.artist); text_record(r, 3, t.tags.album);
    text_record(r, 6, mp3 ? c.mp3_kind : c.aac_kind);
    text_record(r, 2, path);
    set_le(r, 8, r.size());
    return r;
}

// A playlist item as iTunes writes it: its number, repeated in its mhod 100, the track's number,
// date added and 64-bit ID, and a 64-bit value unique to the item record.
Bytes db_item(unsigned track, unsigned number, std::uint32_t added, std::uint64_t track_id, std::uint64_t unique,
              unsigned position_size) {
    auto member = record("mhip", 76);
    set_le(member, 0x0C, 1); set_le(member, 0x14, number); set_le(member, 0x18, track);
    set_le(member, 0x1C, added); set_le(member, 0x2C, track_id, 8); set_le(member, 0x3C, unique, 8);
    auto pos = record("mhod", 24);
    pos.resize(position_size);
    set_le(pos, 8, pos.size()); set_le(pos, 12, 100); set_le(pos, 24, number);
    append(member, pos);
    set_le(member, 8, member.size());
    return member;
}

// Fresh nonzero values for item records' +0x3C, never one already in use.
class UniqueValues {
public:
    explicit UniqueValues(std::set<std::uint64_t> used) : used_(std::move(used)),
        engine_(std::random_device{}() ^ std::uint64_t(std::chrono::steady_clock::now().time_since_epoch().count())) {}
    std::uint64_t next() {
        for (;;) {
            const auto value = engine_();
            if (value && used_.insert(value).second) return value;
        }
    }
private:
    std::set<std::uint64_t> used_;
    std::mt19937_64 engine_;
};

TrackContext track_context(View db, const std::map<std::uint64_t, View>& tracks, std::uint32_t now) {
    TrackContext c;
    c.library = db.size >= 0x2C ? db.u64(0x24) : 0;
    c.now = now;
    bool aac = false, mp3 = false;
    for (const auto& [id, item] : tracks) {
        const auto type = item.u32(0x18);
        auto& found = type == 0x4d344120 ? aac : mp3;
        if (found || (type != 0x4d344120 && type != 0x4d503320)) continue;
        std::string kind;
        db_children(item, item.u32(4), item.u32(12), [&](View child) { if (child.u32(12) == 6) kind = db_text(child); });
        if (kind.empty()) continue;
        (type == 0x4d344120 ? c.aac_kind : c.mp3_kind) = kind;
        found = true;
    }
    return c;
}

Bytes bytes_of(View src) { return {src.data, src.data + src.size}; }

// Offset of the album list ID in a fourth-generation mhit, measured on an iTunes 12.13 database.
constexpr std::size_t album_field = 288;
// Offset of the artist number in the same record. iTunes copies both numbers to iTunesSD.
constexpr std::size_t artist_field = 480;

// The text of one string child of an mhit, mhyp or mhia record; empty when absent.
std::string child_text(View item, unsigned type) {
    std::string result;
    db_children(item, item.u32(4), item.u32(12), [&](View child) { if (child.u32(12) == type) result = db_text(child); });
    return result;
}

// Offset just after an mhyp's string and settings children, where its members start.
std::size_t members_start(View list) { return db_children(list, list.u32(4), list.u32(12), [](View) {}); }

// True when an existing track record already describes the desired track exactly.
bool same_track(View old, const DeviceTrack& t) {
    auto path = slash_path(t.relative);
    std::replace(path.begin(), path.end(), '/', ':');
    // A record without the gapless fields was written by a release before December 2026; it is
    // rewritten once in iTunes' form.
    const bool timing = old.u32(4) >= 0xC8 && (old.u32(0xBC) || old.u32(0xC0));
    return timing && old.u32(36) == t.bytes && old.u32(40) == t.media.milliseconds &&
           old.u32(44) == t.tags.track && old.u32(92) == t.tags.disc &&
           child_text(old, 1) == t.tags.title && child_text(old, 3) == t.tags.album &&
           child_text(old, 4) == t.tags.artist && lower(child_text(old, 2)) == lower(path);
}

// A string or settings child of a playlist header, whole; empty when absent.
Bytes child_record(View list, unsigned type) {
    Bytes result;
    db_children(list, list.u32(4), list.u32(12), [&](View child) {
        if (child.u32(12) == type && result.empty()) result = bytes_of(child);
    });
    return result;
}

// The most frequent value, the first one seen among equals.
Bytes most_common(const std::vector<Bytes>& values) {
    std::map<Bytes, std::size_t> counts;
    const Bytes* best = nullptr;
    std::size_t top = 0;
    for (const auto& v : values) {
        if (v.empty()) continue;
        const auto n = ++counts[v];
        if (n > top) { top = n; best = &v; }
    }
    return best ? *best : Bytes{};
}

}  // namespace

Shuffle read_sd(const Bytes& bytes) {
    const View data(bytes);
    require(data.is(0, "bdhs") && data.u32(8) == 64, "Unsupported iTunesSD header");
    require(data.u32(4) == sd_version || data.u32(4) == 0x02000003, "Unknown iTunesSD database version");
    Shuffle result;
    result.sd_header.assign(bytes.begin(), bytes.begin() + 64);
    const auto count = data.u32(12), number_lists = data.u32(16);
    require(count <= 100000 && number_lists <= 10000, "iTunesSD table count exceeds limits");
    result.voiceover = data.u8(29) != 0;
    const std::size_t th = data.u32(36), ph = data.u32(40);
    require(data.is(th, "hths") && data.is(ph, "hphs"), "Invalid shuffle table signature");
    require(data.u32(th+8) == count && data.u32(th+4) == 20 + 4 * count, "Invalid shuffle track header");
    require(data.u32(ph+8) == number_lists && data.u32(ph+4) >= 20 + 4 * number_lists, "Invalid shuffle playlist header");
    const auto lp_start = ph + data.u32(ph+4);
    require(lp_start <= data.size, "Shuffle playlist table is truncated");
    std::size_t cursor = th + data.u32(th+4);
    std::set<std::uint64_t> track_ids, list_ids;
    std::set<std::string> track_paths;
    for (unsigned n = 0; n < count; ++n) {
        require(data.u32(th+20+4*n) == cursor && data.is(cursor, "rths"), "Invalid shuffle track offset");
        auto v = data.slice(cursor, track_record);
        require(v.u32(4) == track_record, "Unknown shuffle track record size");
        DeviceTrack t;
        t.relative = fs::u8path(path_from_track(v));
        t.id = v.u64(328);
        require(t.id && track_ids.insert(t.id).second && track_paths.insert(path_key(t.relative)).second,
                "Duplicate shuffle track ID or device path");
        t.media.kind = v.u32(20);
        t.media.milliseconds = v.u32(12);
        t.media.pregap = v.u32(288); t.media.postgap = v.u32(292); t.media.samples = v.u32(296);
        t.tags.title = t.relative.stem().u8string();
        t.tags.track = v.u16(316); t.tags.disc = v.u16(318);
        t.album_link = v.u32(312); t.artist_link = v.u32(336);
        t.original.assign(v.data, v.data + v.size);
        result.tracks.push_back(std::move(t));
        cursor += track_record;
    }
    require(cursor == ph, "Track table does not end at the shuffle playlist table");
    cursor = lp_start;
    for (unsigned n = 0; n < number_lists; ++n) {
        require(data.u32(lp_start-4*number_lists+4*n) == cursor && data.is(cursor, "lphs"), "Invalid shuffle playlist offset");
        const auto length = data.u32(cursor+4), ntracks = data.u32(cursor+8);
        require(length == list_record + 4ull * ntracks, "Invalid shuffle playlist length");
        const auto v = data.slice(cursor, length);
        DeviceList p;
        p.id = v.u64(16); p.master = v.u32(24) == 1;
        require(list_ids.insert(p.id).second, "Duplicate shuffle playlist ID");
        p.name = p.master ? "All Songs" : "Playlist " + std::to_string(n);
        for (unsigned i = 0; i < ntracks; ++i) {
            const auto index = v.u32(list_record + i * 4);
            require(index < count, "Shuffle playlist references a missing track");
            p.tracks.push_back(result.tracks[index].id);
        }
        result.lists.push_back(std::move(p));
        cursor += length;
    }
    require(cursor == data.size, "Unexpected data at the end of iTunesSD");
    return result;
}

Bytes make_sd(const Shuffle& s) {
    require(s.tracks.size() <= 100000 && s.lists.size() <= 10000, "Shuffle database is too large");
    auto out = s.sd_header.size() == 64 ? s.sd_header : Bytes(64);
    set_tag(out, 0, "bdhs"); set_le(out, 4, sd_version); set_le(out, 8, 64);
    set_le(out, 12, s.tracks.size()); set_le(out, 16, s.lists.size());
    out[29] = s.voiceover ? 1 : 0;
    set_le(out, 32, s.tracks.size()); set_le(out, 36, 64);
    auto h = record("hths", 20 + 4 * unsigned(s.tracks.size()));
    set_le(h, 8, s.tracks.size());
    append(out, h);
    std::map<std::uint64_t, unsigned> indexes;
    for (unsigned i = 0; i < s.tracks.size(); ++i) {
        const auto& t = s.tracks[i];
        require(t.id && indexes.emplace(t.id, i).second, "Invalid or duplicate shuffle track ID");
        require(t.media.kind == 1 || t.media.kind == 2, "Cannot write an unsupported device audio type");
        set_le(out, 84 + i*4, out.size());
        auto item = t.original.size() == track_record ? t.original : record("rths", track_record);
        set_le(item, 12, t.media.milliseconds); set_le(item, 20, t.media.kind);
        std::fill(item.begin()+24, item.begin()+280, 0);
        set_tag(item, 24, slash_path(t.relative));
        if (t.original.empty()) item[284] = 1;
        // iTunes' gapless description. pregap + samples + postgap must stay within the samples
        // the file decodes to: a record promising more was not played by the firmware (R3).
        if (t.original.empty() || t.media.samples) {
            set_le(item, 288, t.media.pregap); set_le(item, 292, t.media.postgap);
            set_le(item, 296, std::min<std::uint64_t>(playable_samples(t.media), 0xffffffffu));
        }
        set_le(item, 312, t.album_link);
        set_le(item, 316, t.tags.track, 2); set_le(item, 318, t.tags.disc, 2);
        set_le(item, 328, t.id, 8);
        set_le(item, 336, t.artist_link);
        append(out, item);
    }
    const auto playlist_header = out.size();
    set_le(out, 40, playlist_header);
    // The fourth-generation Apple fixture has a 68-byte prefix before its offset table.
    auto hp = record("hphs", 68 + 4 * unsigned(s.lists.size()));
    set_le(hp, 8, s.lists.size());
    const auto masters = std::count_if(s.lists.begin(), s.lists.end(), [](const DeviceList& v) { return v.master; });
    set_le(hp, 12, masters);
    set_le(hp, 16, s.lists.size() - masters);
    for (unsigned offset : {20, 28, 36, 44}) set_le(hp, offset, 0xffffffffu);
    append(out, hp);
    for (unsigned i = 0; i < s.lists.size(); ++i) {
        const auto& list = s.lists[i];
        if (list.master) {
            auto have = list.tracks;
            std::vector<std::uint64_t> all;
            for (const auto& t : s.tracks) all.push_back(t.id);
            std::sort(have.begin(), have.end()); std::sort(all.begin(), all.end());
            require(have == all, "The master playlist must hold every track once");
        }
        // iTunes orders All Songs differently in each database: iTunesDB follows the track
        // table, iTunesSD puts the longest tracks first. Regular lists are the same in both.
        const auto members = list.master ? playback_master(s.tracks) : list.tracks;
        set_le(out, playlist_header + 68 + 4*i, out.size());
        auto item = record("lphs", list_record + 4 * unsigned(members.size()));
        set_le(item, 8, members.size()); set_le(item, 12, members.size());
        set_le(item, 16, list.id, 8); set_le(item, 24, list.master ? 1 : 2);
        for (unsigned n = 0; n < members.size(); ++n) set_le(item, list_record + 4*n, indexes.at(members[n]));
        append(out, item);
    }
    return out;
}

std::vector<std::uint64_t> playback_master(const std::vector<DeviceTrack>& tracks) {
    std::vector<std::size_t> order(tracks.size());
    std::iota(order.begin(), order.end(), std::size_t(0));
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return tracks[a].media.milliseconds > tracks[b].media.milliseconds;
    });
    std::vector<std::uint64_t> ids;
    for (const auto i : order) ids.push_back(tracks[i].id);
    return ids;
}

Bytes reset_play_state(const Bytes& previous) {
    // Every iTunes sync observed so far leaves a 136-byte file holding only the first word.
    if (previous.size() != 136) return previous;
    Bytes out(previous.size(), 0);
    std::copy_n(previous.begin(), 4, out.begin());
    return out;
}

Bytes make_itunes_db(const Shuffle& s, std::uint64_t library_id) {
    if (s.db_library_id) library_id = s.db_library_id;
    auto out = record("mhbd", 244);
    set_le(out, 12, 1); set_le(out, 16, 0x73); set_le(out, 20, 3); set_le(out, 24, library_id, 8);
    set_le(out, 32, 2, 2); set_le(out, 0x24, library_id, 8);
    TrackContext context;
    context.library = library_id; context.now = s.now_mac;
    Bytes tracks, lists;
    std::map<std::uint64_t, unsigned> numeric;
    std::map<std::uint64_t, std::uint32_t> added;
    for (unsigned i = 0; i < s.tracks.size(); ++i) {
        const auto& t = s.tracks[i];
        numeric[t.id] = 10000 + 4 * i;
        added[t.id] = t.added_mac ? t.added_mac : s.now_mac;
        append(tracks, db_track(t, numeric[t.id], context));
    }
    UniqueValues unique({});
    unsigned next = 10000 + 4 * unsigned(s.tracks.size());
    for (const auto& p : s.lists) {
        auto r = record("mhyp", 184);
        set_le(r, 16, p.tracks.size()); r[20] = p.master ? 1 : 0;
        set_le(r, 0x18, s.now_mac);
        set_le(r, 28, p.master ? (s.db_master_id ? s.db_master_id : library_id) : p.id, 8);
        set_le(r, 40, 1, 2); set_le(r, 44, 1);
        if (!p.master) {
            set_le(r, 0x3C, library_id, 8); set_le(r, 0x44, p.id, 8); set_le(r, 0x54, 0x01000000);
            set_le(r, 0x58, s.now_mac);
        }
        text_record(r, 1, p.name);
        for (const auto track : p.tracks) {
            const auto number = next++;
            append(r, db_item(numeric.at(track), number, added.at(track), track, unique.next(), 44));
        }
        set_le(r, 8, r.size());
        append(lists, r);
    }
    append(out, section(1, "mhlt", unsigned(s.tracks.size()), tracks));
    append(out, section(3, "mhlp", unsigned(s.lists.size()), lists));
    append(out, section(2, "mhlp", unsigned(s.lists.size()), lists));
    set_le(out, 8, out.size());
    return out;
}

Bytes append_itunes_db(const Bytes& previous, const std::vector<DeviceTrack>& additions, std::uint32_t now) {
    if (additions.empty()) return previous;
    const View db(previous);
    require(db.is(0,"mhbd") && db.u32(4)==244 && db.u32(8)==db.size && db.u32(16)==0x73 &&
            db.u16(0x30)==0 && db.u16(0x70)==0, "Append requires the verified unsigned shuffle companion layout");
    std::vector<View> sections;
    std::set<unsigned> kinds;
    std::map<std::uint64_t, View> known_tracks;
    std::set<std::uint64_t> item_values;
    unsigned highest_id=0;
    for (std::size_t offset=244; offset<db.size;) {
        require(db.is(offset,"mhsd"), "Invalid companion section");
        const auto s=db.slice(offset,db.u32(offset+8));
        const auto kind=s.u32(12);
        require(s.u32(4)==96 && kinds.insert(kind).second, "Unsupported or repeated companion section");
        sections.push_back(s);
        offset+=s.size;
        if (kind==4 || kind==9) continue;
        require((kind==1 && s.is(96,"mhlt")) || ((kind==2 || kind==3 || kind==5) && s.is(96,"mhlp")),
                "Unrecognized companion section could contain dependent data");
        const auto count=s.u32(104);
        std::size_t pos=96+s.u32(100);
        for (unsigned i=0; i<count; ++i) {
            require(s.is(pos,kind==1?"mhit":"mhyp"),"Expected a companion table entry");
            const auto item=s.slice(pos,s.u32(pos+8));
            if (kind==1) {
                highest_id=std::max(highest_id,item.u32(16));
                if (item.u32(4)>=0x200) highest_id=std::max(highest_id,item.u32(0x1F4));
                known_tracks.emplace(item.u64(112),item);
            } else {
                auto member=db_children(item,item.u32(4),item.u32(12),[](View){});
                for (unsigned j=0; j<item.u32(16); ++j) {
                    require(item.is(member,"mhip") && item.u32(member+8)>=76,"Unknown companion member layout");
                    highest_id=std::max(highest_id,item.u32(member+20));
                    item_values.insert(item.u64(member+0x3C));
                    member+=item.u32(member+8);
                }
            }
            pos+=item.size;
        }
        require(pos==s.size,"Trailing companion entries are unsupported for append");
    }
    require(kinds.count(1) && kinds.count(2) && kinds.count(3) && kinds.size()==db.u32(20),
            "Incomplete companion database");
    require(highest_id+std::uint64_t(additions.size())*5 < 0xffffffffu, "No available numeric companion IDs");
    const auto context=track_context(db,known_tracks,now);
    // Track numbers step by four, as iTunes allocates them; item numbers follow.
    const auto track_number=[&](unsigned i) { return highest_id+1+4*i; };
    const auto item_number=[&](unsigned i) { return highest_id+1+4*unsigned(additions.size())+i; };
    UniqueValues unique(item_values);
    std::vector<std::uint64_t> item_ids;
    for (unsigned i=0; i<additions.size(); ++i) item_ids.push_back(unique.next());
    auto result=bytes_of(db.slice(0,244));
    for (const auto& original:sections) {
        auto s=bytes_of(original);
        const auto kind=original.u32(12);
        if (kind==1) {
            for (unsigned i=0; i<additions.size(); ++i) append(s,db_track(additions[i],track_number(i),context));
            set_le(s,104,original.u32(104)+additions.size());
        } else if (kind==2 || kind==3) {
            const auto start=96+original.u32(100);
            const auto master=original.slice(start,original.u32(start+8));
            require(master.u8(20)==1,"The master playlist must be first");
            auto pos=db_children(master,master.u32(4),master.u32(12),[](View child){
                const auto type=child.u32(12);
                require(type==1 || type==100 || type==102,"Master has an unvalidated dependent index");
            });
            unsigned last=0, position_size=40;
            for (unsigned i=0; i<master.u32(16); ++i) {
                const auto member=master.slice(pos,master.u32(pos+8));
                const auto mark=member.u32(4);
                require(member.is(0,"mhip") && member.u32(12)==1 && member.is(mark,"mhod") && member.u32(mark+12)==100,
                        "Unsupported master playlist position");
                position_size=member.u32(mark+8);
                require((position_size==40 || position_size==44) && mark+position_size==member.size,
                        "Unknown master playlist positions");
                last=std::max(last,member.u32(mark+24));
                pos+=member.size;
            }
            require(pos==master.size && last+std::uint64_t(additions.size())<0xffffffffu,
                    "Unsupported master playlist tail");
            Bytes members;
            for (unsigned i=0; i<additions.size(); ++i) {
                const auto& t=additions[i];
                append(members,db_item(track_number(i),item_number(i),t.added_mac?t.added_mac:now,t.id,item_ids[i],
                                       position_size));
            }
            s.insert(s.begin()+start+master.size,members.begin(),members.end());
            set_le(s,start+8,master.size+members.size());
            set_le(s,start+16,master.u32(16)+additions.size());
        }
        set_le(s,8,s.size());
        append(result,s);
    }
    set_le(result,8,result.size());
    return result;
}

Bytes rebuild_itunes_db(const Bytes& previous, const Shuffle& desired) {
    const View db(previous);
    require(db.is(0,"mhbd") && db.u32(4)==244 && db.u32(8)==db.size && db.u32(16)==0x73 &&
            db.u16(0x30)==0 && db.u16(0x70)==0, "Rebuild requires the verified unsigned shuffle companion layout");
    std::vector<View> sections;
    std::set<unsigned> kinds;
    std::map<std::uint64_t, View> old_tracks;
    std::map<unsigned, View> old_albums;
    std::map<std::pair<std::string, std::string>, unsigned> album_ids;
    std::map<std::string, unsigned> artist_ids;
    std::map<unsigned, std::map<std::uint64_t, View>> old_lists;  // section kind -> playlist ID -> record
    std::map<unsigned, View> old_masters;
    std::set<std::uint64_t> item_values;
    unsigned highest = 0, position_size = 44;
    for (std::size_t offset = 244; offset < db.size;) {
        require(db.is(offset,"mhsd") && db.u32(offset+8) >= 96 && db.u32(offset+8) <= db.size-offset, "Invalid companion section");
        const auto s = db.slice(offset, db.u32(offset+8));
        const auto kind = s.u32(12);
        require(s.u32(4)==96 && kinds.insert(kind).second, "Unsupported or repeated companion section");
        sections.push_back(s);
        offset += s.size;
        if (kind == 9) continue;  // An opaque identifier string with no references.
        require((kind==1 && s.is(96,"mhlt")) || (kind==4 && s.is(96,"mhla")) ||
                ((kind==2 || kind==3 || kind==5) && s.is(96,"mhlp")),
                "Unrecognized companion section could contain dependent data");
        const auto count = s.u32(104);
        std::size_t pos = 96 + s.u32(100);
        for (unsigned i = 0; i < count; ++i) {
            const char* expected = kind==1 ? "mhit" : kind==4 ? "mhia" : "mhyp";
            require(s.is(pos, expected) && s.u32(pos+8) >= s.u32(pos+4) && s.u32(pos+8) <= s.size-pos,
                    "Expected a companion table entry");
            const auto item = s.slice(pos, s.u32(pos+8));
            pos += item.size;
            if (kind == 1) {
                require(item.u32(4) >= album_field+4 && old_tracks.emplace(item.u64(112), item).second,
                        "Unknown or repeated companion track record");
                highest = std::max(highest, item.u32(16));
                if (item.u32(4) >= 0x1F8) highest = std::max(highest, item.u32(0x1F4));
                if (item.u32(4) >= artist_field+4 && item.u32(artist_field)) {
                    highest = std::max(highest, item.u32(artist_field));
                    artist_ids.emplace(child_text(item, 4), item.u32(artist_field));
                }
            } else if (kind == 4) {
                require(item.u32(4) >= 28 && old_albums.emplace(item.u32(16), item).second, "Repeated companion album record");
                highest = std::max(highest, item.u32(16));
                album_ids.emplace(std::make_pair(child_text(item, 200), child_text(item, 201)), item.u32(16));
            } else {
                auto member = members_start(item);
                // Apple's own smart lists hold rules and no members. Members there would
                // reference tracks the rebuild may remove.
                require(kind != 5 || item.u32(16) == 0, "Companion smart playlists with members are unsupported");
                for (unsigned j = 0; j < item.u32(16); ++j) {
                    require(item.is(member,"mhip") && item.u32(member+4) >= 28 && item.u32(member+12) == 1 &&
                            item.u32(member+16) == 0, "Unknown companion member layout");
                    const auto mark = member + item.u32(member+4);
                    require(item.is(mark,"mhod") && item.u32(mark+12) == 100, "Unknown companion member position");
                    position_size = item.u32(mark+8);
                    require((position_size == 40 || position_size == 44) && mark+position_size == member+item.u32(member+8),
                            "Unknown companion member positions");
                    highest = std::max({highest, item.u32(member+20), item.u32(mark+24)});
                    if (item.u32(member+4) >= 0x44) item_values.insert(item.u64(member+0x3C));
                    member += item.u32(member+8);
                }
                require(member == item.size, "Unexpected data after companion playlist members");
                if (kind == 5) continue;
                if (item.u8(20) == 1) require(old_masters.emplace(kind, item).second, "Repeated companion master playlist");
                else require(old_lists[kind].emplace(item.u64(28), item).second, "Repeated companion playlist ID");
            }
        }
        require(pos == s.size, "Trailing companion entries are unsupported");
    }
    require(kinds.count(1) && kinds.count(2) && kinds.count(3) && kinds.size()==db.u32(20) &&
            old_masters.size()==2, "Incomplete companion database");
    require(highest + 4ull*(desired.tracks.size() + 1) + 2ull*std::accumulate(desired.lists.begin(), desired.lists.end(),
            std::size_t(0), [](std::size_t n, const DeviceList& p) { return n + p.tracks.size(); }) < 0xffffffffu,
            "No available numeric companion IDs");

    // Track table: unchanged records stay byte for byte, with their play data and album link.
    Bytes tracks, new_albums;
    std::map<std::uint64_t, unsigned> numeric;
    std::map<unsigned, std::pair<std::uint64_t, std::uint32_t>> track_of;  // number -> ID, date added
    std::set<unsigned> used_albums;
    const View* album_template = old_albums.empty() ? nullptr : &old_albums.begin()->second;
    unsigned added_albums = 0;
    const auto context = track_context(db, old_tracks, desired.now_mac);
    for (const auto& t : desired.tracks) {
        const auto found = old_tracks.find(t.id);
        if (found != old_tracks.end() && same_track(found->second, t)) {
            require(numeric.emplace(t.id, found->second.u32(16)).second, "Repeated desired track ID");
            track_of[found->second.u32(16)] = {t.id, found->second.u32(0x68)};
            used_albums.insert(found->second.u32(album_field));
            append(tracks, bytes_of(found->second));
            continue;
        }
        unsigned id = 0;
        if (found != old_tracks.end()) id = found->second.u32(16);
        else { id = highest + 1; highest += 4; }
        require(numeric.emplace(t.id, id).second, "Repeated desired track ID");
        auto described = t;
        if (!described.added_mac && found != old_tracks.end()) described.added_mac = found->second.u32(0x68);
        if (!described.added_mac) described.added_mac = desired.now_mac;
        track_of[id] = {t.id, described.added_mac};
        auto r = db_track(described, id, context);
        if (found != old_tracks.end() && found->second.u32(4) >= 0x1F8 && found->second.u32(0x1F4))
            set_le(r, 0x1F4, found->second.u32(0x1F4));
        // iTunes links every track to an album entry, including tracks without an album name.
        {
            auto album = album_ids.find({t.tags.album, t.tags.artist});
            if (album == album_ids.end()) {
                const auto album_id = ++highest;
                auto a = album_template ? Bytes(album_template->data, album_template->data + album_template->u32(4))
                                        : record("mhia", 88);
                if (!album_template) set_le(a, 28, 2, 2);
                set_le(a, 12, 0); set_le(a, 16, album_id);
                set_le(a, 20, id_for("album\n" + t.tags.album + "\n" + t.tags.artist), 8);
                text_record(a, 200, t.tags.album);
                text_record(a, 201, t.tags.artist);
                set_le(a, 8, a.size());
                append(new_albums, a);
                ++added_albums;
                album = album_ids.emplace(std::make_pair(t.tags.album, t.tags.artist), album_id).first;
            }
            set_le(r, album_field, album->second);
            used_albums.insert(album->second);
        }
        // iTunes never leaves the artist number at zero. A known artist keeps its number.
        {
            auto artist = artist_ids.find(t.tags.artist);
            if (artist == artist_ids.end()) artist = artist_ids.emplace(t.tags.artist, ++highest).first;
            set_le(r, artist_field, artist->second);
        }
        append(tracks, r);
    }

    // Items are built once so that both playlist tables stay identical, as Apple writes them
    // (DIFF-A1-F2.md, R5). iTunes leaves the master items of tracks that stay untouched and
    // appends new ones; it renumbers every item of the other lists on each sync. A new item's
    // mhod 100 repeats its number, and its +0x3C value is unique to the item record. A master
    // item that an earlier release had cleared gets its track's ID and date back.
    UniqueValues unique(item_values);
    std::map<unsigned, View> old_master_items;
    {
        const auto& master = old_masters.at(2);
        for (auto pos = members_start(master); pos < master.size; pos += master.u32(pos+8))
            old_master_items.emplace(master.u32(pos+24), master.slice(pos, master.u32(pos+8)));
    }
    const auto new_item = [&](unsigned track) {
        const auto number = ++highest;
        const auto& [id, added] = track_of.at(track);
        return db_item(track, number, added, id, unique.next(), position_size);
    };
    std::vector<Bytes> members;
    for (const auto& p : desired.lists) {
        Bytes m;
        // iTunes renumbers the items of every other list when it syncs. Here a list whose
        // sequence is unchanged and whose items carry iTunes' fields keeps them, so a sync that
        // changes nothing writes nothing; any other list is numbered afresh.
        if (!p.master)
            if (const auto it = old_lists[2].find(p.id); it != old_lists[2].end()) {
                const auto& old = it->second;
                const auto start = members_start(old);
                std::vector<unsigned> have, wanted;
                bool complete = true;
                for (auto pos = start; pos < old.size; pos += old.u32(pos+8)) {
                    have.push_back(old.u32(pos+24));
                    complete = complete && old.u32(pos+4) >= 0x44 && old.u64(pos+0x2C);
                }
                for (const auto track : p.tracks) wanted.push_back(numeric.at(track));
                if (complete && have == wanted) {
                    members.push_back(bytes_of(old.slice(start, old.size - start)));
                    continue;
                }
            }
        for (const auto track_id : p.tracks) {
            const auto track = numeric.at(track_id);
            const auto old = p.master ? old_master_items.find(track) : old_master_items.end();
            if (old == old_master_items.end()) { append(m, new_item(track)); continue; }
            auto item = bytes_of(old->second);
            const auto& [id, added] = track_of.at(track);
            if (item.size() >= 0x44 && View(item).u64(0x2C) != id) {
                set_le(item, 0x1C, added); set_le(item, 0x2C, id, 8);
                if (!View(item).u64(0x3C)) set_le(item, 0x3C, unique.next(), 8);
            }
            append(m, item);
        }
        members.push_back(std::move(m));
    }

    // A new playlist header takes the view (mhod 100) that most lists of the database share, and
    // the settings (mhod 102) all of them share, as iTunes did for a new list.
    std::map<unsigned, std::pair<Bytes, Bytes>> list_templates;
    for (const auto& [kind, lists] : old_lists) {
        std::vector<Bytes> views, settings;
        for (const auto& [id, list] : lists) {
            views.push_back(child_record(list, 100));
            settings.push_back(child_record(list, 102));
        }
        list_templates[kind] = {most_common(views), most_common(settings)};
    }

    auto out = bytes_of(db.slice(0, 244));
    for (const auto& s : sections) {
        const auto kind = s.u32(12);
        if (kind != 1 && kind != 2 && kind != 3 && kind != 4) { append(out, bytes_of(s)); continue; }
        auto rebuilt = bytes_of(s.slice(0, 96 + s.u32(100)));
        if (kind == 1) {
            append(rebuilt, tracks);
            set_le(rebuilt, 104, desired.tracks.size());
        } else if (kind == 4) {
            unsigned count = 0;
            std::size_t pos = 96 + s.u32(100);
            for (unsigned i = 0; i < s.u32(104); ++i) {
                const auto item = s.slice(pos, s.u32(pos+8));
                pos += item.size;
                if (!used_albums.count(item.u32(16))) continue;
                append(rebuilt, bytes_of(item));
                ++count;
            }
            append(rebuilt, new_albums);
            set_le(rebuilt, 104, count + added_albums);
        } else {
            for (std::size_t i = 0; i < desired.lists.size(); ++i) {
                const auto& p = desired.lists[i];
                Bytes r;
                const View* old = nullptr;
                if (p.master) old = &old_masters.at(kind);
                else if (const auto it = old_lists[kind].find(p.id); it != old_lists[kind].end() &&
                         child_text(it->second, 1) == p.name) old = &it->second;
                if (old) {
                    // Keeps the name, view and sort settings of a playlist that stays.
                    r = bytes_of(old->slice(0, members_start(*old)));
                } else {
                    r = record("mhyp", 184);
                    set_le(r, 0x18, desired.now_mac);
                    set_le(r, 28, p.id, 8);
                    set_le(r, 40, 1, 2); set_le(r, 44, 1);
                    set_le(r, 0x3C, context.library, 8); set_le(r, 0x44, p.id, 8);
                    set_le(r, 0x54, 0x01000000); set_le(r, 0x58, desired.now_mac);
                    text_record(r, 1, p.name);
                    const auto& templates = list_templates[kind];
                    for (const auto* child : {&templates.first, &templates.second}) {
                        if (child->empty()) continue;
                        append(r, *child);
                        set_le(r, 12, View(r).u32(12) + 1);
                    }
                }
                set_le(r, 16, p.tracks.size());
                append(r, members[i]);
                set_le(r, 8, r.size());
                append(rebuilt, r);
            }
            set_le(rebuilt, 104, desired.lists.size());
        }
        set_le(rebuilt, 8, rebuilt.size());
        append(out, rebuilt);
    }
    set_le(out, 8, out.size());
    return out;
}

void read_itunes_db(const Bytes& bytes, Shuffle& s, bool verify_membership) {
    const View data(bytes);
    require(data.is(0, "mhbd") && data.u32(8) == data.size, "Unsupported companion iTunesDB");
    s.db_library_id = data.u64(24);
    std::map<std::uint64_t, DeviceTrack*> tracks;
    std::map<std::uint64_t, DeviceList*> lists;
    for (auto& track : s.tracks) tracks.emplace(track.id, &track);
    for (auto& list : s.lists) lists.emplace(list.id, &list);
    std::map<unsigned, std::uint64_t> numeric_ids;
    std::set<unsigned> verified_sections;
    bool track_table = false, list_table = false;
    auto offset = std::size_t(data.u32(4));
    require(offset >= 32 && offset <= data.size, "Invalid iTunesDB header length");
    while (offset < data.size) {
        require(data.is(offset, "mhsd"), "Invalid iTunesDB section tag");
        const auto length = data.u32(offset+8), header = data.u32(offset+4), kind = data.u32(offset+12);
        require(header >= 16 && length >= header, "Invalid iTunesDB section size");
        auto v = data.slice(offset, length).slice(header, length - header);
        offset += length;
        const bool is_tracks = kind == 1 && !track_table;
        const bool is_lists = (kind == 2 || kind == 3) && (!list_table || verify_membership);
        if (!is_tracks && !is_lists) continue;
        require(v.is(0, is_tracks ? "mhlt" : "mhlp"), "Unknown iTunesDB table signature");
        const auto count = v.u32(8);
        if (verify_membership) {
            require(verified_sections.insert(kind).second, "Duplicate companion database section");
            require(count == (is_tracks ? tracks.size() : lists.size()), "Companion database count disagrees with iTunesSD");
        }
        std::set<std::uint64_t> seen_lists;
        auto pos = std::size_t(v.u32(4));
        require(pos >= 12 && count <= 100000, "Invalid iTunesDB table size");
        for (unsigned i = 0; i < count; ++i) {
            require(v.is(pos, is_tracks ? "mhit" : "mhyp"), "Unknown iTunesDB record signature");
            const auto h = v.u32(pos+4), n = v.u32(pos+8);
            require(h >= (is_tracks ? 120u : 48u) && n >= h, "Invalid iTunesDB record size");
            const auto r = v.slice(pos, n);
            pos += n;
            if (is_tracks) {
                const auto found = tracks.find(r.u64(112));
                if (verify_membership) require(found != tracks.end() && numeric_ids.emplace(r.u32(16),found->first).second,
                                               "Unknown track or repeated numeric ID in companion database");
                if (found == tracks.end()) continue;
                auto& t = *found->second;
                t.modified_mac = r.u32(32);
                t.bytes = r.u32(36);
                t.tags.track = r.u32(44);
                t.tags.disc = r.u32(92);
                if (h >= 0x6C) t.added_mac = r.u32(0x68);
                t.db_timing = h >= 0xC8 && (r.u32(0xBC) || r.u32(0xC0));
                // iTunes writes the same stop time to both databases, and iTunesDB kept iTunes'
                // values when an earlier release rewrote iTunesSD's. A record without gapless
                // fields was written by this program, and iTunesSD's time is the one that plays.
                if (t.db_timing || !t.media.samples) t.media.milliseconds = r.u32(40);
                t.media.bitrate = r.u32(56); t.media.rate = r.u32(60) >> 16;
                if (h >= artist_field + 4) { t.album_link = r.u32(album_field); t.artist_link = r.u32(artist_field); }
                bool matched_path=false;
                db_children(r, h, r.u32(12), [&](View item) {
                    switch (item.u32(12)) {
                    case 1: t.tags.title = db_text(item); break;
                    case 2: {
                        if (!verify_membership) break;
                        auto path=db_text(item);
                        std::replace(path.begin(),path.end(),':','/');
                        matched_path=lower(path)==lower(slash_path(t.relative));
                        break;
                    }
                    case 3: t.tags.album = db_text(item); break;
                    case 4: t.tags.artist = db_text(item); break;
                    }
                });
                if (verify_membership) require(matched_path,"Companion track path disagrees with iTunesSD");
            } else {
                if (r.u8(20) == 1) s.db_master_id = r.u64(28);
                const auto found = lists.find(verify_membership && r.u8(20) == 1 ? 0 : r.u64(28));
                if (verify_membership) require(found != lists.end() && seen_lists.insert(found->first).second,
                                              "Unknown or duplicate playlist ID in companion database");
                if (found == lists.end()) continue;
                auto member = db_children(r, h, r.u32(12), [&](View item) {
                    if (item.u32(12) == 1) found->second->name = db_text(item);
                });
                if (verify_membership) {
                    const auto& members = found->second->tracks;
                    require(r.u32(16) == members.size(), "Companion playlist length disagrees with iTunesSD");
                    std::vector<std::uint64_t> actual;
                    for (std::size_t i=0;i<members.size();++i) {
                        require(r.is(member,"mhip") && r.u32(member+8) >= 76,"Invalid companion playlist member");
                        actual.push_back(numeric_ids.at(r.u32(member+24)));
                        member += r.u32(member+8);
                    }
                    // Apple's master has a different ordering in each database. Regular playlists agree.
                    require(found->second->master?std::is_permutation(members.begin(),members.end(),actual.begin()):
                            members==actual,"Companion playlist membership or order disagrees with iTunesSD");
                    require(member == r.size, "Unexpected data after companion playlist members");
                }
            }
        }
        if (is_tracks) track_table = true;
        if (is_lists) list_table = true;
    }
    if (verify_membership) require(verified_sections == std::set<unsigned>{1,2,3}, "Missing companion database section");
}

Shuffle inspect_shuffle(const fs::path& root) {
    const auto sd = safe_child(root, L"iPod_Control/iTunes/iTunesSD");
    const auto db = safe_child(root, L"iPod_Control/iTunes/iTunesDB");
    if (!fs::exists(sd)) {
        if (fs::exists(db)) throw std::runtime_error("An iTunesDB exists without a recognizable shuffle playback database");
        return {};
    }
    auto result = read_sd(read_bytes(sd));
    if (fs::is_regular_file(db)) read_itunes_db(read_bytes(db), result);
    return result;
}

// iTunes names an announcement by the item's ID in upper-case hexadecimal (R2).
std::string voice_path(std::uint64_t id, bool playlist) {
    auto name = hex_id(id);
    std::transform(name.begin(), name.end(), name.begin(), [](char c) { return char(std::toupper((unsigned char)c)); });
    return std::string("iPod_Control/Speakable/") + (playlist ? "Playlists/" : "Tracks/") + name + ".wav";
}

std::uint64_t phrase_hash(std::string_view text) {
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (const unsigned char c : text) { h *= 0x100000001b3ull; h ^= c; }
    return h;
}

int voiceover_language_code(std::string_view language) {
    const auto prefix = lower(std::string(language.substr(0, language.find_first_of("_-"))));
    if (prefix == "en") return 0;
    if (prefix == "zh") return 7;
    if (prefix == "ja") return 20;
    if (prefix == "ko") return 21;
    return -1;
}

Bytes update_voiceover_db(const Bytes& previous, const std::set<std::uint64_t>& removed_tracks,
                          const std::set<std::uint64_t>& removed_lists, const std::vector<VoiceItem>& items,
                          const std::function<int(const VoiceItem&)>& language) {
    // Header: 3, the voice table's offset (46), the summed lengths + 1 of keyed and of number
    // records, their counts, four constant pairs, the voice count at 40 and the default
    // language at 44. Records follow the 108-byte voice entries: u16 length, u16 text length,
    // key, language code, text. A keyed key is a 4-byte tag, the item ID and the phrase hash.
    const View v(previous);
    if (v.size < 46 || v.u32(0) != 3 || v.u32(4) != 46) return previous;
    const std::size_t start = 46 + 108ull * v.u32(40);
    if (start > v.size) return previous;
    struct Record { std::string tag; std::uint64_t id = 0, hash = 0; Bytes raw; };
    std::vector<Record> records;
    for (std::size_t pos = start; pos < v.size;) {
        if (pos + 4 > v.size) return previous;
        const auto length = v.u16(pos), text = v.u16(pos + 2);
        if (length < 4 + text || pos + length > v.size) return previous;
        Record r;
        r.raw.assign(v.data + pos, v.data + pos + length);
        if (length - 4 - text == 21 && v.is(pos + 4, "SS")) {
            r.tag = v.str(pos + 4, 4); r.id = v.u64(pos + 8); r.hash = v.u64(pos + 16);
        }
        records.push_back(std::move(r));
        pos += length;
    }
    const auto default_language = v.u16(44);
    std::map<std::pair<std::string, std::uint64_t>, const VoiceItem*> wanted;
    for (const auto& item : items) wanted[{item.playlist ? "SSLP" : "SSRT", item.id}] = &item;
    std::set<std::pair<std::string, std::uint64_t>> current;
    std::vector<std::string> order;
    std::map<std::string, std::vector<Bytes>> blocks;
    for (const auto& r : records) {
        const auto key = std::make_pair(r.tag, r.id);
        if (std::find(order.begin(), order.end(), r.tag) == order.end()) order.push_back(r.tag);
        if ((r.tag == "SSRT" && removed_tracks.count(r.id)) || (r.tag == "SSLP" && removed_lists.count(r.id))) continue;
        const auto it = wanted.find(key);
        if (it != wanted.end()) {
            const auto& item = *it->second;
            if (r.hash != phrase_hash(item.phrase) && r.hash != phrase_hash(item.alternative)) continue;
            current.insert(key);
        }
        blocks[r.tag].push_back(r.raw);
    }
    for (const auto& item : items) {
        const std::string tag = item.playlist ? "SSLP" : "SSRT";
        if (current.count({tag, item.id})) continue;
        const auto code = item.playlist ? -1 : language(item);
        Bytes raw;
        add_le(raw, 25, 2); add_le(raw, 0, 2);
        raw.insert(raw.end(), tag.begin(), tag.end());
        add_le(raw, item.id, 8); add_le(raw, phrase_hash(item.phrase), 8);
        raw.push_back(std::uint8_t(code < 0 ? default_language : code));
        if (std::find(order.begin(), order.end(), tag) == order.end()) order.push_back(tag);
        blocks[tag].push_back(std::move(raw));
        current.insert({tag, item.id});
    }
    Bytes out(previous.begin(), previous.begin() + start);
    std::uint32_t keyed_sum = 0, number_sum = 0, keyed = 0, numbers = 0;
    for (const auto& tag : order)
        for (const auto& raw : blocks[tag]) {
            (tag.empty() ? number_sum : keyed_sum) += std::uint32_t(raw.size() + 1);
            ++(tag.empty() ? numbers : keyed);
            append(out, raw);
        }
    set_le(out, 8, keyed_sum); set_le(out, 12, number_sum); set_le(out, 16, keyed); set_le(out, 20, numbers);
    return out;
}
}  // namespace ipod
