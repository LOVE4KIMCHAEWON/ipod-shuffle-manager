"""Rebuild the playlist records of a device iTunesDB by iTunes' rules (R5), offline.

Usage: r5_build.py CURRENT_SAMPLE REFERENCE_SAMPLE OUT_DIR

CURRENT_SAMPLE holds the device's iTunesDB and iTunesSD (F2). REFERENCE_SAMPLE is the last
iTunes-written state of the same device (A1). Track records (mhit), albums and every other
section stay byte for byte. Rules applied, each observed in every iTunes sample (R0, S01, E1, A1):

- dataset 2 and dataset 3 hold byte-identical playlists;
- an item (mhip) holds the track's 64-bit ID at +0x2C and the track's date added (mhit +0x68)
  at +0x1C; +0x3C is a 64-bit value unique to the item record;
- an item number (+0x14) is unique; a regular list item's mhod 100 holds its own number, and so
  does a master item when it is created;
- a master item that already existed keeps its record (iTunes leaves the master untouched when
  it appends): REFERENCE_SAMPLE's record is restored, with the current track number at +0x18;
- a new regular playlist has created and modified dates, the library ID (mhbd +0x24) at +0x3C,
  its own ID again at +0x44, 0x01000000 at +0x54, and mhods 1, 100 and 102, where 100 and 102
  equal those of the other lists in the same database that use the default view.
"""
import collections
import datetime
import os
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import appledb  # noqa: E402
from appledb import Chunk, LISTS, u32  # noqa: E402


def ser(c):
    if c.tag in LISTS:
        h = bytearray(c.header)
        struct.pack_into("<I", h, 8, len(c.children))
        return bytes(h) + b"".join(ser(x) for x in c.children)
    if c.tag == b"mhod":
        h = bytearray(c.header)
        struct.pack_into("<I", h, 8, len(h) + len(c.body))
        return bytes(h) + c.body
    kids = b"".join(ser(x) for x in c.children)
    h = bytearray(c.header)
    struct.pack_into("<I", h, 8, len(h) + len(kids) + len(c.body))
    if c.tag == b"mhyp":
        struct.pack_into("<II", h, 12, sum(1 for x in c.children if x.tag == b"mhod"),
                         sum(1 for x in c.children if x.tag == b"mhip"))
    if c.tag == b"mhip":
        struct.pack_into("<I", h, 12, len(c.children))
    return bytes(h) + kids + c.body


def chunk(tag_chunk, header=None, children=None, body=None):
    return Chunk(tag_chunk.tag, 0, tag_chunk.hlen, 0, header if header is not None else tag_chunk.header,
                 body if body is not None else tag_chunk.body,
                 children if children is not None else tag_chunk.children)


def patch(header, **fields):
    h = bytearray(header)
    for name, (off, fmt, value) in fields.items():
        struct.pack_into(fmt, h, off, value)
    return bytes(h)


def mac_now():
    return int((datetime.datetime.now() - datetime.datetime(1904, 1, 1)).total_seconds())


def item(ip, number, uid, dbid, added, unique):
    h = patch(ip.header, n=(0x14, "<I", number), u=(0x18, "<I", uid), a=(0x1C, "<I", added),
              t=(0x2C, "<Q", int.from_bytes(bytes.fromhex(dbid), "little")), x=(0x3C, "<Q", unique))
    m = ip.children[0]
    mb = bytearray(m.body)
    struct.pack_into("<I", mb, 0, number)
    return chunk(ip, h, [chunk(m, body=bytes(mb))])


def files_of(sample):
    return Path(sample) / "files" / "iPod_Control"


def build(current, reference):
    raw = (files_of(current) / "iTunes" / "iTunesDB").read_bytes()
    root = appledb.read_itunesdb(files_of(current) / "iTunes" / "iTunesDB")
    assert ser(root) == raw, "serializer does not reproduce the current database"
    ref = appledb.read_itunesdb(files_of(reference) / "iTunes" / "iTunesDB")
    lib_id = u32(root.header, 0x24) | (u32(root.header, 0x28) << 32)

    def tracks_of(r):
        out = {}
        for sd in r.children:
            for lst in sd.children:
                if lst.tag == b"mhlt":
                    for t in lst.children:
                        out[u32(t.header, 0x10)] = t
        return out

    tracks, ref_tracks = tracks_of(root), tracks_of(ref)
    dbid = {uid: t.header[0x70:0x78].hex() for uid, t in tracks.items()}
    added = {uid: u32(t.header, 0x68) for uid, t in tracks.items()}

    def lists_of(r, st):
        for sd in r.children:
            if u32(sd.header, 12) == st:
                return next(l for l in sd.children if l.tag == b"mhlp")

    ref_master = next(p for p in lists_of(ref, 2).children if u32(p.header, 0x14))
    ref_master_items = {ref_tracks[u32(ip.header, 0x18)].header[0x70:0x78].hex(): ip
                        for ip in ref_master.children if ip.tag == b"mhip"}

    cur = lists_of(root, 2).children
    numbers, uniques = set(), set()
    for p in cur:
        for ip in p.children:
            if ip.tag == b"mhip":
                uniques.add(ip.header[0x3C:0x44])
    for ip in ref_master.children:
        if ip.tag == b"mhip":
            uniques.add(ip.header[0x3C:0x44])

    def fresh_unique():
        while True:
            v = os.urandom(8)
            if v not in uniques and any(v):
                uniques.add(v)
                return int.from_bytes(v, "little")

    view = collections.Counter()
    for p in cur:
        if not u32(p.header, 0x14):
            for c in p.children:
                if c.tag == b"mhod" and appledb.mhod_type(c) == 100:
                    view[c.body] += 1
    default_view = view.most_common(1)[0][0] if view else None
    template = {}
    for p in cur:
        if u32(p.header, 0x14):
            continue
        for c in p.children:
            if c.tag == b"mhod" and appledb.mhod_type(c) in (100, 102) and \
                    (appledb.mhod_type(c) == 102 or c.body == default_view):
                template.setdefault(appledb.mhod_type(c), c)

    new_lists, log = [], collections.Counter()
    pending = []  # items that need a fresh number, filled after all kept numbers are known
    for p in cur:
        master = bool(u32(p.header, 0x14))
        mh = [c for c in p.children if c.tag == b"mhod"]
        ips = [c for c in p.children if c.tag == b"mhip"]
        header = p.header
        is_new = not master and u32(p.header, 0x18) == 0 and u32(p.header, 0x3C) == 0
        if is_new:
            now = mac_now()
            pid = u32(p.header, 0x1C) | (u32(p.header, 0x20) << 32)
            header = patch(header, c=(0x18, "<I", now), l=(0x3C, "<Q", lib_id), i=(0x44, "<Q", pid),
                           f=(0x54, "<I", 0x01000000), m=(0x58, "<I", now))
            mh = [mh[0], template[100], template[102]]
            log["new playlist header and mhods 100/102"] += 1
        out_items = []
        for ip in ips:
            uid = u32(ip.header, 0x18)
            d = dbid[uid]
            if master and d in ref_master_items:
                r = ref_master_items[d]
                assert u32(r.header, 0x1C) == added[uid], "date added differs from the reference"
                out_items.append(chunk(r, patch(r.header, u=(0x18, "<I", uid))))
                numbers.add(u32(r.header, 0x14))
                log["master item restored from reference"] += 1
            elif not master and not is_new:
                n = u32(ip.children[0].body, 0)
                out_items.append(chunk(ip, patch(ip.header, n=(0x14, "<I", n))))
                numbers.add(n)
                log["list item renumbered to its mhod 100"] += 1
            else:
                out_items.append(None)
                pending.append((len(new_lists), len(out_items) - 1, ip, uid, d))
                log["new item"] += 1
        new_lists.append([p, header, mh, out_items])
    nxt = max(numbers) + 1
    for li, k, ip, uid, d in pending:
        new_lists[li][3][k] = item(ip, nxt, uid, d, added[uid], fresh_unique())
        numbers.add(nxt)
        nxt += 1
    rebuilt = [chunk(p, header, mh + items) for p, header, mh, items in new_lists]

    out_sets = []
    for sd in root.children:
        st = u32(sd.header, 12)
        if st in (2, 3):
            lst = next(l for l in sd.children if l.tag == b"mhlp")
            sd = chunk(sd, children=[chunk(lst, children=rebuilt)])
        out_sets.append(sd)
    blob = ser(chunk(root, children=out_sets))
    return blob, log


def verify(blob, current):
    tmp = Path(os.environ.get("TEMP", ".")) / "r5_verify_iTunesDB"
    tmp.write_bytes(blob)
    root = appledb.read_itunesdb(tmp)
    tmp.unlink()
    flat, u2d = appledb.flatten_itunesdb(root)
    sd = appledb.read_itunessd(files_of(current) / "iTunes" / "iTunesSD")
    listing = {}
    for line in (Path(current) / "listing.tsv").read_text(encoding="utf-8").splitlines()[1:]:
        c = line.split("\t")
        if len(c) >= 4 and c[0] == "F":
            listing[c[1]] = int(c[3])
    res = collections.Counter()
    tr = {}
    for s in root.children:
        for lst in s.children:
            if lst.tag == b"mhlt":
                for t in lst.children:
                    tr[u32(t.header, 0x10)] = t
    lists = {}
    for s in root.children:
        st = u32(s.header, 12)
        if st not in (2, 3):
            continue
        lst = next(l for l in s.children if l.tag == b"mhlp")
        lists[st] = [appledb.parse_chunk(ser(p), 0) for p in lst.children]
    res["dataset 2 == dataset 3"] = [ser(p) for p in lists[2]] == [ser(p) for p in lists[3]]
    nums, uniq, bad = [], [], collections.Counter()
    for p in lists[2]:
        master = bool(u32(p.header, 0x14))
        for ip in (c for c in p.children if c.tag == b"mhip"):
            t = tr[u32(ip.header, 0x18)]
            nums.append(u32(ip.header, 0x14))
            uniq.append(ip.header[0x3C:0x44])
            bad["+0x2C is not the track ID"] += ip.header[0x2C:0x34] != t.header[0x70:0x78]
            bad["+0x1C is not the track's date added"] += u32(ip.header, 0x1C) != u32(t.header, 0x68)
            if not master:
                bad["list item: mhod 100 != number"] += u32(ip.children[0].body, 0) != u32(ip.header, 0x14)
            bad["+0x3C zero"] += not any(ip.header[0x3C:0x44])
    res["item numbers unique"] = len(nums) == len(set(nums))
    res["+0x3C values unique"] = len(uniq) == len(set(uniq))
    res.update({k: v == 0 for k, v in bad.items()})
    sd_tracks = {t["dbid"]: t for t in sd["tracks"]}
    db_tracks = {t.header[0x70:0x78].hex(): t for t in tr.values()}
    res["same track IDs as iTunesSD"] = set(sd_tracks) == set(db_tracks)
    paths_ok = 0
    for i, t in db_tracks.items():
        p = next((appledb.mhod_text(c) for c in t.children if c.tag == b"mhod" and appledb.mhod_type(c) == 2), "")
        paths_ok += p.replace(":", "/") == sd_tracks[i]["path"] and sd_tracks[i]["path"].lstrip("/") in listing
    res[f"paths equal iTunesSD and exist on the device ({paths_ok}/{len(db_tracks)})"] = paths_ok == len(db_tracks)
    sd_lists = {l["dbid"]: [sd["tracks"][m]["dbid"] for m in l["members"]] for l in sd["lists"] if l["type"] != 1}
    same = 0
    for p in lists[2]:
        if u32(p.header, 0x14):
            members = {tr[u32(ip.header, 0x18)].header[0x70:0x78].hex() for ip in p.children if ip.tag == b"mhip"}
            res["master holds every track once"] = members == set(sd_tracks) and len(members) == len(sd_tracks)
            continue
        pid = p.header[0x1C:0x24].hex()
        members = [tr[u32(ip.header, 0x18)].header[0x70:0x78].hex() for ip in p.children if ip.tag == b"mhip"]
        same += sd_lists.get(pid) == members
    res[f"playlist members and order equal iTunesSD ({same}/{len(sd_lists)})"] = same == len(sd_lists)
    return res


if __name__ == "__main__":
    current, reference, out_dir = sys.argv[1], sys.argv[2], Path(sys.argv[3])
    blob, log = build(current, reference)
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "iTunesDB").write_bytes(blob)
    lines = [f"{k}: {v}" for k, v in log.items()]
    lines += [f"check {k}: {'ok' if v else 'FAILED'}" for k, v in verify(blob, current).items()]
    lines.append(f"size {len(blob)} bytes")
    (out_dir / "build.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("\n".join(lines))
