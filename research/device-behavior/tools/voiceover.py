"""Read iTunes' Speakable/VoiceOverDB and relate it to iTunesSD, iTunesDB and the announcement files.

Layout found in samples written by iTunes 12 for a 4th generation shuffle (all little-endian):

    0   u32 version (3)
    4   u32 46: offset of the voice table
    8   u32 unknown (14500 in every copy so far)
    12  u32 unknown
    16  u32 count of keyed records (SSRT + SSLP + SSYS)
    20  u32 count of number records
    24  4 x (u16, u16) unknown
    40  u32 voice count
    44  u16 default language code (7 on this host, Chinese)
    46  voices, 108 bytes each: u32 1, locale, engine, voice name, engine version (zero-padded strings)
    then records, each: u16 length, u16 text length, key, u8 language code, text (UTF-8, NUL-terminated)
        number record key: u16 0, u64 FNV-1(text)
        keyed record key:  4-byte tag, 8-byte item ID (raw iTunesSD byte order), u64 FNV-1 of the spoken string
            SSRT track:    item = track ID, spoken string = " " + title + " , " + artist + " "
            SSLP playlist: item = playlist ID, spoken string = name
            SSYS message:  item = hash = FNV-1 of the message
        The text holds the engine input only when it differs from the spoken string (readings, markup).
"""
import struct
import sys
from pathlib import Path

M64 = 0xFFFFFFFFFFFFFFFF


def fnv1(data, h=0xCBF29CE484222325):
    for c in data:
        h = ((h * 0x100000001B3) & M64) ^ c
    return h


def track_phrase(title, artist):
    return f" {title or ''} , {artist or ''} "


def parse(blob):
    head = struct.unpack_from("<6I", blob, 0)
    pairs = [struct.unpack_from("<HH", blob, o) for o in range(24, 40, 4)]
    nvoice = struct.unpack_from("<I", blob, 40)[0]
    lang = struct.unpack_from("<H", blob, 44)[0]
    voices = []
    for i in range(nvoice):
        e = blob[head[1] + 108 * i:head[1] + 108 * (i + 1)]
        voices.append((struct.unpack_from("<I", e)[0], [p.decode() for p in e[4:].split(b"\0") if p]))
    o = head[1] + 108 * nvoice
    records = []
    while o < len(blob):
        ln, tl = struct.unpack_from("<HH", blob, o)
        body = blob[o + 4:o + ln]
        key, text = body[:ln - 4 - tl], body[ln - 4 - tl:]
        if key[:2] == b"SS":
            records.append({"offset": o, "tag": key[:4].decode(), "id": key[4:12].hex(), "hash": key[12:20].hex(),
                            "lang": key[20], "text": text})
        else:
            records.append({"offset": o, "tag": "NUM", "id": key[2:10].hex(), "hash": key[2:10].hex(),
                            "lang": key[10], "text": text, "pad": key[:2].hex()})
        o += ln
    return {"head": head, "pairs": pairs, "voices": voices, "lang": lang, "records": records, "end": o}


def summary(blob):
    v = parse(blob)
    tags = {}
    for r in v["records"]:
        tags[r["tag"]] = tags.get(r["tag"], 0) + 1
    return f"head {v['head']} pairs {v['pairs']} voices {len(v['voices'])} lang {v['lang']} records {tags}"


if __name__ == "__main__":
    for p in sys.argv[1:]:
        print(p, summary(Path(p).read_bytes()))
