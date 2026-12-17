#pragma once

#include "library.h"
#include "shuffle.h"
#include "windows_device.h"

#include <atomic>
#include <memory>

namespace ipod {
struct SyncCatalogue;
struct DeviceInventory;
struct SyncState;
using CataloguePtr = std::shared_ptr<const SyncCatalogue>;
using InventoryPtr = std::shared_ptr<const DeviceInventory>;
CataloguePtr sync_catalogue(const Library& library, const std::vector<Track>& tracks);
InventoryPtr read_inventory(const Library& library, const Device& device);
InventoryPtr sync_inventory(const struct SyncPlan&);
CataloguePtr sync_result_catalogue(const Library&, const struct SyncPlan&);

enum class SyncStage { voice, recovery, remove, transfer, databases };
struct SyncProgress {
    const std::atomic_bool* cancelled = nullptr;
    std::function<void(std::size_t, std::size_t, double)> converting;
    std::function<void(SyncStage, std::size_t, std::size_t, std::uint64_t, std::uint64_t)> stage;
};
struct ConvertedCopy {
    fs::path relative;
    std::uint64_t bytes = 0;
    std::string source_hash;
    unsigned kbps = 0;
    std::string origin;
    fs::path cache;
};

bool converts(const Conversion& conversion, const MediaInfo& media);
unsigned encoding_kbps(const Conversion& conversion);
std::uint64_t estimated_aac_bytes(const MediaInfo& source, unsigned kbps);

struct Change {
    fs::path relative, source;
    std::string before, after;  // Existence markers used by the allocation schedule.
    std::uint64_t before_bytes = 0, after_bytes = 0;
    FileStamp original, input;
};
struct SyncCapacity {
    std::uint64_t total = 0, used = 0, free = 0;
    std::uint64_t added = 0, removed = 0, replaced_in = 0, replaced_out = 0;
    std::uint64_t allocated = 0, reclaimed = 0;
    std::uint64_t final_used = 0, peak_needed = 0, directory_reserve = 0;
    bool low_space = false;
    std::uint64_t write_first_peak = 0;
    std::uint64_t shortage() const {
        return std::max(final_used > total ? final_used - total : 0, peak_needed > free ? peak_needed - free : 0);
    }
    bool fits() const { return !shortage(); }
};
struct SyncPlan {
    Device device;
    fs::path staging;
    std::vector<std::string> selected, issues;
    std::vector<Change> changes;
    unsigned adds = 0, removes = 0, updates = 0;
    SyncCapacity capacity;
    bool adoption = false, append_only = false;
    Conversion conversion;
    std::vector<ConvertedCopy> conversions;
    unsigned converted = 0;
    std::shared_ptr<SyncState> state;
};

// The estimate is pure. All inputs, including cache sizes and the mounted volume's allocation unit,
// were collected when the local library and the device were loaded.
SyncCapacity estimate_sync(const SyncCatalogue&, const DeviceInventory&, const std::vector<Playlist>&,
                           std::string_view language, bool voice, const Conversion& conversion);
SyncCapacity sync_capacity(const Device& device, const std::vector<Change>& changes);
SyncPlan plan_sync(const Library&, const Device&, const std::vector<Playlist>&, std::string_view language,
                   bool voice = true, const Conversion& = {}, const SyncProgress* = nullptr, CataloguePtr = {},
                   InventoryPtr = {});
SyncPlan plan_append(const Library&, const Device&, const std::vector<fs::path>&, std::string_view language,
                     bool voice = true, const Conversion& = {}, const SyncProgress* = nullptr, CataloguePtr = {},
                     InventoryPtr = {});
fs::path converted_cache_file(const Library&, const std::string& source_key, unsigned kbps);
fs::path voice_cache_file(const Library&, std::string_view text, std::string_view language);
struct DeviceWrite { fs::path relative; std::uint64_t bytes; bool removed; };
fs::path apply_sync(const Library&, const SyncPlan&, bool confirmed, std::vector<DeviceWrite>* writes = nullptr,
                    const SyncProgress* progress = nullptr);
void discard_staging(const SyncPlan&) noexcept;
struct Backup { fs::path directory; std::string state; };
std::vector<Backup> recoverable_backups(const Library&, const Device&);
void restore_backup(const Library&, const Device&, const fs::path& transaction, bool confirmed);
SourceLibrary device_library(const Device&);
}  // namespace ipod
