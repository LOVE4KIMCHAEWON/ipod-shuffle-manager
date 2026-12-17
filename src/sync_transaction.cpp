#include "sync_internal.h"

#include <windows.h>
#include <algorithm>
#include <cstring>

namespace ipod {
namespace {
struct Lock {
    HANDLE h;
    explicit Lock(const fs::path& root) {
        fs::create_directories(root);
        h = CreateFileW((root / L"transaction.lock").c_str(), GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS,
                        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (h == INVALID_HANDLE_VALUE) throw SystemError("Lock the device sync record", GetLastError());
    }
    ~Lock() { CloseHandle(h); }
};

// Only the application-owned 'pending' directory inside this device's private host record.
void clean(const fs::path& root, const fs::path& pending) {
    if (pending != safe_child(root, L"pending") || !below(root, pending))
        throw std::runtime_error("Invalid transaction directory");
    fs::remove_all(pending);
}
void remove_existing(const fs::path& file) {
    if (!fs::remove(file)) throw std::runtime_error("The expected file disappeared: " + file.u8string());
}

bool matches_copy(const FileStamp& stamp, std::uint64_t bytes, std::uint64_t written, bool fat) {
    // FAT rounds the source time to a two-second tick.
    return stamp.exists && stamp.bytes == bytes &&
        std::max(stamp.written, written) - std::min(stamp.written, written) <= (fat ? 20000000ull : 0);
}
void check_databases(const DeviceInventory& image) {
    for (const auto& pair : {std::make_pair(sd_path, &image.sd), {db_path, &image.db}, {stats_path, &image.stats},
                             {pstate_path, &image.pstate}, {voice_db_path, &image.voice}}) {
        const auto file = safe_child(image.device.root, fs::u8path(pair.first));
        const auto stamp = device_stamp(file);
        if (stamp.exists != !pair.second->empty() || (stamp.exists && read_bytes(file) != *pair.second))
            throw std::runtime_error("The shuffle databases changed. Refresh the device and sync again.");
    }
}

// cursor.bin is replaced atomically on the host before each device operation. Its size and
// write cost are independent of the number of tracks in the manifest.
void progress_cursor(const fs::path& work, std::size_t n) {
    write_atomic(work / L"cursor.bin", std::to_string(n));
}

// Returns true when the interrupted sync had already published its databases and was finished,
// false when the earlier device files were put back.
bool recover(const Library& library, const Device& device, const fs::path& work, const Json& journal) {
    const auto root = sync_root(library, device);
    if (journal.at("device") != device.identity) throw std::runtime_error("Recovery belongs to a different shuffle");
    const auto token = journal.at("token").get<std::string>();
    if (token.size() != 16 || token.find_first_not_of("0123456789abcdef") != std::string::npos)
        throw std::runtime_error("Invalid recovery token");
    const auto& entries = journal.at("changes");
    // Past the commit marker the shuffle holds the new databases and their files, and the sync
    // record describes them. Only deletions of files the databases no longer name remain; they
    // are finished, not undone, so their contents were never copied to this PC.
    if (fs::exists(work / L"committed")) {
        for (const auto& entry : entries) {
            if (!entry.value("post", false)) continue;
            const auto rel = fs::u8path(entry.at("path").get<std::string>());
            require_managed(rel);
            const auto target = safe_child(device.root, rel);
            const auto now = device_stamp(target);
            // A file written there since is not the one this sync removes; it stays.
            if (now.exists && now.bytes == entry.at("size").get<std::uint64_t>() &&
                now.written == entry.at("time").get<std::uint64_t>()) remove_existing(target);
        }
        write_atomic(work / L"finished", "committed");
        clean(root, work);
        return true;
    }
    const auto started = std::stoull(read_text(safe_child(work, L"cursor.bin")));
    if (started > entries.size()) throw std::runtime_error("Invalid recovery cursor");
    std::vector<Change> undo;
    for (std::size_t i = 0; i < started; ++i) {
        const auto& entry = entries.at(i);
        const auto rel = fs::u8path(entry.at("path").get<std::string>());
        require_managed(rel);
        const auto target = safe_child(device.root, rel);
        const auto tmp = safe_child(device.root, fs::path(rel.wstring() + L".tmp-" + wide(token)));
        if (device_stamp(tmp).exists) remove_existing(tmp);
        const auto now = device_stamp(target);
        const auto existed = entry.at("old").get<bool>();
        const auto old_size = entry.at("size").get<std::uint64_t>();
        const auto old_time = entry.at("time").get<std::uint64_t>();
        if (!existed && !now.exists) continue;
        const bool published = entry.at("new").get<bool>() &&
            matches_copy(now, entry.at("newSize"), entry.at("newTime"), device.fat32);
        const auto source = existed ? safe_child(work, fs::path(L"original") / rel) : fs::path{};
        if (existed && now.exists && now.bytes == old_size && now.written == old_time &&
            (!published || (database_file(rel) && read_bytes(target) == read_bytes(source)))) continue;
        if (now.exists && !published)
            throw std::runtime_error("Recovery stopped at an externally changed file: " + rel.u8string());
        if (existed && (!file_stamp(source).exists || fs::file_size(source) != old_size))
            throw std::runtime_error("Missing transaction original: " + rel.u8string());
        undo.push_back({rel, source, now.exists ? "old" : "", existed ? "new" : "", now.bytes, old_size, now});
    }
    // Drop newly published files first to recover their clusters, then restore originals. DBs last.
    for (const auto* c : execution_order(undo, true)) {
        const auto target = safe_child(device.root, c->relative);
        if (c->after.empty()) { remove_existing(target); continue; }
        if (delete_before_write(*c, true)) remove_existing(target);
        transfer_file(c->source, target, c->after_bytes, true, true, {}, token);
    }
    const auto bindings = safe_child(root, L"bindings.json");
    if (journal.at("hadBindings").get<bool>()) write_atomic(bindings, read_bytes(safe_child(work, L"bindings.before")));
    else if (fs::exists(bindings)) remove_existing(bindings);
    write_atomic(work / L"finished", "restored");
    clean(root, work);
    return false;
}
}  // namespace

std::vector<Backup> recoverable_backups(const Library& library, const Device& device) {
    const auto root = sync_root(library, device);
    const auto work = safe_child(root, L"pending");
    if (fs::is_regular_file(work / L"transaction.json") && !fs::exists(work / L"finished")) return {{work, "pending"}};
    return {};
}

void restore_backup(const Library& library, const Device& requested, const fs::path& directory, bool confirmed) {
    const auto device = refresh_device(requested);
    require_idle(device);
    if (!device.simulated && !confirmed) throw std::runtime_error("Confirm recovery of the interrupted device transaction");
    const auto root = sync_root(library, device);
    Lock lock(root);
    if (directory != safe_child(root, L"pending") || fs::exists(directory / L"finished"))
        throw std::runtime_error("No interrupted transaction at this location");
    recover(library, device, directory, Json::parse(read_text(safe_child(directory, L"transaction.json"))));
}

fs::path apply_sync(const Library& library, const SyncPlan& plan, bool confirmed, std::vector<DeviceWrite>* writes,
                    const SyncProgress* progress) {
    if (!plan.state) throw std::runtime_error("Missing sync inventory");
    if (plan.changes.empty()) {
        if (plan.adoption && !plan.state->bindings.empty()) save_bindings(library, plan);
        return {};
    }
    if (!plan.device.simulated && !confirmed) throw std::runtime_error("Confirm the sync before writing a physical shuffle");
    if (!plan.capacity.fits()) throw std::runtime_error("Device space short by " + std::to_string(plan.capacity.shortage()) + " bytes");
    auto device = refresh_device(plan.device);
    require_idle(device);
    const auto root = sync_root(library, device), work = safe_child(root, L"pending");
    Lock lock(root);
    if (!recoverable_backups(library, device).empty()) throw std::runtime_error("Recover the interrupted transaction first");
    if (fs::exists(work)) clean(root, work);
    check_databases(*plan.state->initial);
    const auto capacity = sync_capacity(device, plan.changes);
    if (!capacity.fits()) throw std::runtime_error("Device space short by " + std::to_string(capacity.shortage()) + " bytes");
    if (progress && progress->cancelled && progress->cancelled->load()) throw Cancelled();
    const auto order = execution_order(plan.changes, capacity.low_space);
    // Write-first deletes only after every new file and database is on the shuffle. Those
    // deletions follow the commit and are finished after an interruption, so they need no copy
    // on this PC. Low-space deletions precede the commit and keep one.
    const auto post = [&](const Change* c) { return !capacity.low_space && c->after.empty(); };
    const auto token = file_token();
    auto changes = Json::array();
    std::uint64_t total = 0, transferred = 0;
    std::size_t transfers = 0, removals = 0, originals = 0;
    for (const auto* c : order) {
        require_managed(c->relative);
        const auto dest = safe_child(device.root, c->relative);
        if (device_stamp(dest) != c->original) throw std::runtime_error("Shuffle path changed: " + c->relative.u8string());
        if (!c->after.empty() && file_stamp(c->source) != c->input)
            throw std::runtime_error("Sync source changed: " + c->source.u8string());
        if (device_stamp(fs::path(dest.wstring() + L".tmp-" + wide(token))).exists)
            throw std::runtime_error("A transaction temporary name is already in use");
        changes.push_back({{"path", c->relative.generic_u8string()}, {"old", c->original.exists},
                           {"size", c->before_bytes}, {"time", c->original.written},
                           {"new", !c->after.empty()}, {"newSize", c->after_bytes}, {"newTime", c->input.written},
                           {"post", post(c)}});
        if (c->original.exists && !post(c)) ++originals;
        if (c->after.empty()) ++removals;
        else if (!database_file(c->relative)) { ++transfers; total += c->after_bytes; }
    }
    const auto bindings = safe_child(root, L"bindings.json");
    Json journal{{"device", device.identity}, {"token", token}, {"changes", std::move(changes)},
                 {"hadBindings", fs::is_regular_file(bindings)}};
    fs::create_directories(work);
    bool armed = false, committed = false;
    try {
        if (journal.at("hadBindings").get<bool>()) write_atomic(work / L"bindings.before", read_bytes(bindings));
        std::size_t backed = 0;
        for (const auto* c : order) if (c->original.exists && !post(c)) {
            report_stage(progress, SyncStage::recovery, backed, originals);
            const auto from = safe_child(device.root, c->relative);
            const auto to = safe_child(work, fs::path(L"original") / c->relative);
            transfer_file(from, to, c->before_bytes, false, true);
            if (device_stamp(from) != c->original) throw std::runtime_error("Shuffle changed during transaction preparation");
            ++backed;
        }
        if (progress && progress->cancelled && progress->cancelled->load()) throw Cancelled();
        device = refresh_device(device);
        require_idle(device);
        check_databases(*plan.state->initial);
        progress_cursor(work, 0);
        write_atomic(work / L"transaction.json", journal.dump());
        armed = true;
        std::size_t index = 0, copied = 0, removed = 0;
        bool announced_db = false, recorded = false;
        for (const auto* c : order) {
            if (post(c) && !recorded) {
                // The commit: the record first, so a marker never precedes it.
                save_bindings(library, plan);
                write_atomic(work / L"committed", "committed");
                recorded = true;
            }
            const auto dest = safe_child(device.root, c->relative);
            if (device_stamp(dest) != c->original) throw std::runtime_error("Device file changed: " + c->relative.u8string());
            if (!c->after.empty() && file_stamp(c->source) != c->input)
                throw std::runtime_error("Source changed: " + c->source.u8string());
            progress_cursor(work, ++index);
            if (c->after.empty()) {
                report_stage(progress, SyncStage::remove, ++removed, removals);
                remove_existing(dest);
            } else {
                const bool db = database_file(c->relative);
                if (db && !announced_db) { report_stage(progress, SyncStage::databases, 0, 1); announced_db = true; }
                if (delete_before_write(*c, capacity.low_space)) remove_existing(dest);
                if (!db) report_stage(progress, SyncStage::transfer, copied, transfers, transferred, total);
                transfer_file(c->source, dest, c->after_bytes, c->original.exists, true, [&](std::uint64_t n) {
                    if (!db) { transferred += n; report_stage(progress, SyncStage::transfer, copied, transfers, transferred, total); }
                }, token);
                if (!db) ++copied;
            }
            if (writes) writes->push_back({c->relative, c->after_bytes, c->after.empty()});
        }
        if (!recorded) save_bindings(library, plan);
        write_atomic(work / L"finished", "committed");
        committed = true;
        clean(root, work);
    } catch (const std::exception& e) {
        const auto message = error_text(e);
        if (committed) throw std::runtime_error("Sync committed. Temporary host cleanup failed: " + message);
        if (!armed) { clean(root, work); throw; }
        bool finished = false;
        try {
            const auto mounted = refresh_device(device);
            require_idle(mounted);
            finished = recover(library, mounted, work, journal);
        } catch (const std::exception& failure) {
            throw std::runtime_error(message + "\nRecovery pending on this PC: " + error_text(failure));
        }
        // A deletion after the commit failed and succeeded on the second attempt: the sync is complete.
        if (finished) return {};
        throw std::runtime_error(message + "\nThe affected device files were restored.");
    }
    return {};
}
}  // namespace ipod
