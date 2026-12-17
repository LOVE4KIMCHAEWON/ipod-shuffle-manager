"""Independently check an append preview against the original backup."""

import hashlib
import json
from pathlib import Path
import struct
import sys
import wave


def number(blob, offset, kind="I"):
    return struct.unpack_from("<" + kind, blob, offset)[0]


def sized_records(blob, start, offsets):
    return [blob[pos:pos + number(blob, pos + start)] for pos in offsets]


def playback(blob):
    track_table, playlist_table = struct.unpack_from("<II", blob, 36)
    tracks, lists = struct.unpack_from("<II", blob, 12)
    track_offsets = struct.unpack_from(f"<{tracks}I", blob, track_table + 20)
    list_start = playlist_table + number(blob, playlist_table + 4) - lists * 4
    list_offsets = struct.unpack_from(f"<{lists}I", blob, list_start)
    return sized_records(blob, 4, track_offsets), sized_records(blob, 4, list_offsets)


def companion_sections(blob):
    result = {}
    cursor = number(blob, 4)
    while cursor < len(blob):
        size, kind = struct.unpack_from("<II", blob, cursor + 8)
        assert kind not in result
        result[kind] = blob[cursor:cursor + size]
        cursor += size
    assert cursor == len(blob)
    return result


def digest(data):
    return hashlib.sha256(data).hexdigest()


def main(root, manifest):
    preview = json.loads(manifest.read_text(encoding="utf-8"))
    files = {item["path"]: item for item in preview["files"]}
    db_names = ("iTunesSD", "iTunesDB", "iTunesStats")
    required = {f"iPod_Control/iTunes/{name}" for name in db_names}
    assert len(files) == 5 and required <= files.keys() and preview["tracks_to_add"] == 1
    for rel, item in files.items():
        before = root / rel
        after = Path(item["stage"]).read_bytes()
        assert len(after) == item["after_bytes"] and digest(after) == item["after_sha256"]
        if rel in required:
            old = before.read_bytes()
            assert len(old) == item["before_bytes"] and digest(old) == item["before_sha256"]
        else:
            assert not before.exists() and before.parent.is_dir() and not item["before_sha256"]

    before, after = {}, {}
    for name in db_names:
        rel = f"iPod_Control/iTunes/{name}"
        before[name] = (root / rel).read_bytes()
        after[name] = Path(files[rel]["stage"]).read_bytes()

    original_tracks, original_lists = playback(before["iTunesSD"])
    tracks, lists = playback(after["iTunesSD"])
    assert len(tracks) == len(original_tracks) + 1 and tracks[:-1] == original_tracks
    assert lists[1:] == original_lists[1:]
    master = bytearray(original_lists[0])
    struct.pack_into("<III", master, 4, len(master) + 4, len(original_tracks) + 1, len(original_tracks) + 1)
    assert lists[0] == master + struct.pack("<I", len(original_tracks))
    identifier = number(tracks[-1], 328, "Q")
    music = tracks[-1][24:280].split(bytes(1), 1)[0][1:].decode("utf-8")
    voice = f"iPod_Control/Speakable/Tracks/{identifier:016x}.wav"
    assert {music, voice} == files.keys() - required
    with wave.open(files[voice]["stage"], "rb") as audio:
        assert (audio.getframerate(), audio.getsampwidth(), audio.getnchannels()) == (22050, 2, 1)
        assert any(audio.readframes(audio.getnframes()))

    old_sections, new_sections = map(companion_sections, (before["iTunesDB"], after["iTunesDB"]))
    assert old_sections.keys() == new_sections.keys()
    for kind in old_sections.keys() - {1, 2, 3}:
        assert old_sections[kind] == new_sections[kind]
    old_table, table = old_sections[1], new_sections[1]
    assert number(table, 104) == number(old_table, 104) + 1 and table[108:len(old_table)] == old_table[108:]
    assert table[len(old_table):len(old_table) + 4] == b"mhit"
    assert number(table, len(old_table) + 112, "Q") == identifier
    numeric = number(table, len(old_table) + 16)
    for kind in (2, 3):
        source, dest = old_sections[kind], new_sections[kind]
        start = 96 + number(source, 100)
        old_end = start + number(source, start + 8)
        new_end = start + number(dest, start + 8)
        previous = bytearray(source[start:old_end])
        struct.pack_into("<I", previous, 8, new_end - start)
        struct.pack_into("<I", previous, 16, number(previous, 16) + 1)
        assert dest[start:old_end] == previous and source[old_end:] == dest[new_end:]
        assert dest[old_end:old_end + 4] == b"mhip" and number(dest, old_end + 24) == numeric
        assert old_end + number(dest, old_end + 8) == new_end

    stats = bytearray(before["iTunesStats"])
    struct.pack_into("<I", stats, 0, len(tracks))
    assert after["iTunesStats"] == stats + struct.pack("<I", 32) + bytes(28)
    print(f"Verified {len(original_tracks)} old track records, {len(original_lists)-1} unchanged playlists "
          f"and preserved companion sections {sorted(old_sections.keys() - {1, 2, 3})}")
    print(f"New audio and non-silent VoiceOver are both linked to track {identifier:016x}")


if __name__ == "__main__":
    main(*(Path(arg) for arg in sys.argv[1:]))
