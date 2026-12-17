#include "windows_media.h"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propkey.h>
#include <propsys.h>
#include <propvarutil.h>
#include <shobjidl.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>

namespace ipod {
namespace {

template <class T> struct Release { void operator()(T* v) const { v->Release(); } };
template <class T> using Com = std::unique_ptr<T, Release<T>>;

class Foundation {
public:
    Foundation() {
        if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET))) throw std::runtime_error("Media Foundation is unavailable");
    }
    ~Foundation() { MFShutdown(); }
};

std::string property(IPropertyStore* store, REFPROPERTYKEY key) {
    PROPVARIANT v = {};
    std::string result;
    if (SUCCEEDED(store->GetValue(key, &v))) {
        if (v.vt == (VT_VECTOR | VT_LPWSTR) && v.calpwstr.cElems && v.calpwstr.pElems[0])
            result = utf8(v.calpwstr.pElems[0]);
        else if (v.vt == VT_LPWSTR && v.pwszVal) result = utf8(v.pwszVal);
    }
    PropVariantClear(&v);
    return result;
}

unsigned integer_property(IPropertyStore* store, REFPROPERTYKEY key) {
    PROPVARIANT v = {};
    unsigned result = 0;
    if (SUCCEEDED(store->GetValue(key, &v))) {
        if (v.vt == VT_UI4) result = v.ulVal;
        if (v.vt == VT_UI2) result = v.uiVal;
    }
    PropVariantClear(&v);
    return result;
}

std::uint64_t milliseconds(PROPVARIANT& v) {
    std::uint64_t result = 0;
    if (v.vt == VT_I8 && v.hVal.QuadPart > 0) result = v.hVal.QuadPart / 10000;
    if (v.vt == VT_UI8) result = v.uhVal.QuadPart / 10000;
    PropVariantClear(&v);
    return result;
}

struct Box {
    std::string kind;
    std::uint64_t offset = 0, size = 0;
};

std::uint32_t be32(const std::uint8_t* p) {
    return std::uint32_t(p[0]) << 24 | std::uint32_t(p[1]) << 16 | std::uint32_t(p[2]) << 8 | p[3];
}

void put_be32(std::uint8_t* p, std::uint64_t v) {
    if (v > 0xffffffffu) throw std::runtime_error("An AAC chunk offset exceeds 32 bits");
    for (int i = 0; i < 4; ++i) p[i] = std::uint8_t(v >> (24 - 8 * i));
}

[[noreturn]] void malformed() { throw std::runtime_error("The AAC movie header is malformed"); }

// The boxes in [begin, end) of a movie header.
std::vector<Box> children(const Bytes& data, std::uint64_t begin, std::uint64_t end) {
    std::vector<Box> result;
    for (auto pos = begin; pos < end;) {
        if (end - pos < 8) malformed();
        const std::uint64_t size = be32(&data[pos]);
        if (size < 8 || size > end - pos) malformed();
        result.push_back({std::string(reinterpret_cast<const char*>(&data[pos + 4]), 4), pos, size});
        pos += size;
    }
    return result;
}

const Box& only(const std::vector<Box>& boxes, const char* kind) {
    const Box* found = nullptr;
    for (const auto& box : boxes)
        if (box.kind == kind) {
            if (found) throw std::runtime_error("The encoder wrote an unexpected AAC file structure");
            found = &box;
        }
    if (!found) throw std::runtime_error("The encoder wrote an unexpected AAC file structure");
    return *found;
}

// A copy of box with each sample table box named in replace swapped for its new bytes.
Bytes rebuild(const Bytes& data, const Box& box, const std::map<std::string, Bytes>& replace) {
    const bool container = box.kind == "moov" || box.kind == "trak" || box.kind == "mdia" ||
                           box.kind == "minf" || box.kind == "stbl";
    if (!container) {
        const auto found = replace.find(box.kind);
        return found != replace.end() ? found->second
                                      : Bytes(data.begin() + box.offset, data.begin() + box.offset + box.size);
    }
    Bytes out(data.begin() + box.offset, data.begin() + box.offset + 8);
    for (const auto& child : children(data, box.offset + 8, box.offset + box.size)) {
        const auto bytes = rebuild(data, child, replace);
        out.insert(out.end(), bytes.begin(), bytes.end());
    }
    put_be32(out.data(), out.size());
    return out;
}

// A box whose body is the given 32-bit fields, starting with its version and flags.
Bytes full_box(const char* kind, const std::vector<std::uint32_t>& fields) {
    Bytes out(8 + 4 * fields.size());
    put_be32(out.data(), out.size());
    std::copy(kind, kind + 4, out.begin() + 4);
    for (std::size_t i = 0; i < fields.size(); ++i) put_be32(&out[8 + 4 * i], fields[i]);
    return out;
}

// The movie header with the audio regrouped into chunks of about half a second, as iTunes
// writes AAC: 21 frames at 44.1 kHz. The Media Foundation sink stores a whole song as one chunk
// of several megabytes, a layout no AAC file the shuffle firmware played on the owner's device
// had. The frames stay where they are in the media data; the chunk offsets move by delta, the
// change in the media data's position.
Bytes interleaved(const Bytes& movie, std::int64_t old_mdat, std::uint64_t mdat_size, std::uint64_t new_mdat) {
    const Box root{"moov", 0, movie.size()};
    const auto track = only(children(movie, 8, movie.size()), "trak");
    const auto media = only(children(movie, track.offset + 8, track.offset + track.size), "mdia");
    const auto media_boxes = children(movie, media.offset + 8, media.offset + media.size);
    const auto header = only(media_boxes, "mdhd");
    const auto info = only(media_boxes, "minf");
    const auto table = only(children(movie, info.offset + 8, info.offset + info.size), "stbl");
    const auto boxes = children(movie, table.offset + 8, table.offset + table.size);
    const auto field = [&](const Box& box, std::uint64_t at) {
        if (at + 4 > box.size) malformed();
        return be32(&movie[box.offset + at]);
    };
    if (header.size < 32 || movie[header.offset + 8] != 0) malformed();
    const auto timescale = field(header, 20);
    const auto& sizes_box = only(boxes, "stsz");
    const auto& runs_box = only(boxes, "stsc");
    const auto& chunks_box = only(boxes, "stco");
    const auto fixed = field(sizes_box, 12), count = field(sizes_box, 16);
    if (!count || (!fixed && 20 + 4ull * count > sizes_box.size)) malformed();
    std::vector<std::uint32_t> sizes(count, fixed);
    if (!fixed) for (std::uint32_t i = 0; i < count; ++i) sizes[i] = field(sizes_box, 20 + 4ull * i);
    const auto runs = field(runs_box, 12), chunks = field(chunks_box, 12);
    if (!runs || 16 + 12ull * runs > runs_box.size || !chunks || 16 + 4ull * chunks > chunks_box.size) malformed();

    // Where each frame starts: the encoder's frames must follow one another inside the media data.
    std::vector<std::uint64_t> starts;
    starts.reserve(count);
    for (std::uint32_t chunk = 1, run = 0; chunk <= chunks; ++chunk) {
        while (run + 1 < runs && field(runs_box, 16 + 12ull * (run + 1)) <= chunk) ++run;
        if (field(runs_box, 16 + 12ull * run) > chunk || field(runs_box, 24 + 12ull * run) != 1) malformed();
        auto at = std::uint64_t(field(chunks_box, 12 + 4ull * chunk));
        for (auto n = field(runs_box, 20 + 12ull * run); n; --n) {
            if (starts.size() == count) malformed();
            starts.push_back(at);
            at += sizes[starts.size() - 1];
        }
    }
    if (starts.size() != count) malformed();
    for (std::uint32_t i = 1; i < count; ++i)
        if (starts[i] != starts[i - 1] + sizes[i - 1]) throw std::runtime_error("The encoder wrote non-contiguous AAC frames");
    if (starts.front() < std::uint64_t(old_mdat) + 8 || starts.back() + sizes.back() > std::uint64_t(old_mdat) + mdat_size)
        malformed();

    const std::uint32_t per_chunk = std::max<std::uint32_t>(1, timescale / 2048);
    const std::uint32_t total = (count + per_chunk - 1) / per_chunk, rest = count % per_chunk;
    // Runs of (first chunk, frames, sample description): full chunks, then a shorter last one.
    std::vector<std::uint32_t> layout{0, 1, 1, std::min(count, per_chunk), 1};
    if (rest && total > 1) {
        layout[1] = 2;
        layout.insert(layout.end(), {total, rest, 1});
    }
    std::vector<std::uint32_t> offsets{0, total};
    const std::int64_t delta = std::int64_t(new_mdat) - old_mdat;
    for (std::uint32_t c = 0; c < total; ++c) {
        const auto value = std::int64_t(starts[std::size_t(c) * per_chunk]) + delta;
        if (value < 0 || value > 0xffffffffll) throw std::runtime_error("An AAC chunk offset exceeds 32 bits");
        offsets.push_back(std::uint32_t(value));
    }
    return rebuild(movie, root, {{"stsc", full_box("stsc", layout)}, {"stco", full_box("stco", offsets)}});
}

// Rewrites a finished MPEG-4 file as iTunes lays out AAC files: an M4A file type, the movie
// header, then the media data in half-second chunks.
void movie_header_first(const fs::path& from, const fs::path& to) {
    std::ifstream in(from, std::ios::binary);
    const auto length = fs::file_size(from);
    std::vector<Box> boxes;
    for (std::uint64_t pos = 0; pos < length;) {
        std::uint8_t header[16]{};
        in.seekg(std::streamoff(pos));
        if (!in.read(reinterpret_cast<char*>(header), 8)) throw std::runtime_error("The AAC file is truncated");
        std::uint64_t size = be32(header);
        if (size == 1) {
            if (!in.read(reinterpret_cast<char*>(header + 8), 8)) throw std::runtime_error("The AAC file is truncated");
            size = std::uint64_t(be32(header + 8)) << 32 | be32(header + 12);
        } else if (size == 0) size = length - pos;
        if (size < 8 || pos + size > length) throw std::runtime_error("The AAC file structure is malformed");
        boxes.push_back({std::string(reinterpret_cast<const char*>(header + 4), 4), pos, size});
        pos += size;
    }
    const auto count = [&](const char* kind) {
        return std::count_if(boxes.begin(), boxes.end(), [&](const Box& b) { return b.kind == kind; });
    };
    if (boxes.empty() || boxes.front().kind != "ftyp" || count("ftyp") != 1 || count("moov") != 1 || count("mdat") != 1)
        throw std::runtime_error("The encoder wrote an unexpected AAC file structure");
    const auto read = [&](const Box& box) {
        if (box.size > (64u << 20)) throw std::runtime_error("The AAC movie header is too large");
        Bytes data(std::size_t(box.size));
        in.seekg(std::streamoff(box.offset));
        if (!in.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size())))
            throw std::runtime_error("The AAC file could not be read back");
        return data;
    };
    static constexpr std::uint8_t file_type[32] = {0, 0, 0, 32, 'f', 't', 'y', 'p', 'M', '4', 'A', ' ', 0, 0, 0, 0,
                                                   'M', '4', 'A', ' ', 'm', 'p', '4', '2', 'i', 's', 'o', 'm', 0, 0, 0, 0};
    Bytes head(std::begin(file_type), std::end(file_type));
    const Box* moov = nullptr;
    const Box* mdat = nullptr;
    for (const auto& box : boxes) {
        if (box.kind == "moov") moov = &box;
        else if (box.kind == "mdat") mdat = &box;
        else if (box.kind != "ftyp") {
            const auto data = read(box);
            head.insert(head.end(), data.begin(), data.end());
        }
    }
    const auto encoded = read(*moov);
    // The chunk table's size does not depend on the offsets, so one pass measures the header.
    const auto old_mdat = std::int64_t(mdat->offset);
    const auto measured = interleaved(encoded, old_mdat, mdat->size, mdat->offset).size();
    const auto movie = interleaved(encoded, old_mdat, mdat->size, head.size() + measured);
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(head.data()), std::streamsize(head.size()));
    out.write(reinterpret_cast<const char*>(movie.data()), std::streamsize(movie.size()));
    in.seekg(std::streamoff(mdat->offset));
    std::vector<char> buffer(1 << 20);
    for (std::uint64_t left = mdat->size; left;) {
        const auto n = std::streamsize(std::min<std::uint64_t>(left, buffer.size()));
        if (!in.read(buffer.data(), n)) throw std::runtime_error("The AAC file could not be read back");
        out.write(buffer.data(), n);
        left -= std::uint64_t(n);
    }
    out.close();
    if (!out) throw std::runtime_error("The AAC file could not be written");
}

void check(HRESULT result, const char* what) {
    if (FAILED(result)) {
        char code[16]{};
        std::snprintf(code, sizeof code, "0x%08lx", static_cast<unsigned long>(result));
        throw std::runtime_error(std::string(what) + " (" + code + ")");
    }
}

Com<IMFMediaType> audio_type(const GUID& subtype, UINT32 rate, UINT32 channels) {
    IMFMediaType* raw = nullptr;
    check(MFCreateMediaType(&raw), "Media Foundation could not create a media type");
    Com<IMFMediaType> type(raw);
    type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    type->SetGUID(MF_MT_SUBTYPE, subtype);
    type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, rate);
    type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels);
    return type;
}

void encode_to(const fs::path& source, const fs::path& output, unsigned kbps,
               const std::atomic_bool* cancelled, const std::function<void(double)>& progress) {
    IMFSourceReader* raw_reader = nullptr;
    if (FAILED(MFCreateSourceReaderFromURL(source.c_str(), nullptr, &raw_reader)))
        throw std::runtime_error("Windows could not open this audio for conversion");
    const Com<IMFSourceReader> reader(raw_reader);
    constexpr DWORD audio = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    check(reader->SetStreamSelection(audio, TRUE), "The audio stream cannot be read");
    IMFMediaType* raw_native = nullptr;
    check(reader->GetNativeMediaType(audio, 0, &raw_native), "No readable audio stream");
    const Com<IMFMediaType> native(raw_native);
    UINT32 native_channels = 0;
    native->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &native_channels);
    // Every sample rate field of the AAC files the owner's shuffle played reads 44.1 kHz, even in
    // iTunes' own 48 kHz encodes, so the copies use it; Media Foundation resamples other rates.
    const UINT32 rate = 44100, channels = native_channels == 1 ? 1 : 2;
    auto pcm = audio_type(MFAudioFormat_PCM, rate, channels);
    pcm->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, channels * 2);
    pcm->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, rate * channels * 2);
    pcm->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    check(reader->SetCurrentMediaType(audio, nullptr, pcm.get()), "Windows cannot decode this audio for conversion");
    IMFMediaType* raw_decoded = nullptr;
    check(reader->GetCurrentMediaType(audio, &raw_decoded), "The decoded audio format is unavailable");
    const Com<IMFMediaType> decoded(raw_decoded);
    UINT32 decoded_rate = 0, decoded_channels = 0, decoded_bits = 0;
    decoded->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &decoded_rate);
    decoded->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &decoded_channels);
    decoded->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &decoded_bits);
    if (decoded_rate != rate || decoded_channels != channels || decoded_bits != 16)
        throw std::runtime_error("Windows could not resample this audio for AAC conversion");
    PROPVARIANT length = {};
    std::uint64_t duration = 0;
    if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &length)))
        duration = milliseconds(length) * 10000;

    IMFAttributes* raw_attributes = nullptr;
    check(MFCreateAttributes(&raw_attributes, 4), "Media Foundation could not create writer settings");
    const Com<IMFAttributes> attributes(raw_attributes);
    attributes->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
    attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, FALSE);
    attributes->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
    // The sink's own MF_MPEG4SINK_MOOV_BEFORE_MDAT left a corrupt media data header in tests,
    // so movie_header_first relocates the header after the encoder finishes.
    IMFSinkWriter* raw_writer = nullptr;
    check(MFCreateSinkWriterFromURL(output.c_str(), nullptr, attributes.get(), &raw_writer),
          "Windows could not create the AAC file");
    const Com<IMFSinkWriter> writer(raw_writer);
    auto aac = audio_type(MFAudioFormat_AAC, rate, channels);
    aac->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, kbps * 1000 / 8);
    aac->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
    aac->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29);  // AAC-LC
    DWORD stream = 0;
    check(writer->AddStream(aac.get(), &stream), "Windows' AAC encoder rejected this bit rate");
    check(writer->SetInputMediaType(stream, decoded.get(), nullptr), "Windows' AAC encoder rejected the decoded audio");
    check(writer->BeginWriting(), "The AAC encoder could not start");
    for (;;) {
        if (cancelled && cancelled->load()) throw Cancelled();
        DWORD flags = 0;
        LONGLONG time = 0;
        IMFSample* raw_sample = nullptr;
        check(reader->ReadSample(audio, 0, nullptr, &flags, &time, &raw_sample), "Decoding failed during conversion");
        const Com<IMFSample> sample(raw_sample);
        if (flags & MF_SOURCE_READERF_ERROR) throw std::runtime_error("Decoding failed during conversion");
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)
            throw std::runtime_error("The audio format changes inside the file");
        if (sample) {
            check(writer->WriteSample(stream, sample.get()), "Encoding failed");
            if (progress && duration) progress(std::min(1.0, double(time) / double(duration)));
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        if (flags & MF_SOURCE_READERF_STREAMTICK) writer->SendStreamTick(stream, time);
    }
    check(writer->Finalize(), "The AAC file could not be completed");
}
}  // namespace

void encode_aac(const fs::path& source, const fs::path& output, unsigned kbps,
                const std::atomic_bool* cancelled, const std::function<void(double)>& progress) {
    if (kbps != 96 && kbps != 128 && kbps != 160 && kbps != 192)
        throw std::invalid_argument("Windows' AAC encoder supports 96, 128, 160 and 192 kbit/s");
    const Foundation foundation;
    fs::create_directories(output.parent_path());
    auto partial = output, arranged = output;
    const auto token = wide(file_token().substr(0, 12));
    partial += L"." + token + L".partial";
    arranged += L"." + token + L".arranged";
    try {
        encode_to(source, partial, kbps, cancelled, progress);
        if (cancelled && cancelled->load()) throw Cancelled();
        movie_header_first(partial, arranged);
        fs::remove(partial);
        fs::rename(arranged, output);
    } catch (...) {
        std::error_code ignored;
        fs::remove(partial, ignored);
        fs::remove(arranged, ignored);
        throw;
    }
}

namespace {
const Box* first_box(const std::vector<Box>& boxes, const char* kind) {
    for (const auto& box : boxes)
        if (box.kind == kind) return &box;
    return nullptr;
}

// The iTunSMPB tag iTunes' encoder writes: " 00000000 priming padding length ...", in hex.
bool itunes_gapless(const Bytes& movie, const std::vector<Box>& top, std::uint64_t decodable, MediaInfo& media) {
    const auto* udta = first_box(top, "udta");
    if (!udta) return false;
    const auto* meta = first_box(children(movie, udta->offset + 8, udta->offset + udta->size), "meta");
    if (!meta || meta->size < 12) return false;
    // A full box: version and flags come before its children.
    const auto start = meta->offset + (be32(&movie[meta->offset + 8]) == 0 ? 12 : 8);
    const auto* list = first_box(children(movie, start, meta->offset + meta->size), "ilst");
    if (!list) return false;
    for (const auto& item : children(movie, list->offset + 8, list->offset + list->size)) {
        if (item.kind != "----") continue;
        std::string name, value;
        for (const auto& part : children(movie, item.offset + 8, item.offset + item.size)) {
            const auto text = [&](std::uint64_t skip) {
                return part.size > skip ? std::string(reinterpret_cast<const char*>(&movie[part.offset + skip]),
                                                      std::size_t(part.size - skip)) : std::string();
            };
            if (part.kind == "name") name = text(12);
            else if (part.kind == "data") value = text(16);
        }
        if (name != "iTunSMPB") continue;
        std::vector<std::uint64_t> words;
        for (std::size_t pos = 0; pos < value.size() && words.size() < 4;) {
            pos = value.find_first_not_of(' ', pos);
            if (pos == value.npos) break;
            const auto end = value.find(' ', pos);
            try { words.push_back(std::stoull(value.substr(pos, end - pos), nullptr, 16)); }
            catch (const std::exception&) { return false; }
            pos = end;
        }
        if (words.size() < 4 || !words[3] || words[1] + words[2] + words[3] > decodable ||
            words[1] > 0xffffffffu || words[2] > 0xffffffffu) return false;
        media.pregap = std::uint32_t(words[1]);
        media.postgap = std::uint32_t(words[2]);
        media.samples = words[3];
        return true;
    }
    return false;
}
}  // namespace

void aac_timing(const fs::path& path, MediaInfo& media) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("The AAC file could not be opened to read its sample table");
    const auto length = fs::file_size(path);
    Box moov;
    for (std::uint64_t pos = 0; pos < length;) {
        std::uint8_t header[16]{};
        in.seekg(std::streamoff(pos));
        if (!in.read(reinterpret_cast<char*>(header), 8)) break;
        std::uint64_t size = be32(header);
        if (size == 1) {
            if (!in.read(reinterpret_cast<char*>(header + 8), 8)) break;
            size = std::uint64_t(be32(header + 8)) << 32 | be32(header + 12);
        } else if (size == 0) size = length - pos;
        if (size < 8 || pos + size > length) break;
        if (std::string(reinterpret_cast<const char*>(header + 4), 4) == "moov") {
            moov = {"moov", pos, size};
            break;
        }
        pos += size;
    }
    if (moov.kind.empty() || moov.size > (64u << 20)) throw std::runtime_error("The AAC file has no readable movie header");
    Bytes movie(std::size_t(moov.size));
    in.seekg(std::streamoff(moov.offset));
    if (!in.read(reinterpret_cast<char*>(movie.data()), std::streamsize(movie.size())))
        throw std::runtime_error("The AAC movie header could not be read");
    const auto inside = [&](const Box& box) { return children(movie, box.offset + 8, box.offset + box.size); };
    const auto top = inside({"moov", 0, movie.size()});
    const auto require_box = [](const Box* box) -> const Box& {
        if (!box) malformed();
        return *box;
    };
    const auto& track = require_box(first_box(top, "trak"));
    const auto& mdia = require_box(first_box(inside(track), "mdia"));
    const auto media_boxes = inside(mdia);
    const auto& mdhd = require_box(first_box(media_boxes, "mdhd"));
    const auto& minf = require_box(first_box(media_boxes, "minf"));
    const auto& stbl = require_box(first_box(inside(minf), "stbl"));
    const auto table = inside(stbl);
    const auto& stsz = require_box(first_box(table, "stsz"));
    const auto& stts = require_box(first_box(table, "stts"));
    const auto field = [&](const Box& box, std::uint64_t at) {
        if (at + 4 > box.size) malformed();
        return be32(&movie[box.offset + at]);
    };
    const auto timescale = field(mdhd, movie[mdhd.offset + 8] == 1 ? 28 : 20);
    const auto frames = field(stsz, 16);
    // The frame length is the usual sample delta: 1,024 for AAC-LC, 2,048 for HE-AAC at the
    // output rate. Windows' encoder writes a few odd deltas, which do not change the frames.
    std::map<std::uint32_t, std::uint64_t> deltas;
    const auto entries = field(stts, 12);
    if (16 + 8ull * entries > stts.size) malformed();
    for (std::uint32_t i = 0; i < entries; ++i) deltas[field(stts, 20 + 8ull * i)] += field(stts, 16 + 8ull * i);
    if (!timescale || !frames || deltas.empty()) malformed();
    const auto frame = std::max_element(deltas.begin(), deltas.end(),
                                        [](const auto& a, const auto& b) { return a.second < b.second; })->first;
    const auto decodable = std::uint64_t(frames) * frame;
    bool tagged = false;
    try { tagged = itunes_gapless(movie, top, decodable, media); }
    catch (const std::exception&) {}  // A damaged tag is ignored, like any other tag.
    if (!tagged) {
        // iTunes' record for an AAC file without gapless data: priming 2112, and every sample up
        // to the last frame. iTunes splits the tail into samples and padding by a measure that is
        // not visible in the file; the sum and the stop time are the same.
        media.pregap = decodable > 2112 ? 2112 : 0;
        media.postgap = 0;
        media.samples = decodable - media.pregap;
    }
    const auto stop = (media.samples + media.postgap) * 1000 / timescale;
    if (!stop || stop > 0xffffffffu) malformed();
    media.milliseconds = unsigned(stop);
}

bool media_extension(const fs::path& path) {
    const auto ext = lower(path.extension().u8string());
    return ext == ".mp3" || ext == ".m4a" || ext == ".mp4";
}

Tags embedded_tags(const fs::path& path) {
    Tags tags;
    IPropertyStore* store = nullptr;
    if (SUCCEEDED(SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&store)))) {
        const Com<IPropertyStore> properties(store);
        tags.title = property(store, PKEY_Title);
        tags.artist = property(store, PKEY_Music_Artist);
        tags.album = property(store, PKEY_Music_AlbumTitle);
        tags.track = integer_property(store, PKEY_Music_TrackNumber);
        const auto disc = property(store, PKEY_Music_PartOfSet);
        if (!disc.empty()) {
            try { tags.disc = std::stoul(disc); }
            catch (const std::exception&) {}
        }
    }
    if (tags.title.empty()) tags.title = path.stem().u8string();
    return tags;
}

MediaInfo inspect_media(const fs::path& path) {
    if (!media_extension(path)) throw std::runtime_error("Unsupported format. Choose MP3 or AAC in an MP4 container.");
    const Foundation foundation;
    IMFSourceReader* raw = nullptr;
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &raw)))
        throw std::runtime_error("Windows could not open this audio. It may be damaged, unsupported or protected.");
    const Com<IMFSourceReader> reader(raw);
    PROPVARIANT protection = {};
    if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_FIRST_AUDIO_STREAM, MF_SD_PROTECTED, &protection))) {
        const bool protected_file = (protection.vt == VT_BOOL && protection.boolVal) ||
            (protection.vt == VT_UI4 && protection.ulVal);
        PropVariantClear(&protection);
        if (protected_file) throw std::runtime_error("DRM-protected media is unsupported");
    }
    IMFMediaType* video = nullptr;
    if (SUCCEEDED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &video))) {
        video->Release();
        throw std::runtime_error("Video files are unsupported");
    }
    IMFMediaType* type = nullptr;
    if (FAILED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &type)))
        throw std::runtime_error("No readable audio stream");
    const Com<IMFMediaType> media(type);
    GUID codec = {};
    type->GetGUID(MF_MT_SUBTYPE, &codec);
    MediaInfo info;
    if (IsEqualGUID(codec, MFAudioFormat_MP3)) info.kind = 1;
    else if (IsEqualGUID(codec, MFAudioFormat_AAC)) info.kind = 2;
    else throw std::runtime_error("The audio codec is neither MP3 nor AAC");
    const bool mp3_extension = lower(path.extension().u8string()) == ".mp3";
    if (mp3_extension != (info.kind == 1)) throw std::runtime_error("The audio container does not match the codec");

    UINT32 channels = 0, bytes_per_second = 0, rate = 0;
    type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
    type->GetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &bytes_per_second);
    type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
    if (channels < 1 || channels > 2 || rate < 8000 || rate > 48000 || bytes_per_second > 41000)
        throw std::runtime_error("Audio settings exceed the tested shuffle format limits");
    if (info.kind == 2) {
        UINT32 payload = 0;
        if (SUCCEEDED(type->GetUINT32(MF_MT_AAC_PAYLOAD_TYPE, &payload)) && payload != 0)
            throw std::runtime_error("Raw AAC transport streams are unsupported");
        UINT32 blob_length = 0;
        if (SUCCEEDED(type->GetBlobSize(MF_MT_USER_DATA, &blob_length)) && blob_length >= 14 && blob_length < 4096) {
            Bytes config(blob_length);
            if (SUCCEEDED(type->GetBlob(MF_MT_USER_DATA, config.data(), blob_length, nullptr))) {
                const auto object_type = config[12] >> 3;
                if (object_type != 2 && object_type != 5 && object_type != 29)
                    throw std::runtime_error("The AAC profile is unsupported");
            }
        }
    }
    PROPVARIANT duration = {};
    if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &duration)))
        info.milliseconds = unsigned(std::min<std::uint64_t>(milliseconds(duration), 0xffffffffu));
    if (!info.milliseconds) throw std::runtime_error("No playable audio duration was reported");
    info.bitrate = bytes_per_second * 8 / 1000;
    info.rate = rate;
    return info;
}

Playback::~Playback() { stop(); }

void Playback::play(const fs::path& path) {
    stop();
    if (FAILED(MFPCreateMediaPlayer(path.c_str(), TRUE, MFP_OPTION_NONE, nullptr, nullptr, &player)))
        throw std::runtime_error("Windows playback could not open the track");
}

void Playback::toggle() {
    if (!player) return;
    const HRESULT result = playing() ? player->Pause() : player->Play();
    if (FAILED(result)) throw std::runtime_error("Windows playback could not change state");
}

void Playback::stop() {
    if (!player) return;
    player->Shutdown();
    player->Release();
    player = nullptr;
}

void Playback::seek(std::uint64_t time) {
    if (!player) return;
    PROPVARIANT v = {};
    v.vt = VT_I8;
    v.hVal.QuadPart = LONGLONG(std::min(time, duration()) * 10000);
    if (FAILED(player->SetPosition(MFP_POSITIONTYPE_100NS, &v)))
        throw std::runtime_error("The current audio does not support seeking yet");
}

bool Playback::active() const { return player != nullptr; }
bool Playback::playing() const {
    MFP_MEDIAPLAYER_STATE state = MFP_MEDIAPLAYER_STATE_EMPTY;
    return player && SUCCEEDED(player->GetState(&state)) && state == MFP_MEDIAPLAYER_STATE_PLAYING;
}
std::uint64_t Playback::position() const {
    PROPVARIANT v = {};
    return player && SUCCEEDED(player->GetPosition(MFP_POSITIONTYPE_100NS, &v)) ? milliseconds(v) : 0;
}
std::uint64_t Playback::duration() const {
    PROPVARIANT v = {};
    return player && SUCCEEDED(player->GetDuration(MFP_POSITIONTYPE_100NS, &v)) ? milliseconds(v) : 0;
}
}  // namespace ipod
