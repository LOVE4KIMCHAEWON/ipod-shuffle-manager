#pragma once

#include "core.h"
#include <optional>

namespace ipod {

struct Device {
    fs::path root;
    std::string identity;
    std::wstring name;
    std::uint64_t capacity = 0, free = 0, cluster = 0;
    unsigned node = 0;
    bool simulated = false;
    bool fat32 = false;
};

std::vector<Device> connected_shuffles();
Device simulated_shuffle(const fs::path& directory);
Device refresh_device(const Device& old);
bool itunes_running();
void eject(const Device& device);

}  // namespace ipod
