"""Independently check that a full playlist rebuild kept an iTunes-written iTunesDB intact.

Usage: python -I -B tests/check_shuffle_rebuild.py BEFORE_iTunesDB AFTER_iTunesDB
"""

from pathlib import Path
import struct
import sys


def number(blob, offset, kind="I"):
    return struct.unpack_from("<" + kind, blob, offset)[0]


def sections(blob):
    result, cursor = [], number(blob, 4)
    while cursor < len(blob):
        assert blob[cursor:cursor + 4] == b"mhsd"
        size, kind = number(blob, cursor + 8), number(blob, cursor + 12)
        result.append((kind, blob[cursor:cursor + size]))
        cursor += size
    assert cursor == len(blob) == number(blob, 8)
    return result


def items(section):
    pos, result = 96 + number(section, 100), []
    for _ in range(number(section, 104)):
        result.append(section[pos:pos + number(section, pos + 8)])
        pos += number(section, pos + 8)
    assert pos == len(section)
    return result


def children(record):
    """Returns (mhod list, end offset of the mhods)."""
    pos, result = number(record, 4), []
    for _ in range(number(record, 12)):
        assert record[pos:pos + 4] == b"mhod"
        result.append(record[pos:pos + number(record, pos + 8)])
        pos += number(record, pos + 8)
    return result, pos


def text(record, kind):
    for child in children(record)[0]:
        if number(child, 12) == kind and number(child, 24) == 1:
            return child[40:40 + number(child, 28)].decode("utf-16-le")
    return ""


def members(playlist):
    pos, result = children(playlist)[1], []
    for _ in range(number(playlist, 16)):
        member = playlist[pos:pos + number(playlist, pos + 8)]
        assert member[:4] == b"mhip" and number(member, 12) == 1
        mark = number(member, 4)
        assert member[mark:mark + 4] == b"mhod" and number(member, mark + 12) == 100
        result.append((number(member, 20), number(member, 24), number(member, mark + 24)))
        pos += len(member)
    assert pos == len(playlist)
    return result


def main(before_path, after_path):
    before, after = before_path.read_bytes(), after_path.read_bytes()
    assert before[:8] == after[:8] and before[12:244] == after[12:244], "database header changed"
    old, new = sections(before), sections(after)
    assert [k for k, _ in old] == [k for k, _ in new], "section kinds or order changed"
    old_by, new_by = dict(old), dict(new)
    for kind in old_by.keys() - {1, 2, 3, 4}:
        assert old_by[kind] == new_by[kind], f"auxiliary section {kind} changed"

    old_tracks = {number(t, 112, "Q"): t for t in items(old_by[1])}
    tracks = items(new_by[1])
    numeric = {number(t, 16) for t in tracks}
    assert len(numeric) == len(tracks), "repeated numeric track IDs"
    kept = rewritten = added = 0
    for t in tracks:
        previous = old_tracks.get(number(t, 112, "Q"))
        if previous is None:
            added += 1
        elif previous == t:
            kept += 1
        else:
            rewritten += 1
            assert number(previous, 16) == number(t, 16), "a retained track changed its numeric ID"

    old_albums = {number(a, 16): a for a in items(old_by[4])}
    albums = {number(a, 16): a for a in items(new_by[4])}
    assert len(albums) == number(new_by[4], 104), "repeated album IDs"
    links = {number(t, 288) for t in tracks}
    assert links == set(albums), "album list and track album links disagree"
    for album_id, album in albums.items():
        if album_id in old_albums:
            assert old_albums[album_id] == album, "a retained album record changed"
    for t in tracks:
        album = albums[number(t, 288)]
        if number(t, 112, "Q") not in old_tracks or old_tracks[number(t, 112, "Q")] != t:
            assert (text(album, 200), text(album, 201)) == (text(t, 3), text(t, 4)), "a new album link is wrong"

    assert new_by[2][16:] == new_by[3][16:], "the two playlist tables differ"
    old_lists = {number(p, 28, "Q") if not p[20] else "master": p for p in items(old_by[2])}
    member_ids, retained = set(), 0
    for p in items(new_by[2]):
        key = "master" if p[20] else number(p, 28, "Q")
        previous = old_lists.get(key)
        if previous is not None and text(previous, 1) == text(p, 1):
            head, old_head = bytearray(p[:children(p)[1]]), bytearray(previous[:children(previous)[1]])
            for offset in (8, 16):
                struct.pack_into("<I", head, offset, 0)
                struct.pack_into("<I", old_head, offset, 0)
            assert head == old_head, "a retained playlist lost its settings"
            retained += 1
        entries = members(p)
        for member, track, position in entries:
            assert track in numeric, "a playlist member references a missing track"
            assert member not in member_ids, "repeated playlist member ID"
            member_ids.add(member)
        positions = [position for _, _, position in entries]
        assert positions == sorted(positions), "playlist positions are not in file order"
    print(f"Sections {[k for k, _ in new]} in the original order; auxiliary sections "
          f"{sorted(old_by.keys() - {1, 2, 3, 4})} and the header are unchanged")
    print(f"Tracks: {kept} kept byte for byte, {rewritten} rewritten, {added} new; "
          f"albums: {len(albums)} linked, {len(set(albums) & set(old_albums))} kept from {len(old_albums)}")
    print(f"Playlists: {number(new_by[2], 104)} in both tables, {retained} kept their settings; "
          f"{len(member_ids)} unique members")


if __name__ == "__main__":
    main(*(Path(arg) for arg in sys.argv[1:]))
