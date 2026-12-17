#include "library.h"

#include <algorithm>
#include <iterator>

namespace ipod {

bool in_playlist_folder(const fs::path& item, const fs::path& folder) {
    if (folder.empty()) return !item.empty();
    const auto prefix = path_key(folder) + '/';
    return path_key(item).rfind(prefix, 0) == 0;
}

fs::path moved_playlist_path(const fs::path& path, const std::vector<PlaylistMove>& moves) {
    const auto key = path_key(path);
    for (const auto& move : moves) {
        if (key == path_key(move.from)) return move.to;
        if (!in_playlist_folder(path, move.from)) continue;
        auto result = move.to;
        for (auto part = std::next(path.begin(), std::distance(move.from.begin(), move.from.end()));
             part != path.end(); ++part) result /= *part;
        return result;
    }
    return path;
}

namespace {

fs::path folder_path(const Library& library, const fs::path& folder) {
    const auto path = folder.empty() ? library.lists : safe_child(library.lists, folder);
    if (!fs::is_directory(path)) throw std::runtime_error("The playlist folder no longer exists");
    return path;
}

bool playlist_file(const fs::path& path) {
    return lower(path.extension().u8string()) == ".m3u8" && fs::is_regular_file(path);
}

// Moving across directory levels changes the relative paths inside M3U8 files.
// The original documents and successful renames can be restored if a rewrite fails.
std::vector<PlaylistMove> relocate(const Library& library, std::vector<PlaylistMove> moves,
                                   const fs::path& unwrap = {}) {
    std::vector<Playlist> rewrite;
    if (std::any_of(moves.begin(), moves.end(), [](const PlaylistMove& move) {
        return std::distance(move.from.begin(), move.from.end()) != std::distance(move.to.begin(), move.to.end());
    })) {
        for (auto p : library.playlists()) {
            const auto next = moved_playlist_path(p.relative, moves);
            if (std::distance(next.begin(), next.end()) != std::distance(p.relative.begin(), p.relative.end())) {
                p.relative = next;
                rewrite.push_back(std::move(p));
            }
        }
    }

    std::vector<std::pair<fs::path, Bytes>> original;
    std::size_t renamed = 0;
    try {
        for (const auto& move : moves) {
            const auto target = safe_child(library.lists, move.to);
            if (fs::exists(target)) throw std::runtime_error("A playlist item already exists at " + move.to.u8string());
            fs::rename(safe_child(library.lists, move.from), target);
            ++renamed;
        }
        for (const auto& p : rewrite) {
            const auto target = safe_child(library.lists, p.relative);
            original.emplace_back(target, read_bytes(target));
            library.save_playlist(p);
        }
        if (!unwrap.empty() && !fs::remove(folder_path(library, unwrap)))
            throw std::runtime_error("Could not remove the empty folder");
    } catch (const std::exception& e) {
        std::string failure = error_text(e);
        for (const auto& [file, bytes] : original) {
            try { write_atomic(file, bytes); }
            catch (const std::exception& ex) { failure += "\n" + file.u8string() + ": " + error_text(ex); }
        }
        while (renamed) {
            const auto& move = moves[--renamed];
            try {
                const auto from = safe_child(library.lists, move.from);
                if (fs::exists(from)) throw std::runtime_error("The original item name has been taken");
                fs::rename(safe_child(library.lists, move.to), from);
            } catch (const std::exception& ex) { failure += "\n" + move.to.u8string() + ": " + error_text(ex); }
        }
        throw std::runtime_error(failure);
    }
    return moves;
}

std::vector<PlaylistMove> moves_to(const Library& library, const std::vector<fs::path>& items,
                                   const fs::path& folder) {
    folder_path(library, folder);
    std::vector<PlaylistMove> moves;
    std::set<std::string> used, seen;
    for (const auto& item : items) {
        if (!seen.insert(path_key(item)).second) continue;
        if (path_key(item.parent_path()) == path_key(folder)) continue;
        const auto source = safe_child(library.lists, item);
        const bool directory = fs::is_directory(source);
        if (!directory && !playlist_file(source)) throw std::runtime_error("The playlist item no longer exists");
        if (directory && (path_key(item) == path_key(folder) || in_playlist_folder(folder, item)))
            throw std::runtime_error("A folder cannot be moved into itself");
        const auto name = directory ? item.filename() : item.stem();
        const auto extension = directory ? fs::path{} : item.extension();
        auto target = folder / item.filename();
        for (unsigned i = 2; used.count(path_key(target)) || fs::exists(safe_child(library.lists, target)); ++i)
            target = folder / fs::path(name.wstring() + L" (" + std::to_wstring(i) + L")" + extension.wstring());
        used.insert(path_key(target));
        moves.push_back({item, std::move(target)});
    }
    return moves;
}

}  // namespace

fs::path Library::new_playlist_folder(std::string_view name, const fs::path& parent) const {
    folder_path(*this, parent);
    const auto label = fs::u8path(component(std::string(name), "Playlist folder"));
    auto result = parent / label;
    for (unsigned i = 2; !fs::create_directory(safe_child(lists, result)); ++i)
        result = parent / fs::path(label.wstring() + L" (" + std::to_wstring(i) + L")");
    return result;
}

std::vector<PlaylistMove> Library::rename_playlist_folder(const fs::path& folder, std::string_view name) const {
    if (folder.empty()) throw std::runtime_error("The Playlists root cannot be renamed");
    folder_path(*this, folder);
    auto to = folder.parent_path() / fs::u8path(component(std::string(name), "Playlist folder"));
    if (path_key(to) == path_key(folder)) return {};
    return relocate(*this, {{folder, std::move(to)}});
}

std::vector<PlaylistMove> Library::move_playlist_items(const std::vector<fs::path>& items,
                                                        const fs::path& folder) const {
    return relocate(*this, moves_to(*this, items, folder));
}

std::vector<PlaylistMove> Library::unwrap_playlist_folder(const fs::path& folder) const {
    if (folder.empty()) throw std::runtime_error("The Playlists root cannot be removed");
    std::vector<fs::path> children;
    for (const auto& entry : fs::directory_iterator(folder_path(*this, folder))) {
        const auto child = folder / entry.path().filename();
        const auto path = safe_child(lists, child);
        if (!fs::is_directory(path) && !playlist_file(path))
            throw std::runtime_error("The folder contains a file outside playlist management: " + child.u8string());
        children.push_back(child);
    }
    return relocate(*this, moves_to(*this, children, folder.parent_path()), folder);
}

}  // namespace ipod
