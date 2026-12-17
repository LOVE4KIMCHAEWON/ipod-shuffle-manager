#pragma once

#include "core.h"
#include <mfplay.h>

#include <atomic>
#include <functional>

namespace ipod {

bool media_extension(const fs::path& path);
Tags embedded_tags(const fs::path& path);
MediaInfo inspect_media(const fs::path& path);

// Fills media.pregap, postgap, samples and milliseconds of an AAC file as iTunes describes it on
// the shuffle, from the MP4 sample table alone (only the movie header is read):
// - with an iTunSMPB tag: its priming, padding and original length;
// - otherwise: priming 2112, and playable samples up to the last frame (frames x frame length),
//   so pregap + samples + postgap equals the decodable length;
// - milliseconds = (samples + postgap) / rate, iTunes' stop time.
// The duration in the movie header is not used: Windows' encoder writes one frame 485 samples
// too long there, and a record that promised those samples was not played by the firmware.
void aac_timing(const fs::path& path, MediaInfo& media);

// Encodes the first audio stream of source into an AAC-LC M4A at kbps (96, 128, 160 or 192)
// with Windows' Media Foundation encoder, 44.1 or 48 kHz, mono or stereo, the movie header
// before the media data. Writes output atomically. progress receives the decoded fraction.
// Throws Cancelled when *cancelled becomes true; no partial file remains.
void encode_aac(const fs::path& source, const fs::path& output, unsigned kbps,
                const std::atomic_bool* cancelled = nullptr, const std::function<void(double)>& progress = {});

class Playback {
public:
    Playback() = default;
    ~Playback();
    Playback(const Playback&) = delete;
    void play(const fs::path& path);
    void toggle();
    void stop();
    void seek(std::uint64_t milliseconds);
    bool active() const;
    bool playing() const;
    std::uint64_t position() const;
    std::uint64_t duration() const;
private:
    IMFPMediaPlayer* player = nullptr;
};

}  // namespace ipod
