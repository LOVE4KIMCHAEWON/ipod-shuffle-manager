"""Compare the same audio as written by iTunes and by this program.

Usage: pair.py MANIFEST ITUNES_SAMPLE OURS_SAMPLE [REPORT]

MANIFEST is the TSV written for A1 (order, file, faulty device path, dbid,
stop_ms, bytes, sha256). ITUNES_SAMPLE is a snapshot taken by snapshot.py
after iTunes synced those files; its listing.tsv gives each device file's
size, which pairs the file with a manifest row. OURS_SAMPLE holds this
program's iTunesSD (and iTunesPState when captured).
"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import appledb  # noqa: E402

SKIP = {"filename", "dbid"}


def itunes_dir(sample):
    p = Path(sample)
    for c in (p / "files" / "iPod_Control" / "iTunes", p / "iPod_Control" / "iTunes", p):
        if (c / "iTunesSD").exists():
            return c
    raise SystemExit(f"no iTunesSD under {p}")


def listing_sizes(sample):
    sizes = {}
    f = Path(sample) / "listing.tsv"
    for line in f.read_text(encoding="utf-8").splitlines()[1:]:
        cols = line.split("\t")
        if len(cols) >= 4 and cols[0] == "F":
            sizes["/" + cols[1].replace("\\", "/").lstrip("/")] = int(cols[3])
    return sizes


def pstate_words(d):
    p = d / "iTunesPState"
    if not p.exists():
        return None
    b = p.read_bytes()
    return {4 * i: w for i, w in enumerate(struct.unpack_from(f"<{len(b) // 4}I", b)) if w}


def run(manifest, it_sample, our_sample):
    out = []
    rows = [l.split("\t") for l in Path(manifest).read_text(encoding="utf-8").splitlines()[1:] if l]
    by_size = {int(r[5]): r for r in rows}
    it_dir, our_dir = itunes_dir(it_sample), itunes_dir(our_sample)
    it, ours = appledb.read_itunessd(it_dir / "iTunesSD"), appledb.read_itunessd(our_dir / "iTunesSD")
    sizes = listing_sizes(it_sample)
    ours_by_dbid = {t["dbid"]: t for t in ours["tracks"]}

    pairs = []
    for t in it["tracks"]:
        r = by_size.get(sizes.get(t["path"].lower()) or sizes.get(t["path"]))
        if r:
            pairs.append((int(r[0]), t, ours_by_dbid[r[3]]))
    pairs.sort(key=lambda p: p[0])
    out.append(f"paired {len(pairs)} of {len(rows)} manifest rows by device file size")

    out.append("\n== rths fields: iTunes vs ours (same audio file)")
    names = [n for n, _, _ in appledb.RTHS_NAMES if n not in SKIP]
    same = {n: all(a[n] == b[n] for _, a, b in pairs) for n in names}
    out.append("identical in every pair: " + ", ".join(n for n in names if same[n]))
    for n in names:
        if same[n]:
            continue
        vals = [(o, a[n], b[n]) for o, a, b in pairs]
        if isinstance(vals[0][1], int):
            deltas = sorted({b - a for _, a, b in vals})
            out.append(f"{n}: ours - iTunes deltas {deltas[:8]}{' ...' if len(deltas) > 8 else ''}")
        for o, a, b in vals[:4]:
            out.append(f"   file {o:02d}: iTunes {a!r}  ours {b!r}")
    out.append("\nraw byte offsets that differ (excluding filename 24..279 and dbid 328..335):")
    offs = set()
    for _, a, b in pairs:
        offs |= {i for i in range(len(a["raw"])) if a["raw"][i] != b["raw"][i] and not (24 <= i < 280 or 328 <= i < 336)}
    out.append(str(sorted(offs)))
    out.append("paths, first 3: " + "; ".join(f"{o:02d} {a['path']} | {b['path']}" for o, a, b in pairs[:3]))

    out.append("\n== table and list placement")
    for label, sd, idx in (("iTunes", it, {id(a): a["index"] for _, a, _ in pairs}),
                           ("ours", ours, {id(b): b["index"] for _, _, b in pairs})):
        table = [idx[id(x)] for p in pairs for x in p[1:] if id(x) in idx]
        n = len(sd["tracks"])
        master = sd["lists"][0]["members"]
        stop = [t["stop_ms"] for t in sd["tracks"]]
        by_stop = sorted(range(n), key=lambda i: (-stop[i], i))
        out.append(f"{label}: {n} tracks, {len(sd['lists'])} lists; file order -> table index {table}")
        out.append(f"   master == identity {master == list(range(n))}; master == stop_ms desc (ties by index) {master == by_stop}")
        lst = next((l for l in sd["lists"] if l["type"] == 2 and sorted(l["members"]) == sorted(table)), None)
        if lst:
            out.append(f"   test list at list index {lst['index']} dbid {lst['dbid']}; members follow file order "
                       f"{lst['members'] == table}; head {lst['head'][:44].hex()}")
        out.append(f"   list order {[(l['type'], l['dbid'][:6], l['songs']) for l in sd['lists']]}")
        out.append(f"   bdhs {sd['head'].hex()}")
        out.append(f"   hphs {sd['hphs'].hex()}")
        out.append(f"   album ids of test tracks {sorted({p[1 if label == 'iTunes' else 2]['album_id'] for p in pairs})}; "
                   f"artist ids {sorted({p[1 if label == 'iTunes' else 2]['artist_id'] for p in pairs})}")
        zero_album = sum(1 for t in sd["tracks"] if t["album_id"] == 0)
        out.append(f"   tracks with album_id 0: {zero_album}; with artist_id 0: "
                   f"{sum(1 for t in sd['tracks'] if t['artist_id'] == 0)}")
    out.append("\n== iTunesPState words (offset: value)")
    out.append(f"iTunes after sync: {pstate_words(it_dir)}")
    out.append(f"ours: {pstate_words(our_dir)}")
    return "\n".join(out)


if __name__ == "__main__":
    text = run(*sys.argv[1:4])
    if len(sys.argv) > 4:
        Path(sys.argv[4]).write_text(text + "\n", encoding="utf-8")
    print(text)
