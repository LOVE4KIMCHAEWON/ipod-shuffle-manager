"""Independent readers for the iPod shuffle's Apple database files, from raw bytes.

Written for the behavioural study in this folder. Nothing is shared with the application's
parsers. Only positions that iTunes' own output has confirmed are named (see ../FIELDS.md);
every other byte stays raw, so a diff shows it without interpretation."""
import struct
from pathlib import Path

LISTS = {b"mhlt", b"mhlp", b"mhla", b"mhli"}  # tag, header length, item count; items follow


def u32(d, o):
    return struct.unpack_from("<I", d, o)[0]


class Chunk:
    __slots__ = ("tag", "offset", "hlen", "total", "header", "body", "children")

    def __init__(self, tag, offset, hlen, total, header, body, children):
        self.tag, self.offset, self.hlen, self.total = tag, offset, hlen, total
        self.header, self.body, self.children = header, body, children


def parse_chunk(d, pos):
    tag, hlen, third = d[pos:pos + 4], u32(d, pos + 4), u32(d, pos + 8)
    header = d[pos:pos + hlen]
    if tag in LISTS:
        children, p = [], pos + hlen
        for _ in range(third):
            c = parse_chunk(d, p)
            children.append(c)
            p += c.total
        return Chunk(tag, pos, hlen, p - pos, header, b"", children)
    if tag == b"mhod":
        return Chunk(tag, pos, hlen, third, header, d[pos + hlen:pos + third], [])
    children, p = [], pos + hlen
    while p + 12 <= pos + third and d[p:p + 2] == b"mh":
        c = parse_chunk(d, p)
        children.append(c)
        p += c.total
    return Chunk(tag, pos, hlen, third, header, d[p:pos + third], children)


def mhod_type(c):
    return u32(c.header, 12)


def mhod_text(c):
    """Strings (types below 50): position, byte length, two words, then UTF-16LE text."""
    if mhod_type(c) >= 50 or len(c.body) < 16:
        return None
    n = u32(c.body, 4)
    return c.body[16:16 + n].decode("utf-16-le", "replace")


def read_itunesdb(path):
    d = Path(path).read_bytes()
    root = parse_chunk(d, 0)
    assert root.tag == b"mhbd" and root.total == len(d), "unexpected iTunesDB framing"
    return root


def flatten_itunesdb(root):
    """{key: chunk}. Tracks by 64-bit ID (mhit+0x70), playlists by ID (mhyp+0x1C) inside their
    dataset (mhsd type), playlist items by position, mhods by type and occurrence."""
    out, uid_to_dbid = {}, {}
    for sd in root.children:
        st = u32(sd.header, 12)
        out[("mhsd", st)] = sd
        for lst in sd.children:
            out[("list", st, lst.tag.decode())] = lst
            for i, item in enumerate(lst.children):
                if item.tag == b"mhit":
                    key = ("mhit", item.header[0x70:0x78].hex())
                    uid_to_dbid[u32(item.header, 0x10)] = item.header[0x70:0x78].hex()
                elif item.tag == b"mhyp":
                    key = ("mhyp", st, item.header[0x1C:0x24].hex())
                else:
                    key = (item.tag.decode(), st, i)
                out[key] = item
                seen = {}
                for ch in item.children:
                    if ch.tag == b"mhod":
                        t = mhod_type(ch)
                        seen[t] = seen.get(t, -1) + 1
                        out[key + ("mhod", t, seen[t])] = ch
                    elif ch.tag == b"mhip":
                        k = seen.get("mhip", -1) + 1
                        seen["mhip"] = k
                        out[key + ("mhip", k)] = ch
    return out, uid_to_dbid


def playlist_members(chunk, uid_to_dbid):
    return [uid_to_dbid.get(u32(ch.header, 0x18), f"uid:{u32(ch.header, 0x18)}")
            for ch in chunk.children if ch.tag == b"mhip"]


RTHS_NAMES = [("start_ms", 8, "I"), ("stop_ms", 12, "I"), ("volume_gain", 16, "I"), ("filetype", 20, "I"),
              ("filename", 24, "256s"), ("bookmark", 280, "I"), ("dontskip", 284, "B"), ("remember", 285, "B"),
              ("unint_album", 286, "B"), ("b287", 287, "B"), ("pregap", 288, "I"), ("postgap", 292, "I"),
              ("samples", 296, "I"), ("u300", 300, "I"), ("gapless", 304, "I"), ("u308", 308, "I"),
              ("album_id", 312, "I"), ("track", 316, "H"), ("disc", 318, "H"), ("u320", 320, "Q"),
              ("dbid", 328, "8s"), ("artist_id", 336, "I"), ("u340", 340, "32s")]


def read_itunessd(path):
    d = Path(path).read_bytes()
    assert d[:4] == b"bdhs"
    nt, nl, toff, poff = u32(d, 12), u32(d, 16), u32(d, 36), u32(d, 40)
    tracks = []
    for i in range(nt):
        o = u32(d, toff + 20 + 4 * i)
        raw = d[o:o + u32(d, o + 4)]
        rec = {n: struct.unpack_from("<" + f, raw, at)[0] for n, at, f in RTHS_NAMES}
        rec.update(raw=raw, index=i, offset=o, dbid=rec["dbid"].hex(),
                   path=rec["filename"].split(b"\0", 1)[0].decode("utf-8", "replace"))
        tracks.append(rec)
    hlen = u32(d, poff + 4)
    fixed = hlen - 4 * nl
    lists = []
    for i in range(nl):
        o = u32(d, poff + fixed + 4 * i)
        n = u32(d, o + 8)
        lists.append({"index": i, "offset": o, "head": d[o:o + 44], "songs": n, "nonpodcast": u32(d, o + 12),
                      "dbid": d[o + 16:o + 24].hex(), "type": u32(d, o + 24), "tail": d[o + 28:o + 44].hex(),
                      "members": [u32(d, o + 44 + 4 * k) for k in range(n)]})
    return {"data": d, "head": d[:64], "hphs": d[poff:poff + fixed], "tracks": tracks, "lists": lists}
