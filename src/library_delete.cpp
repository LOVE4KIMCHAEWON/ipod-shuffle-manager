#include "library_delete.h"
#include "windows_media.h"

#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <algorithm>
#include <memory>

namespace ipod {
namespace {

bool unchanged(const std::vector<Playlist>& before, const std::vector<Playlist>& current) {
    return before.size() == current.size() &&
        std::equal(before.begin(), before.end(), current.begin(), [](const Playlist& a, const Playlist& b) {
            return a.relative == b.relative && a.modified == b.modified && a.tracks == b.tracks;
        });
}

template<class T> struct Release {
    void operator()(T* ptr) const { ptr->Release(); }
};

// Use the Shell's recycle operation only. Windows asks separately if it would
// have to destroy an item on a volume without a working Recycle Bin.
std::set<std::string> recycle(const std::vector<fs::path>& files, std::vector<std::string>& issues) {
    std::set<std::string> gone;
    if (files.empty()) return gone;
    IFileOperation* raw = nullptr;
    auto result = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&raw));
    std::unique_ptr<IFileOperation, Release<IFileOperation>> operation(raw);
    if (SUCCEEDED(result))
        result = operation->SetOperationFlags(FOF_SILENT | FOF_NOERRORUI | FOF_NOCONFIRMATION |
                                               FOF_WANTNUKEWARNING | FOFX_RECYCLEONDELETE | FOFX_ADDUNDORECORD);
    if (FAILED(result)) {
        for (const auto& file : files) issues.push_back(file.u8string() + ": Windows Recycle Bin could not be opened");
        return gone;
    }
    std::vector<fs::path> queued;
    for (const auto& file : files) {
        IShellItem* item = nullptr;
        result = SHCreateItemFromParsingName(file.c_str(), nullptr, IID_PPV_ARGS(&item));
        std::unique_ptr<IShellItem, Release<IShellItem>> source(item);
        if (SUCCEEDED(result)) result = operation->DeleteItem(source.get(), nullptr);
        if (SUCCEEDED(result)) queued.push_back(file);
        else issues.push_back(file.u8string() + ": Windows could not queue this item for recycling");
    }
    if (!queued.empty()) operation->PerformOperations();
    for (const auto& file : queued) {
        const auto attr = GetFileAttributesW(file.c_str());
        const auto status = attr == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
        if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) gone.insert(path_key(file));
        else issues.push_back(file.u8string() + ": Windows did not move this item to the Recycle Bin");
    }
    return gone;
}

void remove_tracks(Playlist& list, const std::set<std::string>& removed) {
    list.tracks.erase(std::remove_if(list.tracks.begin(), list.tracks.end(), [&](const fs::path& track) {
        return removed.count(path_key(track)) != 0;
    }), list.tracks.end());
}

bool save(const Library& library, const Playlist& p, std::vector<std::string>& issues) {
    try { library.save_playlist(p); return true; }
    catch (const std::exception& e) {
        issues.push_back(p.relative.u8string() + ": " + error_text(e));
        return false;
    }
}

void finish_folder(const Library& library, const fs::path& relative, std::vector<std::string>& issues) {
    if (relative.empty()) return;
    try {
        const auto folder = safe_child(library.lists, relative);
        for (const auto& entry : fs::recursive_directory_iterator(folder)) {
            const auto attributes = GetFileAttributesW(entry.path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
                issues.push_back(relative.u8string() + ": The folder was kept because it still contains " +
                                 entry.path().lexically_relative(folder).u8string());
                return;
            }
        }
        recycle({folder}, issues);
    } catch (const std::exception& e) {
        issues.push_back(relative.u8string() + ": " + error_text(e));
    }
}

}  // namespace

bool deletes_music(const DeleteTrack& track, DeleteMusic choice) {
    return track.present && (choice == DeleteMusic::all ||
                             (choice == DeleteMusic::unshared && track.other_playlists.empty()));
}

DeletePlan plan_delete(const Library& library, DeleteRequest request) {
    DeletePlan plan;
    plan.request = std::move(request);
    const auto& args = plan.request;
    const bool lists = !args.playlists.empty() || !args.folder.empty();
    if (int(lists) + int(!args.entry_list.empty()) + int(!args.music.empty()) != 1 ||
        args.entry_list.empty() != args.entries.empty())
        throw std::runtime_error("Choose one valid deletion scope");
    plan.snapshot = library.playlists();
    if (!args.folder.empty() && !fs::is_directory(safe_child(library.lists, args.folder)))
        throw std::runtime_error("The selected playlist folder no longer exists");

    std::map<std::string, const Playlist*> playlists;
    for (const auto& p : plan.snapshot) {
        const auto key = path_key(p.relative);
        playlists.emplace(key, &p);
        if (!args.folder.empty() && in_playlist_folder(p.relative, args.folder))
            plan.lists_to_delete.insert(key);
    }
    for (const auto& path : args.playlists) {
        const auto key = path_key(path);
        if (!playlists.count(key)) throw std::runtime_error("A selected playlist no longer exists");
        plan.lists_to_delete.insert(key);
    }
    const auto candidate = [&](const fs::path& track) {
        auto [found, inserted] = plan.tracks.try_emplace(path_key(track));
        if (!inserted) return;
        const auto file = library.music_file(track);
        auto& target = found->second;
        target.relative = track;
        target.title = track.stem().u8string();
        if (media_extension(file) && fs::is_regular_file(file)) {
            const auto details = library.track(track);
            target.title = details.tags.title;
            target.bytes = details.bytes;
            target.modified = fs::last_write_time(file);
            target.present = true;
            plan.bytes += target.bytes;
            ++plan.present;
        }
    };
    for (const auto& key : plan.lists_to_delete)
        for (const auto& path : playlists.at(key)->tracks) candidate(path);
    for (const auto& path : args.music) candidate(path);
    if (!args.entry_list.empty()) {
        const auto selected = playlists.find(path_key(args.entry_list));
        if (selected == playlists.end()) throw std::runtime_error("The selected playlist no longer exists");
        const auto& entries = selected->second->tracks;
        for (const auto& entry : args.entries) {
            if (entry.index >= entries.size() || path_key(entries[entry.index]) != path_key(entry.track))
                throw std::runtime_error("The playlist entries changed. Select the songs again.");
            candidate(entry.track);
        }
    }

    if (!plan.present) return plan;
    std::size_t affected = 0;
    for (const auto& [key, playlist] : playlists) {
        if (plan.lists_to_delete.count(key) || (!args.entry_list.empty() && key == path_key(args.entry_list))) continue;
        bool shared = false;
        for (const auto& path : playlist->tracks) {
            const auto match = plan.tracks.find(path_key(path));
            if (match == plan.tracks.end() || !match->second.present) continue;
            auto& refs = match->second.other_playlists;
            if (!refs.empty() && refs.back() == playlist->relative) continue;
            refs.push_back(playlist->relative);
            shared = true;
        }
        if (shared) ++affected;
    }
    plan.other_playlists = affected;
    for (const auto& [key, track] : plan.tracks) if (!track.other_playlists.empty()) ++plan.shared;
    return plan;
}

DeleteReport execute_delete(const Library& library, const DeletePlan& plan, DeleteMusic choice) {
    if (!unchanged(plan.snapshot, library.playlists()))
        throw std::runtime_error("The playlists changed while confirming. Review deletion again.");
    DeleteReport report;
    std::map<std::string, fs::path> media;
    for (const auto& [key, track] : plan.tracks) {
        if (!deletes_music(track, choice)) continue;
        const auto file = library.music_file(track.relative);
        if (fs::file_size(file) != track.bytes || fs::last_write_time(file) != track.modified)
            throw std::runtime_error("A music file changed while confirming: " + track.relative.u8string());
        media.emplace(key, file);
    }

    auto remaining = plan.snapshot;
    std::vector<fs::path> playlist_files;
    for (const auto& p : remaining)
        if (plan.lists_to_delete.count(path_key(p.relative))) playlist_files.push_back(safe_child(library.lists, p.relative));
    const auto recycled_lists = recycle(playlist_files, report.issues);
    remaining.erase(std::remove_if(remaining.begin(), remaining.end(), [&](const Playlist& p) {
        const auto key = path_key(p.relative);
        if (!plan.lists_to_delete.count(key)) return false;
        if (recycled_lists.count(path_key(library.lists / p.relative))) {
            report.playlists.insert(key);
            return true;
        }
        // A playlist that could not be removed keeps all its music.
        for (const auto& track : p.tracks)
            if (media.erase(path_key(track))) report.issues.push_back(track.u8string() + ": Music kept because a selected playlist could not be recycled");
        return false;
    }), remaining.end());

    if (!plan.request.entry_list.empty() && !plan.request.entries.empty()) {
        const auto key = path_key(plan.request.entry_list);
        auto p = std::find_if(remaining.begin(), remaining.end(), [&](const Playlist& playlist) {
            return path_key(playlist.relative) == key;
        });
        std::set<std::size_t> removed;
        for (const auto& entry : plan.request.entries) removed.insert(entry.index);
        auto next = *p;
        for (auto index = removed.rbegin(); index != removed.rend(); ++index) next.tracks.erase(next.tracks.begin() + *index);
        if (save(library, next, report.issues)) {
            *p = std::move(next);
            report.entries = std::move(removed);
        } else media.clear();
    }

    std::set<std::string> requested;
    std::vector<fs::path> files;
    for (const auto& [key, file] : media) { requested.insert(key); files.push_back(file); }
    if (!requested.empty()) {
        // Write reference changes first, so failures cannot leave references to audio
        // already recycled. If audio recycling is partial, restore the surviving references.
        std::vector<std::size_t> rewritten;
        bool ready = true;
        for (std::size_t i = 0; i < remaining.size(); ++i) {
            auto next = remaining[i];
            remove_tracks(next, requested);
            if (next.tracks.size() == remaining[i].tracks.size()) continue;
            if (!save(library, next, report.issues)) { ready = false; break; }
            rewritten.push_back(i);
        }
        std::vector<fs::path> sidecars;
        if (ready) {
            const auto recycled = recycle(files, report.issues);
            for (const auto& [key, file] : media) if (recycled.count(path_key(file))) {
                report.music.insert(key);
                auto relative = plan.tracks.at(key).relative;
                relative += L".ipod.json";
                try {
                    auto sidecar = safe_child(library.music, relative);
                    if (fs::is_regular_file(sidecar)) sidecars.push_back(std::move(sidecar));
                } catch (const std::exception& e) { report.issues.push_back(relative.u8string() + ": " + error_text(e)); }
            }
        } else {
            for (const auto& file : files) report.issues.push_back(file.u8string() + ": Music kept because references could not be updated");
        }
        if (report.music.size() != requested.size()) {
            for (const auto i : rewritten) {
                auto survivor = std::move(remaining[i]);
                remove_tracks(survivor, report.music);
                save(library, survivor, report.issues);
            }
        }
        recycle(sidecars, report.issues);
    }
    finish_folder(library, plan.request.folder, report.issues);
    return report;
}

}  // namespace ipod
