"""Check the copied Phase 0.1 device sample and the Phase 0 synthetic fixture."""

from collections import Counter
from pathlib import Path
import struct
import sys


def number(data, offset, kind="I"):
    return struct.unpack_from("<" + kind, data, offset)[0]


def offsets(data, start, count):
    return struct.unpack_from(f"<{count}I", data, start)


def check_sd(path):
    data = path.read_bytes()
    assert data[:4] == b"bdhs" and number(data, 8) == 64
    tracks, playlists = offsets(data, 12, 2)
    track_header, playlist_header = offsets(data, 36, 2)
    assert 64 == track_header < playlist_header < len(data)
    assert data[track_header:track_header + 4] == b"hths"
    assert data[playlist_header:playlist_header + 4] == b"hphs"
    assert number(data, track_header + 4) == 20 + 4 * tracks
    assert number(data, track_header + 8) == tracks
    assert number(data, playlist_header + 8) == playlists

    track_ids = []
    pos = track_header + number(data, track_header + 4)
    for entry in offsets(data, track_header + 20, tracks):
        assert entry == pos and pos + 372 <= playlist_header
        assert data[pos:pos + 4] == b"rths" and number(data, pos + 4) == 372
        track_ids.append(number(data, pos + 0x148, "Q"))
        pos += 372
    assert pos == playlist_header

    list_header_length = number(data, playlist_header + 4)
    pos = playlist_header + list_header_length
    index_start = pos - 4 * playlists
    assert playlist_header + 20 <= index_start <= pos <= len(data)
    memberships = {}
    list_kinds = Counter()
    for entry in offsets(data, index_start, playlists):
        assert entry == pos and pos + 44 <= len(data)
        assert data[pos:pos + 4] == b"lphs"
        length, items = offsets(data, pos + 4, 2)
        assert length == 44 + 4 * items and pos + length <= len(data)
        entries = offsets(data, pos + 44, items)
        assert all(i < tracks for i in entries)
        list_kinds[number(data, pos + 24)] += 1
        memberships[number(data, pos + 16, "Q")] = tuple(track_ids[i] for i in entries)
        pos += length
    assert pos == len(data)
    print(f"{path.name}: {len(data)} bytes, version {number(data, 4):#010x}, {tracks} tracks, {playlists} lists")
    print(f"HPHS {list_header_length} bytes, index at header+{index_start - playlist_header}, list types {dict(list_kinds)}")
    return set(track_ids), set(memberships)


def check_wav(path):
    data = path.read_bytes()
    assert data[:4] == b"RIFF" and data[8:12] == b"WAVE" and number(data, 4) + 8 == len(data)
    pos = 12
    fmt = None
    chunks = {}
    while pos < len(data):
        tag, size = struct.unpack_from("<4sI", data, pos)
        assert pos + 8 + size <= len(data)
        chunks[tag.decode("ascii")] = size
        if tag == b"fmt ":
            fmt = struct.unpack_from("<HHIIHH", data, pos + 8)
        pos += 8 + size + (size & 1)
    assert fmt and fmt[0] == 1 and pos == len(data)
    print(f"{path.parent.name}: PCM {fmt[1]} channel(s), {fmt[2]} Hz, {fmt[5]} bits, chunks {chunks}")


if __name__ == "__main__":
    directory = Path(sys.argv[1])
    track_ids, playlist_ids = check_sd(directory / "iTunesSD")
    keyed_groups = {"Tracks": track_ids, "Playlists": playlist_ids}
    for sample in sorted(directory.glob("*/*.wav")):
        check_wav(sample)
        ids = keyed_groups.get(sample.parent.name)
        if ids is not None:
            assert len(sample.stem) == 16 and int(sample.stem, 16) in ids
            print(f"{sample.parent.name}: WAV stem matches a database ID")
