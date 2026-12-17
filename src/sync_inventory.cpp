#include "sync_internal.h"
#include "windows_media.h"

#include <windows.h>
#include <algorithm>

namespace ipod {
namespace {
FileStamp attributes(DWORD flags, DWORD high, DWORD low, FILETIME written) {
    if (flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error("A shuffle database path names a directory or a reparse point");
    return {true, (std::uint64_t(high) << 32) | low, (std::uint64_t(written.dwHighDateTime) << 32) | written.dwLowDateTime};
}

Json encode_stamp(const FileStamp& s) { return {s.exists, s.bytes, s.written}; }
FileStamp decode_stamp(const Json& j) { return {j.at(0), j.at(1), j.at(2)}; }

void load_records(const Library& library, DeviceInventory& image) {
    const auto path = sync_root(library, image.device) / L"bindings.json";
    if (fs::is_regular_file(path)) {
        const auto j = Json::parse(read_text(path));
        if (j.at("version") != 1 || j.at("device") != image.device.identity)
            throw std::runtime_error("The sync record belongs to another device or version");
        for (const auto& t : j.at("tracks")) {
            auto& b = image.bindings[t.at("id").get<std::uint64_t>()];
            b = {t.at("local"), t.at("revision"), t.at("voice"), t.at("encoder"), t.at("kbps"),
                 decode_stamp(t.at("audio")), decode_stamp(t.at("speech"))};
        }
        for (const auto& p : j.at("lists")) {
            const auto id = p.at("id").get<std::uint64_t>();
            image.lists.emplace(p.at("local").get<std::string>(), id);
            image.list_voices[id] = {p.at("voice"), decode_stamp(p.at("speech"))};
        }
        image.associated = true;
        return;
    }
    // Older releases recorded only converted tracks. Import the source association and encoder
    // layout, without using the old device hashes or touching archived media.
    const auto legacy = safe_child(library.backups, fs::u8path(image.device.identity) / L"conversions.json");
    if (!fs::is_regular_file(legacy)) return;
    const auto j = Json::parse(read_text(legacy));
    for (const auto& f : j.at("files")) {
        const auto relative = fs::u8path(f.at("path").get<std::string>());
        require_managed(relative);
        Binding b;
        b.revision = f.at("source"); b.kbps = f.at("kbps"); b.audio.bytes = f.at("bytes");
        b.encoder = f.value("origin", "") == "itunes" ? "itunes" :
            f.value("encoder", j.value("encoder", "windows-aac-lc/1"));
        image.legacy.emplace(path_key(relative), std::move(b));
    }
}

// Enumerate each *referenced* parent once, collecting only entries named by the Apple databases.
// On FAT this replaces hundreds of synchronous USB opens with a few directory reads.
void load_file_attributes(DeviceInventory& image) {
    std::map<fs::path, std::map<std::wstring, FileStamp*>> folders;
    auto need = [&](const fs::path& path) {
        require_managed(path);
        auto& value = image.files[path_key(path)];
        auto name = path.filename().wstring();
        CharLowerBuffW(name.data(), DWORD(name.size()));
        folders[path.parent_path()][name] = &value;
    };
    for (const auto& t : image.contents.tracks) {
        need(t.relative);
        need(fs::u8path(voice_path(t.id, false)));
    }
    for (const auto& p : image.contents.lists)
        if (!p.master) need(fs::u8path(voice_path(p.id, true)));
    // The song folders are read anyway for the songs they hold; every name in them is kept.
    for (const auto& dir : image.music_dirs) folders[dir];
    for (const auto& [parent, names] : folders) {
        const bool songs = path_key(parent).rfind("ipod_control/music/", 0) == 0;
        const auto directory = safe_child(image.device.root, parent);
        WIN32_FIND_DATAW info{};
        auto h = FindFirstFileExW((directory / L"*").c_str(), FindExInfoBasic, &info, FindExSearchNameMatch,
                                  nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (h == INVALID_HANDLE_VALUE) {
            const auto e = GetLastError();
            if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) continue;
            throw SystemError("Read shuffle directory " + parent.u8string(), e);
        }
        try {
            do {
                auto name = std::wstring(info.cFileName);
                CharLowerBuffW(name.data(), DWORD(name.size()));
                if (songs) image.music_names.insert(path_key(parent / fs::path(name)));
                const auto found = names.find(name);
                if (found != names.end()) *found->second = attributes(info.dwFileAttributes, info.nFileSizeHigh,
                                                                       info.nFileSizeLow, info.ftLastWriteTime);
            } while (FindNextFileW(h, &info));
            const auto e = GetLastError();
            if (e != ERROR_NO_MORE_FILES) throw SystemError("Read shuffle directory " + parent.u8string(), e);
        } catch (...) { FindClose(h); throw; }
        FindClose(h);
    }
}
}  // namespace

FileStamp device_stamp(const fs::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
        return attributes(data.dwFileAttributes, data.nFileSizeHigh, data.nFileSizeLow, data.ftLastWriteTime);
    const auto e = GetLastError();
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return {};
    throw SystemError("Read shuffle attributes " + path.u8string(), e);
}

fs::path sync_root(const Library& library, const Device& device) {
    if (below(device.root, library.root) || path_key(library.root) == path_key(device.root))
        throw std::runtime_error("The library and transaction records must be on the computer");
    return safe_child(library.cache, fs::path(L"DeviceSync") / fs::u8path(device.identity));
}

InventoryPtr read_inventory(const Library& library, const Device& device) {
    require_idle(device);
    auto image = std::make_shared<DeviceInventory>();
    image->device = device;
    if (fs::exists(safe_child(device.root, L"iPod_Control/iTunes/iTunesCDB")))
        throw std::runtime_error("This shuffle contains an unsupported iTunesCDB companion");
    const auto read = [&](const char* name) {
        const auto file = safe_child(device.root, fs::u8path(name));
        const auto stamp = device_stamp(file);
        image->files.emplace(path_key(fs::u8path(name)), stamp);
        return stamp.exists ? read_bytes(file) : Bytes{};
    };
    image->sd = read(sd_path); image->db = read(db_path); image->stats = read(stats_path);
    image->pstate = read(pstate_path); image->voice = read(voice_db_path);
    if (image->sd.empty() != image->db.empty() || (image->sd.empty() && !device.simulated))
        throw std::runtime_error("The shuffle needs both supported Apple databases");
    if (!image->sd.empty()) {
        image->contents = read_sd(image->sd);
        read_itunes_db(image->db, image->contents, true);
    }
    for (unsigned i = 0; i < 20; ++i) {
        const auto dir = fs::u8path("iPod_Control/Music/F" + std::string(i < 10 ? "0" : "") + std::to_string(i));
        if (fs::is_directory(safe_child(device.root, dir))) image->music_dirs.push_back(dir);
    }
    load_file_attributes(*image);
    load_records(library, *image);
    return image;
}

CataloguePtr sync_catalogue(const Library& library, const std::vector<Track>& tracks) {
    auto catalog = std::make_shared<SyncCatalogue>();
    const bool converted = fs::is_directory(safe_child(library.cache, L"Converted"));
    for (const auto& t : tracks) {
        auto& song = catalog->songs[path_key(t.relative)];
        song.track = t;
        if (converted && t.media.bitrate > 128) {
            for (unsigned rate : {128u, 192u}) {
                const auto file = converted_cache_file(library, t.revision, rate);
                const auto stamp = file_stamp(file);
                if (stamp.exists && stamp.bytes) song.cached_aac[rate] = stamp.bytes;
            }
        }
    }
    const auto index = safe_child(library.cache, L"speech-sizes.json");
    if (fs::is_regular_file(index)) {
        const auto j = Json::parse(read_text(index));
        for (const auto& [key, value] : j.items()) {
            const auto file = safe_child(library.voices, fs::u8path(value.get<std::string>()));
            const auto stamp = file_stamp(file);
            if (stamp.exists && stamp.bytes > 44) catalog->cached_voice.emplace(key, stamp.bytes);
        }
    }
    return catalog;
}

void save_bindings(const Library& library, const SyncPlan& plan) {
    const auto& state = *plan.state;
    auto songs = Json::array(), lists = Json::array();
    std::set<std::string> touched;
    for (const auto& c : plan.changes) touched.insert(path_key(c.relative));
    const auto stamp = [&](const fs::path& rel) {
        const auto key = path_key(rel);
        const auto found = state.initial->files.find(key);
        if (!touched.count(key) && found != state.initial->files.end()) return found->second;
        return device_stamp(safe_child(plan.device.root, rel));
    };
    for (const auto& [id, b] : state.bindings) {
        const auto f = state.paths.find(id);
        if (f == state.paths.end()) continue;
        songs.push_back({{"id", id}, {"local", b.local}, {"revision", b.revision}, {"voice", b.voice},
                         {"encoder", b.encoder}, {"kbps", b.kbps}, {"audio", encode_stamp(stamp(f->second))},
                         {"speech", encode_stamp(stamp(fs::u8path(voice_path(id, false))))}});
    }
    for (const auto& [key, id] : state.lists) {
        const auto it = state.list_voices.find(id);
        lists.push_back({{"local", key}, {"id", id}, {"voice", it == state.list_voices.end() ? "" : it->second.first},
                         {"speech", encode_stamp(stamp(fs::u8path(voice_path(id, true))))}});
    }
    write_atomic(sync_root(library, plan.device) / L"bindings.json",
                 Json{{"version", 1}, {"device", plan.device.identity}, {"tracks", songs}, {"lists", lists}}.dump());
}
}  // namespace ipod
