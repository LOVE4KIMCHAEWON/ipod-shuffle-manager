#include "core.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>
#include <system_error>
#include <utility>
#include <vector>

namespace ipod {
namespace {

[[noreturn]] void sys(std::string_view operation) {
    throw SystemError(operation, GetLastError());
}

// Converts without the strict flag: an error message must never fail to convert.
std::string lenient_utf8(std::wstring_view text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n > 0 ? std::size_t(n) : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

// Text that is not valid UTF-8 came from the ANSI code page.
std::string from_ansi(std::string_view text) {
    if (text.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), int(text.size()), nullptr, 0))
        return std::string(text);
    const int n = MultiByteToWideChar(CP_ACP, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring wide_text(n > 0 ? std::size_t(n) : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_ACP, 0, text.data(), int(text.size()), wide_text.data(), n);
    return lenient_utf8(wide_text);
}

class Hash {
public:
    Hash() {
        if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
            throw std::runtime_error("Windows SHA-256 is unavailable");
        if (BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) < 0) {
            BCryptCloseAlgorithmProvider(algorithm, 0);
            throw std::runtime_error("Could not start SHA-256");
        }
    }
    ~Hash() { BCryptDestroyHash(hash); BCryptCloseAlgorithmProvider(algorithm, 0); }
    Hash(const Hash&) = delete;
    void add(const void* data, ULONG size) {
        if (size && BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<void*>(data)), size, 0) < 0)
            throw std::runtime_error("SHA-256 read failed");
    }
    std::string finish() {
        std::array<unsigned char, 32> bytes{};
        if (BCryptFinishHash(hash, bytes.data(), ULONG(bytes.size()), 0) < 0)
            throw std::runtime_error("SHA-256 finalization failed");
        std::string result;
        for (const auto byte : bytes) {
            result += digits[byte >> 4];
            result += digits[byte & 15];
        }
        return result;
    }
    static constexpr char digits[] = "0123456789abcdef";
private:
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
};

class Temp {
public:
    Temp(const fs::path& final, std::string_view token) : path(final.wstring() + L".tmp-" + wide(token.empty() ? file_token() : std::string(token))) {}
    ~Temp() { if (owned) { std::error_code ignored; fs::remove(path, ignored); } }
    fs::path path;
    bool owned = false;
};

class Handle {
public:
    explicit Handle(HANDLE value) : value(value) {}
    ~Handle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE get() const { return value; }
    bool valid() const { return value != INVALID_HANDLE_VALUE; }
    void close(std::string_view operation) {
        const auto h = std::exchange(value, INVALID_HANDLE_VALUE);
        if (!CloseHandle(h)) sys(operation);
    }
private:
    HANDLE value;
};

// The whole path, so a failure report says which copy of a file failed: the library's, the
// cache's, the backup's or the shuffle's.
std::string named(std::string_view operation, const fs::path& path) {
    return std::string(operation) + " " + path.u8string();
}

// Writes a staged file beside `destination` through one handle, flushes it and renames it into
// place on that same handle. The staged file is never opened a second time, so another program
// (a scanner, an indexer, a tool holding a duplicate handle) cannot fail the publish by having
// it open. `fill` writes the contents.
template <class Fill>
void publish(const fs::path& destination, bool overwrite, const FILETIME* written, Fill fill, std::string_view token = {}) {
    fs::create_directories(destination.parent_path());
    Temp temp(destination, token);
    Handle out(CreateFileW(temp.path.c_str(), GENERIC_WRITE | DELETE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!out.valid()) sys(named("Create the staged copy of", destination));
    temp.owned = true;
    fill(out.get());
    if (written && !SetFileTime(out.get(), nullptr, nullptr, written)) sys(named("Set the time of", destination));
    if (!FlushFileBuffers(out.get())) sys(named("Flush", destination));
    // The full path: Windows resolves a relative name against the current directory.
    const auto name = fs::absolute(destination).wstring();
    std::vector<unsigned char> buffer(sizeof(FILE_RENAME_INFO) + name.size() * sizeof(wchar_t));
    auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
    rename->ReplaceIfExists = overwrite ? TRUE : FALSE;
    rename->RootDirectory = nullptr;
    rename->FileNameLength = DWORD(name.size() * sizeof(wchar_t));
    std::memcpy(rename->FileName, name.c_str(), name.size() * sizeof(wchar_t));
    if (SetFileInformationByHandle(out.get(), FileRenameInfo, rename, DWORD(buffer.size()))) {
        temp.owned = false;
        // Commits the new directory entry before the handle closes.
        if (!FlushFileBuffers(out.get())) sys(named("Flush", destination));
        out.close(named("Close", destination));
        return;
    }
    const auto refused = GetLastError();
    if (refused != ERROR_INVALID_PARAMETER && refused != ERROR_NOT_SUPPORTED && refused != ERROR_INVALID_FUNCTION)
        throw SystemError(named("Publish", destination), refused);
    // A file system without rename by handle: publish by name once the copy is closed.
    out.close(named("Close", destination));
    const DWORD flags = MOVEFILE_WRITE_THROUGH | (overwrite ? MOVEFILE_REPLACE_EXISTING : 0);
    if (!MoveFileExW(temp.path.c_str(), destination.c_str(), flags)) sys(named("Publish", destination));
    temp.owned = false;
}

void write_all(HANDLE file, const void* data, std::size_t size, const fs::path& destination) {
    const auto* bytes = static_cast<const char*>(data);
    while (size) {
        const DWORD chunk = DWORD(std::min<std::size_t>(size, 1u << 20));
        DWORD written = 0;
        if (!WriteFile(file, bytes, chunk, &written, nullptr)) sys(named("Write", destination));
        if (!written) throw SystemError(named("Write", destination), ERROR_WRITE_FAULT);
        bytes += written;
        size -= written;
    }
}

std::wstring folded(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), DWORD(s.size()));
    return s;
}

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace

std::wstring wide(std::string_view value) {
    if (value.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), int(value.size()), nullptr, 0);
    if (!n) sys("Decode UTF-8");
    std::wstring out(n, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), int(value.size()), out.data(), n)) sys("Decode UTF-8");
    return out;
}

std::string utf8(std::wstring_view value) {
    if (value.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), int(value.size()), nullptr, 0, nullptr, nullptr);
    if (!n) sys("Encode UTF-8");
    std::string out(n, '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), int(value.size()), out.data(), n, nullptr, nullptr)) sys("Encode UTF-8");
    return out;
}

std::string lower(std::string value) { return utf8(folded(wide(value))); }
std::string path_key(const fs::path& path) { return lower(path.lexically_normal().generic_u8string()); }

std::string component(std::string value, std::string_view fallback) {
    auto name = wide(value);
    for (auto& c : name) {
        if (c < 32 || std::wstring_view(L"<>:\"/\\|?*").find(c) != std::wstring_view::npos) c = L'_';
    }
    if (name.size() > 96) {
        name.resize(96);
        if (name.back() >= 0xd800 && name.back() <= 0xdbff) name.pop_back();
    }
    while (!name.empty() && (name.back() == L' ' || name.back() == L'.')) name.pop_back();
    if (name.empty()) return std::string(fallback);
    const auto stem = folded(name.substr(0, name.find(L'.')));
    const bool port = stem.size() == 4 && (stem.substr(0, 3) == L"com" || stem.substr(0, 3) == L"lpt") &&
        ((stem[3] >= L'0' && stem[3] <= L'9') || stem[3] == L'¹' || stem[3] == L'²' || stem[3] == L'³');
    if (port || stem == L"con" || stem == L"prn" || stem == L"nul" || stem == L"aux" ||
        stem == L"conin$" || stem == L"conout$") name.insert(name.begin(), L'_');
    return utf8(name);
}

fs::path file_url(std::string_view value) {
    if (value.substr(0, 7) != "file://") {
        if (value.find("://") != std::string_view::npos) return {};
        return fs::u8path(value);
    }
    value.remove_prefix(7);
    std::string decoded;
    if (!value.empty() && value.front() != '/') {
        const auto slash = value.find('/');
        if (slash == value.npos) return {};
        if (lower(std::string(value.substr(0, slash))) != "localhost") decoded = "//";
        else value.remove_prefix(slash);
    }
    if (decoded.empty() && value.size() >= 3 && value[0] == '/' && value[2] == ':') value.remove_prefix(1);
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '%') { decoded += value[i]; continue; }
        if (i + 2 >= value.size()) return {};
        const int h = hex_digit(value[i + 1]), l = hex_digit(value[i + 2]);
        if (h < 0 || l < 0 || (h == 0 && l == 0)) return {};
        decoded += char(h * 16 + l);
        i += 2;
    }
    return fs::u8path(decoded);
}

bool below(const fs::path& base, const fs::path& path) {
    const auto a = fs::weakly_canonical(base), b = fs::weakly_canonical(path);
    auto i = a.begin(), j = b.begin();
    for (; i != a.end(); ++i, ++j) {
        if (j == b.end() || folded(i->wstring()) != folded(j->wstring())) return false;
    }
    return j != b.end();
}

fs::path safe_child(const fs::path& base, const fs::path& relative) {
    if (relative.empty() || relative.has_root_path()) throw std::runtime_error("Invalid relative path");
    fs::path result = base;
    for (const auto& part : relative) {
        const auto name = part.wstring();
        if (name.empty() || name == L"." || name == L".." || name.find(L':') != name.npos)
            throw std::runtime_error("Invalid relative path component");
        result /= part;
        const DWORD attr = GetFileAttributesW(result.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT))
            throw std::runtime_error("A managed path contains a Windows reparse point");
    }
    if (!below(base, result)) throw std::runtime_error("Path leaves its managed directory");
    return result;
}

std::string file_token() {
    std::uint64_t value = 0;
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&value), sizeof(value), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        throw std::runtime_error("Could not generate a temporary filename");
    return hex_id(value);
}

Bytes read_bytes(const fs::path& path, std::uintmax_t limit) {
    const auto n = fs::file_size(path);
    if (n > limit) throw std::runtime_error("File exceeds the parser size limit");
    Bytes bytes(static_cast<std::size_t>(n));
    std::ifstream in(path, std::ios::binary);
    if (!in || (n && !in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(n))))
        throw std::runtime_error("Could not read " + path.u8string());
    return bytes;
}

std::string read_text(const fs::path& path) {
    auto b = read_bytes(path);
    return std::string(b.begin(), b.end());
}

void write_atomic(const fs::path& path, const Bytes& bytes) {
    if (bytes.empty()) write_atomic(path, std::string_view{});
    else write_atomic(path, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}

void write_atomic(const fs::path& path, std::string_view text) {
    publish(path, true, nullptr, [&](HANDLE out) { write_all(out, text.data(), text.size(), path); });
}

namespace {
std::uint64_t stream_copy(const fs::path& source, const fs::path& destination, bool overwrite,
                          bool keep_time, Hash* digest, const CopyProgress& progress,
                          std::string_view token, std::optional<std::uint64_t> expected) {
    Handle in(CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                          FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!in.valid()) sys(named("Open", source));
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(in.get(), &length)) sys(named("Read size of", source));
    const auto size = std::uint64_t(length.QuadPart);
    if (expected && size != *expected) throw std::runtime_error(named("Size changed before copying", source));
    FILETIME written{};
    if (keep_time && !GetFileTime(in.get(), nullptr, nullptr, &written)) sys(named("Read the time of", source));
    std::uint64_t copied = 0;
    publish(destination, overwrite, keep_time ? &written : nullptr, [&](HANDLE out) {
        std::vector<char> buffer(1u << 20);
        for (;;) {
            DWORD got = 0;
            if (!ReadFile(in.get(), buffer.data(), DWORD(buffer.size()), &got, nullptr)) sys(named("Read", source));
            if (!got) break;
            if (digest) digest->add(buffer.data(), got);
            write_all(out, buffer.data(), got, destination);
            copied += got;
            if (progress) progress(got);
        }
        if (copied != size) throw std::runtime_error(named("Incomplete copy of", source));
    }, token);
    return copied;
}
}  // namespace

std::string copy_atomic(const fs::path& source, const fs::path& destination, bool overwrite, bool keep_time) {
    Hash hash;
    stream_copy(source, destination, overwrite, keep_time, &hash, {}, {}, {});
    return hash.finish();
}

std::uint64_t transfer_file(const fs::path& source, const fs::path& destination, std::uint64_t expected,
                            bool overwrite, bool keep_time, const CopyProgress& progress, std::string_view token) {
    return stream_copy(source, destination, overwrite, keep_time, nullptr, progress, token, expected);
}

FileStamp file_stamp(const fs::path& path) {
    Handle h(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!h.valid()) {
        const auto error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return {};
        throw SystemError(named("Read attributes of", path), error);
    }
    FILE_BASIC_INFO basic{};
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h.get(), &info) ||
        !GetFileInformationByHandleEx(h.get(), FileBasicInfo, &basic, sizeof(basic))) sys(named("Read attributes of", path));
    if (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
        throw std::runtime_error(named("Expected an ordinary file at", path));
    return {true, (std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow,
            std::uint64_t(basic.LastWriteTime.QuadPart), std::uint64_t(basic.ChangeTime.QuadPart),
            (std::uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow};
}

std::string sha256(const fs::path& path) {
    // Shares writing, as the C runtime did: a program that holds the file open does not fail the
    // hash. Callers that keep a hash compare the file's stamp before and after.
    Handle in(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                          FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!in.valid()) sys(named("Open for hashing", path));
    Hash hash;
    std::vector<char> buffer(1u << 20);
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(in.get(), buffer.data(), DWORD(buffer.size()), &got, nullptr)) sys(named("Read for hashing", path));
        if (!got) break;
        hash.add(buffer.data(), got);
    }
    return hash.finish();
}

SystemError::SystemError(std::string_view operation, unsigned long code)
    : std::runtime_error(std::string(operation) + ": " + system_message(code)), code(code) {}

std::string system_message(unsigned long code) {
    wchar_t* text = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                   FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, DWORD(code), 0,
                                   reinterpret_cast<wchar_t*>(&text), 0, nullptr);
    std::wstring message(text && n ? text : L"", text ? n : 0);
    if (text) LocalFree(text);
    while (!message.empty() && (message.back() == L'\r' || message.back() == L'\n' || message.back() == L' '))
        message.pop_back();
    auto result = lenient_utf8(message);
    return result + (result.empty() ? "" : " ") + "(Windows error " + std::to_string(code) + ")";
}

std::string error_text(const std::exception& error) {
    auto text = from_ansi(error.what());
    if (const auto* file = dynamic_cast<const fs::filesystem_error*>(&error)) {
        // The library writes the paths in the ANSI code page; they are written again in full.
        if (const auto paths = text.find(" ["); paths != std::string::npos) text.erase(paths);
        for (const auto* path : {&file->path1(), &file->path2()})
            if (!path->empty()) text += " [" + path->u8string() + "]";
    }
    return text;
}

std::string hash_text(std::string_view text) {
    if (text.size() > std::numeric_limits<ULONG>::max()) throw std::runtime_error("Hash input is too large");
    Hash hash;
    hash.add(text.data(), ULONG(text.size()));
    return hash.finish();
}

std::string hex_id(std::uint64_t id) {
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i, id >>= 4) out[i] = Hash::digits[id & 15];
    return out;
}

std::uint64_t id_for(std::string_view key) {
    const auto hash = hash_text(key);
    std::uint64_t id = 0;
    for (int i = 0; i < 16; ++i) id = (id << 4) | hex_digit(hash[i]);
    return id ? id : 1;
}

View View::slice(std::size_t offset, std::size_t length) const {
    if (offset > size || length > size - offset) throw std::runtime_error("Truncated binary record");
    return {data ? data + offset : nullptr, length};
}
bool View::is(std::size_t offset, std::string_view tag) const {
    return offset <= size && tag.size() <= size - offset &&
        (tag.empty() || std::memcmp(data + offset, tag.data(), tag.size()) == 0);
}
std::string View::str(std::size_t offset, std::size_t length) const {
    const auto v = slice(offset, length);
    return length ? std::string(reinterpret_cast<const char*>(v.data), length) : std::string{};
}
std::uint8_t View::u8(std::size_t i) const { return *slice(i, 1).data; }
std::uint16_t View::u16(std::size_t i) const { return std::uint16_t(u8(i) | (u8(i+1) << 8)); }
std::uint32_t View::u32(std::size_t i) const { return u16(i) | (std::uint32_t(u16(i+2)) << 16); }
std::uint64_t View::u64(std::size_t i) const { return u32(i) | (std::uint64_t(u32(i+4)) << 32); }
std::uint32_t View::be32(std::size_t i) const {
    return (std::uint32_t(u8(i)) << 24) | (std::uint32_t(u8(i+1)) << 16) | (std::uint32_t(u8(i+2)) << 8) | u8(i+3);
}

void set_le(Bytes& b, std::size_t offset, std::uint64_t value, unsigned width) {
    for (unsigned i = 0; i < width; ++i, value >>= 8) b.at(offset + i) = std::uint8_t(value);
}
void set_tag(Bytes& b, std::size_t offset, std::string_view tag) {
    if (offset > b.size() || tag.size() > b.size() - offset) throw std::runtime_error("Binary tag is out of range");
    std::copy(tag.begin(), tag.end(), b.begin() + offset);
}
void add_le(Bytes& b, std::uint64_t value, unsigned width) {
    const auto offset = b.size();
    b.resize(offset + width);
    set_le(b, offset, value, width);
}
std::string utf16le(View v) {
    if (v.size % 2) throw std::runtime_error("Invalid UTF-16 byte length");
    std::wstring text;
    text.reserve(v.size / 2);
    for (std::size_t i = 0; i < v.size; i += 2) text += wchar_t(v.u16(i));
    while (!text.empty() && text.back() == L'\0') text.pop_back();
    std::replace(text.begin(), text.end(), L'\0', L' ');
    return utf8(text);
}

}  // namespace ipod
