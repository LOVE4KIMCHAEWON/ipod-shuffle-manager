#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace ipod {
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

struct Tags {
    std::string title, artist, album;
    unsigned track = 0, disc = 0;
};

struct MediaInfo {
    unsigned kind = 0;  // 1 = MPEG Layer III, 2 = AAC in MP4
    unsigned milliseconds = 0, bitrate = 0, rate = 0;  // bitrate in kbit/s
    // The gapless description iTunes writes for a device copy (iTunesSD rths +288, +292, +296 and
    // iTunesDB mhit +0xB8, +0xC8, +0xBC): encoder priming, end padding and playable samples. Their
    // sum never exceeds the samples the file decodes to. samples == 0 means not measured.
    std::uint32_t pregap = 0, postgap = 0;
    std::uint64_t samples = 0;
};

// Per-device sync conversion, like iTunes' "Convert higher bit rate songs to … AAC": songs
// above the target are written to the device as AAC-LC. The library itself is never changed.
struct Conversion {
    bool enabled = false;
    unsigned kbps = 256;  // 128, 192 or 256
    bool operator==(const Conversion& other) const { return enabled == other.enabled && kbps == other.kbps; }
    bool operator!=(const Conversion& other) const { return !(*this == other); }
};

// Windows' AAC encoder stops at 192 kbit/s. A 256 kbit/s target keeps matching copies that
// are already on the device and encodes new ones at this rate.
constexpr unsigned native_aac_limit = 192;

// Thrown when the user cancels a long operation. Work already finished stays reusable.
struct Cancelled : std::runtime_error {
    Cancelled() : std::runtime_error("The operation was cancelled") {}
};

// A failed Windows call. what() is UTF-8: the operation, Windows' own message and the code.
struct SystemError : std::runtime_error {
    SystemError(std::string_view operation, unsigned long code);
    unsigned long code;
};

// Windows' message for an error code, as UTF-8, followed by the code.
std::string system_message(unsigned long code);
// The text of any exception as UTF-8. The standard library gives file system and system errors
// in the ANSI code page, with paths that cannot hold every Chinese, Japanese or Korean name.
std::string error_text(const std::exception& error);

std::wstring wide(std::string_view value);
std::string utf8(std::wstring_view value);
std::string lower(std::string value);
std::string path_key(const fs::path& path);
std::string component(std::string value, std::string_view fallback);
fs::path file_url(std::string_view value);
bool below(const fs::path& base, const fs::path& path);
fs::path safe_child(const fs::path& base, const fs::path& relative);
std::string file_token();

Bytes read_bytes(const fs::path& path, std::uintmax_t limit = 128ull << 20);
std::string read_text(const fs::path& path);
void write_atomic(const fs::path& path, const Bytes& bytes);
void write_atomic(const fs::path& path, std::string_view text);
// Writes the copy beside the destination, flushes it and renames it into place through the one
// handle that wrote it, so no other open of the file can come between. Returns the SHA-256 of
// the bytes written. With keep_time the copy keeps the source's last write time, as CopyFileW
// does; without it the copy is stamped when written.
std::string copy_atomic(const fs::path& source, const fs::path& destination, bool overwrite = false,
                        bool keep_time = true);
std::string sha256(const fs::path& path);
using CopyProgress = std::function<void(std::uint64_t bytes)>;
std::uint64_t transfer_file(const fs::path& source, const fs::path& destination, std::uint64_t expected,
                            bool overwrite, bool keep_time, const CopyProgress& progress = {}, std::string_view token = {});
struct FileStamp {
    bool exists = false;
    std::uint64_t bytes = 0, written = 0, changed = 0, id = 0;
    bool operator==(const FileStamp& b) const {
        return exists == b.exists && bytes == b.bytes && written == b.written && changed == b.changed && id == b.id;
    }
    bool operator!=(const FileStamp& b) const { return !(*this == b); }
};
FileStamp file_stamp(const fs::path& path);
std::string hash_text(std::string_view text);
std::string hex_id(std::uint64_t id);
std::uint64_t id_for(std::string_view key);

struct View {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    View() = default;
    View(const std::uint8_t* p, std::size_t n) : data(p), size(n) {}
    explicit View(const Bytes& b) : data(b.data()), size(b.size()) {}
    View slice(std::size_t offset, std::size_t length) const;
    bool is(std::size_t offset, std::string_view tag) const;
    std::string str(std::size_t offset, std::size_t length) const;
    std::uint8_t u8(std::size_t offset) const;
    std::uint16_t u16(std::size_t offset) const;
    std::uint32_t u32(std::size_t offset) const;
    std::uint64_t u64(std::size_t offset) const;
    std::uint32_t be32(std::size_t offset) const;
};

void set_le(Bytes& b, std::size_t offset, std::uint64_t value, unsigned width = 4);
void set_tag(Bytes& b, std::size_t offset, std::string_view tag);
void add_le(Bytes& b, std::uint64_t value, unsigned width = 4);
std::string utf16le(View v);

}  // namespace ipod
