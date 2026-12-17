"""Apply iTunes' observed VoiceOverDB update rule offline, for the R4 experiment.

Usage: vo_update.py BASE_VOICEOVERDB OLD_SAMPLE NEW_SAMPLE OUT_FILE [LANG_SAMPLE]

The rule, from iTunes' A1 sync (see VOICEOVERDB.md): records whose item the sync removed
(present in OLD_SAMPLE's iTunesSD, absent from NEW_SAMPLE's) are deleted; items new in NEW_SAMPLE
get a record; every other record stays byte for byte, stale ones included. A new track record
takes the hash of " title , artist " from NEW_SAMPLE's iTunesDB. Playlists take the file's
default language, as all iTunes playlist records do. A new track takes the language code
iTunes gave the same audio in LANG_SAMPLE (paired by file size), because the code table of the
engine is not known yet. Text stays empty.
"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import appledb  # noqa: E402
import voiceover  # noqa: E402


def sample_files(sample):
    p = Path(sample) / "files" / "iPod_Control"
    return p if p.exists() else Path(sample) / "iPod_Control"


def sizes(sample):
    out = {}
    for line in (Path(sample) / "listing.tsv").read_text(encoding="utf-8").splitlines()[1:]:
        c = line.split("\t")
        if len(c) >= 4 and c[0] == "F":
            out[c[1].lower()] = int(c[3])
    return out


def strings(sample):
    flat, _ = appledb.flatten_itunesdb(appledb.read_itunesdb(sample_files(sample) / "iTunes" / "iTunesDB"))
    out = {}
    for k, c in flat.items():
        if (k[0] == "mhit" and len(k) == 2) or (k[0] == "mhyp" and len(k) == 3):
            d = {}
            for ch in c.children:
                if ch.tag == b"mhod" and appledb.mhod_type(ch) in (1, 4):
                    d[appledb.mhod_type(ch)] = appledb.mhod_text(ch)
            out[k[-1]] = d
    return out


def record(tag, item, phrase, lang):
    key = tag.encode() + bytes.fromhex(item) + voiceover.fnv1(phrase.encode("utf-8")).to_bytes(8, "little") + bytes([lang])
    return struct.pack("<HH", 4 + len(key), 0) + key


def build(base, old, new, lang_sample=None):
    v = voiceover.parse(base)
    sd_old = appledb.read_itunessd(sample_files(old) / "iTunes" / "iTunesSD")
    sd_new = appledb.read_itunessd(sample_files(new) / "iTunes" / "iTunesSD")
    ids = lambda sd: ({t["dbid"] for t in sd["tracks"]}, {l["dbid"] for l in sd["lists"] if l["type"] != 1})
    (ot, ol), (nt, nl) = ids(sd_old), ids(sd_new)
    remove = {("SSRT", i) for i in ot - nt} | {("SSLP", i) for i in ol - nl}
    have = {(r["tag"], r["id"]) for r in v["records"]}
    add_t = [t for t in sd_new["tracks"] if ("SSRT", t["dbid"]) not in have]
    add_l = [l for l in sd_new["lists"] if l["type"] != 1 and ("SSLP", l["dbid"]) not in have]
    text = strings(new)
    lang_of = {}
    if lang_sample:
        ls, ns = sizes(lang_sample), sizes(new)
        by_size = {}
        lsd = appledb.read_itunessd(sample_files(lang_sample) / "iTunes" / "iTunesSD")
        lv = {r["id"]: r["lang"] for r in voiceover.parse((sample_files(new) / "Speakable" / "VoiceOverDB").read_bytes())["records"]}
        for t in lsd["tracks"]:
            if t["dbid"] in lv:
                by_size.setdefault(ls.get(t["path"].lstrip("/").lower()), []).append(lv[t["dbid"]])
        for t in add_t:
            got = by_size.get(ns.get(t["path"].lstrip("/").lower()))
            if got and len(set(got)) == 1:
                lang_of[t["dbid"]] = got[0]
    kept = [r for r in v["records"] if (r["tag"], r["id"]) not in remove]
    blob = bytearray(base[:v["head"][1] + 108 * len(v["voices"])])
    raw = {}
    o = len(blob)
    while o < len(base):
        ln = struct.unpack_from("<H", base, o)[0]
        raw[o] = base[o:o + ln]
        o += ln
    groups = {}
    for r in kept:
        groups.setdefault(r["tag"], []).append(raw[r["offset"]])
    missing = []
    for t in add_t:
        d = text.get(t["dbid"], {})
        if t["dbid"] not in lang_of:
            missing.append(t["dbid"])
        groups.setdefault("SSRT", []).append(record("SSRT", t["dbid"], voiceover.track_phrase(d.get(1), d.get(4)),
                                                    lang_of.get(t["dbid"], v["lang"])))
    for l in add_l:
        groups.setdefault("SSLP", []).append(record("SSLP", l["dbid"], text.get(l["dbid"], {}).get(1) or "", v["lang"]))
    order = []
    for r in v["records"]:
        if r["tag"] not in order:
            order.append(r["tag"])
    for tag in order:
        for rec in groups.get(tag, []):
            blob += rec
    recs = [r for tag in order for r in groups.get(tag, [])]
    keyed = [r for r in recs if r[4:6] == b"SS"]
    nums = [r for r in recs if r[4:6] != b"SS"]
    struct.pack_into("<4I", blob, 8, sum(len(r) + 1 for r in keyed), sum(len(r) + 1 for r in nums), len(keyed), len(nums))
    report = (f"removed {sorted(remove)}\nadded tracks {len(add_t)}, playlists {[l['dbid'] for l in add_l]}\n"
              f"tracks without a paired language code (default used): {missing}\n"
              f"records {len(v['records'])} -> {len(recs)}, bytes {len(base)} -> {len(blob)}")
    return bytes(blob), report


if __name__ == "__main__":
    base = Path(sys.argv[1]).read_bytes()
    blob, report = build(base, sys.argv[2], sys.argv[3], sys.argv[5] if len(sys.argv) > 5 else None)
    Path(sys.argv[4]).parent.mkdir(parents=True, exist_ok=True)
    Path(sys.argv[4]).write_bytes(blob)
    check = voiceover.parse(blob)
    print(report)
    print("re-parsed:", voiceover.summary(blob), "end", check["end"], "size", len(blob))
