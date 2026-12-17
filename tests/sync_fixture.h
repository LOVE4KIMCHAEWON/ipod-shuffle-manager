#pragma once
#include "sync.h"

// Tests that model a new application session explicitly open the host library and its metadata.
// Timed tests keep this catalogue and the connection inventory outside the measured operation.
inline ipod::SyncPlan fixture_plan(const ipod::Library& library, const ipod::Device& device,
        const std::vector<ipod::Playlist>& selected, std::string_view language, bool voice=true,
        const ipod::Conversion& conversion={}, const ipod::SyncProgress* progress=nullptr) {
    return ipod::plan_sync(library, device, selected, language, voice, conversion, progress,
                           ipod::sync_catalogue(library, library.tracks()), {});
}
inline ipod::SyncPlan fixture_append(const ipod::Library& library, const ipod::Device& device,
        const std::vector<ipod::fs::path>& selected, std::string_view language, bool voice=true,
        const ipod::Conversion& conversion={}) {
    return ipod::plan_append(library, device, selected, language, voice, conversion, nullptr,
                             ipod::sync_catalogue(library, library.tracks()), {});
}
inline std::optional<ipod::SyncCapacity> fixture_estimate(const ipod::Library& library, const ipod::Device& device,
        const std::vector<ipod::Playlist>& selected, std::string_view language, bool voice,
        const ipod::Conversion& conversion, const std::atomic_bool&) {
    return ipod::estimate_sync(*ipod::sync_catalogue(library,library.tracks()), *ipod::read_inventory(library,device),
                               selected, language, voice, conversion);
}
