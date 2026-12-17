#include "itunes.h"

#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <xmllite.h>

#include "json/json.hpp"
#include "miniz/miniz.h"

#include <algorithm>
#include <cctype>
#include <memory>

namespace ipod {
namespace {
using Json = nlohmann::json;

// The iTunes 12.x section layout and metadata envelope follow pytuneslib 0.2.0.
// The MIT notice is in third_party/pytuneslib/LICENSE.
struct Aes {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    ~Aes() {
        if (key) BCryptDestroyKey(key);
        if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    }
};

Bytes unpack_itl(const Bytes& file) {
    const View raw(file);
    if (!raw.is(0, "hdfm")) throw std::runtime_error("Unsupported iTunes ITL header");
    const auto header = raw.be32(4);
    if (header < 0x60 || header >= raw.size || raw.be32(8) != raw.size)
        throw std::runtime_error("Invalid iTunes ITL file length");
    Bytes payload(file.begin() + header, file.end());
    const auto configured = raw.be32(0x5c);
    const auto crypt = ULONG(std::min<std::size_t>(configured ? configured : 102400u, payload.size()) & ~std::size_t(15));
    if (crypt) {
        Aes aes;
        unsigned char key[] = "BHUILuilfghuila3";
        const wchar_t mode[] = BCRYPT_CHAIN_MODE_ECB;
        if (BCryptOpenAlgorithmProvider(&aes.algorithm, BCRYPT_AES_ALGORITHM, nullptr, 0) < 0 ||
            BCryptSetProperty(aes.algorithm, BCRYPT_CHAINING_MODE,
                reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(mode)), sizeof(mode), 0) < 0 ||
            BCryptGenerateSymmetricKey(aes.algorithm, &aes.key, nullptr, 0, key, 16, 0) < 0)
            throw std::runtime_error("Windows could not initialize the ITL AES reader");
        ULONG size = 0;
        if (BCryptDecrypt(aes.key, payload.data(), crypt, nullptr, nullptr, 0,
                         payload.data(), crypt, &size, 0) < 0 || size != crypt)
            throw std::runtime_error("Could not decode the ITL metadata envelope");
    }
    if (View(payload).is(0, "msdh")) return payload;
    for (std::size_t capacity = 1 << 20; capacity <= (128u << 20); capacity *= 2) {
        Bytes output(capacity);
        tinfl_decompressor inflater;
        tinfl_init(&inflater);
        auto input_size = payload.size(), output_size = output.size();
        const auto result = tinfl_decompress(&inflater, payload.data(), &input_size,
            output.data(), output.data(), &output_size,
            TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
        if (result == TINFL_STATUS_DONE) {
            output.resize(output_size);
            return output;
        }
        if (result != TINFL_STATUS_HAS_MORE_OUTPUT) break;
    }
    throw std::runtime_error("Could not inflate the ITL metadata within the size limit");
}

std::string itl_string(View chunk) {
    if (chunk.size < 40 || chunk.u32(28) != chunk.size - 40) return {};
    const auto value = chunk.slice(40, chunk.size - 40);
    if (chunk.u32(24) == 1) return utf16le(value);
    if (chunk.u32(24) > 3) return {};
    std::wstring text;
    for (std::size_t i = 0; i < value.size; ++i) text += value.u8(i) ? wchar_t(value.u8(i)) : L' ';
    return utf8(text);
}

template<class Reader>
void itl_records(View section, std::string_view list_tag, std::string_view item_tag, Reader read) {
    if (!section.is(0, list_tag)) throw std::runtime_error("Invalid ITL table header");
    const auto start = section.u32(4);
    if (start < 12) throw std::runtime_error("Invalid ITL list header length");
    const auto count = section.u32(8);
    std::size_t offset = start;
    for (std::uint32_t index = 0; index < count; ++index) {
        if (!section.is(offset, item_tag)) throw std::runtime_error("Unknown record in required ITL table");
        const auto head = section.u32(offset + 4), total = section.u32(offset + 8);
        if (head < 12 || total < head) throw std::runtime_error("Invalid ITL record length");
        read(section.slice(offset, total), head);
        offset += total;
    }
    if (offset != section.size) throw std::runtime_error("ITL table count does not match its records");
}

template<class Reader>
void itl_children(View record, std::size_t offset, Reader child) {
    while (offset < record.size) {
        const auto n = record.u32(offset + (record.is(offset, "mhoh") ? 8 : 4));
        if (n < 12) throw std::runtime_error("Invalid ITL child record");
        child(record.slice(offset, n));
        offset += n;
    }
}

bool protected_kind(const std::string& v) {
    const auto s = lower(v);
    return s.find("protected") != s.npos || s.find("fairplay") != s.npos || s.find("受保护") != s.npos;
}

SourceLibrary read_itl(const fs::path& path) {
    const auto payload = unpack_itl(read_bytes(path));
    const View data(payload);
    SourceLibrary result;
    bool tracks_seen = false, lists_seen = false;
    for (std::size_t off = 0; off < data.size;) {
        if (!data.is(off, "msdh")) throw std::runtime_error("Invalid ITL section signature");
        const auto header = data.u32(off + 4), len = data.u32(off + 8), kind = data.u32(off + 12);
        if (header < 16 || len < header) throw std::runtime_error("Invalid ITL section size");
        const auto section = data.slice(off, len).slice(header, len - header);
        if (kind == 1 && !tracks_seen) {
            tracks_seen = true;
            itl_records(section, "mlth", "mith", [&](View track, std::size_t head) {
                const auto h = track.slice(0, head);
                SourceTrack t;
                t.id = std::to_string(h.u32(16)); t.persistent_id = hex_id(h.u64(0x80));
                t.tags.track = h.u16(0x2c); t.tags.disc = h.u16(0x68);
                std::string url, file;
                itl_children(track, head, [&](View v) {
                    if (!v.is(0, "mhoh")) return;
                    switch (v.u32(12)) {
                    case 2: t.tags.title = itl_string(v); break;
                    case 3: t.tags.album = itl_string(v); break;
                    case 4: t.tags.artist = itl_string(v); break;
                    case 6: t.protected_media = protected_kind(itl_string(v)); break;
                    case 11: url = itl_string(v); break;
                    case 13: file = itl_string(v); break;
                    }
                });
                t.path = file_url(url.empty() ? file : url);
                result.tracks.push_back(std::move(t));
            });
        } else if (kind == 2 && !lists_seen) {
            lists_seen = true;
            itl_records(section, "mlph", "miph", [&](View list, std::size_t head) {
                const auto h = list.slice(0, head);
                SourceList p;
                p.id = hex_id(h.u64(0x1b8));
                const auto parent = h.u64(0x210);
                if (parent) p.parent = hex_id(parent);
                p.folder = h.u8(0x20a) != 0;
                const auto type = h.u8(0x239);
                p.kind = type;
                p.unsupported = h.u8(0x16) != 0 || type == 7 || type == 26 || type == 47 || type == 48 || type == 64;
                itl_children(list, head, [&](View v) {
                    if (v.is(0, "mtph")) p.tracks.push_back(std::to_string(v.u32(0x18)));
                    if (v.is(0, "mhoh") && v.u32(12) == 100) p.name = itl_string(v);
                    if (v.is(0, "mhoh") && v.u32(12) == 101) p.smart = true;
                });
                if (p.tracks.size() != h.u32(0x10)) throw std::runtime_error("ITL playlist count mismatch");
                result.playlists.push_back(std::move(p));
            });
        }
        off += len;
    }
    if (!tracks_seen || !lists_seen) throw std::runtime_error("ITL track or playlist table is missing");
    return result;
}

template<class T> struct ReleaseCom { void operator()(T* p) const { p->Release(); } };
template<class T> using Com = std::unique_ptr<T, ReleaseCom<T>>;

class Plist {
public:
    explicit Plist(const fs::path& path) {
        IStream* raw_stream = nullptr;
        if (FAILED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr, &raw_stream)))
            throw std::runtime_error("Could not open iTunes XML");
        stream.reset(raw_stream);
        IXmlReader* raw_reader = nullptr;
        if (FAILED(CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void**>(&raw_reader), nullptr)))
            throw std::runtime_error("Could not create Windows XML reader");
        reader.reset(raw_reader);
        // iTunes includes a plist DOCTYPE. XmlLite has no external resolver here.
        if (FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Parse)) ||
            FAILED(reader->SetProperty(XmlReaderProperty_XmlResolver, 0)) ||
            FAILED(reader->SetProperty(XmlReaderProperty_MaxEntityExpansion, 1024)) ||
            FAILED(reader->SetProperty(XmlReaderProperty_MaxElementDepth, 48)) || FAILED(reader->SetInput(stream.get())))
            throw std::runtime_error("Could not configure iTunes XML reader");
    }
    Json root() {
        if (!next() || node != XmlNodeType_Element || name() != L"plist" || !next())
            throw std::runtime_error("The file is not an iTunes XML property list");
        return value(0);
    }
private:
    Com<IStream> stream;
    Com<IXmlReader> reader;
    XmlNodeType node = XmlNodeType_None;
    bool next(bool skip_space = true) {
        HRESULT status;
        do { status = reader->Read(&node); }
        while (status == S_OK && (node == XmlNodeType_Comment || node == XmlNodeType_XmlDeclaration ||
               node == XmlNodeType_DocumentType || (skip_space && node == XmlNodeType_Whitespace)));
        if (FAILED(status)) throw std::runtime_error("Invalid iTunes XML document");
        return status == S_OK;
    }
    std::wstring name() {
        const wchar_t* s = nullptr;
        UINT n = 0;
        if (FAILED(reader->GetLocalName(&s, &n))) throw std::runtime_error("Invalid XML element");
        return n ? std::wstring(s, n) : std::wstring{};
    }
    Json value(unsigned depth) {
        if (depth > 32 || node != XmlNodeType_Element) throw std::runtime_error("Invalid XML property list structure");
        const auto tag = name();
        const bool empty = reader->IsEmptyElement();
        if (tag == L"true" || tag == L"false") {
            if (!empty && (!next() || node != XmlNodeType_EndElement)) throw std::runtime_error("Invalid XML boolean");
            return tag == L"true";
        }
        if (tag == L"dict" || tag == L"array") {
            Json j = tag == L"dict" ? Json::object() : Json::array();
            if (empty) return j;
            while (next()) {
                if (node == XmlNodeType_EndElement) return j;
                if (tag == L"array") j.push_back(value(depth + 1));
                else {
                    if (node != XmlNodeType_Element || name() != L"key") throw std::runtime_error("XML dictionary key is missing");
                    const std::string key = value(depth + 1).get<std::string>();
                    if (!next()) throw std::runtime_error("XML dictionary value is missing");
                    j[key] = value(depth + 1);
                }
            }
            throw std::runtime_error("Unclosed XML container");
        }
        std::wstring text;
        if (!empty) {
            while (next(false) && node != XmlNodeType_EndElement) {
                if (node != XmlNodeType_Text && node != XmlNodeType_CDATA && node != XmlNodeType_Whitespace)
                    throw std::runtime_error("Unexpected XML inside a scalar value");
                if (tag == L"data") continue;
                const wchar_t* s = nullptr;
                UINT n = 0;
                if (FAILED(reader->GetValue(&s, &n)) || text.size() + n > (1u << 20))
                    throw std::runtime_error("Invalid or too large XML property value");
                if (n) text.append(s, n);
            }
            if (node != XmlNodeType_EndElement) throw std::runtime_error("Unclosed XML property");
        }
        const auto str = utf8(text);
        if (tag == L"integer") return std::stoll(str);
        return str;
    }
};

std::string string_field(const Json& j, const char* key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

std::string id_field(const Json& j, const char* key) {
    const auto it = j.find(key);
    if (it == j.end()) return {};
    return it->is_number_integer() ? std::to_string(it->get<std::int64_t>()) : string_field(j, key);
}

SourceLibrary read_xml(const fs::path& path) {
    const auto xml = Plist(path).root();
    if (!xml.contains("Tracks") || !xml.at("Tracks").is_object()) throw std::runtime_error("XML track dictionary is missing");
    SourceLibrary result;
    for (const auto& item : xml.at("Tracks").items()) {
        const auto& v = item.value();
        if (!v.is_object()) continue;
        SourceTrack t;
        t.id = id_field(v, "Track ID");
        if (t.id.empty()) t.id = item.key();
        t.persistent_id = string_field(v, "Persistent ID");
        t.path = file_url(string_field(v, "Location"));
        t.tags = {string_field(v, "Name"), string_field(v, "Artist"), string_field(v, "Album"),
                  v.value("Track Number", 0u), v.value("Disc Number", 0u)};
        t.protected_media = v.value("Protected", false) || protected_kind(string_field(v, "Kind"));
        result.tracks.push_back(std::move(t));
    }
    for (const auto& v : xml.value("Playlists", Json::array())) {
        if (!v.is_object()) continue;
        SourceList p;
        p.id = lower(string_field(v, "Playlist Persistent ID"));
        if (p.id.empty()) p.id = id_field(v, "Playlist ID");
        p.parent = lower(string_field(v, "Parent Persistent ID"));
        p.name = string_field(v, "Name");
        p.folder = v.value("Folder", false);
        p.smart = v.contains("Smart Criteria");
        p.kind = unsigned(std::max<std::int64_t>(0, v.value("Distinguished Kind", std::int64_t(0))));
        p.unsupported = v.value("Master", false) || v.value("Movies", false) || v.value("TV Shows", false) ||
            v.value("Podcasts", false) || v.value("Audiobooks", false) || v.value("iTunesU", false) ||
            v.value("Distinguished Kind", 0) == 26;
        for (const auto& e : v.value("Playlist Items", Json::array())) {
            if (e.is_object()) p.tracks.push_back(id_field(e, "Track ID"));
        }
        result.playlists.push_back(std::move(p));
    }
    return result;
}
}  // namespace

SourceLibrary read_itunes(const fs::path& path) {
    const auto extension = lower(path.extension().u8string());
    if (extension == ".itl") return read_itl(path);
    if (extension == ".xml") return read_xml(path);
    throw std::runtime_error("Choose an iTunes .itl or .xml file");
}

std::vector<fs::path> itunes_library_candidates(const fs::path& remembered) {
    std::vector<fs::path> candidates;
    const auto append = [&](const fs::path& file) {
        if (file.empty()) return;
        const auto key = path_key(file);
        if (std::none_of(candidates.begin(), candidates.end(), [&](const auto& other) { return path_key(other) == key; }))
            candidates.push_back(file);
    };
    const auto folder = [](const KNOWNFOLDERID& id) {
        PWSTR path = nullptr;
        fs::path result;
        if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &path))) result = path;
        CoTaskMemFree(path);
        return result;
    };
    append(remembered);
    const auto music = folder(FOLDERID_Music);
    if (!music.empty()) append(music / L"iTunes" / L"iTunes Library.itl");
    const auto profile = folder(FOLDERID_Profile);
    if (!profile.empty()) append(profile / L"Music" / L"iTunes" / L"iTunes Library.itl");
    return candidates;
}
}  // namespace ipod
