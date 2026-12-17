#include "windows_device.h"

#include <windows.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#include <tlhelp32.h>
#include <winioctl.h>

#include <array>
#include <map>
#include <sstream>

namespace ipod {
namespace {
constexpr GUID disk_interface{0x53f56307, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}};

struct DiskList {
    HDEVINFO value = SetupDiGetClassDevsW(&disk_interface, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    ~DiskList() { if (value != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(value); }
};

std::optional<DWORD> disk_number(const wchar_t* path) {
    const auto h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::nullopt;
    STORAGE_DEVICE_NUMBER info{};
    DWORD used = 0;
    const auto ok = DeviceIoControl(h, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0,
                                    &info, sizeof(info), &used, nullptr);
    CloseHandle(h);
    return ok && info.DeviceType == FILE_DEVICE_DISK ? std::optional<DWORD>(info.DeviceNumber) : std::nullopt;
}

std::pair<DEVINST, std::string> shuffle_parent(DEVINST node) {
    for (unsigned i = 0; i < 16; ++i) {
        std::array<wchar_t, MAX_DEVICE_ID_LEN> hardware{};
        if (CM_Get_Device_IDW(node, hardware.data(), ULONG(hardware.size()), 0) != CR_SUCCESS) break;
        const auto id = lower(utf8(hardware.data()));
        if (id.rfind("usb\\vid_05ac&pid_1303\\", 0) == 0) return {node, hash_text(id).substr(0, 24)};
        DEVINST parent = 0;
        if (CM_Get_Parent(&parent, node, 0) != CR_SUCCESS) break;
        node = parent;
    }
    return {};
}

bool capacity(Device& d, const fs::path& volume) {
    ULARGE_INTEGER available{}, total{};
    DWORD sectors = 0, bytes = 0, free = 0, clusters = 0;
    if (!GetDiskFreeSpaceExW(d.root.c_str(), &available, &total, nullptr)) return false;
    if (!GetDiskFreeSpaceW(volume.c_str(), &sectors, &bytes, &free, &clusters) || !sectors || !bytes)
        return false;
    d.capacity = total.QuadPart;
    d.free = available.QuadPart;
    d.cluster = std::uint64_t(sectors) * bytes;
    wchar_t filesystem[32]{}, label[MAX_PATH]{};
    if (GetVolumeInformationW(volume.c_str(), label, MAX_PATH, nullptr, nullptr, nullptr, filesystem, 32)) {
        d.fat32 = _wcsicmp(filesystem, L"FAT32") == 0;
        if (!d.simulated) d.name = label;
    }
    return true;
}
}  // namespace

std::vector<Device> connected_shuffles() {
    DiskList disks;
    std::map<DWORD, std::pair<DEVINST, std::string>> ipods;
    if (disks.value == INVALID_HANDLE_VALUE) return {};
    for (DWORD index = 0;; ++index) {
        SP_DEVICE_INTERFACE_DATA item{};
        item.cbSize = sizeof(item);
        if (!SetupDiEnumDeviceInterfaces(disks.value, nullptr, &disk_interface, index, &item)) break;
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(disks.value, &item, nullptr, 0, &size, nullptr);
        if (size < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;
        std::vector<unsigned char> storage(size);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage.data());
        detail->cbSize = sizeof(*detail);
        SP_DEVINFO_DATA data{};
        data.cbSize = sizeof(data);
        if (!SetupDiGetDeviceInterfaceDetailW(disks.value, &item, detail, size, nullptr, &data)) continue;
        auto parent = shuffle_parent(data.DevInst);
        if (!parent.first) continue;
        if (const auto number = disk_number(detail->DevicePath)) ipods.emplace(*number, std::move(parent));
    }
    std::vector<Device> devices;
    if (ipods.empty()) return devices;
    const auto drives = GetLogicalDrives();
    for (unsigned i = 0; i < 26; ++i) {
        if (!(drives & (1ul << i))) continue;
        const wchar_t letter = wchar_t(L'A' + i);
        const std::wstring mount{letter, L':', L'\\'};
        const auto type = GetDriveTypeW(mount.c_str());
        if (type != DRIVE_REMOVABLE && type != DRIVE_FIXED) continue;
        const auto number = disk_number((L"\\\\.\\" + mount.substr(0, 2)).c_str());
        if (!number || !ipods.count(*number)) continue;
        const auto& [node, identity] = ipods.at(*number);
        Device device;
        device.root = mount;
        device.node = node;
        device.identity = identity;
        if (capacity(device, device.root)) devices.push_back(std::move(device));
    }
    return devices;
}

Device simulated_shuffle(const fs::path& directory) {
    Device d;
    d.root = fs::canonical(directory);
    wchar_t volume[MAX_PATH]{};
    if (!fs::is_directory(d.root) || !GetVolumePathNameW(d.root.c_str(), volume, MAX_PATH) ||
        GetDriveTypeW(volume) != DRIVE_FIXED || !below(volume, d.root))
        throw std::runtime_error("A simulation must be a directory on a fixed local disk, below its volume root");
    for (const auto& real : connected_shuffles()) {
        if (path_key(real.root) == path_key(d.root) || below(real.root, d.root))
            throw std::runtime_error("A physical iPod cannot be used as a simulation directory");
    }
    d.identity = "sim-" + hash_text(path_key(d.root)).substr(0, 20);
    d.simulated = true;
    if (!capacity(d, volume)) throw std::runtime_error("The simulation disk has no capacity information");
    // A simulation stands in for a small or nearly full shuffle when "<folder>.capacity" beside
    // it holds a volume size in bytes and, optionally, a cluster size. Free space is then that
    // size less the clusters its files and folders occupy, never more than the host has free.
    auto limit = d.root;
    limit += L".capacity";
    if (fs::is_regular_file(limit)) {
        std::uint64_t total = 0, cluster = 0;
        std::istringstream values(read_text(limit));
        if (!(values >> total) || !total) throw std::runtime_error("The simulation capacity file has no size");
        if (values >> cluster) d.cluster = cluster;
        if (!d.cluster) throw std::runtime_error("The simulation capacity file has no cluster size");
        std::uint64_t used = 0;
        for (const auto& item : fs::recursive_directory_iterator(d.root)) {
            const auto bytes = item.is_directory() ? 1 : item.file_size();
            used += (bytes + d.cluster - 1) / d.cluster * d.cluster;
        }
        d.capacity = total;
        d.free = std::min(d.free, total - std::min(total, used));
    }
    return d;
}

Device refresh_device(const Device& old) {
    if (old.simulated) {
        auto now = simulated_shuffle(old.root);
        if (now.identity == old.identity) return now;
    } else {
        for (auto device : connected_shuffles()) {
            if (device.identity == old.identity && path_key(device.root) == path_key(old.root)) return device;
        }
    }
    throw std::runtime_error("The same shuffle volume is no longer connected at the inspected path");
}

bool itunes_running() {
    const auto h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (h == INVALID_HANDLE_VALUE) return true;
    PROCESSENTRY32W process{};
    process.dwSize = sizeof(process);
    bool present = !Process32FirstW(h, &process);
    if (!present) do {
        if (_wcsicmp(process.szExeFile,L"iTunes.exe")==0 ||
            _wcsicmp(process.szExeFile,L"AppleDevices.exe")==0) { present = true; break; }
    } while (Process32NextW(h, &process));
    CloseHandle(h);
    return present;
}

void eject(const Device& initial) {
    if (initial.simulated) return;
    const auto device = refresh_device(initial);
    PNP_VETO_TYPE veto = PNP_VetoTypeUnknown;
    wchar_t name[MAX_PATH]{};
    const auto result = CM_Request_Device_EjectW(device.node, &veto, name, MAX_PATH, 0);
    if (result != CR_SUCCESS)
        throw std::runtime_error("Windows could not eject the shuffle (status " + std::to_string(result) +
            ", veto " + std::to_string(veto) + "): " + utf8(name));
}
}  // namespace ipod
