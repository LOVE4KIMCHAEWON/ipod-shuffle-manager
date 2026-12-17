# Device behaviour study: how iTunes manages the 4th-generation shuffle

This folder holds the black-box study that the device data layer must rest on. iTunes 12.13.1 is the reference implementation. Its behaviour is observed through its inputs and outputs only: device snapshots before and after an operation, the order of file-system changes during it, and playback on the shuffle. iTunes is never decompiled or modified.

Nothing here writes to the shuffle. The owner performs every iTunes operation and every playback test. A write by this study's tools would need the owner's explicit approval first.

Device samples, copied audio and monitor logs live in `samples/` and `logs/`. Both are ignored by Git: they hold the owner's music metadata and Apple's database files.

## Tools

All tools are plain Python 3 and share nothing with the application's parsers.

- `tools/snapshot.py DEVICE_ROOT OUT` copies `iPod_Control/iTunes/*` and lists every file and folder from its directory entry: long name, 8.3 name, size, FAT creation and write times, attributes. Files are opened with every share mode, so iTunes is never blocked. No song is opened.
- `tools/observe.py DEVICE_ROOT NAME` snapshots `samples/NAME-before`, records each create, delete, rename and write on the volume in order into `logs/NAME.log` (ReadDirectoryChangesW), stops 45 s after iTunesSD changes (or on Ctrl+C), snapshots `samples/NAME-after` and writes `samples/NAME-diff.txt`. Windows refuses to eject the shuffle while it runs. Reads are not recorded: FAT keeps no access time, and Process Monitor would need a kernel driver, which needs the owner's approval.
- `tools/diffsnap.py BEFORE AFTER [REPORT]` compares two snapshots. Tracks and playlists are matched by their 64-bit IDs, so moves show as index changes and every changed byte of a matched record is named.
- `tools/appledb.py` reads iTunesSD and iTunesDB from raw bytes. It names only positions that iTunes output has confirmed and leaves every other byte raw.
- `tools/pair.py MANIFEST ITUNES_SAMPLE OURS_SAMPLE [REPORT]` pairs the same audio file in an iTunes sample and in this program's sample, by device file size, and compares their iTunesSD records, table and list placement and play state. `samples/A1-vs-F1.txt` is its report for A1 against F1.
- `manager_tests.exe --device ROOT` (application build) checks that the application's iTunesSD writer reproduces a sample byte for byte. All four iTunes samples (R0, S01, E1-nochange-2, A1 after) pass.

Run them with `python -I -B`.

## Samples

| Sample | Written by | What it is | Plays on the shuffle |
| --- | --- | --- | --- |
| `R0-itunes-0925` | iTunes, 25 Sep 2026 | The device before this program first wrote to it. Database files plus a file listing without FAT times. | Yes (years of use) |
| `T1-tone-append` | This program, 16 Dec | R0 with one synthetic AAC tone appended by the append path: end of the track table, master playlist only. | Yes, accepted by the owner |
| `F1-ours-64c7bb8` | This program, 17 Dec 10:21 | Full sync by release 64c7bb8: Playlist A (31 songs) replaced by a new playlist Playlist B (26 songs transcoded to AAC). Captured before iTunes rewrote it. | No: Playlist B in order gives no reaction; Playlist B in shuffle plays all songs |
| `S01-itunes-1032-after-open` | iTunes, 17 Dec 10:32 | iTunes opened by the owner auto-synced the device back to its selected playlists. | Not tested separately |
| `A1-our-aac` | This program's encoder | Byte-identical copies of the 26 AAC files of F1, named by playlist order and title. `A1-our-aac-manifest.tsv` maps them to F1. | See A1 |
| `E1-nochange-*` | iTunes, 18 Dec | The first run caught iTunes still restoring Playlist A (146.65 MB of transfers), so it is not a no-change sync. Use it only for how iTunes transfers files. | Not tested |
| `E1-nochange-2-*` | iTunes, 18 Dec | A sync with nothing to change. | Not tested |
| `A1-itunes-our-aac-*` | iTunes, 18 Dec | iTunes synced playlist `TestB` (the 26 files of `A1-our-aac`) in place of Playlist A. The 26 device files hash identical to the manifest. | Yes: plays correctly (owner) |
| `F2-ours-7cdbce3` | This program, release 7cdbce3, 18 Dec 02:33 | Full sync with Playlist B, after an unrecorded iTunes write at about 02:12. Snapshot after the owner's test, including VoiceOverDB, CacheInfo.plist, the language plists and Device/PData. The 26 songs hash identical to the manifest. | No: selecting Playlist B falls back to All Songs |
| `G1-ours-r3-plays` | F2 + R4 + R5 + R3 (owner-approved single-file writes), 18 Dec | The success sample: the state that plays. Databases, plists and a full listing with FAT times; iTunesPState as the firmware left it. | Yes: playback fully normal (owner) |

## Experiments

Each experiment changes one variable. Its record is the `NAME-before`/`NAME-after` snapshots, `logs/NAME.log`, `NAME-diff.txt` and the owner's playback result: in-order play of a chosen playlist, shuffle restricted to that playlist, and switching playlists.

| Id | Question | Operation (by the owner) | Status |
| --- | --- | --- | --- |
| P0 | Does iTunes' own output play correctly on this shuffle? | Test S01 as it is. | Superseded by A1 |
| E1 | What does a sync without changes rewrite, and does it reset playback state? | Sync in iTunes with no change, under `observe.py`. | Done: `E1-nochange-2` |
| A1 | Is the fault in the AAC files or in the database? | Add `samples/A1-our-aac` to iTunes, make a playlist of them, replace Playlist A with it in the shuffle's sync settings, sync under `observe.py`. iTunes then writes its own database around this program's exact audio files. | Done: plays correctly |

A1 cleared the audio: the same bytes play when iTunes writes the databases around them. Release 7cdbce3 matched iTunes' iTunesSD container and ordering, and still failed (F2). [DIFF-A1-F2.md](DIFF-A1-F2.md) lists every difference between A1 and F2.

### R4 first: VoiceOverDB on the F2 state (needs the owner's approval to write)

The shuffle still holds F2: on 18 December, iTunesDB, iTunesSD, iTunesStats, iTunesPState, VoiceOverDB and Playlist B's announcement matched the snapshot in size and write time, and Music and Speakable held 280 and 346 files, as in the snapshot. R4 changes one file and leaves everything else as F2.

- **Written:** `E:\iPod_Control\Speakable\VoiceOverDB`, replaced by `samples/R4-voiceoverdb/VoiceOverDB`: 17,287 bytes, SHA-256 `4076BB1D…D658`. `tools/vo_update.py` builds it from F2's file by iTunes' update rule (VOICEOVERDB.md):
  - TestB's SSLP and its 26 SSRT records are removed;
  - Playlist B's SSLP is added, with language code 7, like every playlist;
  - 26 SSRT records are added for F2's track IDs, with the hash of `" title , artist "` from F2's iTunesDB and the language code iTunes gave the same audio in A1;
  - every other record stays byte for byte;
  - the header sums and counts are recomputed.

  It covers F2's iTunesSD completely (274 of 274 tracks, 8 of 8 playlists).
- **Not written:** everything else, including the lower-case announcement names (R2).
- **Undo:** copy back `samples/F2-ours-7cdbce3/files/iPod_Control/Speakable/VoiceOverDB`: 17,494 bytes, SHA-256 `DC0A8801…D73C`, the file the device holds now.
- **Test by the owner:** select Playlist B. Then play in order, shuffle within Playlist B, switch playlists, and listen to the VoiceOver announcements.

**Result (owner, 18 December):** **failed.** VoiceOver now announces "Playlist B", but selecting it still enters All Songs. VoiceOverDB alone does not cause the fault. The R4 file stays on the device, because the application must maintain VoiceOverDB in any case. The next experiment starts from F2 + R4.

### R5 next: iTunesDB playlist records on F2 + R4 (needs the owner's approval to write)

**Base state.** F2 with R4's VoiceOverDB. Checked on 18 December: the device's iTunesDB is 480,346 bytes, SHA-256 `1095A201…A69F`, identical to the F2 snapshot, and VoiceOverDB is R4's `4076BB1D…D658`.

**Written.** Only `E:\iPod_Control\iTunes\iTunesDB` is replaced, by `samples/R5-itunesdb/iTunesDB`: 482,354 bytes, SHA-256 `788BE17F…D5AF`. `tools/r5_build.py` builds it from F2's database.

- The `mhbd` header changes only in its total length.
- Track, album and smart-list sections (datasets 1, 4, 5 and 9) stay byte for byte.
- Datasets 2 and 3 are rebuilt identically:
  - **Playlist B's header:**
    - created and modified dates;
    - the library ID at +0x3C;
    - its own ID at +0x44;
    - 0x01000000 at +0x54.
  - **Playlist B's mhods:** 100 and 102 are added, equal to those of the six lists in this database that use the default view, as iTunes did for TestB.
  - **Playlist B's 26 items and the 26 new master items:**
    - a fresh unique number, which their mhod 100 repeats;
    - the track ID at +0x2C;
    - a fresh unique 64-bit value at +0x3C;
    - the track's date added at +0x1C.

    That date is 0, because these 26 tracks' own date-added field (`mhit`+0x68) is still 0. That field belongs to R6 and is not changed here.
  - **The 248 kept master items** get back the records iTunes wrote in A1, with the current track number at +0x18. This program had zeroed their dates, track IDs and +0x3C values.
  - **The 248 items of the seven kept lists** take their mhod 100 value as their number again, which is A1's number.

**Checks on the built file:**

- the two datasets are identical;
- item numbers and +0x3C values are unique;
- every item's +0x2C is its track's ID and +0x1C its track's date added;
- every list item's mhod 100 equals its number;
- track IDs equal iTunesSD's, and 274 of 274 paths equal iTunesSD's and exist on the device;
- the master holds every track once;
- all 8 playlists have iTunesSD's members in iTunesSD's order.

**Undo.** Copy back `samples/F2-ours-7cdbce3/files/iPod_Control/iTunes/iTunesDB` (480,346 bytes, `1095A201…A69F`).

**Written (owner-approved, 18 December 06:16).** The device's iTunesDB was `1095A201…A69F` before the write and reads back as `788BE17F…D5AF`. iTunesSD and VoiceOverDB were unchanged. Record: `samples/R5-itunesdb/write-log.txt`.

**Result (owner, 18 December):** **failed.** Playlist B still cannot be entered. The R5 file stays on the device.

### Owner's observations on F2 + R4, before R5

- All Songs in shuffle plays songs from several playlists, apparently within a limited set, and never a Playlist B song.
- All Songs in order plays only a few songs. Many songs heard in shuffle never come up.
- Playlist B is announced, but selecting it falls back to All Songs.
- **Every older playlist plays correctly.** The two failing lists, All Songs and Playlist B, are the two that contain the 26 tracks this program wrote. The working lists hold only tracks iTunes wrote.

This points at the 26 track records or their files, not at playlist records. In iTunesSD, All Songs runs longest first, and its first new track is at position 29. A firmware that stops or restarts on an unplayable track would give the limited set in both modes. That is a hypothesis.

### R3 prepared: the 26 tracks' timing fields in iTunesSD (needs the owner's approval to write)

**Finding.** This program declares more audio than the files hold, on every one of the 26 new tracks and on no other track.

- This program's AAC files hold `frames` × 1,024 samples. Their `stts` gives one frame a duration of 1,509 and one of 1,025, so `mdhd` claims 485 or 486 samples more than the frames decode to. A1's iTunes copies are the same bytes and play.
- **iTunes:** `pregap` + `samples` + `postgap` = `frames` × 1,024 exactly, with `pregap` 2112. DOCTOR, with its irregular `stts`, is 15 short. `stop_ms` = (`samples` + `postgap`) / 44.1.
- **This program:** `pregap` 0, `postgap` 0, `samples` = the `mdhd` duration. That is 442–494 samples (10–11 ms) beyond the last frame. `stop_ms` follows it and is 58–60 ms longer than iTunes'.
- T1's tone had `pregap` and `postgap` 0 and played. Zero gaps alone are therefore not the suspect; the overshoot is.

**Written if approved.** Only `E:\iPod_Control\iTunes\iTunesSD`, replaced by `samples/R3-itunessd/iTunesSD`: 105,800 bytes, SHA-256 `E4CA9BDF…B0CD`. `tools/r3_build.py` builds it from F2's iTunesSD:

- the 26 records take `stop_ms`, `pregap`, `postgap` and `samples` from the iTunes record of the same audio in A1, paired by file size;
- no other byte of any record changes, including paths, IDs, album, artist, track and disc;
- All Songs is reordered by iTunes' rule from the new lengths. The rule reproduces F2's current order from F2's lengths. Six positions move, and the order becomes A1's;
- the header, the other eight lists and the file length are unchanged.

**Base state.** The device as it is after R5. Its iTunesSD is F2's: 105,800 bytes, `0FF4492E…C1BE`.

**Not written.** iTunesDB keeps this program's timing values in the 26 `mhit` records, so the two databases disagree on them for the duration of the test.

**Undo.** Copy back `samples/F2-ours-7cdbce3/files/iPod_Control/iTunes/iTunesSD`: 105,800 bytes, `0FF4492E…C1BE`.

**Written (owner-approved, 18 December 06:32).** The device's iTunesSD was `0FF4492E…C1BE` before the write, with R5's iTunesDB and R4's VoiceOverDB verified, and reads back as `E4CA9BDF…B0CD`. iTunesDB and VoiceOverDB were unchanged. Record: `samples/R3-itunessd/write-log.txt`.

**Result: playback fully normal** (owner, 18 December). The firmware did not play a record whose `samples` (and stop time) promised audio past the last frame, and refused a list made only of such records. R4 and R5 had no effect on playback but stay part of iTunes' format. The state is kept as `G1-ours-r3-plays`. The owner ended the single-variable experiments; the rules are implemented in the application (HANDOFF.md, 18 December, "iTunes' data rules in the sync").

**Order after R3.** If R3 fails, the next suspect is R1, the 26 file names (12 lower-case hex digits and `.M4A`, a long name; iTunes uses 4 letters and `.m4a`, an 8.3 name). Testing it renames 26 files and changes the iTunesSD paths, and iTunesDB's paths should follow. The album, artist, track and disc numbers of the new records come after that. R6 waits until a test shows that the firmware reads iTunesDB.

### Single-variable plan on A1 (each step needs the owner's approval to write)

E0 puts A1 back on the device as the positive control. Each variant then changes one thing in E0 and is undone before the next. E0 must first prove that the 248 kept tracks' paths, IDs and announcements match the restored databases, not only the four database files.

| Step | Change from A1 | Device writes |
| --- | --- | --- |
| E0 | none: A1's iTunesSD, iTunesDB, iTunesStats and iTunesPState; the 26 songs renamed to A1's names; the 26 + 1 announcements renamed to A1's names. Their audio is this program's speech, because iTunes' announcements were deleted by F2. | 4 database files, 53 renames |
| V1 | the 26 track records take F2's values for `stop_ms`, `pregap`, `postgap`, `samples`, track, disc, album and artist (R3 and tags) | iTunesSD |
| V2 | the 26 songs take F2's names, and the iTunesSD path fields follow (R1) | 26 renames, iTunesSD |
| V3 | the 27 announcements take lower-case names (R2) | 27 renames |
| V4 | the playlist takes F2's ID `52a9757b977e01b9` in iTunesSD, with its announcement renamed to match. VoiceOverDB then has no record for it (R4). | iTunesSD, 1 rename |
| V5 | iTunesDB's new playlist and track records in this program's form (R5, R6), only if V1 to V4 all play | iTunesDB |

A variant that fails is split further. For example, V1 splits into timing fields, track and disc, and album and artist.

See [FIELDS.md](FIELDS.md) for the behaviour confirmed so far.

## Final result (18 December 2026)

Release 1.1.0 implements the R1–R6 rules (HANDOFF.md, "iTunes' data rules in the sync") and passed the owner's hardware acceptance: every playlist and All Songs play in order and shuffled, shuffle stays within the playlist, switching works, and songs are announced title first. R3 was the cause of the playback fault. `G1-ours-r3-plays` stays the local success sample. Open, non-blocking: iTunes two-way compatibility on hardware, the `" . "` separator rule, further VoiceOverDB language codes and conditioned text, and iTunes' `samples`/`postgap` split.
