"""Compare two device snapshots: file listing, iTunesSD, iTunesDB, iTunesStats, iTunesPState, prefs.

usage: diffsnap.py BEFORE AFTER [REPORT]
A snapshot is a folder made by snapshot.py (files/iPod_Control/iTunes and listing.tsv). Older
captures with iPod_Control/iTunes directly under the folder are accepted too; their listing comes
from listing-*.txt (path, short name, size, write time, attributes) or from the copied tree.
Tracks and playlists are matched by their 64-bit IDs, so moves show as index changes and every
byte that differs inside a matched record is named by its offset."""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import appledb as A  # noqa: E402

out_lines = []


def say(*parts):
    out_lines.append(" ".join(str(p) for p in parts))


def db_folder(snap):
    for cand in (snap / "files" / "iPod_Control" / "iTunes", snap / "iPod_Control" / "iTunes"):
        if cand.is_dir():
            return cand
    raise SystemExit(f"No iPod_Control/iTunes in {snap}")


def listing(snap):
    """{lower-case path: (path, short, size, created or None)}"""
    rows = {}
    if (snap / "listing.tsv").is_file():
        for line in (snap / "listing.tsv").read_text(encoding="utf-8").splitlines()[1:]:
            kind, path, short, size, created, written, attrs = line.split("\t")
            if kind == "F":
                rows[path.lower()] = (path, short, int(size), int(created))
        return rows
    olds = sorted(snap.glob("listing-*.txt"))
    if olds:
        for f in olds:
            for line in f.read_text(encoding="utf-8").splitlines():
                path, short, size, written, attrs = line.split("\t")
                rows[path.lower()] = (path, short, int(size), None)
        return rows
    for p in snap.rglob("*"):
        if p.is_file():
            rel = p.relative_to(snap).as_posix()
            rows[rel.lower()] = (rel, "", p.stat().st_size, None)
    return rows


def diff_listing(a, b):
    la, lb = listing(a), listing(b)
    scope = ("ipod_control/music/", "ipod_control/speakable/")
    gone = sorted(k for k in la if k not in lb and k.startswith(scope))
    new = sorted(k for k in lb if k not in la and k.startswith(scope))
    resized = sorted(k for k in la if k in lb and k.startswith(scope) and la[k][2] != lb[k][2])
    say(f"== Files under Music and Speakable: {len(gone)} removed, {len(new)} added, {len(resized)} resized")
    for k in gone:
        say("  -", la[k][0], la[k][1], la[k][2])
    for k in sorted(new, key=lambda k: (lb[k][3] or 0, k)):
        say("  +", lb[k][0], lb[k][1], lb[k][2], "created", lb[k][3])
    for k in resized:
        say("  ~", la[k][0], la[k][2], "->", lb[k][2])


def field_at(off):
    for name, at, fmt in reversed(A.RTHS_NAMES):
        if off >= at:
            return name
    return "?"


def diff_sd(fa, fb):
    a, b = A.read_itunessd(fa), A.read_itunessd(fb)
    say(f"== iTunesSD: tracks {len(a['tracks'])} -> {len(b['tracks'])}, lists {len(a['lists'])} -> {len(b['lists'])}")
    for o in range(0, 64, 4):
        x, y = a["head"][o:o + 4], b["head"][o:o + 4]
        if x != y:
            say(f"  bdhs @{o}: {x.hex()} -> {y.hex()}")
    if a["hphs"] != b["hphs"]:
        say(f"  hphs fixed part: {a['hphs'].hex()} -> {b['hphs'].hex()}")
    ta = {t["dbid"]: t for t in a["tracks"]}
    tb = {t["dbid"]: t for t in b["tracks"]}
    removed = [t for t in a["tracks"] if t["dbid"] not in tb]
    added = [t for t in b["tracks"] if t["dbid"] not in ta]
    say(f"  tracks removed {len(removed)}, added {len(added)}, kept {len(ta) - len(removed)}")
    for t in removed:
        say(f"    - [{t['index']}] {t['dbid']} {t['path']}")
    for t in added:
        say(f"    + [{t['index']}] {t['dbid']} {t['path']} stop {t['stop_ms']} type {t['filetype']} "
            f"album {t['album_id']:#x} artist {t['artist_id']:#x} track {t['track']} disc {t['disc']}")
    moved = changed = 0
    field_counts = {}
    for t in b["tracks"]:
        o = ta.get(t["dbid"])
        if not o:
            continue
        moved += o["index"] != t["index"]
        if o["raw"] != t["raw"]:
            changed += 1
            names = sorted({field_at(i) for i in range(len(t["raw"])) if o["raw"][i:i + 1] != t["raw"][i:i + 1]})
            for n in names:
                field_counts[n] = field_counts.get(n, 0) + 1
    say(f"  kept tracks at a new index: {moved}; kept tracks with changed bytes: {changed} {field_counts}")
    old_order = [t["dbid"] for t in a["tracks"] if t["dbid"] in tb]
    new_order = [t["dbid"] for t in b["tracks"] if t["dbid"] in ta]
    say(f"  kept tracks keep their relative table order: {old_order == new_order}")
    if added:
        say(f"  added tracks sit at table indexes {[t['index'] for t in added]}")
    la = {p["dbid"]: p for p in a["lists"]}
    lb = {p["dbid"]: p for p in b["lists"]}
    for p in b["lists"]:
        o = la.get(p["dbid"])
        members = [b["tracks"][i]["dbid"] for i in p["members"]]
        if not o:
            say(f"  + list [{p['index']}] {p['dbid']} type {p['type']} songs {p['songs']} nonpodcast "
                f"{p['nonpodcast']} tail {p['tail']} members {p['members']}")
            continue
        old_members = [a["tracks"][i]["dbid"] for i in o["members"]]
        notes = []
        if o["index"] != p["index"]:
            notes.append(f"index {o['index']}->{p['index']}")
        if o["head"][8:] != p["head"][8:]:
            notes.append(f"head {o['head'][8:].hex()}->{p['head'][8:].hex()}")
        if old_members != members:
            kept = [m for m in old_members if m in set(members)]
            notes.append(f"members {len(old_members)}->{len(members)}, "
                         f"order of kept {'same' if kept == [m for m in members if m in set(kept)] else 'CHANGED'}")
        if notes:
            say(f"  ~ list {p['dbid']} type {p['type']}: " + "; ".join(notes))
    for p in a["lists"]:
        if p["dbid"] not in lb:
            say(f"  - list [{p['index']}] {p['dbid']} type {p['type']} songs {p['songs']}")
    say(f"  list order before: {[(p['type'], p['dbid'][:6]) for p in a['lists']]}")
    say(f"  list order after:  {[(p['type'], p['dbid'][:6]) for p in b['lists']]}")
    master = next(p for p in b["lists"] if p["type"] == 1)
    say(f"  master is table identity: {master['members'] == list(range(len(b['tracks'])))}; "
        f"by stop_ms descending: {all(b['tracks'][x]['stop_ms'] >= b['tracks'][y]['stop_ms'] for x, y in zip(master['members'], master['members'][1:]))}")
    if added:
        pos = [master["members"].index(t["index"]) for t in added]
        say(f"  added tracks at master positions {pos}")
    return a, b


def diff_db(fa, fb):
    ra, rb = A.read_itunesdb(fa), A.read_itunesdb(fb)
    ka, ua = A.flatten_itunesdb(ra)
    kb, ub = A.flatten_itunesdb(rb)
    say(f"== iTunesDB: {len(Path(fa).read_bytes())} -> {len(Path(fb).read_bytes())} bytes")
    for o in range(0, max(ra.hlen, rb.hlen), 4):
        x, y = ra.header[o:o + 4], rb.header[o:o + 4]
        if x != y:
            say(f"  mhbd @{o:#x}: {x.hex()} -> {y.hex()}")
    say(f"  datasets before {[ (A.u32(s.header, 12), len(s.children[0].children) if s.children else 0) for s in ra.children]}")
    say(f"  datasets after  {[ (A.u32(s.header, 12), len(s.children[0].children) if s.children else 0) for s in rb.children]}")
    gone = [k for k in ka if k not in kb and len(k) == 2 or (k not in kb and k[0] == "mhyp" and len(k) == 3)]
    new = [k for k in kb if k not in ka and (len(k) == 2 or (k[0] == "mhyp" and len(k) == 3))]
    say(f"  items removed {len(gone)}, added {len(new)}")
    for k in new:
        c = kb[k]
        say(f"    + {k} hlen {c.hlen} total {c.total} children {len(c.children)}")
    offsets = {}
    for k, c in kb.items():
        o = ka.get(k)
        if o is None or o.tag != c.tag:
            continue
        if c.tag == b"mhod":
            if o.header != c.header or o.body != c.body:
                key = ("mhod", k[0], k[-3] if len(k) >= 3 else "", A.mhod_type(c))
                offsets[key] = offsets.get(key, 0) + 1
            continue
        for i in range(0, min(len(o.header), len(c.header)), 4):
            if o.header[i:i + 4] != c.header[i:i + 4]:
                key = (k[0], f"@{i:#x}")
                offsets[key] = offsets.get(key, 0) + 1
    say("  changed header words in matched items (tag, offset: count):")
    for key in sorted(offsets, key=str):
        say(f"    {key}: {offsets[key]}")
    for k, c in kb.items():
        if k[0] == "mhyp" and len(k) == 3:
            o = ka.get(k)
            names = [A.mhod_text(ch) for ch in c.children if ch.tag == b"mhod" and A.mhod_type(ch) == 1]
            mb = A.playlist_members(c, ub)
            if o is None:
                say(f"    playlist + st{k[1]} {k[2]} {names} items {len(mb)} hlen {c.hlen} "
                    f"mhods {[A.mhod_type(ch) for ch in c.children if ch.tag == b'mhod']}")
            else:
                ma = A.playlist_members(o, ua)
                if ma != mb:
                    say(f"    playlist ~ st{k[1]} {k[2]} {names} items {len(ma)} -> {len(mb)}")
    for k, c in ka.items():
        if k[0] == "mhyp" and len(k) == 3 and k not in kb:
            names = [A.mhod_text(ch) for ch in c.children if ch.tag == b"mhod" and A.mhod_type(ch) == 1]
            say(f"    playlist - st{k[1]} {k[2]} {names}")


def diff_words(name, fa, fb):
    a, b = Path(fa).read_bytes(), Path(fb).read_bytes()
    say(f"== {name}: {len(a)} -> {len(b)} bytes, identical {a == b}")
    if a != b and name == "iTunesPState":
        wa = struct.unpack_from(f"<{len(a) // 4}I", a)
        wb = struct.unpack_from(f"<{len(b) // 4}I", b)
        say("  words before:", {i * 4: v for i, v in enumerate(wa) if v})
        say("  words after: ", {i * 4: v for i, v in enumerate(wb) if v})
    elif a != b and len(a) == len(b) and len(a) < 4096:
        diffs = [i for i in range(len(a)) if a[i] != b[i]]
        say(f"  {len(diffs)} bytes differ at {diffs[:40]}{'...' if len(diffs) > 40 else ''}")


def diff_stats(fa, fb, sd_a, sd_b):
    a, b = Path(fa).read_bytes(), Path(fb).read_bytes()
    say(f"== iTunesStats: header {a[:8].hex()} -> {b[:8].hex()}, entries {(len(a) - 8) // 32} -> {(len(b) - 8) // 32}")
    ea = {sd_a["tracks"][i]["dbid"]: a[8 + 32 * i:40 + 32 * i] for i in range(min(len(sd_a["tracks"]), (len(a) - 8) // 32))}
    changed = 0
    nonzero_new = []
    for i in range(min(len(sd_b["tracks"]), (len(b) - 8) // 32)):
        e = b[8 + 32 * i:40 + 32 * i]
        d = sd_b["tracks"][i]["dbid"]
        if d in ea and ea[d] != e:
            changed += 1
        if d not in ea and e[4:] != bytes(28):
            nonzero_new.append(i)
    say(f"  kept tracks whose entry changed: {changed}; added tracks with non-zero entries: {nonzero_new}")


def run(a, b, report=None):
    out_lines.clear()
    a, b = Path(a), Path(b)
    fa, fb = db_folder(a), db_folder(b)
    say(f"BEFORE {a}\nAFTER  {b}")
    diff_listing(a, b)
    sd_a, sd_b = diff_sd(fa / "iTunesSD", fb / "iTunesSD")
    diff_db(fa / "iTunesDB", fb / "iTunesDB")
    diff_stats(fa / "iTunesStats", fb / "iTunesStats", sd_a, sd_b)
    for name in ("iTunesPState", "iTunesPrefs", "iTunesPrefs.plist", "iTunesControl"):
        if (fa / name).is_file() and (fb / name).is_file():
            diff_words(name, fa / name, fb / name)
    text = "\n".join(out_lines) + "\n"
    if report:
        Path(report).write_text(text, encoding="utf-8")
    return text


if __name__ == "__main__":
    sys.stdout.write(run(sys.argv[1], sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else None))
