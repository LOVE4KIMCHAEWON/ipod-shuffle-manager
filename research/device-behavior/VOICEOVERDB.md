# Speakable/VoiceOverDB

What iTunes writes, from two iTunes versions of the file on this shuffle:

- **V-old** (18,065 bytes): the copy in every backup from 16 December (`.phase0/fault-20261217/device-now`). It is also the A1-before state, by size and by its coverage of A1-before's iTunesSD.
- **V-A1** (17,494 bytes): iTunes' A1 sync (`samples/F2-ours-7cdbce3/files/iPod_Control/Speakable/VoiceOverDB`, unchanged on the device since 02:08:16).

The reader is `tools/voiceover.py`. This program has never written this file, so F2 still holds V-A1.

## Layout (little-endian)

| Offset | Size | Field | V-old / V-A1 | Rule |
| --- | --- | --- | --- | --- |
| 0 | u32 | version | 3 / 3 | constant |
| 4 | u32 | offset of the voice table | 46 / 46 | constant |
| 8 | u32 | Σ (length + 1) over keyed records | 15,076 / 14,500 | checked exactly on both |
| 12 | u32 | Σ (length + 1) over number records | 181 / 181 | 10 records, 171 bytes |
| 16 | u32 | keyed record count (SSRT + SSLP + SSYS) | 360 / 355 | checked |
| 20 | u32 | number record count | 10 / 10 | checked |
| 24 | 4 × (u16, u16) | (3, 26134) (3, 17426) (3, 25485) (3, 100) | same | meaning unknown; keep |
| 40 | u32 | voice count | 29 | |
| 44 | u16 | default language code | 7 | the host's language (Chinese) |
| 46 | 29 × 108 | voices: u32 1, then locale, engine (`Nuance`), voice name, engine version, zero-padded | same | the kit's voices, e.g. `zh_CN Mei-Ling 3.5.2.3.10020` |
| 3178 | | records to the end of the file | | |

Each record has the following fields:

| Field | Size |
| --- | --- |
| length | u16 |
| text length | u16 |
| key | |
| language code | u8 |
| text | text length bytes, UTF-8, NUL included |

The key has one of two forms:

- **Number record:** u16 0, then u64 FNV-1(text). Holds the digits "1" to "10".
- **Keyed record:** a 4-byte tag, then the 8-byte item ID, then u64 FNV-1 of the spoken phrase.

FNV-1 here is the 64-bit hash: basis 0xCBF29CE484222325, prime 0x100000001B3, multiply then XOR, over UTF-8 bytes.

| Tag | Item ID | Spoken phrase hashed | Evidence |
| --- | --- | --- | --- |
| `SSRT` | track ID, raw bytes as at iTunesSD `rths`+328 and iTunesDB `mhit`+0x70 | `" " + title + " , " + artist + " "`; an empty artist leaves `" title ,  "` | 255 of 274 A1 tracks |
| `SSRT` | (same) | `" " + title + " . " + artist + " "` | the other 19. What selects " . " is not known: it is not the language, word count, or a hyphen or comma in the title. |
| `SSLP` | playlist ID (iTunesSD `lphs`+16, iTunesDB `mhyp`+0x1C) | the name | 8 of 8 |
| `SSYS` | equals the hash | the message, e.g. `Genius 混合曲目`, `电池电量 25%` | 2 of 2 tested |

- **Language code.** For a track, it is the language the engine detected for the phrase: 0 English, 7 Chinese, 20 Japanese, 21 Korean; 24, 25 and 33 also occur, for single English words. Every playlist, system and number record carries the default code 7, including `TestB`. The code table of the kit is not known yet; it is not an index into the voice table.
- **Text.** It is present only when the engine's conditioned input differs from the phrase: phonetic markup (`\x1b/+ R+i.'m@s.tE0R+d\x1b/+` for "Remastered"), Japanese readings (katakana for a name written in kanji), pinyin for digits, or changed spacing. 110 of 365 records in V-A1 have it.

## Relation to the other files

- Every iTunesSD track and playlist has a record with its ID, and a WAV in `Speakable/Tracks` or `Speakable/Playlists`. The WAV is named by the byte-reversed ID in upper-case hex. In A1 the records cover 274 of 274 tracks and 8 of 8 playlists; in V-old they cover 279 of 279 tracks and 8 of 8 playlists.
- Records may outlive their items. V-A1 has 57 track records and 3 playlist records whose items are on neither the device nor R0. No WAV exists for them.
- The hash ties the record to the track's current title and artist. With the voice table, this is what lets iTunes decide whether an announcement is current. The VoiceOver kit that iTunes loads exports a sync-info API next to its speech functions: `VVViTSLOpenSyncSession`, `VVViTSLIsSyncRequired`, `VVViTSLIsRegenerateRequired`, `VVViTSLUpdateSyncInfo`, `VVViTSLDeleteSyncInfo` and `VVViTSLCloseSyncSession`. Those names come from the export table only; nothing was disassembled. Whether the shuffle's firmware reads this file is not known.

## Update rule (V-old to V-A1, iTunes' A1 sync)

| Records | Count | Items |
| --- | --- | --- |
| Deleted | 31 SSRT, 1 SSLP | Playlist A and its tracks: in A1-before's iTunesSD, removed by this sync |
| Added | 26 SSRT, 1 SSLP | TestB and its tracks: added by this sync |
| Kept byte for byte | 248 SSRT, 7 SSLP | items on the device before and after |
| Kept byte for byte | 57 SSRT, 3 SSLP | stale items, on neither iTunesSD |
| Kept byte for byte | 13 SSYS, 10 numbers | |

So iTunes deletes the records of what the sync deletes and adds records for what it adds. It neither collects stale records nor rewrites current ones. The order of records is not kept:

- The tag blocks moved from numbers, SSYS, SSLP, SSRT to numbers, SSRT, SSLP, SSYS.
- Within SSRT, SSLP and SSYS the order changed, sorted neither by ID nor by hash.

Readers therefore cannot depend on order. A sync with nothing to change (E1-nochange-2) rewrote the file with identical content, before iTunesDB.

## Open

1. Which phrases take " . ".
2. The language-code table, and whether iTunes stores the detected language or the default for tracks with mixed scripts.
3. The engine's text conditioning, which produces the stored text.
4. The meaning of the four (u16, u16) pairs.
5. Whether the firmware uses the file. The R4 experiment in README.md answers this for the F2 fault.

Items 1 to 3 belong to the kit's sync-info API. Calling that API in an isolated process, with copies, is the way to reproduce them without reimplementing Apple's text rules.

## In the application (18 December)

`update_voiceover_db` in `src/shuffle.cpp` applies the update rule above. A record is current when it hashes the comma or the dot phrase. A new song record takes the language of the clip generated in the same sync, or the engine's detection of the phrase for a clip iTunes made (`Engine::Detect`), mapped to 0, 7, 20 or 21; any other language takes the file's default. New records carry no text. The engine receives the comma phrase itself, title first. A shuffle without VoiceOverDB keeps none.
