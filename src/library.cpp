#include "library.h"
#include "windows_media.h"

#include "json/json.hpp"

#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <set>
#include <sstream>

namespace ipod {
namespace {
using Json = nlohmann::json;

std::string revision_of(const FileStamp& stamp) {
    return hex_id(stamp.written) + hex_id(stamp.changed) + hex_id(stamp.id) + hex_id(stamp.bytes);
}

Json media_fields(const Track& t) {
    return {{"revision", t.revision}, {"stamp", revision_of(t.stamp)}, {"content", t.hash},
            {"media", {t.media.kind, t.media.milliseconds, t.media.bitrate, t.media.rate}}};
}

bool load_media_fields(Track& t, const Json& j) {
    if (!j.is_object() || j.value("stamp", "") != revision_of(t.stamp) || !j.contains("media")) return false;
    const auto& m = j.at("media");
    t.media = {m.at(0), m.at(1), m.at(2), m.at(3)};
    t.hash = j.value("content", "");
    t.revision = j.at("revision").get<std::string>();
    return true;
}

// A one-time upgrade imports only metadata already known by the local library.
// The device never opens a source to compute its identity.
Json catalogue_file(const fs::path& path) {
    if (fs::is_regular_file(path)) {
        try { return Json::parse(read_text(path)); }
        catch (const Json::exception&) {}
    }
    return Json::object();
}

class TrackCatalogue {
public:
    explicit TrackCatalogue(const Library& library) : path(library.cache / L"library-media.json"),
        old_index(library.cache / L"file-hashes.json"), entries(catalogue_file(path)) {}

    void fill(Track& t, const fs::path& file, const Json& sidecar) {
        const auto key = path_key(t.relative);
        t.stamp = file_stamp(file);
        t.bytes = t.stamp.bytes;
        t.local_id = sidecar.is_object() ? sidecar.value("localId", "") : "";
        if (t.local_id.empty()) t.local_id = hex_id(id_for("library/" + key));
        if (sidecar.is_object() && sidecar.contains("audio") && load_media_fields(t, sidecar.at("audio"))) return;
        const auto known = entries.find(key);
        if (known != entries.end() && load_media_fields(t, *known)) return;
        if (!legacy) legacy = catalogue_file(old_index).value("files", Json::object());
        const auto candidate = legacy->find(path_key(file));
        if (candidate != legacy->end() && candidate->value("size", 0ull) == t.bytes &&
            candidate->value("written", 0ull) == t.stamp.written && candidate->value("id", 0ull) == t.stamp.id &&
            candidate->value("changed", 0ull) == t.stamp.changed) {
            t.hash = candidate->value("sha256", "");
            if (candidate->contains("media")) {
                const auto& m = candidate->at("media");
                t.media = {m.at(0), m.at(1), m.at(2), m.at(3)};
            }
        }
        if (!t.media.kind) {
            try { t.media = inspect_media(file); }
            catch (const std::exception&) { t.media = {}; }
        }
        t.revision = t.hash.empty() ? revision_of(t.stamp) : t.hash;
        entries[key] = media_fields(t);
        dirty = true;
    }
    void save() const { if (dirty) write_atomic(path, entries.dump()); }
private:
    fs::path path, old_index;
    Json entries;
    std::optional<Json> legacy;
    bool dirty = false;
};

fs::path meta_file(fs::path p) { p += L".ipod.json"; return p; }

Json encode(const Tags& t) {
    return {{"title", t.title}, {"artist", t.artist}, {"album", t.album}, {"track", t.track}, {"disc", t.disc}};
}

Tags decode(const Json& j) {
    return {j.value("title", ""), j.value("artist", ""), j.value("album", ""),
            j.value("track", 0u), j.value("disc", 0u)};
}

void store_tags(const fs::path& file, const Track& track, const SourceTrack* source = nullptr) {
    const auto sidecar = meta_file(file);
    const auto attributes = GetFileAttributesW(sidecar.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("A managed metadata file is a Windows reparse point");
    auto j = fs::is_regular_file(sidecar) ? Json::parse(read_text(sidecar)) : Json::object();
    j["tags"] = encode(track.tags);
    if (!track.local_id.empty()) j["localId"] = track.local_id;
    if (!track.revision.empty()) {
        auto current = track;
        current.stamp = file_stamp(file);
        j["audio"] = media_fields(current);
    }
    if (source && !source->persistent_id.empty()) {
        auto& ids = j["itunesIds"];
        if (ids.is_null()) ids = Json::array();
        if (std::find(ids.begin(), ids.end(), Json(source->persistent_id)) == ids.end()) ids.push_back(source->persistent_id);
    }
    write_atomic(sidecar, j.dump(2));
}

bool plain(const fs::path& p) {
    const auto a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_REPARSE_POINT);
}

struct Entry {
    fs::path relative;
    std::uint64_t bytes = 0;
};

// Every file below a managed folder, with its size, from one FindFirstFileExW pass per
// directory. Reparse points (links, junctions) are neither entered nor returned, so each
// file found is inside the folder by construction.
void walk(const fs::path& root, const fs::path& relative, std::vector<Entry>& out,
          std::vector<fs::path>* folders = nullptr) {
    WIN32_FIND_DATAW data{};
    const auto folder = relative.empty() ? root : root / relative;
    const auto find = FindFirstFileExW((folder / L"*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr,
                                       FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_NO_MORE_FILES) return;
        throw std::runtime_error("Cannot list " + folder.u8string() + " (Windows error " + std::to_string(error) + ")");
    }
    do {
        const std::wstring_view name(data.cFileName);
        if (name == L"." || name == L".." || (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        auto child = relative / data.cFileName;
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (folders) folders->push_back(child);
            walk(root, child, out, folders);
        }
        else out.push_back({std::move(child), (std::uint64_t(data.nFileSizeHigh) << 32) | data.nFileSizeLow});
    } while (FindNextFileW(find, &data));
    const auto error = GetLastError();
    FindClose(find);
    if (error != ERROR_NO_MORE_FILES)
        throw std::runtime_error("Cannot list " + folder.u8string() + " (Windows error " + std::to_string(error) + ")");
}

// Sorted by path_key, computed once per entry rather than in every comparison.
template <class T, class Path>
void sort_by_key(std::vector<T>& items, Path path_of) {
    std::vector<std::pair<std::string, std::size_t>> keys;
    keys.reserve(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) keys.emplace_back(path_key(path_of(items[i])), i);
    std::sort(keys.begin(), keys.end());
    std::vector<T> sorted;
    sorted.reserve(items.size());
    for (const auto& key : keys) sorted.push_back(std::move(items[key.second]));
    items = std::move(sorted);
}

std::vector<fs::path> list_files(const fs::path& root, bool media) {
    std::vector<Entry> entries;
    walk(root, {}, entries);
    std::vector<fs::path> result;
    for (auto& entry : entries)
        if (media ? media_extension(entry.relative) : lower(entry.relative.extension().u8string()) == ".m3u8")
            result.push_back(std::move(entry.relative));
    sort_by_key(result, [](const fs::path& p) -> const fs::path& { return p; });
    return result;
}

std::vector<std::string> m3u_lines(const fs::path& path) {
    auto content = read_text(path);
    if (content.compare(0, 3, "\xef\xbb\xbf") == 0) content.erase(0, 3);
    std::istringstream input(content);
    std::vector<std::string> entries;
    for (std::string line; std::getline(input, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line.front() != '#' && line.find('\0') == line.npos) entries.push_back(std::move(line));
    }
    return entries;
}

fs::path track_path(const SourceTrack& t, const Tags& tags, const std::string& hash) {
    const auto artist = component(tags.artist, "Unknown Artist");
    const auto album = component(tags.album, "Unknown Album");
    std::string title;
    if (tags.track) title = (tags.track < 10 ? "0" : "") + std::to_string(tags.track) + " - ";
    title += component(tags.title, "Track");
    if (!hash.empty()) title += " [" + hash + "]";
    return fs::u8path(artist) / fs::u8path(album) / fs::u8path(title + lower(t.path.extension().u8string()));
}

std::vector<Playlist> referring_playlists(const Library& library, const fs::path& track) {
    const auto key = path_key(track);
    auto lists = library.playlists();
    lists.erase(std::remove_if(lists.begin(), lists.end(), [&](const auto& p) {
        return std::none_of(p.tracks.begin(), p.tracks.end(), [&](const auto& t) { return path_key(t) == key; });
    }), lists.end());
    return lists;
}

// Containment of a playlist entry, by its spelling: both paths are absolute and lexically
// normal. Parsing a playlist must not touch the disk once per entry (weakly_canonical does,
// several times); a track file is opened only through Library::music_file, whose safe_child
// checks reparse points and canonical containment.
bool lexically_below(const fs::path& base, const fs::path& path) {
    auto i = base.begin(), j = path.begin();
    for (; i != base.end(); ++i, ++j) {
        if (i->empty()) { --j; continue; }  // a trailing separator
        if (j == path.end() || CompareStringOrdinal(i->c_str(), -1, j->c_str(), -1, TRUE) != CSTR_EQUAL) return false;
    }
    return j != path.end();
}

void remove_own_file(const fs::path& p) noexcept {
    std::error_code ignored;
    fs::remove(p, ignored);
}

}  // namespace

std::string ImportReport::text() const {
    std::string result = "Added: " + std::to_string(added) + "\nReused: " + std::to_string(reused) +
        "\nPlaylists: " + std::to_string(playlists) + "\nSkipped / other notices: " + std::to_string(issues.size()) + "\n";
    if (playlist_entries) result += "Added to existing playlist: " + std::to_string(playlist_entries) + "\n";
    for (const auto& issue : issues) result += "\n" + issue;
    return result;
}

Settings load_settings(const fs::path& path, const fs::path& default_root) {
    if (!fs::is_regular_file(path)) return {default_root, "", "", {}, {}};
    const auto j = Json::parse(read_text(path));
    const auto relative = fs::u8path(j.value("library", ""));
    // "." (the settings folder itself) and other relative values become a plain absolute folder.
    auto root = fs::absolute(path.parent_path() / relative).lexically_normal();
    if (!root.has_filename() && root.has_relative_path()) root = root.parent_path();
    Settings settings{relative.empty() ? default_root : root,
            j.value("uiLanguage", ""), j.value("voiceLanguage", ""), j.value("selected", std::vector<std::string>{}),
            fs::u8path(j.value("itunesSource", "")), j.value("voiceEnabled",true), fs::u8path(j.value("voiceOverKit", "")),
            j.value("sidebarWidth", 0), j.value("playlistsCollapsed", false),
            j.value("collapsedPlaylistFolders", std::vector<std::string>{}), {}};
    if (j.contains("deviceConversion") && j["deviceConversion"].is_object()) {
        for (const auto& [identity, value] : j["deviceConversion"].items()) {
            if (!value.is_object()) continue;
            Conversion conversion{value.value("enabled", false), value.value("kbps", 256u)};
            if (conversion.kbps == 128 || conversion.kbps == 192 || conversion.kbps == 256)
                settings.conversions[identity] = conversion;
        }
    }
    return settings;
}

void save_settings(const fs::path& path, const Settings& settings) {
    auto relative = settings.library_root.lexically_relative(path.parent_path());
    if (relative.empty()) relative = settings.library_root;
    Json j{{"library", relative.generic_u8string()}, {"uiLanguage", settings.ui_language},
                 {"voiceLanguage", settings.voice_language}, {"selected", settings.selected},
                 {"itunesSource", settings.itunes_source.generic_u8string()},{"voiceEnabled",settings.voice_enabled},
                 {"voiceOverKit", settings.voiceover_kit.generic_u8string()}, {"sidebarWidth", settings.sidebar_width},
                 {"playlistsCollapsed", settings.playlists_collapsed},
                 {"collapsedPlaylistFolders", settings.collapsed_playlist_folders}};
    auto conversions = Json::object();
    for (const auto& [identity, conversion] : settings.conversions)
        conversions[identity] = Json{{"enabled", conversion.enabled}, {"kbps", conversion.kbps}};
    j["deviceConversion"] = conversions;
    write_atomic(path, j.dump(2));
}

Library::Library(fs::path at) : root(fs::absolute(at).lexically_normal()),
    music(safe_child(root, L"Library/Music")), lists(safe_child(root, L"Library/Playlists")),
    voices(safe_child(root, L"Library/VoiceOver")), backups(safe_child(root, L"Backups")), cache(safe_child(root, L"Cache")) {
    for (const auto& path : {music, lists, voices, backups, cache}) fs::create_directories(path);
}

fs::path Library::music_file(const fs::path& relative) const { return safe_child(music, relative); }

Track Library::track(const fs::path& relative) const {
    const auto p = music_file(relative);
    const auto sidecar = meta_file(p);
    if (!media_extension(p) || !fs::is_regular_file(p)) throw std::runtime_error("Managed track is missing or unsupported");
    const auto metadata = plain(sidecar) && fs::is_regular_file(sidecar) ? Json::parse(read_text(sidecar)) : Json(nullptr);
    Tags tags = metadata.is_object() ? decode(metadata.at("tags")) : embedded_tags(p);
    std::vector<std::string> itunes_ids;
    if (metadata.contains("itunesIds") && metadata["itunesIds"].is_array())
        for (const auto& id : metadata["itunesIds"])
            if (id.is_string()) itunes_ids.push_back(id.get<std::string>());
    if (tags.title.empty()) tags.title = p.stem().u8string();
    Track t{relative, std::move(tags), {}, 0, std::move(itunes_ids)};
    TrackCatalogue catalogue(*this);
    catalogue.fill(t, p, metadata);
    return t;
}

// The same result as track() for every media file, from one walk of the music folder: the
// walk already establishes what safe_child checks per path (no reparse point, inside the
// folder), and gives the sizes and which sidecars exist without asking the disk per file.
std::vector<Track> Library::tracks(bool save_catalogue) const {
    std::vector<Entry> entries;
    walk(music, {}, entries);
    std::set<std::wstring> sidecars;
    for (const auto& entry : entries) {
        auto name = entry.relative.wstring();
        if (name.size() > 10 && CompareStringOrdinal(name.c_str() + name.size() - 10, 10, L".ipod.json", 10, TRUE) == CSTR_EQUAL) {
            CharLowerBuffW(name.data(), DWORD(name.size()));
            sidecars.insert(std::move(name));
        }
    }
    TrackCatalogue catalogue(*this);
    std::vector<Track> result;
    for (auto& entry : entries) {
        if (!media_extension(entry.relative)) continue;
        auto sidecar = meta_file(entry.relative).wstring();
        CharLowerBuffW(sidecar.data(), DWORD(sidecar.size()));
        const auto file = music / entry.relative;
        const auto metadata = sidecars.count(sidecar) ? Json::parse(read_text(meta_file(file))) : Json(nullptr);
        auto tags = metadata.is_object() ? decode(metadata.at("tags")) : embedded_tags(file);
        if (tags.title.empty()) tags.title = entry.relative.stem().u8string();
        Track t{std::move(entry.relative), std::move(tags), {}, entry.bytes};
        if (metadata.is_object()) t.itunes_ids = metadata.value("itunesIds", std::vector<std::string>{});
        catalogue.fill(t, file, metadata);
        result.push_back(std::move(t));
    }
    if (save_catalogue) catalogue.save();
    sort_by_key(result, [](const Track& t) -> const fs::path& { return t.relative; });
    return result;
}

Playlist Library::playlist(const fs::path& relative) const {
    Playlist result{relative, {}};
    const auto file = safe_child(lists, relative);
    result.modified = fs::last_write_time(file);
    for (const auto& line : m3u_lines(file)) {
        const auto parsed = file_url(line);
        if (parsed.empty()) continue;
        const auto path = (file.parent_path() / parsed).lexically_normal();
        if (lexically_below(music, path)) result.tracks.push_back(path.lexically_relative(music));
    }
    return result;
}

void Library::refresh_playlist(Playlist& p) const {
    if (fs::last_write_time(safe_child(lists,p.relative)) != p.modified) p=playlist(p.relative);
}

std::vector<Playlist> Library::playlists() const {
    std::vector<Playlist> result;
    for (const auto& file : list_files(lists, false)) result.push_back(playlist(file));
    return result;
}

std::vector<fs::path> Library::playlist_folders() const {
    std::vector<Entry> entries;
    std::vector<fs::path> folders;
    walk(lists, {}, entries, &folders);
    sort_by_key(folders, [](const fs::path& path) -> const fs::path& { return path; });
    return folders;
}

void Library::save_playlist(const Playlist& p) const {
    const auto file = safe_child(lists, p.relative);
    if (lower(file.extension().u8string()) != ".m3u8") throw std::runtime_error("Expected a managed M3U8 playlist");
    std::string text = "#EXTM3U\n";
    for (const auto& relative : p.tracks)
        text += music_file(relative).lexically_relative(file.parent_path()).generic_u8string() + '\n';
    write_atomic(file, text);
}

void Library::append_playlist_tracks(const fs::path& relative, const std::vector<fs::path>& entries) const {
    if (entries.empty()) return;
    auto p = playlist(relative);
    p.tracks.insert(p.tracks.end(), entries.begin(), entries.end());
    save_playlist(p);
}

Playlist Library::new_playlist(std::string_view name, const fs::path& folder) const {
    const auto base = component(std::string(name), "Playlist");
    Playlist p{folder / fs::u8path(base + ".m3u8"), {}};
    for (unsigned i = 2; fs::exists(safe_child(lists, p.relative)); ++i)
        p.relative = folder / fs::u8path(base + " (" + std::to_string(i) + ").m3u8");
    save_playlist(p);
    return p;
}

Playlist Library::rename_playlist(const Playlist& p, std::string_view name) const {
    const auto target = p.relative.parent_path() / fs::u8path(component(std::string(name), "Playlist") + ".m3u8");
    if (path_key(target) == path_key(p.relative)) return p;
    if (fs::exists(safe_child(lists, target))) throw std::runtime_error("A playlist with that name already exists");
    fs::rename(safe_child(lists, p.relative), safe_child(lists, target));
    return {target, p.tracks};
}

Track Library::edit_track(const Track& old, const Tags& tags) const {
    const auto src = music_file(old.relative);
    if (!fs::is_regular_file(src)) throw std::runtime_error("The track no longer exists");
    Track updated = old;
    updated.tags = tags;
    SourceTrack source;
    source.path = src;
    updated.relative = track_path(source, tags, "");
    if (path_key(updated.relative) == path_key(old.relative)) {
        updated.relative = old.relative;
        store_tags(src, updated);
        return updated;
    }
    const auto hash = sha256(src);
    for (unsigned i = 0; fs::exists(music_file(updated.relative)); ++i)
        updated.relative = track_path(source, tags, hash.substr(0, 8) + (i ? "-" + std::to_string(i) : ""));
    const auto dest = music_file(updated.relative);
    const auto references = referring_playlists(*this, old.relative);
    std::size_t saved = 0;
    copy_atomic(src, dest);
    try {
        if (plain(meta_file(src))) copy_atomic(meta_file(src), meta_file(dest));
        store_tags(dest, updated);
        for (auto p : references) {
            for (auto& entry : p.tracks) if (path_key(entry) == path_key(old.relative)) entry = updated.relative;
            save_playlist(p);
            ++saved;
        }
        fs::remove(src);
        remove_own_file(meta_file(src));
    } catch (...) {
        bool restored = true;
        for (std::size_t i = 0; i < saved; ++i) {
            try { save_playlist(references[i]); }
            catch (...) { restored = false; }
        }
        if (restored) { remove_own_file(dest); remove_own_file(meta_file(dest)); }
        throw;
    }
    return updated;
}

void Library::index_hashes() {
    hashes.clear();
    for (const auto& file : list_files(music, true)) hashes.emplace(sha256(music_file(file)), file);
}

fs::path Library::import_one(const SourceTrack& t, ImportReport& r) {
    const std::string label = t.tags.title.empty() ? t.path.filename().u8string() : t.tags.title;
    try {
        if (t.protected_media) throw std::runtime_error("DRM-protected track");
        if (t.path.empty()) throw std::runtime_error("No local source (cloud-only or missing location)");
        if (!fs::is_regular_file(t.path)) throw std::runtime_error("Source file is missing");
        const auto hash = sha256(t.path);
        const auto known = hashes.find(hash);
        if (known != hashes.end()) {
            if (!t.persistent_id.empty()) store_tags(music_file(known->second), track(known->second), &t);
            ++r.reused;
            return known->second;
        }
        const auto media = inspect_media(t.path);
        auto tags = embedded_tags(t.path);
        if (!t.tags.title.empty()) tags.title = t.tags.title;
        if (!t.tags.artist.empty()) tags.artist = t.tags.artist;
        if (!t.tags.album.empty()) tags.album = t.tags.album;
        if (t.tags.track) tags.track = t.tags.track;
        if (t.tags.disc) tags.disc = t.tags.disc;
        auto rel = track_path(t, tags, "");
        for (unsigned i = 0; fs::exists(music_file(rel)); ++i)
            rel = track_path(t, tags, hash.substr(0, 8) + (i ? "-" + std::to_string(i) : ""));
        const auto dest = music_file(rel);
        const auto copied = copy_atomic(t.path, dest);
        try {
            if (copied != hash) throw std::runtime_error("Source changed while importing");
            Track added{rel, tags, hash};
            added.local_id = hex_id(id_for("library/" + path_key(rel)));
            added.revision = hash;
            added.media = media;
            store_tags(dest, added, &t);
        } catch (...) {
            remove_own_file(dest);
            remove_own_file(meta_file(dest));
            throw;
        }
        hashes[hash] = rel;
        ++r.added;
        return rel;
    } catch (const std::exception& e) {
        r.issues.push_back((label.empty() ? "Track " + t.id : label) + ": " + error_text(e));
        return {};
    }
}

void Library::report(const ImportReport& r) const { write_atomic(safe_child(cache, L"last-import.txt"), r.text()); }

void reorder_playlist_entries(Playlist& playlist, const std::vector<std::size_t>& from,
                              std::size_t destination) {
    auto& tracks = playlist.tracks;
    const std::set<std::size_t> moving(from.begin(), from.end());
    if (moving.empty() || moving.count(destination)) return;
    if (destination >= tracks.size() || *moving.rbegin() >= tracks.size())
        throw std::runtime_error("The playlist order changed. Reopen the playlist and try again.");
    const bool after = *moving.begin() < destination;
    std::vector<fs::path> block;
    for (const auto entry : moving) block.push_back(tracks[entry]);
    std::vector<fs::path> result;
    result.reserve(tracks.size());
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        if (moving.count(i)) continue;
        if (i == destination && !after) result.insert(result.end(), block.begin(), block.end());
        result.push_back(std::move(tracks[i]));
        if (i == destination && after) result.insert(result.end(), block.begin(), block.end());
    }
    tracks = std::move(result);
}

ImportReport Library::import_files(const std::vector<fs::path>& files, const fs::path& destination) {
    ImportReport r;
    std::vector<fs::path> entries;
    index_hashes();
    const auto import_file = [&](const fs::path& p) {
        SourceTrack t;
        t.path = p;
        t.protected_media = lower(p.extension().u8string()) == ".m4p";
        auto managed = import_one(t, r);
        if (!destination.empty() && !managed.empty()) entries.push_back(std::move(managed));
    };
    for (const auto& p : files) {
        std::error_code status_error;
        if (!fs::is_directory(p, status_error)) {
            import_file(p);
            continue;
        }
        try {
            if (!plain(p)) throw std::runtime_error("Folder links are skipped");
            std::vector<Entry> entries;
            walk(p, {}, entries);
            sort_by_key(entries, [](const Entry& entry) -> const fs::path& { return entry.relative; });
            bool found = false;
            for (const auto& entry : entries) {
                const auto ext = lower(entry.relative.extension().u8string());
                if (media_extension(entry.relative) || ext == ".m4p" || ext == ".aac" ||
                    ext == ".flac" || ext == ".wav" || ext == ".wma" || ext == ".ogg" || ext == ".aiff") {
                    import_file(p / entry.relative);
                    found = true;
                }
            }
            if (!found) r.issues.push_back(p.u8string() + ": no music files found");
        } catch (const std::exception& e) {
            r.issues.push_back(p.u8string() + ": " + error_text(e));
        }
    }
    if (!entries.empty()) {
        try {
            append_playlist_tracks(destination, entries);
            r.playlist_entries = entries.size();
        } catch (const std::exception& e) {
            r.issues.push_back(destination.u8string() + ": Could not add imported music to the playlist. " + error_text(e));
        }
    }
    report(r);
    return r;
}

ImportReport Library::import_m3u(const fs::path& file) {
    ImportReport r;
    index_hashes();
    const auto lines = m3u_lines(file);
    Playlist p = new_playlist(file.stem().u8string());
    for (const auto& line : lines) {
        SourceTrack t;
        const auto parsed = file_url(line);
        if (!parsed.empty()) t.path = file.parent_path() / parsed;
        const auto copied = import_one(t, r);
        if (!copied.empty()) p.tracks.push_back(copied);
    }
    save_playlist(p);
    r.playlists = 1;
    report(r);
    return r;
}

ImportReport Library::import_itunes(const SourceLibrary& src, const std::set<std::string>& selected, bool entire,
                                   const ImportProgress& progress) {
    ImportReport r;
    const auto notify = [&](ImportStage stage, std::size_t completed, std::size_t total) {
        if (progress) progress(stage, completed, total);
    };
    notify(ImportStage::indexing, 0, 0);
    index_hashes();
    std::map<std::string, const SourceList*> hierarchy;
    std::set<std::string> wanted;
    for (const auto& p : src.playlists) {
        hierarchy[p.id] = &p;
        if (!p.unsupported && !p.folder && selected.count(p.id)) wanted.insert(p.tracks.begin(), p.tracks.end());
    }
    const auto copy_track = [&](const SourceTrack& track) { return entire || wanted.count(track.id); };
    // An entire-library import brings the user's own playlists; iTunes built-in lists such as
    // Music or Downloaded only mirror the library itself and are left out without a notice.
    const auto copy_list = [&](const SourceList& list) {
        if (list.folder) return false;
        return entire ? list.kind == 0 && !list.unsupported : selected.count(list.id) != 0;
    };
    const auto track_total = std::count_if(src.tracks.begin(), src.tracks.end(), copy_track);
    const auto list_total = std::count_if(src.playlists.begin(), src.playlists.end(), copy_list);
    std::map<std::string, fs::path> imported;
    std::size_t done = 0;
    notify(ImportStage::tracks, 0, track_total);
    for (const auto& track : src.tracks) {
        if (!copy_track(track)) continue;
        imported[track.id] = import_one(track, r);
        notify(ImportStage::tracks, ++done, track_total);
    }
    done = 0;
    notify(ImportStage::playlists, 0, list_total);
    for (const auto& p : src.playlists) {
        if (!copy_list(p)) continue;
        if (p.unsupported) {
            r.issues.push_back(p.name + ": skipped a system or unsupported playlist");
            notify(ImportStage::playlists, ++done, list_total);
            continue;
        }
        fs::path folder;
        std::set<std::string> visited{p.id};
        for (std::string parent = p.parent; !parent.empty() && visited.insert(parent).second;) {
            const auto it = hierarchy.find(parent);
            if (it == hierarchy.end()) break;
            folder = fs::u8path(component(it->second->name, "Folder")) / folder;
            parent = it->second->parent;
        }
        auto playlist = new_playlist(p.name, folder);
        unsigned missing = 0;
        for (const auto& id : p.tracks) {
            const auto it = imported.find(id);
            if (it != imported.end() && !it->second.empty()) playlist.tracks.push_back(it->second);
            else ++missing;
        }
        if (missing) r.issues.push_back(p.name + ": " + std::to_string(missing) + " unavailable entries");
        if (p.smart) r.issues.push_back(p.name + ": imported as a static snapshot");
        save_playlist(playlist);
        ++r.playlists;
        notify(ImportStage::playlists, ++done, list_total);
    }
    report(r);
    return r;
}

}  // namespace ipod
