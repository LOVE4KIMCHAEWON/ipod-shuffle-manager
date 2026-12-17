#include "sync_internal.h"
#include "voiceover/apple_voiceover.h"
#include "windows_media.h"

#include <windows.h>
#include <algorithm>
#include <chrono>
#include <mutex>
#include <thread>

namespace ipod {
std::uint64_t allocated_bytes(std::uint64_t bytes, std::uint64_t cluster) {
    return (bytes / cluster + (bytes % cluster != 0)) * cluster;
}

bool database_file(const fs::path& relative) {
    const auto key = path_key(relative);
    return key == lower(sd_path) || key == lower(db_path) || key == lower(stats_path) || key == lower(pstate_path) ||
           key == lower(voice_db_path);
}

// The order of the device operations. sync_capacity measures it; apply_sync and rollback run it.
// Write-first keeps the plan's order (songs and announcements, the companion databases, iTunesSD
// last) and deletes afterwards. Low-space deletes first, then writes the replacements that
// shrink, the other songs and announcements, and the databases in the plan's order.
std::vector<const Change*> execution_order(const std::vector<Change>& changes, bool low_space) {
    std::vector<const Change*> order;
    const auto take = [&](const auto& wanted) {
        for (const auto& c : changes) if (wanted(c)) order.push_back(&c);
    };
    const auto removal = [](const Change& c) { return c.after.empty(); };
    if (!low_space) {
        take([&](const Change& c) { return !removal(c); });
        take(removal);
        return order;
    }
    const auto media = [&](const Change& c) { return !removal(c) && !database_file(c.relative); };
    const auto shrinks = [](const Change& c) { return !c.before.empty() && c.after_bytes < c.before_bytes; };
    take(removal);
    take([&](const Change& c) { return media(c) && shrinks(c); });
    take([&](const Change& c) { return media(c) && !shrinks(c); });
    take([&](const Change& c) { return !removal(c) && database_file(c.relative); });
    return order;
}

// A low-space sync deletes a replaced song or announcement just before writing its new copy.
// Databases are always replaced atomically.
bool delete_before_write(const Change& c, bool low_space) {
    return low_space && !c.before.empty() && !c.after.empty() && !database_file(c.relative);
}

// Stops before a copy that the volume cannot hold, instead of failing part way through it.

void require_managed(const fs::path& relative) {
    const auto key = path_key(relative);
    if (!relative.has_root_path() && database_file(relative)) return;
    if (!relative.has_root_path() && key.rfind("ipod_control/music/", 0) == 0 && media_extension(relative)) return;
    if (!relative.has_root_path() && lower(relative.extension().u8string()) == ".wav" &&
        (path_key(relative.parent_path()) == "ipod_control/speakable/tracks" ||
         path_key(relative.parent_path()) == "ipod_control/speakable/playlists")) return;
    throw std::runtime_error("The sync or backup contains a path outside managed shuffle data");
}


void require_idle(const Device& device) {
    if (!device.simulated && !device.fat32) throw std::runtime_error("Physical sync requires a Windows FAT32 shuffle volume");
    if (!device.simulated && itunes_running()) throw std::runtime_error("Close iTunes and Apple Devices before accessing the shuffle");
}

void report_stage(const SyncProgress* p, SyncStage stage, std::size_t done, std::size_t total,
                  std::uint64_t bytes, std::uint64_t all) {
    if (p && p->stage) p->stage(stage, done, total, bytes, all);
}

namespace {
SyncCapacity measure_order(const Device& device, const std::vector<Change>& changes, bool low_space) {
    SyncCapacity result;
    result.total=device.capacity;
    result.free=std::min(device.free,device.capacity);
    result.used=result.total-result.free;
    result.low_space=low_space;
    if (!device.cluster) throw std::runtime_error("Allocation unit size is unavailable");

    std::uint64_t released=0;
    std::map<fs::path,std::uint64_t> directory_entries;
    for (const auto* item:execution_order(changes,low_space)) {
        const auto& c=*item;
        const auto before=allocated_bytes(c.before_bytes,device.cluster);
        const auto after=allocated_bytes(c.after_bytes,device.cluster);
        result.reclaimed+=before;
        if (c.after.empty()) {
            // Write-first deletes after the last write, so this only helps a low-space order.
            result.removed+=c.before_bytes;
            released+=before;
            continue;
        }
        if (c.before.empty()) result.added+=c.after_bytes;
        else {
            result.replaced_in+=c.after_bytes;
            result.replaced_out+=c.before_bytes;
        }
        // Otherwise a sibling temporary file must fit alongside the old target, and publishing
        // releases that target's clusters.
        const bool early=delete_before_write(c,low_space);
        if (early) released+=before;
        result.allocated+=after;
        if (result.allocated>released)
            result.peak_needed=std::max(result.peak_needed,result.allocated-released);
        if (!early) released+=before;
        if (device.fat32) {
            auto parent=c.relative.parent_path();
            auto& entries=directory_entries[parent];
            if (c.before.empty()) entries+=1+(c.relative.filename().wstring().size()+12)/13;
        }
    }
    result.final_used=result.used+result.allocated-std::min(result.used+result.allocated,result.reclaimed);
    // FAT directory space can grow independently of the files. Budget the incoming long
    // names, one working cluster per affected directory and the first cluster of new folders.
    for (const auto& [path,entries]:directory_entries)
        result.directory_reserve+=device.cluster+allocated_bytes(entries*32,device.cluster);

    result.peak_needed+=result.directory_reserve;
    return result;
}
}  // namespace

SyncCapacity sync_capacity(const Device& device, const std::vector<Change>& changes) {
    auto result=measure_order(device,changes,false);
    // Contents that do not fit stay refused. Contents that fit, but not beside the temporary
    // copies, are written in the low-space order when that needs less room.
    if (result.final_used<=result.total && result.peak_needed>result.free) {
        auto low=measure_order(device,changes,true);
        if (low.peak_needed<result.peak_needed) {
            low.write_first_peak=result.peak_needed;
            return low;
        }
    }
    return result;
}
bool converts(const Conversion& conversion, const MediaInfo& media) {
    return conversion.enabled && media.bitrate > conversion.kbps;
}

unsigned encoding_kbps(const Conversion& conversion) {
    return std::min(conversion.kbps, native_aac_limit);
}

std::uint64_t estimated_aac_bytes(const MediaInfo& media, unsigned kbps) {
    return (std::uint64_t(media.milliseconds) * kbps + 7) / 8;
}
fs::path converted_cache_file(const Library& library, const std::string& source_hash, unsigned kbps) {
    const auto key = hash_text(std::string(encoder_name) + "\n" + std::to_string(kbps) + "\n" + source_hash);
    return safe_child(library.cache, fs::u8path("Converted/" + key + ".m4a"));
}
fs::path voice_cache_file(const Library& library, std::string_view text, std::string_view language) {
    const auto key = hash_text("Apple VoiceOver Kit 1.43.128.3/v1\n" + std::string(language) + "\n" + std::string(text));
    return safe_child(library.voices, fs::u8path(key + ".wav"));
}

namespace {
bool same_track_tags(const Tags& a, const Tags& b) {
    return a.title==b.title && a.artist==b.artist && a.album==b.album && a.track==b.track && a.disc==b.disc;
}

bool same_duration(unsigned a, unsigned b) {
    return a && b && std::max(a,b)-std::min(a,b)<=1500;
}


struct Encoding { fs::path source, output, song; MediaInfo media; };
bool valid_conversion(const fs::path& file, const MediaInfo& source, unsigned kbps) {
    if (!fs::is_regular_file(file)) return false;
    try {
        const auto media=inspect_media(file);
        return media.kind==2 && media.bitrate==kbps && same_duration(media.milliseconds,source.milliseconds);
    } catch (const std::exception&) {
        return false;
    }
}
void encode_all(const std::vector<Encoding>& work, unsigned kbps, const SyncProgress* progress) {
    if (work.empty()) return;
    const auto* cancelled=progress?progress->cancelled:nullptr;
    std::mutex lock;
    std::vector<double> partial(work.size(),0.0);
    std::size_t done=0;
    std::exception_ptr failure;
    std::atomic_size_t next{0};
    std::atomic_bool stop{false};
    auto last=std::chrono::steady_clock::time_point{};
    // Called with the lock held, so the callback sees one report at a time.
    const auto report=[&](bool always) {
        if (!progress || !progress->converting) return;
        const auto now=std::chrono::steady_clock::now();
        if (!always && now-last<std::chrono::milliseconds(80)) return;
        last=now;
        double sum=double(done);
        for (const auto value:partial) sum+=value;
        progress->converting(done,work.size(),std::min(1.0,sum/double(work.size())));
    };
    {
        const std::lock_guard<std::mutex> guard(lock);
        report(true);
    }
    const auto worker=[&]{
        const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        for (;;) {
            const auto i=next++;
            if (i>=work.size() || stop || (cancelled && cancelled->load())) break;
            try {
                std::error_code ignored;
                fs::remove(work[i].output,ignored);
                encode_aac(work[i].source,work[i].output,kbps,cancelled,[&,i](double fraction) {
                    const std::lock_guard<std::mutex> guard(lock);
                    partial[i]=std::clamp(fraction,0.0,1.0);
                    report(false);
                });
                if (!valid_conversion(work[i].output,work[i].media,kbps)) {
                    fs::remove(work[i].output,ignored);
                    throw std::runtime_error("The AAC file did not match the source length or bit rate");
                }
                const std::lock_guard<std::mutex> guard(lock);
                partial[i]=0;
                ++done;
                report(true);
            } catch (const Cancelled&) {
                break;
            } catch (const std::exception& error) {
                const std::lock_guard<std::mutex> guard(lock);
                if (!failure) failure=std::make_exception_ptr(std::runtime_error(
                    "Could not convert "+work[i].song.generic_u8string()+" to AAC: "+error_text(error)));
                stop=true;
            }
        }
        if (SUCCEEDED(com)) CoUninitialize();
    };
    const auto threads=std::clamp<std::size_t>(std::thread::hardware_concurrency()/2,1,4);
    std::vector<std::thread> pool;
    for (std::size_t i=1;i<std::min(threads,work.size());++i) pool.emplace_back(worker);
    worker();
    for (auto& thread:pool) thread.join();
    if (cancelled && cancelled->load()) throw Cancelled();
    if (failure) std::rethrow_exception(failure);
}

Bytes update_stats(const Bytes& bytes, const Shuffle& previous, const Shuffle& desired) {
    const View view(bytes);
    if (view.size < 8 || view.u32(0) != previous.tracks.size() || view.size != 8 + previous.tracks.size()*32)
        throw std::runtime_error("The installed iTunesStats layout cannot be safely reindexed");
    std::map<std::string, std::size_t> paths;
    for (std::size_t i = 0; i < previous.tracks.size(); ++i) {
        if (view.u32(8 + i*32) != 32) throw std::runtime_error("Unsupported iTunesStats track entry");
        paths.emplace(path_key(previous.tracks[i].relative), i);
    }
    Bytes out(bytes.begin(), bytes.begin()+8);
    set_le(out, 0, desired.tracks.size());
    for (const auto& track : desired.tracks) {
        const auto old = paths.find(path_key(track.relative));
        if (old != paths.end()) {
            const auto record = view.slice(8+old->second*32, 32);
            out.insert(out.end(), record.data, record.data+record.size);
        } else {
            const auto pos = out.size();
            out.resize(pos + 32, 0);
            set_le(out, pos, 32);
        }
    }
    return out;
}

FileStamp on_device(const DeviceInventory& d, const fs::path& relative) {
    const auto it = d.files.find(path_key(relative));
    return it == d.files.end() ? FileStamp{} : it->second;
}

// The phrase iTunes speaks for a song, title first, and hashes into its VoiceOverDB record:
// " title , artist " (255 of 274 records on the owner's shuffle). For the other 19 iTunes wrote
// " title . artist " by a rule the samples do not reveal; such a record still counts as current.
std::string spoken(const Tags& t) { return " " + t.title + " , " + t.artist + " "; }
std::string spoken_alternative(const Tags& t) { return " " + t.title + " . " + t.artist + " "; }
// The text releases before December 2026 spoke, artist first.
std::string legacy_spoken(const Tags& t) { return t.artist.empty() ? t.title : t.artist + ", " + t.title; }

// Mac seconds, local time, of a Windows file time, as iTunes dates its records; 0 if unknown.
std::uint32_t mac_time(std::uint64_t filetime) {
    FILETIME ft{DWORD(filetime), DWORD(filetime >> 32)}, local{};
    SYSTEMTIME utc{}, here{};
    if (!filetime || !FileTimeToSystemTime(&ft, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &here) ||
        !SystemTimeToFileTime(&here, &local)) return 0;
    const auto seconds = ((std::uint64_t(local.dwHighDateTime) << 32) | local.dwLowDateTime) / 10000000;
    return seconds > 9561628800ull ? std::uint32_t(std::min<std::uint64_t>(seconds - 9561628800ull, 0xffffffffu)) : 0;
}
std::uint32_t mac_now() {
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    return mac_time((std::uint64_t(now.dwHighDateTime) << 32) | now.dwLowDateTime);
}

// iTunes names a song file with four random capital letters and a lower-case extension
// (F00/CUUE.m4a): an 8.3 name, with no long-name entry on FAT (R1). The name never repeats a
// file the folder holds, listed in the databases or not.
fs::path song_path(const DeviceInventory& d, std::uint64_t id, unsigned kind, std::set<std::string>& used) {
    const auto folder = d.music_dirs.empty() ? fs::path("iPod_Control/Music/F00") : d.music_dirs[id % d.music_dirs.size()];
    auto seed = id;
    for (unsigned attempt = 0; attempt < 100000; ++attempt) {
        std::string name;
        for (auto v = seed; name.size() < 4; v /= 26) name += char('A' + v % 26);
        const auto path = folder / fs::u8path(name + (kind == 1 ? ".mp3" : ".m4a"));
        const auto key = path_key(path);
        if (!d.music_names.count(key) && !d.files.count(key) && used.insert(key).second) return path;
        seed = seed * 6364136223846793005ull + 1442695040888963407ull;
    }
    throw std::runtime_error("No free song file name is left on the shuffle");
}

// iTunes writes regular playlists in name order, as its source list shows them, in the
// collation of the computer's language: on a Chinese system Latin names first, then Han names in
// pinyin order. Equal names keep the order they were selected in. The master stays first.
void sort_playlists(std::vector<DeviceList>& lists) {
    const auto first = std::find_if(lists.begin(), lists.end(), [](const DeviceList& l) { return !l.master; });
    std::stable_sort(first, lists.end(), [](const DeviceList& a, const DeviceList& b) {
        const auto x = wide(a.name), y = wide(b.name);
        return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE, x.c_str(), int(x.size()),
                               y.c_str(), int(y.size()), nullptr, nullptr, 0) == CSTR_LESS_THAN;
    });
}
std::string speech_key(std::string_view language, const std::string& text) {
    return std::string(language) + "\n" + text;
}
std::uint64_t metadata_id(std::string_view text) {
    std::uint64_t h = 14695981039346656037ull;
    for (unsigned char c : text) { h ^= c; h *= 1099511628211ull; }
    return h;
}
std::uint64_t new_id(const std::string& key, std::set<std::uint64_t>& occupied) {
    auto id = metadata_id(key);
    while (!id || !occupied.insert(id).second) ++id;
    return id;
}

bool source_predates(const Track& source, const DeviceTrack& t) {
    if (!t.modified_mac) return false;
    const auto seconds = mac_time(source.stamp.written);
    return seconds && seconds <= std::uint64_t(t.modified_mac) + 2;
}

struct SongDelta {
    const SyncSong* song;
    const DeviceTrack* previous;
    std::uint64_t id;
    fs::path path;
    Binding binding;
    bool transfer;
    std::uint64_t bytes;
};
struct Speech { fs::path relative; std::string text; };
struct Delta {
    std::vector<SongDelta> songs;
    std::vector<DeviceList> lists;
    std::vector<Speech> speech;
    std::vector<Change> files;
    std::map<std::string, std::uint64_t> list_keys;
    std::map<std::uint64_t, std::pair<std::string, FileStamp>> list_voices;
    std::vector<std::string> issues;
    bool database_changed = false;
    unsigned added = 0, removed = 0, updated = 0;
};
Change delta_file(const DeviceInventory& d, const fs::path& path, std::optional<std::uint64_t> size) {
    const auto before = on_device(d, path);
    return {path, {}, before.exists ? "old" : "", size ? "new" : "", before.bytes, size.value_or(0), before};
}
void remove_file(Delta& out, const DeviceInventory& d, const fs::path& relative) {
    if (on_device(d, relative).exists) out.files.push_back(delta_file(d, relative, {}));
}

Delta differences(const SyncCatalogue& catalogue, const DeviceInventory& d, const std::vector<Playlist>& selected,
                  std::string_view language, bool voice, const Conversion& conversion, bool append) {
    const auto& old = d.contents;
    Delta out;
    std::map<std::string, const DeviceTrack*> locals, persistent, legacy;
    std::multimap<std::pair<std::uint64_t, std::string>, const DeviceTrack*> originals;
    std::set<std::uint64_t> occupied_tracks, occupied_lists, used_lists, used_tracks;
    std::set<std::string> used_paths, desired_paths;
    std::map<std::string, std::uint64_t> chosen;
    std::map<std::string, std::vector<const DeviceList*>> named_lists;
    const DeviceList* old_master = nullptr;
    for (const auto& t : old.tracks) {
        occupied_tracks.insert(t.id);
        const auto key = path_key(t.relative);
        used_paths.insert(key);
        if (const auto b = d.bindings.find(t.id); b != d.bindings.end()) locals[b->second.local] = &t;
        else {
            persistent[hex_id(t.id)] = &t;
            originals.emplace(std::make_pair(t.bytes, spoken(t.tags)), &t);
        }
        if (const auto b = d.legacy.find(key); b != d.legacy.end()) legacy[b->second.revision] = &t;
    }
    for (const auto& p : old.lists) {
        occupied_lists.insert(p.id);
        if (p.master) old_master = &p;
        else named_lists[p.name].push_back(&p);
    }
    if (!old.lists.empty() && !old_master) throw std::runtime_error("The shuffle has no master playlist");
    out.lists.push_back(old_master ? *old_master : DeviceList{0, "All Songs", {}, true});
    if (!append) out.lists.front().tracks.clear();
    else {
        for (const auto& list : old.lists) if (!list.master) out.lists.push_back(list);
        out.list_keys = d.lists; out.list_voices = d.list_voices;
        voice = d.sd.empty() ? voice : old.voiceover;
    }
    const auto speech = [&](std::uint64_t id, bool list, const std::string& name, const std::string& prior_key,
                            FileStamp prior_stamp, bool adopt, const std::string& legacy = {}) {
        const auto rel = fs::u8path(voice_path(id, list));
        const auto stamp = on_device(d, rel);
        const auto key = speech_key(language, name);
        if (!voice) return prior_key;
        if (stamp.exists && stamp.bytes > 44 && ((key == prior_key && stamp == prior_stamp) ||
                                                  (adopt && prior_key.empty() && language.empty()))) return key;
        // Earlier releases recorded songs under the artist-first text. An announcement that iTunes
        // made already says the title first and stays; one this program generated is made again.
        if (!legacy.empty() && stamp.exists && stamp.bytes > 44 && stamp == prior_stamp &&
            prior_key == speech_key(language, legacy)) {
            const auto generated = catalogue.cached_voice.find(prior_key);
            if (generated == catalogue.cached_voice.end() || generated->second != stamp.bytes) return key;
        }
        const auto cached = catalogue.cached_voice.find(key);
        // PCM is 44,100 bytes per second. Only uncached announcements need this approximation.
        const auto size = cached != catalogue.cached_voice.end() ? cached->second :
            44ull + 44100ull * std::clamp<std::size_t>(name.size() + 12, 14, 240) / 14;
        out.files.push_back(delta_file(d, rel, size));
        out.speech.push_back({rel, name});
        return key;
    };
    for (const auto& playlist : selected) {
        const auto list_key = path_key(playlist.relative);
        DeviceList list;
        list.name = playlist.relative.stem().u8string();
        for (const auto& relative : playlist.tracks) {
            const auto it = catalogue.songs.find(path_key(relative));
            if (it == catalogue.songs.end() || !it->second.track.media.kind) {
                out.issues.push_back(relative.u8string() + ": source missing or unsupported");
                continue;
            }
            const auto& song = it->second;
            const auto& source = song.track;
            if (const auto known = chosen.find(source.local_id); known != chosen.end()) {
                list.tracks.push_back(known->second);
                continue;
            }
            const DeviceTrack* previous = nullptr;
            Binding b;
            bool unchanged = false;
            if (const auto i = locals.find(source.local_id); i != locals.end()) {
                previous = i->second;
                b = d.bindings.at(previous->id);
                unchanged = b.revision == source.revision && b.audio == on_device(d, previous->relative);
            } else {
                for (const auto& pid : source.itunes_ids) {
                    const auto i = persistent.find(lower(pid));
                    if (i == persistent.end()) continue;
                    if (previous && previous != i->second) { previous = nullptr; break; }
                    previous = i->second;
                }
                if (!previous) {
                    const auto i = legacy.find(source.revision);
                    if (i != legacy.end()) previous = i->second;
                }
                if (!previous) {
                    const auto range = originals.equal_range({source.bytes, spoken(source.tags)});
                    for (auto i = range.first; i != range.second; ++i) {
                        const auto* t = i->second;
                        if (t->media.kind != source.media.kind || !same_track_tags(t->tags, source.tags) ||
                            !same_duration(t->media.milliseconds, source.media.milliseconds)) continue;
                        if (previous) { previous = nullptr; break; }
                        previous = t;
                    }
                }
                if (previous) {
                    const auto attr = on_device(d, previous->relative);
                    const auto rec = d.legacy.find(path_key(previous->relative));
                    if (rec != d.legacy.end() && rec->second.revision == source.revision) {
                        b = rec->second;
                        unchanged = attr.exists && attr.bytes == b.audio.bytes;
                    } else if (attr.exists && attr.bytes == previous->bytes && same_track_tags(previous->tags, source.tags)) {
                        if (previous->media.kind == source.media.kind && attr.bytes == source.bytes)
                            unchanged = true;
                        else if (previous->media.kind == 2 && previous->media.bitrate < source.media.bitrate &&
                                 same_duration(previous->media.milliseconds, source.media.milliseconds) &&
                                 source_predates(source, *previous)) {
                            b.encoder = "itunes"; b.kbps = previous->media.bitrate; unchanged = true;
                        }
                    }
                }
            }
            if (previous && used_tracks.count(previous->id)) { previous = nullptr; unchanged = false; b = {}; }
            const bool convert = converts(conversion, source.media);
            const auto rate = encoding_kbps(conversion);
            const bool same_format = convert ? (b.encoder == encoder_name || b.encoder == "itunes") &&
                (b.kbps == rate || b.kbps == conversion.kbps) : b.encoder.empty();
            const auto id = previous ? previous->id : new_id("song/" + source.local_id, occupied_tracks);
            chosen[source.local_id] = id;
            list.tracks.push_back(id);
            used_tracks.insert(id);
            if (append && previous) {
                if (!unchanged || !same_format) out.issues.push_back(relative.u8string() +
                    ": already on the shuffle. Apply & Sync updates this copy.");
                continue;
            }
            out.lists.front().tracks.push_back(id);
            const bool transfer = !unchanged || !same_format || !previous || !on_device(d, previous->relative).exists;
            const auto kind = convert ? 2u : source.media.kind;
            fs::path path;
            if (previous && previous->media.kind == kind) path = previous->relative;
            else path = song_path(d, id, kind, used_paths);
            desired_paths.insert(path_key(path));
            std::uint64_t bytes = previous ? on_device(d, previous->relative).bytes : 0;
            if (transfer) {
                bytes = source.bytes;
                if (convert) {
                    const auto cached = song.cached_aac.find(rate);
                    bytes = cached == song.cached_aac.end() ? estimated_aac_bytes(source.media, rate) : cached->second;
                }
                out.files.push_back(delta_file(d, path, bytes));
                b.encoder = convert ? encoder_name : ""; b.kbps = convert ? rate : 0;
            }
            if (!previous) ++out.added;
            else if (transfer || !same_track_tags(previous->tags, source.tags)) ++out.updated;
            b.local = source.local_id; b.revision = source.revision;
            const auto name = spoken(source.tags);
            b.voice = speech(id, false, name, b.voice, b.speech, previous && spoken(previous->tags) == name && !d.associated,
                             legacy_spoken(source.tags));
            out.songs.push_back({&song, previous, id, path, std::move(b), transfer, bytes});
        }
        if (append) continue;
        if (const auto k = d.lists.find(list_key); k != d.lists.end() && occupied_lists.count(k->second))
            list.id = k->second;
        if (!list.id) for (const auto* p : named_lists[list.name]) {
            if (!used_lists.count(p->id)) { list.id = p->id; break; }
        }
        if (!list.id || !used_lists.insert(list.id).second) {
            list.id = new_id("playlist/" + list_key, occupied_lists); used_lists.insert(list.id);
        }
        const auto b = d.list_voices.find(list.id);
        const auto prior = b == d.list_voices.end() ? std::pair<std::string, FileStamp>{} : b->second;
        out.list_voices[list.id] = {speech(list.id, true, list.name, prior.first, prior.second,
                                           !d.associated && !named_lists[list.name].empty()), {}};
        out.list_keys[list_key] = list.id;
        out.lists.push_back(std::move(list));
    }
    if (!append) {
        for (const auto& t : old.tracks) {
            if (!desired_paths.count(path_key(t.relative))) remove_file(out, d, t.relative);
            if (!used_tracks.count(t.id)) { remove_file(out, d, fs::u8path(voice_path(t.id, false))); ++out.removed; }
        }
        for (const auto& p : old.lists)
            if (!p.master && !used_lists.count(p.id)) remove_file(out, d, fs::u8path(voice_path(p.id, true)));
        sort_playlists(out.lists);
    }
    out.database_changed = out.added || out.removed || out.updated || voice != old.voiceover ||
                           out.lists.size() != old.lists.size();
    // Track records of releases before December 2026 lack iTunes' gapless and date fields, and
    // their AAC records may promise samples past the last frame. They are rewritten once.
    if (!append)
        for (const auto& t : old.tracks) if (!t.db_timing) out.database_changed = true;
    // With no track added, removed or changed the master holds the same tracks, and the table
    // keeps its order. Its iTunesSD order is derived; a database written in another order is
    // rewritten in the one iTunes uses.
    for (std::size_t i = 0; !out.database_changed && i < old.lists.size(); ++i) {
        const auto& a = out.lists[i]; const auto& b = old.lists[i];
        out.database_changed = a.master != b.master || a.id != b.id ||
            (a.master ? b.tracks != playback_master(old.tracks) : a.name != b.name || a.tracks != b.tracks);
    }
    if (append && !out.added) out.database_changed = false;
    return out;
}

SyncCapacity project(const DeviceInventory& d, const Delta& delta, bool append) {
    if (!delta.database_changed) return sync_capacity(d.device, delta.files);
    auto files = delta.files;
    const auto count = std::int64_t(delta.songs.size() + (append ? d.contents.tracks.size() : 0));
    const auto lists = std::int64_t(delta.lists.size());
    const auto members = [](const std::vector<DeviceList>& lists) {
        std::int64_t n = 0;
        for (const auto& p : lists) n += p.tracks.size();
        return n;
    };
    const auto dt = count - std::int64_t(d.contents.tracks.size());
    const auto dp = lists - std::int64_t(d.contents.lists.size());
    const auto dm = members(delta.lists) - members(d.contents.lists);
    const auto base = d.db.empty() ? 1200 : std::int64_t(d.db.size());
    files.push_back(delta_file(d, db_path, std::max<std::int64_t>(1200, base + 1200*dt + 600*dp + 320*dm)));
    files.push_back(delta_file(d, sd_path, 152 + 376*count + 48*lists + 4*members(delta.lists)));
    if (!d.stats.empty() && dt) files.push_back(delta_file(d, stats_path, 8 + 32*count));
    return sync_capacity(d.device, files);
}
void check_cancel(const SyncProgress* p) {
    if (p && p->cancelled && p->cancelled->load()) throw Cancelled();
}

SyncPlan prepare(const Library& library, const Device& requested, const std::vector<Playlist>& selected,
                 std::string_view language, bool voice, const Conversion& conversion, const SyncProgress* progress,
                 CataloguePtr catalogue, InventoryPtr connected, bool append) {
    check_cancel(progress);
    if (!catalogue) throw std::runtime_error("Load the local library metadata before synchronizing");
    const auto device = refresh_device(requested);
    require_idle(device);
    if (!recoverable_backups(library, device).empty())
        throw std::runtime_error("An interrupted transaction needs recovery before the next sync");
    // Device-directory reads are grouped by the database's referenced parents. An external
    // edit with unchanged database timestamps is visible on the next click.
    auto image = read_inventory(library, device);
    if (connected && (connected->device.identity != device.identity || connected->device.root != device.root))
        throw std::runtime_error("The selected shuffle has changed");
    std::set<std::string> seen;
    std::shared_ptr<SyncCatalogue> revised;
    for (const auto& p : selected) for (const auto& relative : p.tracks) {
        const auto key = path_key(relative);
        if (!seen.insert(key).second) continue;
        const auto it = catalogue->songs.find(key);
        if (it == catalogue->songs.end()) continue;
        const auto& t = it->second.track;
        if (file_stamp(library.music / t.relative) == t.stamp) continue;
        if (!revised) revised = std::make_shared<SyncCatalogue>(*catalogue);
        revised->songs.erase(key);
        if (fs::is_regular_file(library.music_file(t.relative))) {
            const auto changed = sync_catalogue(library, {library.track(t.relative)});
            revised->songs.emplace(key, changed->songs.at(key));
        }
    }
    if (revised) catalogue = revised;
    auto delta = differences(*catalogue, *image, selected, language, voice, conversion, append);
    SyncPlan plan;
    plan.device = image->device; plan.conversion = conversion; plan.adoption = !image->associated;
    plan.append_only = append; plan.adds = delta.added; plan.removes = delta.removed; plan.updates = delta.updated;
    plan.issues = delta.issues;
    if (!plan.issues.empty() && !append) throw std::runtime_error(plan.issues.front());
    for (const auto& p : selected) plan.selected.push_back(p.relative.generic_u8string());
    plan.capacity = project(*image, delta, append);
    plan.state = std::make_shared<SyncState>();
    auto& state = *plan.state;
    state.catalogue = catalogue;
    state.initial = image; state.lists = delta.list_keys; state.list_voices = delta.list_voices;
    if (append) {
        state.bindings = image->bindings;
        for (const auto& t : image->contents.tracks) state.paths[t.id] = t.relative;
    }
    for (const auto& s : delta.songs) {
        state.bindings[s.id] = s.binding;
        state.paths[s.id] = s.path;
    }
    // AAC and speech are estimates before generation. Near the boundary let their real sizes decide.
    std::uint64_t uncertainty = 3 * device.cluster + 2048 * (1 + delta.added + delta.updated + delta.lists.size());
    for (const auto& s : delta.songs)
        if (s.transfer && !s.binding.encoder.empty() && !s.song->cached_aac.count(s.binding.kbps))
            uncertainty += s.bytes / 20;
    for (const auto& s : delta.speech) {
        const auto found = catalogue->cached_voice.find(speech_key(language, s.text));
        if (found == catalogue->cached_voice.end()) uncertainty += 128 * 1024;
    }
    if (plan.capacity.shortage() > uncertainty)
        throw std::runtime_error("Estimated device space short by " + std::to_string(plan.capacity.shortage()) + " bytes");
    const auto& old = image->contents;
    const bool no_changes = !delta.database_changed && delta.files.empty();
    if (no_changes) return plan;

    std::map<std::string, std::size_t> indexes;
    plan.changes = std::move(delta.files);
    for (std::size_t i = 0; i < plan.changes.size(); ++i) indexes[path_key(plan.changes[i].relative)] = i;
    const auto assign = [&](const fs::path& rel, const fs::path& source) {
        auto& c = plan.changes.at(indexes.at(path_key(rel)));
        c.source = source;
        c.input = file_stamp(source);
        if (!c.input.exists || !c.input.bytes) throw std::runtime_error("Missing sync source: " + source.u8string());
        c.after_bytes = c.input.bytes;
    };
    const auto rate = encoding_kbps(conversion);
    std::vector<Encoding> encodes;
    std::map<std::uint64_t, fs::path> outputs;
    std::set<fs::path> scheduled;
    for (const auto& s : delta.songs) {
        if (!s.transfer || s.binding.encoder.empty()) continue;
        const auto& t = s.song->track;
        const auto file = converted_cache_file(library, t.revision, rate);
        outputs[s.id] = file;
        if (scheduled.insert(file).second && !valid_conversion(file, t.media, rate))
            encodes.push_back({library.music_file(t.relative), file, t.relative, t.media});
    }
    encode_all(encodes, rate, progress);
    plan.converted = unsigned(encodes.size());
    Shuffle desired;
    desired.voiceover = append && !image->sd.empty() ? old.voiceover : voice;
    desired.sd_header = old.sd_header; desired.db_master_id = old.db_master_id; desired.db_library_id = old.db_library_id;
    desired.now_mac = mac_now();
    desired.lists = std::move(delta.lists);
    if (append) desired.tracks = old.tracks;
    for (const auto& s : delta.songs) {
        const auto& t = s.song->track;
        DeviceTrack track = s.previous ? *s.previous : DeviceTrack{};
        track.id = s.id; track.tags = t.tags; track.relative = s.path;
        if (s.transfer) {
            const auto output = outputs.find(s.id);
            const auto file = output == outputs.end() ? library.music_file(t.relative) : output->second;
            assign(s.path, file);
            const auto& c = plan.changes.at(indexes.at(path_key(s.path)));
            if (c.after_bytes > UINT32_MAX) throw std::runtime_error("Track exceeds the shuffle file size limit");
            track.media = output == outputs.end() ? t.media : inspect_media(file);
            track.media.pregap = track.media.postgap = 0; track.media.samples = 0;
            // The stop time and gapless fields come from the frames the copy holds (R3).
            if (track.media.kind == 2) aac_timing(file, track.media);
            track.bytes = std::uint32_t(c.after_bytes);
            track.original.clear();
            track.file_mac = mac_time(c.input.written);
            if (!s.previous) track.added_mac = desired.now_mac;
        } else if (track.media.kind == 2 && !track.media.pregap && s.binding.encoder.rfind("windows-aac-lc", 0) == 0) {
            // A copy written before December 2026 is described again from its frames: its record
            // promised up to 494 samples past the last one, and the firmware would not play it.
            // The conversion cache holds the same bytes; the shuffle's copy is read otherwise.
            const auto cached = converted_cache_file(library, t.revision, s.binding.kbps);
            const auto local = file_stamp(cached);
            aac_timing(local.exists && local.bytes == track.bytes ? cached : safe_child(device.root, track.relative),
                       track.media);
        }
        if (!track.file_mac) track.file_mac = mac_time(on_device(*image, track.relative).written);
        if (!s.binding.encoder.empty()) plan.conversions.push_back({s.path, track.bytes, t.revision, s.binding.kbps,
            s.binding.encoder == "itunes" ? "itunes" : "windows", outputs.count(s.id) ? outputs.at(s.id) : fs::path{}});
        desired.tracks.push_back(std::move(track));
    }
    if (!append) {
        // iTunes keeps the table order of the tracks that stay and appends new tracks after them.
        std::map<std::uint64_t, std::size_t> rank;
        for (std::size_t i = 0; i < old.tracks.size(); ++i) rank.emplace(old.tracks[i].id, i);
        const auto key = [&](const DeviceTrack& t) {
            const auto found = rank.find(t.id);
            return found == rank.end() ? old.tracks.size() : found->second;
        };
        std::stable_sort(desired.tracks.begin(), desired.tracks.end(),
                         [&](const DeviceTrack& a, const DeviceTrack& b) { return key(a) < key(b); });
    }
    // The model's master follows the table, as the iTunesDB master does.
    desired.lists.front().tracks.clear();
    for (const auto& t : desired.tracks) desired.lists.front().tracks.push_back(t.id);
    std::map<std::string, std::string> spoken_languages;  // text -> engine language, generated now
    if (!delta.speech.empty()) {
        const auto index = safe_child(library.cache, L"speech-sizes.json");
        auto known = fs::is_regular_file(index) ? Json::parse(read_text(index)) : Json::object();
        std::size_t n = 0;
        for (const auto& s : delta.speech) {
            check_cancel(progress);
            const auto file = voice_cache_file(library, s.text, language);
            const auto stamp = file_stamp(file);
            if (!stamp.exists || stamp.bytes <= 44) {
                report_stage(progress, SyncStage::voice, n, delta.speech.size());
                auto clip = voiceover::Engine::Shared().Generate(s.text, language);
                write_atomic(file, clip.wav);
                spoken_languages[s.text] = clip.language;
            }
            ++n;
            known[speech_key(language, s.text)] = file.filename().u8string();
            assign(s.relative, file);
            state.speech_sizes[speech_key(language,s.text)] = plan.changes.at(indexes.at(path_key(s.relative))).after_bytes;
        }
        write_atomic(index, known.dump());
    }
    if (delta.database_changed) {
        plan.staging = safe_child(library.cache, fs::u8path("stage-" + file_token()));
        try {
            const auto stage = [&](const char* name, const Bytes& before, const Bytes& after) {
                if (before == after) return;
                auto c = delta_file(*image, name, after.size());
                c.source = plan.staging / c.relative.filename();
                write_atomic(c.source, after); c.input = file_stamp(c.source);
                plan.changes.push_back(std::move(c));
            };
            Bytes db;
            if (append && !image->db.empty()) {
                std::vector<DeviceTrack> additions(desired.tracks.begin() + old.tracks.size(), desired.tracks.end());
                db = append_itunes_db(image->db, additions, desired.now_mac);
            } else if (!image->db.empty() && View(image->db).u32(20) != 3) db = rebuild_itunes_db(image->db, desired);
            else db = make_itunes_db(desired, desired.db_library_id ? desired.db_library_id : metadata_id(device.identity));
            {
                // iTunesSD carries each track's album and artist numbers from iTunesDB.
                auto linked = desired;
                read_itunes_db(db, linked);
                for (std::size_t i = 0; i < desired.tracks.size(); ++i) {
                    desired.tracks[i].album_link = linked.tracks[i].album_link;
                    desired.tracks[i].artist_link = linked.tracks[i].artist_link;
                }
            }
            const auto sd = make_sd(desired);
            auto check = read_sd(sd);
            read_itunes_db(db, check, true);
            // VoiceOverDB follows iTunes' rule (R4). A shuffle without one keeps none: its voice
            // table cannot be made here.
            Bytes voice_db = image->voice;
            if (!image->voice.empty() && desired.voiceover) {
                std::set<std::uint64_t> kept_tracks, kept_lists, removed_tracks, removed_lists;
                for (const auto& t : desired.tracks) kept_tracks.insert(t.id);
                for (const auto& p : desired.lists) kept_lists.insert(p.id);
                for (const auto& t : old.tracks) if (!kept_tracks.count(t.id)) removed_tracks.insert(t.id);
                for (const auto& p : old.lists) if (!p.master && !kept_lists.count(p.id)) removed_lists.insert(p.id);
                std::vector<VoiceItem> items;
                for (const auto& t : desired.tracks) items.push_back({t.id, false, spoken(t.tags), spoken_alternative(t.tags)});
                for (const auto& p : desired.lists) if (!p.master) items.push_back({p.id, true, p.name, p.name});
                voice_db = update_voiceover_db(image->voice, removed_tracks, removed_lists, items, [&](const VoiceItem& item) {
                    if (!language.empty()) return voiceover_language_code(language);
                    const auto known = spoken_languages.find(item.phrase);
                    if (known != spoken_languages.end()) return voiceover_language_code(known->second);
                    try { return voiceover_language_code(voiceover::Engine::Shared().Detect(item.phrase)); }
                    catch (const std::exception&) { return -1; }
                });
            }
            // iTunes writes VoiceOverDB, iTunesDB, iTunesPState, then iTunesSD. This plan keeps
            // iTunesSD last.
            if (!image->stats.empty()) stage(stats_path, image->stats, update_stats(image->stats, old, desired));
            stage(voice_db_path, image->voice, voice_db);
            stage(db_path, image->db, db);
            if (!image->pstate.empty()) stage(pstate_path, image->pstate, reset_play_state(image->pstate));
            stage(sd_path, image->sd, sd);
        } catch (...) { discard_staging(plan); throw; }
    }
    plan.capacity = sync_capacity(device, plan.changes);
    return plan;
}
}  // namespace

InventoryPtr sync_inventory(const SyncPlan& plan) { return plan.state->initial; }

CataloguePtr sync_result_catalogue(const Library&, const SyncPlan& plan) {
    if (plan.conversions.empty() && plan.state->speech_sizes.empty()) return plan.state->catalogue;
    auto out = std::make_shared<SyncCatalogue>(*plan.state->catalogue);
    std::map<std::string, SyncSong*> sources;
    for (auto& [key,s] : out->songs) sources[s.track.revision] = &s;
    for (const auto& c : plan.conversions)
        if (!c.cache.empty() && sources.count(c.source_hash))
            sources.at(c.source_hash)->cached_aac[c.kbps] = c.bytes;
    for (const auto& [key,bytes] : plan.state->speech_sizes) out->cached_voice[key] = bytes;
    return out;
}

SyncCapacity estimate_sync(const SyncCatalogue& c, const DeviceInventory& d, const std::vector<Playlist>& playlists,
                           std::string_view lang, bool voice, const Conversion& conversion) {
    const auto delta = differences(c, d, playlists, lang, voice, conversion, false);
    return project(d, delta, false);
}
SyncPlan plan_sync(const Library& library, const Device& device, const std::vector<Playlist>& playlists,
                   std::string_view lang, bool voice, const Conversion& conversion, const SyncProgress* p,
                   CataloguePtr catalogue, InventoryPtr inventory) {
    return prepare(library, device, playlists, lang, voice, conversion, p, std::move(catalogue), std::move(inventory), false);
}
SyncPlan plan_append(const Library& library, const Device& device, const std::vector<fs::path>& tracks,
                     std::string_view lang, bool voice, const Conversion& conversion, const SyncProgress* p,
                     CataloguePtr catalogue, InventoryPtr inventory) {
    if (tracks.empty()) throw std::runtime_error("Select songs to add to the shuffle");
    return prepare(library, device, {Playlist{"All Songs", tracks}}, lang, voice, conversion, p,
                   std::move(catalogue), std::move(inventory), true);
}

void discard_staging(const SyncPlan& plan) noexcept {
    if (plan.staging.empty()) return;
    std::error_code error;
    for (const auto* name : {L"iTunesDB", L"iTunesSD", L"iTunesStats", L"iTunesPState", L"VoiceOverDB"})
        fs::remove(plan.staging / name, error);
    fs::remove(plan.staging, error);
}

SourceLibrary device_library(const Device& requested) {
    const auto device = refresh_device(requested);
    const auto db = inspect_shuffle(device.root);
    SourceLibrary result;
    for (const auto& t : db.tracks)
        result.tracks.push_back({hex_id(t.id), hex_id(t.id), safe_child(device.root, t.relative), t.tags, false});
    for (const auto& p : db.lists) {
        if (p.master) continue;
        SourceList list;
        list.id = hex_id(p.id);
        list.name = p.name;
        for (const auto id : p.tracks) list.tracks.push_back(hex_id(id));
        result.playlists.push_back(std::move(list));
    }
    return result;
}
}  // namespace ipod
