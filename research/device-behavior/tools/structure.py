"""Structural comparison of two device samples: a good one (reference) and a faulty one.

Usage: structure.py GOOD_SAMPLE BAD_SAMPLE [REPORT] [--device ROOT]

Both samples are snapshot.py folders. The comparison separates organisation rules (how files
are named, which records exist, which references resolve) from content (IDs, lengths, tags).
With --device, WAV headers of announcements are read from the mounted shuffle, read-only.
"""
import collections
import re
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import appledb  # noqa: E402


def load(sample):
    p = Path(sample)
    files = p / "files" / "iPod_Control"
    listing = {}
    for line in (p / "listing.tsv").read_text(encoding="utf-8").splitlines()[1:]:
        c = line.split("\t")
        if len(c) >= 7:
            listing[c[1]] = {"kind": c[0], "short": c[2], "size": int(c[3]), "created": int(c[4]),
                             "written": int(c[5]), "attrs": int(c[6], 16)}
    sd = appledb.read_itunessd(files / "iTunes" / "iTunesSD")
    flat, u2d = appledb.flatten_itunesdb(appledb.read_itunesdb(files / "iTunes" / "iTunesDB"))
    vo = files / "Speakable" / "VoiceOverDB"
    return {"path": p, "files": files, "listing": listing, "sd": sd, "flat": flat, "u2d": u2d,
            "voiceover": vo.read_bytes() if vo.exists() else None}


def name_class(name):
    stem, _, ext = name.rpartition(".")
    if not stem:
        stem, ext = name, ""
    case = "upper" if stem.isupper() else "lower" if stem.islower() else "mixed" if any(ch.isalpha() for ch in stem) else "digits"
    kind = "hex" if re.fullmatch(r"[0-9A-Fa-f]+", stem) else "alpha" if stem.isalpha() else "other"
    ecase = "upper" if ext.isupper() else "lower" if ext.islower() else "-"
    return f"{len(stem)} {kind} {case} stem, .{ext.lower()} {ecase}"


def tree(sample):
    out = collections.defaultdict(collections.Counter)
    for path, e in sample["listing"].items():
        if e["kind"] != "F":
            continue
        folder, _, name = path.rpartition("/")
        group = re.sub(r"/F\d\d$", "/Fxx", folder)
        lfn = "8.3" if e["short"].upper() == name.upper() and e["short"] == name.upper() else \
              "8.3+case" if e["short"].upper() == name.upper() else "LFN"
        out[group][f"{name_class(name)}; {lfn}"] += 1
    return out


def voiceover_records(blob):
    recs = collections.defaultdict(list)
    for m in re.finditer(rb"SS(RT|LP|YS)", blob):
        recs[m.group(0).decode()].append(blob[m.end():m.end() + 8].hex())
    return recs


def wav_header(path):
    with open(path, "rb") as f:
        h = f.read(64)
    if h[:4] != b"RIFF":
        return "not RIFF"
    fmt = h.find(b"fmt ")
    tag, ch, rate, _, align, bits = struct.unpack_from("<HHIIHH", h, fmt + 8)
    return f"format {tag}, {ch} ch, {rate} Hz, {bits} bit"


def speakable_refs(sample):
    files = {p.rpartition("/")[2]: p for p, e in sample["listing"].items() if e["kind"] == "F"
             and p.startswith("iPod_Control/Speakable/") and p.lower().endswith(".wav")}
    lower = {n.lower(): n for n in files}
    res = collections.Counter()
    for kind, ids in (("track", [t["dbid"] for t in sample["sd"]["tracks"]]),
                      ("list", [l["dbid"] for l in sample["sd"]["lists"] if l["type"] != 1])):
        for i in ids:
            want = bytes.fromhex(i)[::-1].hex().upper() + ".wav"
            res[f"{kind}: exact name" if want in files else
                f"{kind}: differs in case only" if want.lower() in lower else f"{kind}: missing"] += 1
    return res


def run(good, bad, device=None):
    A, B = load(good), load(bad)
    out = [f"GOOD {A['path'].name}\nBAD  {B['path'].name}"]

    out.append("\n== 0. Every file on the volume: only in good, only in bad, changed (size or write time), per folder")
    la, lb = A["listing"], B["listing"]
    groups = collections.defaultdict(lambda: collections.defaultdict(list))
    for p in sorted(set(la) | set(lb)):
        a, b = la.get(p), lb.get(p)
        if (a or b)["kind"] != "F":
            continue
        state = "only good" if not b else "only bad" if not a else \
            "changed" if (a["size"], a["written"]) != (b["size"], b["written"]) else "same"
        groups[re.sub(r"/F\d\d$", "/Fxx", p.rpartition("/")[0])][state].append(p.rpartition("/")[2])
    for folder, states in sorted(groups.items()):
        parts = []
        for state in ("only good", "only bad", "changed", "same"):
            names = states.get(state, [])
            if names:
                parts.append(f"{state} {len(names)}" + (f" {names}" if state != "same" and len(names) <= 8 else ""))
        out.append(f"  {folder}: " + "; ".join(parts))

    out.append("\n== 1. Directory structure and naming (files per folder by name pattern)")
    ta, tb = tree(A), tree(B)
    for folder in sorted(set(ta) | set(tb)):
        for pat in sorted(set(ta[folder]) | set(tb[folder])):
            a, b = ta[folder][pat], tb[folder][pat]
            out.append(f"  {folder:42s} {pat:52s} good {a:4d} bad {b:4d}{'' if a == b else '  <'}")
    fa = {p for p, e in A["listing"].items() if e["kind"] == "D"}
    fb = {p for p, e in B["listing"].items() if e["kind"] == "D"}
    out.append(f"  folders only in good: {sorted(fa - fb)}; only in bad: {sorted(fb - fa)}")
    firm = [p for p, e in B["listing"].items() if e["kind"] == "F" and e["created"] == 119599668000000000
            and (p not in A["listing"] or A["listing"][p]["created"] != e["created"])]
    out.append(f"  files in bad created at the FAT epoch (1980-01-01, no clock) that good lacks: {firm}")

    out.append("\n== 2. Announcement files referenced by iTunesSD IDs (name = byte-reversed ID, upper-case hex)")
    for label, s in (("good", A), ("bad", B)):
        out.append(f"  {label}: {dict(speakable_refs(s))}")
    if device:
        root = Path(device)
        out.append("  WAV headers read from the mounted device (bad sample's files):")
        seen = collections.Counter()
        for p, e in B["listing"].items():
            if e["kind"] == "F" and p.startswith("iPod_Control/Speakable/") and p.lower().endswith(".wav"):
                who = "upper-case name" if p.rpartition("/")[2][:-4].isupper() or p.rpartition("/")[2][:-4].isdigit() \
                    else "lower-case name"
                seen[(p.split("/")[2], who, wav_header(root / p))] += 1
        for k, n in sorted(seen.items()):
            out.append(f"    {k[0]:9s} {k[1]:15s} {k[2]:32s} {n}")

    out.append("\n== 3. VoiceOverDB records against iTunesSD")
    for label, s in (("good", A), ("bad", B)):
        blob = s["voiceover"] or A["voiceover"] or B["voiceover"]
        if not blob:
            out.append(f"  {label}: no VoiceOverDB captured")
            continue
        r = voiceover_records(blob)
        tracks = {t["dbid"] for t in s["sd"]["tracks"]}
        lists = {l["dbid"] for l in s["sd"]["lists"] if l["type"] != 1}
        out.append(f"  {label}{'' if s['voiceover'] else ' (VoiceOverDB of the other sample)'}: header words "
                   f"{struct.unpack_from('<6I', blob, 0)}; records SSRT {len(r['SSRT'])}, SSLP {len(r['SSLP'])}, "
                   f"SSYS {len(r['SSYS'])}")
        out.append(f"    SD tracks with an SSRT record {len(tracks & set(r['SSRT']))} of {len(tracks)}; "
                   f"SSRT records for tracks not in SD {len(set(r['SSRT']) - tracks)}")
        out.append(f"    SD playlists with an SSLP record {len(lists & set(r['SSLP']))} of {len(lists)}; "
                   f"missing {sorted(lists - set(r['SSLP']))}; SSLP not in SD {sorted(set(r['SSLP']) - lists)}")

    out.append("\n== 4. iTunesSD")
    sa, sb = A["sd"], B["sd"]
    out.append(f"  bdhs identical: {sa['head'] == sb['head']}; hphs identical: {sa['hphs'] == sb['hphs']}")
    out.append(f"  track header offsets consistent: good {all(t['offset'] == 64 + 20 + 4 * len(sa['tracks']) + 372 * t['index'] for t in sa['tracks'])}, "
               f"bad {all(t['offset'] == 64 + 20 + 4 * len(sb['tracks']) + 372 * t['index'] for t in sb['tracks'])}")
    for label, s in (("good", sa), ("bad", sb)):
        out.append(f"  {label} lists: " + "; ".join(
            f"[{l['index']}] off {l['offset']} type {l['type']} songs {l['songs']}/{l['nonpodcast']} id {l['dbid'][:8]} "
            f"tail {'zero' if set(l['tail']) <= {'0'} else l['tail']}" for l in s["lists"]))
    gi = {t["dbid"]: t for t in sa["tracks"]}
    kept = [(gi[t["dbid"]], t) for t in sb["tracks"] if t["dbid"] in gi]
    new_a = [t for t in sa["tracks"] if t["dbid"] not in {x["dbid"] for x in sb["tracks"]}]
    new_b = [t for t in sb["tracks"] if t["dbid"] not in gi]
    names = [n for n, _, _ in appledb.RTHS_NAMES if n not in ("filename", "dbid")]
    diff = collections.Counter(n for a, b in kept for n in names if a[n] != b[n])
    out.append(f"  kept tracks {len(kept)}: fields that differ {dict(diff)}; same index {all(a['index'] == b['index'] for a, b in kept)}")
    out.append(f"  new tracks good {len(new_a)}, bad {len(new_b)}; field values (good | bad):")
    for n in names:
        va = collections.Counter(t[n] for t in new_a)
        vb = collections.Counter(t[n] for t in new_b)
        if len(va) <= 3 and len(vb) <= 3:
            out.append(f"    {n:12s} {dict(va)} | {dict(vb)}")
        else:
            out.append(f"    {n:12s} {len(va)} distinct, e.g. {sorted(va)[:3]} | {len(vb)} distinct, e.g. {sorted(vb)[:3]}")
    for label, s in (("good", sa), ("bad", sb)):
        bad_end = [t for t in s["tracks"] if t["filetype"] == 2 and t["samples"] and
                   abs(t["samples"] + t["pregap"] + t["postgap"] - round(t["stop_ms"] * 44.1) - t["pregap"]) > 2000]
        out.append(f"  {label}: AAC tracks whose stop_ms disagrees with pregap+samples+postgap by >2000 samples: {len(bad_end)}")

    out.append("\n== 5. iTunesDB records of the new playlist and new tracks")
    for label, s, news in (("good", A, new_a), ("bad", B, new_b)):
        f = s["flat"]
        lst = [k for k in f if k[0] == "mhyp" and len(k) == 3 and k[1] == 2 and
               k[2] in {l["dbid"] for l in s["sd"]["lists"]} - {l["dbid"] for l in (sb if s is A else sa)["lists"]}]
        for k in lst:
            c = f[k]
            mh = [appledb.mhod_type(ch) for ch in c.children if ch.tag == b"mhod"]
            words = {hex(o): hex(appledb.u32(c.header, o)) for o in range(0x10, c.hlen, 4) if appledb.u32(c.header, o)}
            out.append(f"  {label} playlist {k[2][:8]}: hlen {c.hlen}, mhods {mh}, non-zero header words {words}")
        if news:
            c = f[("mhit", news[0]["dbid"])]
            mh = [appledb.mhod_type(ch) for ch in c.children if ch.tag == b"mhod"]
            nz = sum(1 for o in range(0x10, c.hlen, 4) if appledb.u32(c.header, o))
            out.append(f"  {label} new track {news[0]['dbid'][:8]}: hlen {c.hlen}, mhods {mh}, non-zero header words {nz}")

    out.append("\n== 5b. Cross-file references")
    for label, s in (("good", A), ("bad", B)):
        sd, f, u2d = s["sd"], s["flat"], s["u2d"]
        files = {p: e for p, e in s["listing"].items() if e["kind"] == "F"}
        lower = {p.lower(): p for p in files}
        path_res = collections.Counter()
        for t in sd["tracks"]:
            p = t["path"].lstrip("/")
            path_res["exact" if p in files else "case differs" if p.lower() in lower else "missing"] += 1
        mh = {k[1]: c for k, c in f.items() if k[0] == "mhit" and len(k) == 2}
        db_path = collections.Counter()
        for t in sd["tracks"]:
            c = mh.get(t["dbid"])
            texts = [appledb.mhod_text(ch) for ch in c.children if ch.tag == b"mhod" and appledb.mhod_type(ch) == 2] if c else []
            db_path["no mhit" if not c else "no path" if not texts else
                     "same" if texts[0].replace(":", "/") == t["path"] else
                     "case differs" if texts[0].replace(":", "/").lower() == t["path"].lower() else "differs"] += 1
        albums = {appledb.u32(c.header, 0x10) for k, c in f.items() if k[0] == "mhia" and len(k) == 3}
        links = collections.Counter("ok" if appledb.u32(c.header, 0x120) in albums else "dangling" for c in mh.values())
        uids = {appledb.u32(c.header, 0x10) for c in mh.values()}
        mhips = [c for k, c in f.items() if len(k) >= 4 and k[-2] == "mhip"]
        dangling_items = sum(1 for c in mhips if appledb.u32(c.header, 0x18) not in uids)
        referenced = {t["path"].lstrip("/").lower() for t in sd["tracks"]}
        orphans = sorted(p.rpartition("/")[2] for p in files if p.startswith("iPod_Control/Music/") and p.lower() not in referenced)
        stats = (s["files"] / "iTunes" / "iTunesStats").read_bytes()
        out.append(f"  {label}: iTunesSD path -> file {dict(path_res)}; iTunesDB path vs iTunesSD {dict(db_path)}; "
                   f"SD ids == DB ids {set(t['dbid'] for t in sd['tracks']) == set(mh)}; album links {dict(links)}; "
                   f"playlist items to unknown tracks {dangling_items}; Stats count {struct.unpack_from('<I', stats)[0]} "
                   f"vs SD {len(sd['tracks'])}")
        out.append(f"    music files no iTunesSD record names: {orphans}")
        kept_tags = collections.Counter((t["track"] > 0, t["disc"]) for t in sd["tracks"])
        out.append(f"    (track number set, disc) over all tracks: {dict(kept_tags)}")

    out.append("\n== 6. Companion files")
    for name in ("iTunesPState", "iTunesStats", "iTunesPrefs", "iTunesPrefs.plist", "iTunesControl"):
        a = (A["files"] / "iTunes" / name).read_bytes()
        b = (B["files"] / "iTunes" / name).read_bytes()
        line = f"  {name}: {len(a)} -> {len(b)} bytes, identical {a == b}"
        if name == "iTunesPState":
            line += f"; words good {dict((4 * i, w) for i, w in enumerate(struct.unpack_from('<34I', a)) if w)} " \
                    f"bad {dict((4 * i, w) for i, w in enumerate(struct.unpack_from('<34I', b)) if w)}"
        out.append(line)
    for name in ("iPod_Control/iTunes/iTunesPrefs", "iPod_Control/iTunes/iTunesStats", "iPod_Control/iTunes/iTunesDB",
                 "iPod_Control/iTunes/iTunesSD", "iPod_Control/iTunes/iTunesPState", "iPod_Control/Speakable/VoiceOverDB"):
        a, b = A["listing"].get(name), B["listing"].get(name)
        out.append(f"  {name}: written good {a and a['written']} bad {b and b['written']}; created bad {b and b['created']}")
    return "\n".join(out)


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if a != "--device"]
    device = sys.argv[sys.argv.index("--device") + 1] if "--device" in sys.argv else None
    if device:
        args.remove(device)
    text = run(args[0], args[1], device)
    if len(args) > 2:
        Path(args[2]).write_text(text + "\n", encoding="utf-8")
    print(text)
