"""Check original VoiceOver cache associations and PCM without writing files."""

from collections import Counter
from hashlib import sha256
from pathlib import Path
import re
import struct
import sys
import wave


def uint(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def database_ids(path):
    data = path.read_bytes()
    assert data[:4] == b"bdhs"
    track_count, playlist_count = struct.unpack_from("<II", data, 12)
    tracks, lists = struct.unpack_from("<II", data, 36)
    assert data[tracks:tracks + 4] == b"hths" and data[lists:lists + 4] == b"hphs"
    list_index = lists + uint(data, lists + 4) - 4 * playlist_count
    ids = {}
    for group, off, count, tag, dbid_offset in (
        ("Tracks", tracks + 20, track_count, b"rths", 0x148),
        ("Playlists", list_index, playlist_count, b"lphs", 16),
    ):
        records = struct.unpack_from(f"<{count}I", data, off)
        assert all(data[o:o + 4] == tag for o in records)
        ids[group] = {struct.unpack_from("<Q", data, o + dbid_offset)[0] for o in records}
    return ids


def inspect_group(directory, expected_ids):
    formats = Counter()
    contents = Counter()
    actual_ids = set()
    nonsilent = 0
    bytes_total = 0
    for path in sorted(directory.glob("*.wav")):
        bytes_total += path.stat().st_size
        with wave.open(str(path), "rb") as clip:
            fmt = (clip.getframerate(), clip.getsampwidth() * 8, clip.getnchannels())
            frames = clip.getnframes()
            pcm = clip.readframes(frames)
            assert frames > 0 and len(pcm) == frames * clip.getsampwidth() * clip.getnchannels()
        formats[fmt] += 1
        contents[(fmt, sha256(pcm).digest())] += 1
        nonsilent += any(pcm)
        if expected_ids is not None:
            assert re.fullmatch(r"[0-9a-fA-F]{16}", path.stem)
            actual_ids.add(int(path.stem, 16))

    print(f"{directory.name}: {sum(formats.values())} WAVs, {nonsilent} non-silent, {bytes_total} file bytes")
    print(f"  (Hz, bits, channels): {dict(formats)}; exact duplicate PCM groups: {sum(n > 1 for n in contents.values())}")
    if expected_ids is not None:
        print(f"  {len(actual_ids & expected_ids)} matching IDs, {len(actual_ids - expected_ids)} orphans, "
              f"{len(expected_ids - actual_ids)} database IDs without a named file")


if __name__ == "__main__":
    ids = database_ids(Path(sys.argv[1]))
    speakable = Path(sys.argv[2])
    for group in ("Tracks", "Playlists", "Messages", "System"):
        inspect_group(speakable / group, ids.get(group))
