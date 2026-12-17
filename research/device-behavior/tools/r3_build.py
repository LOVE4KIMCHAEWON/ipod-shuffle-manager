"""Build the R3 iTunesSD: the current device iTunesSD with iTunes' timing fields for new songs.

Usage: r3_build.py CURRENT_SAMPLE REFERENCE_SAMPLE OUT_DIR

CURRENT_SAMPLE holds this program's iTunesSD (the faulty state). REFERENCE_SAMPLE is the
iTunes sample in which iTunes synced the same audio files (A1: hash identical copies). Each
song of CURRENT whose path does not exist in REFERENCE (a song this program added) is paired with the
REFERENCE song whose device file has the same size; its stop time (+12), pregap (+288),
postgap (+292) and sample count (+296) take iTunes' values. Nothing else in the record changes.

All Songs is then ordered by iTunes' rule (longest stop time first, ties in table order).
The rule is checked first: it must reproduce the current order from the current stop times.
"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import appledb  # noqa: E402

FIELDS = (("stop_ms", 12), ("pregap", 288), ("postgap", 292), ("samples", 296))


def sizes(sample):
    out = {}
    for line in (Path(sample) / "listing.tsv").read_text(encoding="utf-8").splitlines()[1:]:
        c = line.split("\t")
        if len(c) >= 4 and c[0] == "F":
            out["/" + c[1].lstrip("/").lower()] = int(c[3])
    return out


def master_order(tracks):
    return sorted(range(len(tracks)), key=lambda i: (-tracks[i]["stop_ms"], i))


def main(cur, ref, out_dir):
    cur, ref, out_dir = Path(cur), Path(ref), Path(out_dir)
    src = cur / "files/iPod_Control/iTunes/iTunesSD"
    sd, rsd = appledb.read_itunessd(src), appledb.read_itunessd(ref / "files/iPod_Control/iTunes/iTunesSD")
    data = bytearray(sd["data"])
    log = []
    master = [l for l in sd["lists"] if l["type"] == 1]
    assert len(master) == 1
    master = master[0]
    assert master["members"] == master_order(sd["tracks"]), "All Songs rule does not reproduce the current order"
    log.append("All Songs rule (longest first, ties in table order) reproduces the current order: ok")

    ref_paths = {t["path"].lower() for t in rsd["tracks"]}
    csz, rsz = sizes(cur), sizes(ref)
    by_size = {}
    for t in rsd["tracks"]:
        by_size.setdefault(rsz[t["path"].lower()], []).append(t)
    changed = []
    for t in sd["tracks"]:
        if t["path"].lower() in ref_paths:
            continue
        same = by_size.get(csz[t["path"].lower()], [])
        assert len(same) == 1, f"no unique size pair for {t['path']}"
        r = same[0]
        assert r["filetype"] == t["filetype"] == 2
        before = {n: t[n] for n, _ in FIELDS}
        for n, off in FIELDS:
            struct.pack_into("<I", data, t["offset"] + off, r[n])
        changed.append((t["index"], t["path"], r["path"], before, {n: r[n] for n, _ in FIELDS}))
    log.append(f"songs added by this program (path not in the reference): {len(changed)}")
    for i, path, rpath, b, a in changed:
        log.append(f"  #{i} {path} <- {rpath}: " + ", ".join(f"{n} {b[n]}->{a[n]}" for n, _ in FIELDS))

    tracks = [dict(t, stop_ms=struct.unpack_from("<I", data, t["offset"] + 12)[0]) for t in sd["tracks"]]
    order = master_order(tracks)
    for k, i in enumerate(order):
        struct.pack_into("<I", data, master["offset"] + 44 + 4 * k, i)
    moved = sum(1 for a, b in zip(order, master["members"]) if a != b)
    log.append(f"All Songs positions that changed: {moved}")

    # Checks.
    out = appledb_parse(bytes(data))
    rm = [l for l in rsd["lists"] if l["type"] == 1][0]["members"]
    log.append(f"All Songs order equals the reference's: {[l for l in out['lists'] if l['type'] == 1][0]['members'] == rm}")
    for t, o in zip(sd["tracks"], out["tracks"]):
        diff = [k for k in range(len(t["raw"])) if t["raw"][k] != o["raw"][k]]
        assert all(any(off <= k < off + 4 for _, off in FIELDS) for k in diff), f"unexpected change in #{t['index']}"
    lists_same = all(a["members"] == b["members"] and a["head"] == b["head"]
                     for a, b in zip(sd["lists"], out["lists"]) if a["type"] != 1)
    log.append(f"other lists unchanged: {lists_same}; header unchanged: {out['head'] == sd['head']}; "
               f"length unchanged: {len(data) == len(sd['data'])}")
    for t, r in ((t, by_size[csz[t['path'].lower()]][0]) for t in out["tracks"] if t["index"] in {c[0] for c in changed}):
        assert r["pregap"] + r["samples"] + r["postgap"] == t["pregap"] + t["samples"] + t["postgap"]
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "iTunesSD").write_bytes(data)
    (out_dir / "build.txt").write_text("\n".join(log) + "\n", encoding="utf-8")
    print("\n".join(log))


def appledb_parse(blob):
    tmp = Path(sys.argv[3]) / "_parse.tmp"
    tmp.parent.mkdir(parents=True, exist_ok=True)
    tmp.write_bytes(blob)
    try:
        return appledb.read_itunessd(tmp)
    finally:
        tmp.unlink()


if __name__ == "__main__":
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    main(*sys.argv[1:])
