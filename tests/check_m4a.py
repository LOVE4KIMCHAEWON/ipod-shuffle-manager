"""Independent structure check of AAC files written for the iPod shuffle (4th generation).

Usage: python -I -B tests/check_m4a.py FILE [FILE ...]

Reports the top-level box order, brands, the AAC-LC decoder configuration, sample tables and
the payload bit rate, and fails when a file is not a single-track AAC-LC M4A that the shuffle
plays: MPEG-4 audio object type 2, 8-48 kHz, mono or stereo, 16-bit sample entry, payload at
most 320 kbit/s, and the movie header before the media data.
"""
import struct
import sys

CONTAINERS = {b"moov", b"trak", b"mdia", b"minf", b"stbl", b"udta", b"edts", b"dinf"}
RATES = [96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350]


def boxes(data, start, end):
    pos = start
    while pos + 8 <= end:
        size, kind = struct.unpack(">I4s", data[pos:pos + 8])
        header = 8
        if size == 1:
            size = struct.unpack(">Q", data[pos + 8:pos + 16])[0]
            header = 16
        elif size == 0:
            size = end - pos
        if size < header or pos + size > end:
            raise ValueError(f"bad box {kind!r} at {pos}")
        yield kind, pos, pos + header, pos + size
        pos += size
    if pos != end:
        raise ValueError(f"trailing bytes at {pos}")


def find(data, start, end, path):
    for kind, _, body, stop in boxes(data, start, end):
        if kind == path[0]:
            return (body, stop) if len(path) == 1 else find(data, body, stop, path[1:])
    return None


def descriptor(data, pos):
    tag = data[pos]
    pos += 1
    length = 0
    for _ in range(4):
        b = data[pos]
        pos += 1
        length = (length << 7) | (b & 0x7F)
        if not b & 0x80:
            break
    return tag, pos, pos + length


def check(path):
    data = open(path, "rb").read()
    top = [(k.decode("latin-1"), s, e) for k, s, _, e in boxes(data, 0, len(data))]
    order = [k for k, _, _ in top]
    problems = []
    ftyp = find(data, 0, len(data), [b"ftyp"])
    brands = []
    if ftyp:
        body, stop = ftyp
        brands = [data[body:body + 4].decode("latin-1")] + [
            data[p:p + 4].decode("latin-1") for p in range(body + 8, stop, 4)]
    if "moov" not in order or "mdat" not in order:
        problems.append("missing moov or mdat")
    elif order.index("moov") > order.index("mdat"):
        problems.append("moov after mdat")
    traks = [1 for k, _, _, _ in boxes(data, *find(data, 0, len(data), [b"moov"])) if k == b"trak"]
    if len(traks) != 1:
        problems.append(f"{len(traks)} tracks")
    mdhd = find(data, 0, len(data), [b"moov", b"trak", b"mdia", b"mdhd"])
    version = data[mdhd[0]]
    if version == 1:
        timescale, duration = struct.unpack(">IQ", data[mdhd[0] + 20:mdhd[0] + 32])
    else:
        timescale, duration = struct.unpack(">II", data[mdhd[0] + 12:mdhd[0] + 20])
    hdlr = find(data, 0, len(data), [b"moov", b"trak", b"mdia", b"hdlr"])
    handler = data[hdlr[0] + 8:hdlr[0] + 12]
    stbl = find(data, 0, len(data), [b"moov", b"trak", b"mdia", b"minf", b"stbl"])
    stsd = find(data, stbl[0], stbl[1], [b"stsd"])
    entry = stsd[0] + 8
    entry_size, entry_kind = struct.unpack(">I4s", data[entry:entry + 8])
    channels, sample_size = struct.unpack(">HH", data[entry + 24:entry + 28])
    entry_rate = struct.unpack(">I", data[entry + 32:entry + 36])[0] >> 16
    esds = find(data, entry + 36, entry + entry_size, [b"esds"])
    tag, pos, stop = descriptor(data, esds[0] + 4)
    pos += 3  # ES_ID, flags
    tag, pos, stop = descriptor(data, pos)
    object_type = data[pos]
    max_rate, avg_rate = struct.unpack(">II", data[pos + 5:pos + 13])
    tag, dsi, dsi_end = descriptor(data, pos + 13)
    config = int.from_bytes(data[dsi:dsi + 2], "big")
    audio_object = config >> 11
    rate_index = (config >> 7) & 0xF
    channel_config = (config >> 3) & 0xF
    stsz = find(data, stbl[0], stbl[1], [b"stsz"])
    fixed, count = struct.unpack(">II", data[stsz[0] + 4:stsz[0] + 12])
    sizes = [fixed] * count if fixed else list(struct.unpack(f">{count}I", data[stsz[0] + 12:stsz[0] + 12 + 4 * count]))
    payload = sum(sizes)
    seconds = duration / timescale if timescale else 0
    kbps = payload * 8 / seconds / 1000 if seconds else 0
    rate = RATES[rate_index] if rate_index < len(RATES) else 0
    if handler != b"soun":
        problems.append(f"handler {handler!r}")
    if entry_kind != b"mp4a":
        problems.append(f"sample entry {entry_kind!r}")
    if object_type != 0x40 or audio_object != 2:
        problems.append(f"not AAC-LC (object 0x{object_type:02x}, audio object {audio_object})")
    if rate not in (8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000) or rate != entry_rate:
        problems.append(f"sample rate {rate}/{entry_rate}")
    if channel_config not in (1, 2) or channels != channel_config:
        problems.append(f"channels {channel_config}/{channels}")
    if sample_size != 16:
        problems.append(f"sample size {sample_size}")
    if kbps > 320:
        problems.append(f"payload {kbps:.0f} kbit/s")
    print(f"{path}\n  boxes {' '.join(order)}  brands {' '.join(brands)}\n"
          f"  AAC object {audio_object} {rate} Hz {channel_config} ch, sample entry {channels} ch {sample_size}-bit\n"
          f"  {seconds:.3f} s, {count} frames, payload {payload} bytes = {kbps:.1f} kbit/s; "
          f"esds avg {avg_rate / 1000:.0f} max {max_rate / 1000:.0f} kbit/s; file {len(data)} bytes")
    if problems:
        print("  FAIL: " + "; ".join(problems))
    return not problems


if __name__ == "__main__":
    ok = all([check(p) for p in sys.argv[1:]])
    print("PASSED" if ok else "FAILED")
    sys.exit(0 if ok else 1)
