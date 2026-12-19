# iPod Manager handoff

## Version 1.1.0: hardware acceptance and development freeze (18 December 2026)

### Acceptance

The owner synced the shuffle with the release built from 7b55b4e and accepted it on the hardware. The playback fault and the announcement order are both resolved:

- All Songs and every playlist play in order and shuffled;
- shuffle stays within the chosen playlist, and switching playlists works;
- songs are announced title first, and playlists by their name.

This is the final state of the R1–R6 work. The success sample of the device before the release is `research/device-behavior/samples/G1-ours-r3-plays` (local only).

### Version 1.1.0

- The version is 1.1 in `CMakeLists.txt`, the resource file, the About box, the user guide and the package name (`iPodManager-v1.1.zip`). The application code is the accepted code; only these version strings changed.
- [RELEASE_NOTES.md](RELEASE_NOTES.md) lists the changes and the non-blocking limitations. The README was rewritten for the public repository, with screenshots of the synthetic UI fixture (`docs/screenshots`).
- Personal data was removed from the tracked documents:
  - the device identifier;
  - the owner's playlist names;
  - the artist names used as experiment playlist names, now "Playlist A" (replaced), "Playlist B" (the 26-song playlist) and "TestB" (iTunes' copy in A1);
  - two song and artist references.

  Samples, logs, backups and the local library stay outside Git.

### Release package

`tools/package.ps1 -Dist .phase0/release-v1.1/staged-release` (`package.txt`):

- `iPodManager.exe`: 2,532,352 bytes, SHA-256 `864bc22f…373a`.
- `iPodManager-v1.1.zip`: 74,066,924 bytes, SHA-256 `5751fd34…d92a`.

Against the accepted executable (`a6713637…4107`), 18 bytes differ:

- the version in the About text;
- the VERSIONINFO numbers and strings;
- the link stamp and build ID, which the linker derives from the content.

The code is the accepted code.

`dist` now holds 1.1. A first attempt was refused while the application was running and changed nothing. After the owner closed the application, `.phase0/release-v1.1/publish_local.py .phase0/release-v1.1/staged-release` (`formal-release.txt`):

- replaced the executable and the user guide;
- put `iPodManager-v1.1.zip` in place of `iPodManager-v1.0.zip`;
- verified 2,719 personal files and 51 VoiceOver runtime files by SHA-256.

The accepted 1.0 build (`a6713637…4107`, ZIP `f7ca8228…199d`) is kept in `.phase0/release-v1.1/previous-release`.

Public repository: https://github.com/LOVE4KIMCHAEWON/ipod-shuffle-manager (release v1.1.0 with `iPodManager-v1.1.zip`). It was pushed with the project-local GitHub CLI (`.phase0/tools/gh`, config in `.phase0/tools/gh-config`).

The public repository is published from a fresh single-commit history (`.phase0/github-export`), because earlier commits of these documents contain the removed personal data. The local history is unchanged.

### Freeze

No further changes to the accepted sync code, no further research, no device writes. Follow-ups, none of them blocking:

- iTunes two-way compatibility (acceptance criteria 1 and 7) is not verified on hardware;
- VoiceOver details: the `" . "` separator, language codes beyond 0/7/20/21, conditioned record text, the kit's sync-info functions;
- iTunes' `samples`/`postgap` split without gapless metadata.

## iTunes' data rules in the sync (18 December 2026)

### Owner's result and instructions

- **R3 passed on the hardware:** with iTunes' four timing values in the 26 new iTunesSD records (and the R4 VoiceOverDB and R5 iTunesDB still on the device), playback is fully normal: Playlist B, All Songs, in order and shuffled.
- The owner then reported that this program's announcements say "artist – title"; iTunes says "title – artist".
- Instructions: compute the timing rule (never copy A1's values); implement the R1–R6 rules the evidence supports; fix the announcement text against iTunes' samples; keep sync performance (no full scans, hashes, full backups or long preparation); keep the playing device state as a success sample; no more single-variable experiments; no device write without approval.
- The playing state is saved read-only as `samples/G1-ours-r3-plays` (iTunesDB `788BE17F…`, iTunesSD `E4CA9BDF…`, VoiceOverDB `4076BB1D…`, iTunesPState `A329971C…`, changed by the firmware).

### Evidence used

- **R3:** iTunes' records satisfy `pregap + samples + postgap = frames × 1,024` with `pregap` 2,112 for AAC files without gapless data, and `stop_ms = (samples + postgap) × 1,000 / 44,100` rounded down. iTunes' records always repeat these values in iTunesDB (`mhit` +0x28, +0xB8, +0xBC, +0xC8). How iTunes splits the tail into `samples` and `postgap` (12 to 1,504 on the 26 A1 records) is not visible in the files: the sources are 48 kHz MP3s and the split is not a rounding of milliseconds. This program writes the tail as `samples` with `postgap` 0: the same sum and stop time.
- **Announcement text:** every song record in iTunes' VoiceOverDB (A1, R0, S01, E1) hashes `" title , artist "`, title first, with the spaces; an empty artist still gives `" title ,  "`. 255 of A1's 274 records use `" , "`, 19 use `" . "`; no rule separates them (word count and punctuation tested). This program speaks and hashes the comma form and accepts either form as current. Playlists hash their name.
- **R1:** iTunes names a song file with four random capital letters and a lower-case extension. **R2:** iTunes names an announcement by the ID's 16 hexadecimal digits in capitals; checked on G1: all 274 names match the IDs, iTunes' 248 in capitals, this program's 26 in lower case.
- **R6:** the field table of iTunes' 26 new AAC records in A1 (DIFF-A1-F2.md). The library ID in `mhit` +0x124 and `mhyp` +0x3C is `mhbd` +0x24, not +0x18. iTunes writes a string only for a tag the song has, in the order title, artist, album, kind, path (all records in A1, R0, S01); the kind string is localised (`AAC 音频文件`).
- **R5:** new playlists carry +0x18/+0x58 dates, +0x3C library ID, +0x44 the list ID, +0x54 `0x01000000`, and the view (mhod 100) and settings (mhod 102) most lists share. Items carry their number (repeated in mhod 100), the track's date added (+0x1C), 64-bit ID (+0x2C) and a value unique to the item (+0x3C).
- **R4:** VoiceOverDB layout and update rule in VOICEOVERDB.md.

### Changed

- `src/windows_media.cpp` `aac_timing`: reads only the movie header (`moov`) of an AAC file: frames from `stsz`, frame length from `stts`, the iTunSMPB tag when present (priming, padding, length), else `pregap` 2,112 and every later sample up to the last frame. `MediaInfo` gained `pregap`, `postgap`, `samples`.
- `src/sync.cpp` `prepare`: every transferred AAC is described by `aac_timing` (the conversion output or the native file). A copy written by an earlier release (encoder `windows-aac-lc`, `pregap` 0) is described once again from its frames, read from the conversion cache when it holds the same bytes, else from the shuffle. `differences`: any track record without gapless fields (written before this release) makes the sync rewrite iTunesDB once.
- `src/shuffle.cpp`:
  - `make_sd` writes the gapless fields; `read_sd` and `read_itunes_db` read them. The iTunesSD stop time wins over an iTunesDB record without gapless fields.
  - `db_track` writes iTunes' R6 record: numbers in steps of four with +0x1F4 = number + 2, the library ID, dates (Mac seconds, local time), the float sample rate, the constant words, gapless fields, the database's own kind strings, and strings only for tags present, in iTunes' order.
  - `rebuild_itunes_db`: master items of tracks that stay are kept, new ones appended; a regular list whose sequence is unchanged and whose items carry iTunes' fields keeps them (iTunes renumbers them on each sync; keeping them lets an unchanged sync write nothing), any other list is numbered afresh; new lists get iTunes' header fields and templates; an earlier release's cleared master item gets its track's ID and date.
  - `voice_path` names announcements in capitals.
  - `update_voiceover_db`, `phrase_hash`, `voiceover_language_code`: VoiceOverDB maintenance by iTunes' rule. Records of removed items go; an item without a record of its current phrase gets one, with empty text and the language of its clip (codes 0 English, 7 Chinese, 20 Japanese, 21 Korean, else the file's default); everything else stays byte for byte. A shuffle without VoiceOverDB keeps none.
- `src/sync.cpp`: songs speak `" title , artist "`. An announcement recorded under the old artist-first text is generated again when this program made it (its cached clip has the shuffle clip's size) and only re-keyed when iTunes made it. New song files get iTunes' four-letter names, never a name any file in the song folders already has (`music_names`, read with the folders the inventory already lists).
- `src/voiceover/apple_voiceover.cpp`: `Engine::Detect` returns the engine's own language choice without generating audio, for songs whose clip iTunes made.
- VoiceOverDB is a fifth managed database file: read in the inventory, journaled, checked before writing, staged before iTunesDB as iTunes orders it.

Not changed: sync architecture and planning, capacity calculation, conversion, the order of operations, the append path's file handling, and the device-wide reads (the inventory still lists only folders the databases name plus the 20 song folders).

### Verification (this PC, no physical write)

- `ctest` passes. New checks:
  - `aac_timing` on a converted 48 kHz file (2,112 + samples = frames × 1,024) and on a synthetic iTunSMPB file;
  - after a sync, every record's name, timing in both databases, library ID, +0x1F4, date and sample rate; a record written by an earlier release (no iTunesDB gapless fields, iTunesSD samples past the last frame) is rewritten once, databases only, to a fresh sync's values, and then left alone;
  - VoiceOverDB update on a synthetic file (removal, stale phrase, dot phrase, new song with its language, new playlist with the default, untagged record kept, unchanged file not rewritten), FNV-1 values, capital announcement names;
  - the integration sync writes one VoiceOverDB record per song and playlist with the English code, and the engine receives `" title , artist "`; artist-first keys migrate (a generated clip is made again, an adopted one kept);
  - the engine's detection maps to VoiceOverDB codes (English 0, Chinese 7).
- **The owner's next sync, simulated** (`.phase0/release-check-20261218`, development only): a copy of the release's library, cache and VoiceOver runtime, and a simulated shuffle built from G1 (databases and listing times) with the songs and announcements from the December 17 full copy and the cache. The copy's catalogue stamps were mapped to the copied files (`rebase.cpp`) so the copy keeps the release's revisions. Result:
  - 0 songs transferred or converted; 26 announcements generated again (this program's Playlist B clips), 248 iTunes clips kept and re-keyed; iTunesDB and iTunesPState rewritten; iTunesSD and VoiceOverDB unchanged; planning 88 ms with the clips cached; a second plan has nothing to do.
  - iTunesDB: 248 track records and every playlist, album and auxiliary section byte for byte; the 26 Playlist B records rewritten with iTunesSD's timing and stop time, their numbers, album and artist numbers and strings kept, the library ID, and all 138 words that are constant on iTunes' 26 new AAC records in A1, except where tags differ (A1's files were untagged).
  - A first run on an unrebased copy re-sent all 274 songs: copying a library changes file IDs and change times, which are part of an untagged song's revision. This is a property of copies, not of the release folder.

### Release

Built from 7b55b4e: `previous-release` was renamed `previous-release-7cdbce3`, then `tools/package.ps1 -Dist .phase0/fault-20261217/release/staged-release-5` built the stage (`package-5.txt`). The staged executable passed `--smoke` on `.phase0/ui-fixture` with its simulated shuffle. Published with `publish_local.py` while the application was closed (`formal-release-5.txt`):

- `dist\iPodManager\iPodManager.exe`: 2,532,352 bytes, SHA-256 `a6713637…4107`.
- `dist\iPodManager-v1.0.zip`: 74,066,925 bytes, SHA-256 `f7ca8228…199d`.
- 2,693 personal and manual files and 51 VoiceOver runtime files verified unchanged by SHA-256; the 51 VoiceOver ZIP entries match the previous release.
- `release/previous-release` holds the 7cdbce3 files it replaced.

The owner's next sync is expected to match the simulation: no song transfers, 26 announcements generated again (the clips this program made, now title first), iTunesDB rewritten once with the 26 Playlist B records in iTunes' form, iTunesPState reset; iTunesSD and VoiceOverDB unchanged. A later sync with nothing changed writes nothing.

### Remaining

- ~~Owner's hardware test of this release~~: passed (see "Version 1.1.0" above).
- The `" . "` separator iTunes uses for 7 % of songs; language codes other than 0, 7, 20, 21 (24, 25 and 33 occur for single English words); the record text: iTunes stores the engine's conditioned input when it differs from the phrase (110 of 365 records in V-A1), this program stores none, as in the R4 file the shuffle accepted.
- The kit's sync-info functions (`VVViTSL*SyncSession`, `IsRegenerateRequired`, `UpdateSyncInfo`, `DeleteSyncInfo`) are still unstudied. This release uses the phrase and hash rule that every sample confirms and the engine's own language detection (`VVViTSLCopyLanguageForString`), not a reimplementation of language rules. If those functions turn out to produce the phrase, they should replace `spoken()`.
- How iTunes splits `samples` from `postgap` without gapless metadata.
- F2's kept playlists still hold item numbers that disagree with their mhod 100 (from the unrecorded write at about 02:12). They are kept until a list changes; then it is numbered afresh.
- Acceptance criteria 1 and 7: iTunes reading this program's lists, and alternate management, need a test with "Manually manage music".

## Device data layer on iTunes' observed behaviour (18 December 2026)

### Evidence

- **E1-nochange-2** (iTunes, nothing to change) recorded iTunes' sync protocol: `iTunesLock`, iTunes' VoiceOver cache, iTunesDB, iTunesPState, iTunesSD, prefs, iTunesStats, each replaced in that order. The first E1 run caught iTunes still restoring Playlist A and is not a no-change sync.
- **A1** (iTunes syncing this program's 26 Playlist B AAC files in place of Playlist A) plays correctly, by the owner's test. iTunes copied the files unchanged: all 26 device files hash identical to the manifest (read-only check after the owner reconnected the shuffle). The fault was in what this program wrote around the files.
- Pairing the same files in A1 and F1 (`research/device-behavior/tools/pair.py`, report `samples/A1-vs-F1.txt`) leaves these differences: table order, iTunesSD master order, playlist order, album and artist numbers (F1's iTunesSD had 0 while its iTunesDB had album numbers), four timing fields, and the stale play state. Headers and the playlist record layout are identical.

Details: [FIELDS.md](research/device-behavior/FIELDS.md).

### Changed

- `src/sync.cpp`: the full sync keeps the table order of tracks that stay and appends new ones; the model's master follows the table; regular playlists are sorted by name (`CompareStringEx`, user locale); iTunesDB is built before iTunesSD, and iTunesSD takes each track's album and artist numbers from it; iTunesPState is reset to its volume word with every database write, staged before iTunesSD. The no-change check compares the stored iTunesSD master with the derived order, so an unchanged sync writes nothing and a device written in table order by 64c7bb8 is rewritten once.
- `src/shuffle.cpp`: `make_sd` derives the iTunesSD master (longest first, ties in table order, `playback_master`) and writes `album_id`/`artist_id`; `read_sd` and `read_itunes_db` read them; `rebuild_itunes_db` gives every rebuilt track an artist number (an existing one for a known artist, else a new one); `reset_play_state`.
- `src/sync_internal.h`, `sync_inventory.cpp`, `sync_transaction.cpp`: iTunesPState is a fourth managed database file: read in the inventory, checked before writing, journaled like the others.

Not changed: sync architecture and performance work, capacity calculation, file naming, the append path, the AAC encoder and the timing fields, and the iTunesDB records for new playlists. The reasons are in FIELDS.md.

### Verification (this PC, no physical write)

- `ctest`: passes, including the new `itunes_order_checks` (table order, master order, playlist order, album and artist numbers in both databases, play state reset, no rewrite on an unchanged sync, one-time rewrite of a table-order master).
- `manager_tests.exe --device` reproduces iTunes' iTunesSD byte for byte for R0, S01, E1-nochange-2 and A1.
- One existing test changed a song's length without reordering the master, a state iTunes never writes; it now rewrites its fixture with `make_sd`.

### Release

Built from 7cdbce3 into `.phase0/fault-20261217/release/staged-release-4`. The staged executable passed `--smoke` on the UI fixture. Published to `dist` with `publish_local.py` while the application was closed (record: `formal-release-4.txt`):

- `dist\iPodManager\iPodManager.exe`: 2,475,008 bytes, SHA-256 `76ab2277…a219`.
- `dist\iPodManager-v1.0.zip`: 74,040,662 bytes, SHA-256 `5da00948…3c09`.
- 2,693 personal and manual files and 51 VoiceOver runtime files verified unchanged by SHA-256.
- `release/previous-release` now holds the 64c7bb8 release it replaced. The backup taken when 64c7bb8 was published was renamed `previous-release-64c7bb8`.

The shuffle currently holds iTunes' A1 state (`TestB` in place of Playlist A), so the owner's next sync from this program will change it. After that, a sync with nothing changed writes nothing.

### Remaining

- **The owner's hardware test of 7cdbce3 failed.** After a full sync with the new playlist Playlist B (snapshot `samples/F2-ours-7cdbce3`), selecting Playlist B falls back to All Songs. The 26 songs on the device are byte-identical to A1's.
- `research/device-behavior/DIFF-A1-F2.md` compares every file of A1 and F2. iTunesSD's container, order and references are identical. Six rules still differ:
  - R1: song file names;
  - R2: announcement name case;
  - R3: timing fields;
  - R4: VoiceOverDB, which this program has never written;
  - R5: iTunesDB playlist and item records;
  - R6: iTunesDB track records.

  The earlier `--device` check re-emitted existing iTunes records. It never built a record from the local library, so it could not see any of these differences.
- `research/device-behavior/VOICEOVERDB.md` gives VoiceOverDB's layout and iTunes' update rule. Records are keyed by track or playlist ID with an FNV-1 hash of the spoken phrase; a sync deletes the records of what it deletes and adds the records of what it adds.
- **R4 written (owner-approved, 18 December 03:59):** only `E:\iPod_Control\Speakable\VoiceOverDB` was replaced: 17,494 bytes `DC0A8801…` became 17,287 bytes `4076BB1D…`, verified by reading it back. Record: `samples/R4-voiceoverdb/write-log.txt`. The owner's test **failed**: VoiceOver now says "Playlist B", but selecting it still enters All Songs. The R4 file stays on the device.
- **R5 written (owner-approved, 18 December 06:16):** only `E:\iPod_Control\iTunes\iTunesDB` was replaced: `1095A201…` became `788BE17F…`, verified by reading it back. The file comes from `tools/r5_build.py`, which rebuilds only F2's playlist records by iTunes' rules. Record: `samples/R5-itunesdb/write-log.txt`. The owner's test **failed**: Playlist B still cannot be entered. The R5 file stays on the device.
- **New owner observations (F2 + R4):** every older playlist plays; only All Songs and Playlist B, the lists holding the 26 new tracks, fail. All Songs plays a limited set in shuffle and only a few songs in order. This points at the new track records.
- **R3 prepared:** this program's `samples` (and `stop_ms`) declare 442–494 samples beyond the last AAC frame on all 26 new tracks: our `stts` has one 1,509-sample frame and `samples` is taken from `mdhd`. iTunes keeps `pregap` 2112 + `samples` + `postgap` = `frames` × 1,024. `samples/R3-itunessd/iTunesSD` (`tools/r3_build.py`) gives the 26 records iTunes' four timing values from A1 and reorders All Songs by iTunes' rule. **Written (owner-approved, 18 December 06:32)** as the only change: iTunesSD `0FF4492E…` became `E4CA9BDF…`, verified by reading it back; record `samples/R3-itunessd/write-log.txt`. **Result: playback fully normal** (owner's test). The rules are implemented in the section above.
- The formal implementation must compute `pregap`/`samples`/`postgap` so that they add up to `frames` × 1,024, never from `mdhd`. How iTunes splits `samples` from `postgap` on files without gapless metadata is not known.
- Whatever R4 shows, the application must maintain VoiceOverDB. Prefer the original kit's sync-info API (`VVViTSL*SyncSession`, `IsRegenerateRequired`, `UpdateSyncInfo`, `DeleteSyncInfo`) over reimplementing Apple's phrase, language and text rules. Study it in an isolated process on copies.
- Open: in F2's kept playlists, item numbers (`mhip`+0x14, from 9959) disagree with their mhod 100 (from 8634). This came from the unrecorded write at about 02:12; no iTunes sample has it.
- After that, the application implements the R1 to R6 rules.
- iTunes reading this program's new playlists (acceptance criteria 1 and 7) needs a test with "Manually manage music" once the iTunesDB records (R5, R6) follow iTunes.

## Device behaviour study (17 December 2026)

The owner reported that the playback fault survived the 64c7bb8 release:

- Playlist B in order: no reaction.
- Playlist B in shuffle: plays all songs.
- iTunes did not show Playlist B.

The owner asked for the device data layer to be rebuilt on observed iTunes behaviour, not on format documents or this program's parsers. The study lives in [research/device-behavior](research/device-behavior/README.md): tools, sample inventory, experiment plan and [confirmed behaviour](research/device-behavior/FIELDS.md). Samples and logs stay out of Git. No source code has changed yet, and nothing has been written to the shuffle.

What happened at 10:32: the owner opened iTunes, and iTunes auto-synced the shuffle (it is set to sync eight selected playlists). This removed Playlist B and its 26 tracks and restored Playlist A. The faulty state survives only as sample F1, captured at 10:21 before the auto-sync.

Comparing F1 with iTunes' result (S01) and iTunes' September state (R0) confirmed these differences between this program and iTunes:

- **Track table.** iTunes keeps the table order and appends new tracks; this program regroups the table by playlist.
- **Master list.** iTunes sorts the master list by length, descending; this program writes it in table order.
- **Playlist order.** iTunes sorts playlists by name.
- **Album and artist IDs.** iTunes reassigns non-zero album and artist IDs at every sync.
- **iTunesPState.** iTunes resets it to the volume alone; this program never touches it.
- **New iTunesDB records.** iTunes fills many more fields and mhods in new playlist, playlist-item and track records.

iTunes did parse F1's track list: it kept F1's order and IDs. Which difference stops playback is not established. The next step is the owner's experiments:

1. **P0.** Test iTunes' own state.
2. **E1.** A sync without changes.
3. **A1.** This program's exact 26 AAC files, synced by iTunes in place of Playlist A. This separates the audio from the database.

## Metadata-driven shuffle sync (17 December 2026)

### Owner decisions

The owner's instructions of 17 December supersede the complete device backup, device content auditing and modal sync review in the older sections below and in earlier versions of PROJECT_SPEC.md:

- The local library owns SHA-256, content hashes, directory scans and integrity checks. The device module does none of them: no whole-device scan, no device file hashing, no complete backup, no audit, no repeated reads.
- Ticking playlists updates the capacity bar from in-memory metadata within 100 ms. A shortage shows at once.
- Apply & Sync starts at once: no confirmation window, no capacity-checking phase.
- A sync with no changes finishes in 0.5–1 s, reads no audio and writes nothing to the device.
- An incremental sync converts, generates, copies, deletes and rewrites only what changed. After conversion, capacity is checked from file sizes, without reading content.
- Only the recovery an incremental transaction needs remains.
- The baseline for speed is a direct copy of the same bytes.
- The AAC 44.1 kHz layout, chunk layout, durations, Apple databases and VoiceOver compatibility fixes stay.

### Architecture

Codex implemented this and stopped at its usage limit, with 17 files changed and uncommitted. This session reviewed that work, kept it, and fixed what is listed under "Fixed in this session".

- **Library side.**
  - `Track` has a stable `local_id`, a `revision` (a recorded content SHA-256, otherwise a file stamp), a `FileStamp` and `MediaInfo` (codec, duration, bit rate).
  - `TrackCatalogue` persists them in `Cache/library-media.json`. It imports the earlier `Cache/file-hashes.json` when stamps match.
  - Sidecars carry `localId` and `audio`.
- **Device side (`src/sync_inventory.cpp`).**
  - Reads only iTunesSD, iTunesDB and iTunesStats.
  - Lists, with `FindFirstFileEx`, only the folders those databases reference, for existence, size and write time.
  - `Cache/DeviceSync/<device>/bindings.json` records the library song and conversion behind each device track. The earlier `Backups/<device>/conversions.json` is imported, and that read is the only remaining use of `Backups`.
- **Planning (`src/sync.cpp`).**
  - `estimate_sync` is a pure function of the catalogue, the inventory, the selection and the conversion setting.
  - Songs match by binding, then iTunes persistent ID, then earlier revision, then size, spoken name, kind, tags and duration.
  - `prepare()` re-reads the inventory and the selected songs' stamps. It refuses a selection that is short beyond the estimate's uncertainty before any encoding (`sync.cpp:603`).
  - It then encodes only the songs to transfer into `Cache/Converted` (kept for later syncs), generates the needed VoiceOver, stages the databases, and recomputes capacity from file sizes.
- **Transaction (`src/sync_transaction.cpp`).**
  - A lock file and `Cache/DeviceSync/<device>/pending` hold the journal, the cursor (rewritten before each device operation) and the host copies.
  - Transfers publish through one handle with a length check, without hashing or reading back.
  - Write-first order: new media, then stats and iTunesDB, then iTunesSD, then deletions.
  - Low-space order: deletions, shrinking files, other media, then the databases.
- **UI (`src/main.cpp`).**
  - A checkbox change runs `estimate_sync` synchronously on the UI thread from memory.
  - Apply & Sync calls `plan_sync` then `apply_sync` on the worker thread, with stage progress in the status bar.
  - **Device → Recover interrupted sync…** finishes or rolls back a pending transaction.

### Fixed in this session

1. **Write-first deletions no longer read the deleted song from the shuffle.**
   - Codex's transaction copied every deleted file to the PC before writing, although write-first deletions run after iTunesSD. In the benchmark, one deletion copied 17 MB.
   - Now, right after iTunesSD:
     - the bindings are saved;
     - a `committed` marker is written;
     - the deletions run, and keep no host copy.
   - Recovery with the marker finishes the deletions, removing only files whose size and write time still match the journal, and keeps the new bindings. Without the marker it rolls back as before.
   - Replaced files and low-space deletions precede the commit and keep a host copy.
   - If a deletion after the commit fails and the second attempt succeeds, the sync reports success.
2. **Estimate errors.** `queue_capacity()` let a planner exception reach `dispatch()`, which would open an error dialog on every view update while the selection stayed invalid. The error is now shown once, in place of the capacity note.
3. **Worker threads.** The sync and add workers read the `catalogue` and `inventory` members from the worker thread while the UI thread could replace them. They now capture both shared pointers when they start.
4. **Wording.**
   - The recovery status says "Interrupted sync recovered".
   - PROJECT_SPEC.md §13–14, README.md and the user README describe the new behaviour.
   - A stale gallery comment is fixed.
5. **Tests.**
   - `tests/sync_benchmark.cpp`:
     - includes `<objbase.h>` (it did not compile);
     - adds `crash-delete`;
     - counts in `journal_original_bytes` only the files the transaction keeps.
   - The `--io` check now fails if a write-first sync reads the songs it deletes.

### Verification (this PC, synthetic fixtures, no physical write)

- **Builds.** Dev build, `sync_benchmark`, and a compile of `iPodManagerGuiReview` all succeed.
- **Regression suite.** ctest passed (6.4 s) after the transaction change. That run includes the low-space checks:
  - the low-space order is chosen;
  - with iTunesSD locked after the deletions, every device file is restored, compared by SHA-256 in the test;
  - the exact peak is accepted and one cluster less is refused;
  - deletions come first and iTunesSD last.
- **`--io`, after tightening.**
  - A repeat plan reads 12,734 bytes; a plan for a new list reads 12,734.
  - The sync reads 2,545,031 bytes: the two new songs and the databases. The two deleted songs, over 2 MiB, are not read.
- **`sync_benchmark run`** (`.phase0/sync-arch/bench-2`: host SSD, a simulated 240 MB shuffle, ten 17 MB songs):

  | Case | Result |
  | --- | --- |
  | Direct copy of the same ten files (`CopyFileW` + flush) | 715 ms before the sync, 709 ms after |
  | add-170MB (170,017,155 bytes) | 890 ms in all: 30 ms plan, 803 ms transfer, 24 ms databases. Read 170,037,565 bytes and wrote 170,062,344, so each song once. That is 1.25× the direct copy overall, and 1.12× for the transfer alone. |
  | capacity_40: 40 estimates with every library and device song locked against reading | p50 0.233 ms, max 0.372 ms; 0 bytes read or written |
  | noop-content-denied: plan and apply with the same locks | 25 ms; 22,907 bytes read (the databases), nothing written |
  | playlist-order | 76 ms; only the two databases written (20,368 bytes) |
  | delete-one | 72 ms; read 105,218 bytes, wrote 63,082. Before the fix: 130 ms, of which 68 ms copied the 17 MB song to the PC. |
  | replace-same-size | 200 ms: 86 ms keeping the old song on the PC, 81 ms transfer |
  | repeat-replacement | 16 ms; nothing to do |

  - That run printed `journal_original_bytes=17023960` for delete-one: the field then summed every changed file. The process counters above show the song was not read; the field now counts only what the transaction keeps.
- **Crash recovery**, each in a separate process killed with `TerminateProcess`:
  - **`crash`, then `recover`.** Killed inside the first transfer, before the commit. A new plan is refused while the transaction is pending. Recovery removes the temporary file and restores the databases and selection; the next plan has no changes.
  - **`crash-delete`, then `recover`.** Killed at the write-first deletion, after the commit.
    - The pending transaction holds no song.
    - Recovery finishes the deletion and leaves no temporary file.
    - The next plan of the saved selection has no changes.
- **GUI.** `--smoke` passes on the dev build and on the staged release.
  - The capacity bar calls the same `estimate_sync` measured above. Its timing was not measured inside the window.
- **Real shuffle, read-only.** This ran earlier on 17 December with Codex's code; the estimate path is unchanged since.
  - Drive E: "IPOD", FAT32, 2,016,387,072 bytes, 197,304,320 free. Neither the program nor iTunes was running.
  - `sync_benchmark mounted dist/iPodManager` read the dist library and settings without changing them: Cache and Backups kept 1,549 files with the same bytes.
    - Inventory: 73 ms.
    - Estimate: 7.4 ms, 0 bytes of I/O, 405 library tracks.
    - The saved selection (seven existing lists plus Playlist B1) allocates 243,728,384 bytes, reclaims 30,015,488, and is 46,383,104 bytes short.
  - `.phase0/sync-arch/match_probe.txt`, a development-only read-only probe:
    - The shuffle has 256 tracks and 9 lists. There were no bindings yet, and 117 earlier conversion records.
    - Each of the seven existing selected lists, alone, allocates only database-sized amounts (24–156 KB): all their songs are recognized on the shuffle.
    - The only transfers are Playlist B1's 37 songs (238,878,720 bytes allocated). Their converted copies are already in `Cache/Converted` (37 files, 238,717,712 bytes).

### The owner's syncs with the previous release

From the journals in `dist/iPodManager/Backups`, read-only, before this release:

- **09:19:10–09:19:55.** Low-space order, 52 adds, 52 removes, the databases. The hard-linked complete backup took 1 s.
- **09:20:31–09:20:57.** Write-first, 17 adds, 53 removes, 3 replacements. 56 files (170 MB) were first copied from the shuffle to the PC. This version would keep only the 3 replaced songs and the databases.

The owner has not yet reported timing or playback for these.

### Release

- **Stage.** `previous-release` was renamed `previous-release-9197784`, then `tools/package.ps1 -Dist .phase0/fault-20261217/release/staged-release-3` built the stage (output: `package-3.txt`). `--smoke` passed on the staged EXE.
- **Publish.** With no instance running, `publish_local.py staged-release-3` replaced only the three files below (output: `formal-release-3.txt`). It verified:
  - 2,742 other files by inventory;
  - 2,690 personal and manual files, and the 51 in-use VoiceOver files, by SHA-256;
  - the 51 VoiceOver ZIP entries.
- **What stays.** The library, settings, `Cache` (including `Cache/Converted`), `Backups` and VoiceOver are unchanged. The replaced files are in `.phase0/fault-20261217/release/previous-release`.

| Formal artifact | Bytes | SHA-256 |
| --- | ---: | --- |
| `dist/iPodManager/iPodManager.exe` | 2,362,880 | `37ed347e60ec0edac548aef4f73194eb75a762fc0d2f846fa80ed317d5b0db34` |
| `dist/iPodManager-v1.0.zip` | 73,999,463 | `0eab413f9da3a9a9cd484eeec7d56035058be76fd8e3a3f58bfd4dad4a1f8cec` |
| `dist/iPodManager/README.md` | 8,469 | `d348cb14b4178f141711977ce87aaa419444391d40235a02300799198d867f32` |

### Expected on the owner's next sync

- With the saved selection, the bar shows the 46 MB shortage, and Apply & Sync refuses before encoding or writing.
- With a selection that fits:
  - no song is encoded again for Playlist B1;
  - the new songs and announcements are copied once;
  - the databases are written;
  - deselected songs are deleted after iTunesSD, without being read.
- `Cache/library-media.json` starts from the existing `Cache/file-hashes.json` where stamps match. The first sync, even one with no changes, writes `Cache/DeviceSync/<device>/bindings.json` for the songs it leaves on the shuffle.

### Remaining

- The new transaction has not run on the physical shuffle. The owner runs that sync and reports time and playback.
- A write-first replacement still reads the old file from the shuffle once, to keep it on the PC. Renaming it aside on the shuffle would avoid that read in write-first order. Low-space deletions need their host copy.
- `src/sync_dialog.cpp`, the old review dialog, is now used only by the GUI review gallery. Remove it together with that gallery step.
- `Backups` is no longer written. After one sync with this version, the owner may delete it while the program is closed. It holds the earlier complete backups; the failed attempt's `full/` alone is 1,866.4 MB.
- Physical writes still need the owner's approval each time.

## Slow sync and the "Open staged output" failure (17 December 2026)

### Report

The owner ran the repair sync below with release `a46507a` on the real shuffle: eight playlists, AAC 256 kbps; 274 songs, 2.21 GB. The review stayed on "正在核对容量并准备同步……" for over three minutes. After confirmation, "正在备份并同步……" ran for four minutes and failed with `Open staged output: <mojibake>` and "The previous device files were restored."

### What the running process did (measured, not inferred)

The running process (PID 13892) was observed without stopping it: thread stacks symbolized against `build/release/iPodManager.exe`, process and disk I/O counters, and the backup folder.

- **Review, 08:27:27–08:30:42 (3 min 15 s), 10.26 GB read by the process.**
  - The worker thread sat in `NtReadFile ← ipod::sha256 ← change() ← build_sync_plan ← plan_sync`, reading shuffle songs at about 28 MB/s (USB bound).
  - Every estimate and every plan hashed the 2.21 GB of library sources and every shuffle file it compared, whole, with nothing remembered between runs.
  - VoiceOver took 5 s and encoding the 26 songs 28 s.
- **Sync, 08:34:37–08:38:35, then rollback to 08:39:20. 6.45 GB read and 2.67 GB written by the process.**
  - Complete backup (first sync on this PC), 08:34:37–08:38:11: 636 files, 1.87 GB copied with `CopyFileW`. Then each device file was hashed again and each copy hashed.
  - Change backups, 08:38:11–08:38:21: the 54 replaced or deleted files (163 MB) were copied from the shuffle a second time, although `full/` already held them.
  - Write loop, 08:38:21–08:38:34: each file to delete was read whole again (145 MB from the shuffle) before it was removed.
  - The code also rehashed, from the shuffle, every kept and changed file before the backup, after the new databases, and at commit, and read back every copy.
  - The first copy, at 08:38:35, failed. Rollback wrote 185 MB back in 45 s.
  - Log: `.phase0/hang-20261217/apply-monitor.txt`. Per-phase table: `summarize.py apply-monitor.txt`.

### The failure: Windows error 32, caused by the diagnostic probe

- **Failing file.** The first device write: `E:\iPod_Control\Speakable\Tracks\345d4b8b1bee90fd.wav.tmp-8d03f1aebe88c2ab`, an 84,534-byte announcement.
- **Mechanism.** `copy_atomic` copied with `CopyFileW` and then reopened the staged file by name for writing, sharing reading only, to flush it.
- **Error code.** The mojibake is the GBK text of error 32, `ERROR_SHARING_VIOLATION`. `errtext.exe` renders each candidate code through the old display path; only 32 matches the dialog (`errtext.png` beside `error-dialog-0.png`).
- **Cause.** The monitoring probe `inspect.exe` named the process's open files with `DuplicateHandle`. Its sample at 08:38:35.182 duplicated the handle `CopyFileW` wrote with. That kept the file open with write access when the program reopened it.
  - **The probe caused this failure, not the device or the data.**
  - The design was still fragile: any program that held the new file open would fail the reopen.
  - `inspect.exe` must not be pointed at a live sync again.
- **Staged source.** The source, `Library\VoiceOver\f9f0b7ee…e953.wav`, was intact. Its SHA-256 matches the journal's `after`. Nothing was deleted, moved or overwritten early.
- **Mojibake.** `std::system_category` messages are in the ANSI code page (GBK). `diagnostic()` widened each byte to a code point.

### Rollback checked (read-only)

- The journal says `restored`. Rollback verified all 106 paths by SHA-256.
- The shuffle has 636 files, identical in paths and sizes to the backup's `full/`: none missing, none extra.
- Free space is 56,483,840 bytes, as before the sync.
- There are no `.tmp-` files on the shuffle or in the backup.

### Kept

- `dist/iPodManager/Backups/<device-id>/2026-12-16-213437-0b93ba28`: `full/` (636 files, 1,866.4 MB) with `adoption.json`, `original/` (54 files) and `transaction.json` (state `restored`, low-space order, 106 files).
- `dist/iPodManager/Cache/Converted`: the 26 AAC copies (159.4 MB). Their cache key (`windows-aac-lc/2`) is unchanged, so the next sync uses them without encoding.
- `.phase0/hang-20261217`: the monitor log, the probes, symbols and `iPodManager-a46507a-unstripped.exe`, which matches the code of the failed run, and copies of both journals.

### Fix

**Publishing (`src/core.cpp`).**
- `publish()` writes the staged file through one handle (write and delete access, read sharing, `CREATE_NEW`), flushes it, and renames it into place on that same handle.
  - The rename uses `SetFileInformationByHandle(FileRenameInfo)` with the absolute target path; a bare name resolves against the current directory.
  - It then flushes again and closes.
  - The staged file is never reopened, so another handle on it cannot fail the publish.
  - A file system without rename by handle falls back to `MoveFileExW(WRITE_THROUGH)`.
- `copy_atomic` hashes the bytes as it copies them and returns the SHA-256. `keep_time=false` gives the copy a new write time.
- `sha256` reads through a Win32 handle in 1 MiB blocks, sharing reading and writing as the C runtime did.

**Errors.**
- Windows failures throw `SystemError`: the operation, the full path, Windows' message in UTF-8, and "(Windows error N)".
- `error_text()` converts ANSI text and rewrites `filesystem_error` paths in UTF-8.
- Every message shown or logged (`main.cpp`, `library*.cpp`, `playlist_files.cpp`, `sync.cpp`) goes through it.
- `diagnostic()` decodes non-UTF-8 text from the ANSI code page.

**Reading each file once (`src/sync.cpp`).**
- A `Stamp` is size, last write time, change time and file ID, read without opening the contents.
- `FileIndex` keeps SHA-256 and media details per stamp:
  - `Cache/file-hashes.json` for library, cache and staging files of 1 MiB or more;
  - `Backups/<device>/device-files.json` for the shuffle.
  - A file is read only when its stamp is new.
  - The shuffle's `iPod_Control/iTunes` files are always read; the firmware rewrites them without a clock.
- An earlier complete backup (`adoption.json`) seeds the shuffle hashes for files whose size and write time match its copy.
- The estimate never reads an unindexed shuffle song.
- The sync:
  - checks the plan's files by stamp;
  - in a first sync, hard-links each file from an earlier complete backup when size and write time match, and otherwise copies it once, hashing while copying;
  - hard-links `original/` from `full/`, or copies each file once from the shuffle when there is no complete backup;
  - writes each file once and compares the hash of the bytes written with the plan, with no read-back;
  - does not read files before deleting them;
  - validates and commits by stamp.
- Rollback restores each file with one hashed copy and no read-back.
- `restore_backup` uses the same index.

**Trust boundary.** A shuffle file that something rewrote with the same size, file ID and restored write time would be taken as unchanged; FAT has no change time. iTunes and this program give every written file a new time, and the databases are always read.

### Verification

- **ctest passes.** It includes the new `io_checks` (`--io`), which uses process I/O counters on synthetic songs:
  - a repeat plan reads 54 KB;
  - a plan reads only the two unseen songs;
  - a sync reads 5,076,870 bytes for 5.0 MB backed up and copied, each file once;
  - a first sync retried after a failure reads 2.57 MB, only the new songs, against a 5.0 MB shuffle, and hard-links the four songs from the failed attempt's backup;
  - the failure text is UTF-8 with the file and "(Windows error N)";
  - a missing `不存在 ノ 없음.mp3` is reported by name with error 2.
  - With the shuffle index disabled, the test fails: a repeat plan read 5,066,148 bytes.
- `--compatibility`, `--conversion`, `--capacity`, `--low-space` and `--playlist-management` pass. The capacity test that rewrites a source at the same size and restores its write time (`tests/manager_tests.cpp:644`) still detects the change.
- `--smoke` passes on the dev build and on the staged release.
- The new code has not run on the physical shuffle.

### Expected on the owner's retry

- The first review with this release reads each library song once from this PC's disk (2.21 GB) to build the index.
- Shuffle songs come from the failed attempt's backup, so only the databases are read from the shuffle.
- The 26 AAC copies come from the cache.
- The sync hard-links the complete backup, so no shuffle file is read for it, and copies only the new files: about 162 MB of songs and announcements plus the databases.
  - For scale, the rollback wrote 185 MB back in 45 s.
- Later reviews read only new or changed files.

### Release

- Stage: `tools/package.ps1 -Dist .phase0/fault-20261217/release/staged-release-2`. Output: `package-2.txt`.
- Staged `iPodManager.exe`: 2,382,848 bytes, SHA-256 `5cbb3bc027754d59a7b2ce00abe9857e7df3d51eeafbd460f141ab10d1ffde3d`.
- ZIP: 74,018,298 bytes, SHA-256 `1381cdf6b6881a17462b541476d53735b0788ebc406be35d4d7870336ac600be`.
- The previous publish backup was renamed `previous-release-a46507a`.
- After the owner closed the program, `publish_local.py staged-release-2` replaced only the three files below. Output: `formal-release-2.txt`.
  - It verified 1,958 other files by inventory, and 1,906 personal and manual files and the 51 in-use VoiceOver files by SHA-256. The library, settings, backups (including the failed transaction's), the conversion cache and VoiceOver are unchanged.
  - It verified the 51 VoiceOver ZIP entries against the previous ZIP.
  - The replaced EXE, ZIP and README are in `.phase0/fault-20261217/release/previous-release`.

| Formal artifact | Bytes | SHA-256 |
| --- | ---: | --- |
| `dist/iPodManager/iPodManager.exe` | 2,382,848 | `5cbb3bc027754d59a7b2ce00abe9857e7df3d51eeafbd460f141ab10d1ffde3d` |
| `dist/iPodManager-v1.0.zip` | 74,018,298 | `1381cdf6b6881a17462b541476d53735b0788ebc406be35d4d7870336ac600be` |
| `dist/iPodManager/README.md` | 8,368 | `b1cae4d36cb07a14faa72dec514086f6597f7ba0539143ffec83ff30d087a0c2` |

The owner runs the next physical sync. Until the owner reports its time and playback, no code changes, diagnostic probes or new tests; never duplicate the program's file handles during a sync.

### Remaining

- Rename by handle and fresh write times on the FAT32 shuffle are verified only on NTFS here. Windows' own `MoveFileEx` sends the same rename request.
- Physical writes still need the owner's approval each time.

## Shuffle playback fault after the Playlist B sync (17 December 2026)

### Report

The owner ran the low-space sync (Playlist A replaced by Playlist B: 26 adds, 32 removes) on another PC. Afterwards the real shuffle:

- announced with a noticeable delay;
- did nothing at all in the play-in-order switch position;
- in the shuffle position played music and announced the Playlist B playlist, but kept playing songs from all lists after Playlist B was chosen.

### Evidence kept

- `.phase0/fault-20261217/device-now`: read-only robocopy of the device after the fault (636 files, 1,957,084,011 bytes). The seven files in `iPod_Control/iTunes` were checked against the device by SHA-256. The firmware rewrote `iTunesPState` at 06:55:02, after the sync's databases (06:47:32). The device was not written.
- The pre-sync transaction backup is on the other PC and was not used. The normal reference is the iTunes-written full backup from 16 December (`.phase0/hardware-acceptance/20261216-153845/live-host/Backups/.../full`).
- Independent readers written from the public formats, not from the program's parsers: `analyze_sd.py` (iTunesSD), `walk_db.py` (iTunesDB, cross-checked with iTunesSD by 64-bit IDs), `mp4_compare.py` (MP4 boxes and the AAC configuration), and `decode_check.cpp` (decodes every frame with Media Foundation). Reports: `sd-report.txt`, `db-report.txt`, `mp4-report.txt`, `aac-survey.txt`.

### Findings

The database structure matches iTunes:

- **Headers.** The bdhs, hths and hphs headers, the 372-byte rths and the lphs layouts, every offset and length, and little-endian order are as iTunes writes them. Every byte of the hphs header and the 20 trailing bdhs bytes is identical.
- **Playlists.** The master list is type 1 with ID 0, and the eight playlists are type 2. Song and non-audio counts are equal, as in iTunes. Every member index points at the intended track after the removals. The seven kept playlists list the same tracks in the same order as iTunes' file.
- **Databases agree.** iTunesDB and iTunesSD agree on the 274 track IDs, their order, paths and memberships. The master playlist ID is iTunes' own.
- **Other files.** iTunesStats holds 8 + 274 × 32 bytes in track order. All 274 track and 8 playlist announcements exist under the byte-reversed IDs, as in iTunes, as 22,050 Hz mono WAV with the same `FLLR` chunk and no added leading silence.
- **Orders.** The track table and the master order differ from iTunes. This program groups tracks by playlist and lists the master in table order; iTunes uses its own orders. Both are valid indexes.

Two real defects were found.

1. **Converted AAC layout.** All 26 new Playlist B songs, which make up the whole Playlist B playlist, were AAC files unlike any AAC file the owner's shuffle had played.
   - Media Foundation's MPEG-4 sink stored each song as a single chunk of 7,884–18,170 frames (4.4–9.5 MB).
   - 25 of them were 48 kHz in every rate field.
   - The 124 AAC files iTunes put on the device (117 iTunes 12.13 encodes, 4 Nero encodes, 3 others) use chunks of at most 23 frames, except one untagged file with chunks of about 1 MiB. Every one has 44,100 in the sample entry's rate field, including the 38 iTunes encodes whose audio configuration is 48 kHz.
   - The earlier acceptance tone played. It came from the same encoder, but its single chunk held only 130 frames (44 KB), at 44.1 kHz.
   - The files decode on the PC.
   - Every symptom fits these files failing on the firmware: the Playlist B list cannot play, so choosing it leaves the other songs playing, and play-in-order from Playlist B (or from All Songs, which starts with the Playlist B block) never starts. The firmware's new iTunesPState records list 1 (Playlist B), track 0 at position 0, where the iTunes-era state had a position.
   - The announcement delay is plausibly the firmware stalling on these files. It is not proven.
2. **Stop times of kept songs.** The rths stop time (offset 12) of 17 songs the sync kept unchanged was rewritten from Windows' duration of the library file instead of the device's record:
   - two VBR MP3s were cut to about half: `F02/LPHE.mp3` (312,659 → 160,338 ms) and `F01/ZVMC.mp3` (649,900 → 333,282 ms);
   - five AACs were 47–75 ms longer, and ten MP3s 1 ms shorter.

   iTunesDB kept iTunes' values. The earlier append had not changed them.

### Fix

- `src/windows_media.cpp`:
  - `encode_aac` always encodes at 44.1 kHz; the source reader resamples.
  - `movie_header_first` now rebuilds the chunk tables (`interleaved`): 21 frames per chunk at 44.1 kHz (timescale / 2048), a shorter last chunk, as iTunes' `stsc` does. The frames stay where they are in the media data.
  - Unexpected layouts (more than one track, `co64`, non-contiguous frames, frames outside `mdat`) stop the encode.
- `src/sync.cpp`:
  - **Stop time.** A song whose device file is kept keeps the device's length (iTunes' value merged from the companion database).
  - **Encoder layout.** The encoder name became `windows-aac-lc/2`, which also changes the cache key. `conversions.json` is version 2 with an encoder per Windows copy; version 1 files are read as `windows-aac-lc/1`. Copies from layout 1 are never kept; the next full sync re-encodes and replaces them in place. An append reports them as needing a full sync.
  - **Size estimate.** `estimated_aac_bytes` assumes 44.1 kHz and counts the chunk table.
  - **Hash bug.** `change()` returns the planned hash. The planner recorded `plan.changes.back().after`, which pointed at another file when a new encode equalled the device file.
- `tests/manager_tests.cpp`:
  - `shuffle_compatibility_checks` (`--compatibility`, also run by ctest from `exercise`) checks:
    - a 48 kHz source comes out at 44.1 kHz in `mdhd`, the sample entry and the AAC configuration;
    - its chunks hold 21 frames and tile `mdat` exactly;
    - a kept MP3's stop time survives a repeat sync in both databases (the check fails with the stop-time fix disabled);
    - a copy recorded as layout 1 is replaced in place with the same ID and path, recorded as layout 2, and kept by the next sync.
  - It reads the MP4 boxes on its own.

### Verification

- ctest and `--compatibility`, `--conversion`, `--capacity`, `--low-space` and `--playlist-management` passed.
- `.phase0/fault-20261217/resync_check.cpp` (development only) applied Playlist A → Playlist B to a simulated copy of the iTunes backup, with the real 2,016,387,072-byte volume and a fresh library copy. Output: `resync-from-itunes.txt`.
  - The plan was 26 adds, 31 removals and the low-space order, with a 0-byte peak. Used space afterwards matched the prediction.
  - All 248 kept rths records are byte for byte iTunes' records.
  - The 26 new files are 44.1 kHz with at most 21 frames per chunk, tile their media data, and decode completely. Their decoded length is within 11 ms of the stop time.
- The same probe repaired a copy of the faulty device state (`resync-from-now.txt`). This PC has no conversion records for it.
  - The plan was 26 removals and 26 adds of the Playlist B songs with new announcements, the three databases, 107 operations in the low-space order, and a 147,456-byte peak against 56,541,184 bytes free.
  - All 248 kept records again equal iTunes'.
  - Used space afterwards matched the prediction: 1,959,510,016 bytes.

No physical iPod was written.

### Release

The owner asked for the fixed release without repeating the simulations above.

- `tools/release/README.md` gained one line under the conversion section: copies are 44.1 kHz in iTunes' layout, copies from versions before 17 December 2026 are converted again by the next full sync, and that sync restores the length of kept songs.
- `tools/package.ps1 -Dist .phase0/fault-20261217/release/staged-release` built the stage. The staged executable passed `--smoke` on `.phase0/ui-fixture` and imports the same 20 Windows DLLs.
- `.phase0/fault-20261217/release/publish_local.py` (the earlier publisher, with its repository depth adjusted) replaced only the three files below.
  - It verified 891 other files by inventory, and 839 personal and manual files and the 51 in-use VoiceOver files by SHA-256.
  - It verified the 51 VoiceOver ZIP entries against the previous ZIP.
  - The library, settings, backups and VoiceOver components in `dist/iPodManager` are unchanged.
- The previous EXE, ZIP and README are in `.phase0/fault-20261217/release/previous-release`. Output: `package.txt` and `formal-release.txt` there.

| Formal artifact | Bytes | SHA-256 |
| --- | ---: | --- |
| `dist/iPodManager/iPodManager.exe` | 2,331,136 | `c202464f87be4ce08b5724b47d84d475b32e111da26c9f2a37b397307effa82f` |
| `dist/iPodManager-v1.0.zip` | 73,992,710 | `c2df86821ad8828c937c3f93de6d4646af44abbf832b1068998c149b509486da` |
| `dist/iPodManager/README.md` | 8,122 | `37d09fc6c826c1c31dc745357904924955b7499471bd0f594b8c4ad202b51e61` |

The fault evidence (`device-now`, the reports, the readers and the simulated copies in `sim/`) stays in `.phase0/fault-20261217`.

### Repair plan (the owner runs it)

The owner will run the repair sync with this release and check playback on the device; this program is not to operate the device for it.

1. Use the release above. Earlier builds still write the old layout.
2. On either PC, run the same full sync again: the eight playlists with Playlist B, AAC 256.
   - On the PC holding `conversions.json` for this shuffle, the 26 copies are re-encoded and replaced in place.
   - Elsewhere they are removed and added again under new IDs.
   - The 17 stop times return to iTunes' values.
   - The order, backup and journal are the low-space transaction above.
3. Before writing, take another read-only backup.
4. After ejecting, check on the device:
   - play-in-order starts at once;
   - choosing Playlist B plays only Playlist B songs, in order and shuffled;
   - a Playlist B song plays to its end;
   - two long songs play past their halfway point;
   - announcements are prompt.

   Then take a read-only backup for the record.
5. If Playlist B still fails, the remaining differences from iTunes' files are the `uuid` box (the tone also had it) and the extra `stts` entries from the MP3 decoder delay. The owner asked not to research further AAC fields now; any next step needs the owner's report first.

Fallback: Device → Recover from backup on the other PC returns the shuffle to its pre-sync state from that sync's host backup.

## Low-space sync order (17 December 2026)

### Problem

The owner's sync review on the real shuffle showed:

- 54 MB free, 26 songs to add and 32 to remove;
- +171 MB allocated and −174 MB reclaimed;
- 1.96 GB of 2.02 GB used after the sync;
- a 171 MB peak.

The review refused the sync for lack of temporary space. `apply_sync` always wrote every new and replacement file first: each copy went to a sibling temporary file and was published over its target, the databases came next with iTunesSD last, and the files the sync drops were deleted only after that. `sync_capacity` measured exactly that order, so the peak was the sum of all additions even though the removals free more. All staging stays on the PC: `Cache/stage-*` for databases, `Cache/Converted` for AAC copies, `Library/VoiceOver` for announcements. The only temporary files on the device are the siblings that `copy_atomic` writes next to each target.

### Change

`execution_order` in `src/sync.cpp` is the single definition of the device operation order. `sync_capacity` (through `measure_order`), `apply_sync` and `rollback` all iterate it, so the preview, the review, the apply gates and the actual writes measure and run the same order.

- **Write-first** is the old order, unchanged. It is still used whenever its peak fits.
- **Low-space** is chosen by `sync_capacity` only when the final contents fit, write-first's peak does not, and the low-space peak is lower. The order is:
  1. delete the files the plan drops;
  2. write the song and announcement replacements that shrink;
  3. write the other songs and announcements in plan order, deleting a replaced one just before its new copy is written;
  4. write the databases last in plan order (iTunesStats, iTunesDB, iTunesSD as the commit). Databases are always replaced beside their old copy.
- `SyncCapacity` reports `low_space` and `write_first_peak`. Contents over capacity, or a peak the low-space order cannot meet, are still refused at the preview, at the review and twice in `apply_sync`.
- Before any device write, unchanged from before: transcoding, VoiceOver and the new databases are prepared on the PC. Every file to be deleted or replaced is copied to `Backups/<device>/<time>/original` and verified by SHA-256. A first sync copies the whole device to `full`. The journal (`transaction.json`) is written as pending, and it now records `order`.
- Each copy first checks the volume's current free space (`require_room`), both during a sync and during a restoration, so a copy that cannot fit stops before it starts.
- `rollback` builds its restoration list as before and measures it with `sync_capacity`. On a full device it therefore runs in the low-space order: it deletes the sync's new files first, then brings back the originals, databases last. A failed sync restores automatically. An interrupted one stays pending, blocks the next sync, and is restored by Device → Recover from backup.
- While a low-space sync runs, the old database on the device refers to deleted files until iTunesSD is written. If the shuffle is unplugged in that window, the pending journal and the backup cover it, as they already did for replaced files in write-first.
- The review states the order: "Low space: removed files are backed up here, then deleted before copying." The peak line reads "Peak extra space X (delete first; Y otherwise)". `SyncPlan::headline` says the same.
- For testing, a simulated shuffle reports a fixed volume when `<folder>.capacity` beside it holds a size in bytes and optionally a cluster size. Free space is that size less the clusters its files and folders occupy.

### Bit rate shown in the review

The formal `settings.json` saves `{"enabled":true,"kbps":256}` for this shuffle, so the target is 256:

- `converts()` selects songs above 256 kbps;
- `encoding_kbps()` caps the encoder at `native_aac_limit` (192);
- `encode_all` checks each new file, and `valid_conversion` checks each cached one, to be AAC at that rate and the song's length.

"AAC 256 kbps · 新转换 26 首（192 kbps）" was therefore correct. The review now adds a line when the target is above the encoder limit: "Windows encodes AAC at up to 192 kbps; existing 256 kbps copies are kept."

### Verification

- `manager_tests --low-space ROOT` (new, also run by ctest from `exercise`) passed:
  - a simulated 1 MiB-free shuffle with three songs leaving, three arriving, two in-place AAC replacements and one unchanged song;
  - the device-page estimate equals the review's order, peak and final size;
  - a failure after the deletions restores every earlier file. The device iTunesSD was held open without delete sharing, so the final commit failed;
  - one cluster less than the peak is refused, and exactly the peak syncs with three deletions first and iTunesSD last;
  - the journal records `low-space`, the unchanged song keeps its bytes and time, and the restoration on the full device returns every file;
  - an interrupted transaction (old databases back, one new song missing, journal pending) blocks the next sync and is restored;
  - final contents beyond the capacity are still refused.
- `--capacity` was updated: one byte short for write-first now measures the low-space order with a 0 peak, and a database-only shortage stays refused. `--capacity`, `--conversion` and ctest passed.
- Device backup copy:
  - **Setup:** `.phase0/low-space-review/device_copy_check.cpp` (development only) synced a simulated copy of the shuffle's full backup. The copy holds 646 files and reports the real 2,016,387,072-byte volume with 8,192-byte clusters, so 53,960,704 bytes are free. The backup predates the acceptance tone, which leaves about 188 KB more free than the device's 53,772,288. The host was a fresh copy of the formal library; the probe used the eight saved playlists, VoiceOver and AAC 256.
  - **Unchanged selection:** write-first, only the three databases written, and 643 files kept byte for byte. Used space after the sync was 1,962,426,368 bytes, as predicted, and the restoration returned every file.
  - **Playlist A replaced by Playlist B** (the owner's case, which also removes the acceptance tone on the real device): 26 adds, 31 removals, 26 new copies measured at 192 kbps and 117 iTunes 256 kbps copies kept. Allocation was +170,835,968 / −173,416,448 bytes, and the write-first peak was 170,713,088 bytes, the review's 171 MB. The plan chose the low-space order with a 0-byte peak.
    - The apply ran 119 operations, and all 63 deletions (31 songs and 32 announcements) came before the first write. Every copy passed the free-space check on the 2,016,387,072-byte volume, and iTunesSD was written last.
    - The journal records `low-space`. The databases hold 274 tracks, and used space after the sync was exactly the predicted 1,959,845,888 bytes. 580 files were kept byte for byte and 56 written.
    - The restoration on the full device returned all 646 files. Output: `real-device-copy.txt` and `real-device-copy-swap.txt`.
- The review was checked in English and Chinese with the gallery (`.phase0/low-space-review/gallery`).

No physical iPod was written in this stage. The shuffle was not connected.

| Formal artifact | Bytes | SHA-256 |
| --- | ---: | --- |
| `dist/iPodManager/iPodManager.exe` | 2,316,800 | `5ee2e15b0201843eeeffe25f524c254722864f36252e52f28cb8cb3d842d18fa` |
| `dist/iPodManager-v1.0.zip` | 73,986,303 | `aa94de3359afb8aa4ac3d903cb67870261ae50269d2519b7e46cb5b8edad614f` |
| `dist/iPodManager/README.md` | 7,846 | `c3966bbdd6d8017a86aff5fbfaabbfb4a971a1ebec1d8783ab5674572761e62e` |

The stage came from `tools/package.ps1 -Dist .phase0/low-space-review/staged-release` and passed the smoke check. It imports the same 20 Windows DLLs. `.phase0/low-space-review/publish_local.py` replaced only these three files. It verified 891 other files by inventory, and 839 personal and manual files and 51 VoiceOver files by SHA-256. The previous EXE, ZIP and README are in `.phase0/low-space-review/previous-release`.

### Remaining

- A low-space sync on the physical shuffle needs the owner's approval for the write.

## Sync conversion and shuffle capacity (16 December 2026)

### Diagnosis

The read-only diagnosis is under `.phase0/capacity-review`. The mounted fourth-generation shuffle reports 2,016,387,072 total, 1,962,614,784 used and 53,772,288 available bytes, with 8,192-byte FAT32 clusters. The portable release selects eight playlists containing 279 compatible, content-unique tracks. All 279 persistent iTunes IDs match the device. They occupy 2,105,233,775 source bytes versus 1,875,114,544 bytes on the device. For 156 tracks the bytes match. The other 123 have 320 kbps originals and 256 kbps AAC device copies, which save 230,119,231 bytes.

iTunes 12.13.1 saved the bitrate-conversion flag as enabled at byte 72 of the device's iTunesPrefs, and the 256 kbps rate came from the matching files and their device records. iTunes stayed closed. The owner confirmed the cause: iTunes synced with "Convert higher bit rate songs to 256 kbps AAC" on, and this program copied the originals. The originals do not fit, so the over-capacity warning was correct and was not a capacity bug.

Kept from Codex's capacity work:

- The device's real filesystem total, free space and cluster size (`capacity(d, volume)`).
- One byte model, `sync_capacity`, for the device page, the review and the apply gates. It rounds to clusters, orders the temporary peak (a replacement releases its old file at publish; removals follow the commit) and keeps a FAT directory reserve.
- The passive `estimate_sync`, the exact byte display and the apply-time gates before and after the backup, plus the size and SHA-256 recheck of staged files.

Codex's unconditional reuse of smaller iTunes copies was removed. Reuse now follows the device's conversion setting.

### Sync conversion

Each shuffle has the setting "Convert higher bit rate songs to [128 / 192 / 256 kbps] AAC" (`Settings::conversions`, saved as `deviceConversion` in `settings.json` by device identity). It is off by default. The device page shows it as a row below VoiceOver in the same owner-drawn check and combo style, in both languages. The rules are in `src/sync.cpp`:

- `converts()`: a song is written as AAC when conversion is on and its bit rate is above the target. Nothing is upconverted.
- **Off:** the library file is copied, and a device file is reused only when its SHA-256 matches. Off reuses no converted copy.
- **On, reuse:** a device AAC copy is reused in either of two cases:
  - `Backups/<identity>/conversions.json` records it for the same source SHA-256 at the target rate or at the encoder rate. Its size must match, and its SHA-256 in the explicit plan.
  - The iTunes heuristic matches. This requires a persistent iTunes ID, equal tags and duration, a device bit rate equal to the target, and a source file no newer than the device record. Mac local time is now compared with local time, with 2 s tolerance. No record may pin that device path to other content.
- **On, encode:** otherwise `encode_aac` (Media Foundation AAC-LC, `src/windows_media.cpp`) encodes into `Cache/Converted/<hash of encoder tag, rate and source SHA-256>.m4a`. Up to four threads run in MTA, with progress and cancellation. A cached file is used again only after `inspect_media` confirms AAC at the rate and length. It is deleted after the sync commits.
- **256 kbps:** Windows' AAC encoder accepts only 96, 128, 160 and 192 kbps; higher rates fail with 0xc00d36b4. With 256, new copies are made at 192 (`native_aac_limit`), and the review says so. 256 kbps copies on the device (iTunes) and this program's 192 kbps copies are reused.
- **In-place replacement:** when the new device file is AAC and the device has another AAC rendering of the same song, the new file takes that path. The other rendering is identified by a record or by the iTunes heuristic at any rate. The track keeps its ID, announcement and statistics, and the old file is backed up and released at publish. Without this, moving the owner's shuffle from 256 to 128 kbps needed 577 MB of temporary space with 54 MB free.
- **Records:** written after a committed sync, and for a plan without changes. A full sync replaces them; an append merges.
- **Direct add:** `plan_append` follows the same setting. A song already on the shuffle at another setting is not added twice; it is listed instead.
- **Estimates:** a copy not yet encoded counts at `estimated_aac_bytes`. That model is nominal rate plus 430 B/s of payload, 4 B per frame and 2 KB of headers, measured about 0.1–0.6% above real encoder outputs. In the passive estimate only, an uncached announcement is sized by the device's announcement for the same text, so the device page can show a figure when songs are replaced.
- **File layout:** the MF sink writes ftyp/uuid/mdat/moov. `movie_header_first` rewrites the ftyp as major brand `M4A ` with compatible brands M4A, mp42 and isom, keeps the uuid, moves the moov before the mdat and patches stco/co64, like iTunes' files. The sink's own `MF_MPEG4SINK_MOOV_BEFORE_MDAT` failed Finalize (0x80070005) with a URL sink and left a corrupt mdat header with `MFCreateFile`, so it is not used. Sample rates of 44.1 and 48 kHz are kept, other rates resampled to 44.1 kHz, channels kept as mono or stereo, 16-bit input.
- **GUI:** during encoding the status bar shows "Converting songs to AAC n / N" with a progress bar, and the sync button becomes Cancel. Cancelling leaves nothing staged and nothing on the device; finished copies stay in the cache. The review has a "Song format" line, for example "AAC 256 kbps · 12 new (192 kbps) · 36 kept".

No FFmpeg or other runtime was added. The release EXE imports the same 20 Windows DLLs as before. `PROJECT_SPEC.md` sections 9 and 19 and `tools/release/README.md` describe the feature.

### Verification

- `manager_tests --conversion ROOT` (new) uses a 320 kbps MP3, a 192 kbps AAC of noise and a 128 kbps MP3, and passed:
  - cancellation mid-encode: no staging, no partial file, no device write;
  - estimate at or above the real size (noise within 2%), and the estimate after encoding equal to the plan;
  - only the two higher songs converted, to 128 kbps AAC of the same length;
  - a second plan reusing the cache without encoding;
  - a modified AAC file rejected at apply before any write;
  - apply, records and cache release;
  - a repeat sync with no changes, and an append that skips present songs;
  - 192 replacing both copies in place with consistent databases;
  - 256 keeping the 192 copy;
  - off restoring the MP3;
  - original and library files unchanged.
- `manager_tests --capacity ROOT` was updated and passed: conversion off replaces the iTunes copy; 192 converts and replaces it in place; the matching setting reuses it, with VoiceOver; append; a newer source revision; changed content behind a recorded copy. ctest passed.
- `tests/check_m4a.py` (new) is an independent MP4 checker: box order, brands, AAC object type 2, rate, channels, 16-bit sample entry and payload rate. It passed the 128 and 192 kbps outputs of a 320 kbps 48 kHz MP3 (812.9 s) and a 320 kbps AAC (262.2 s), both read from the library without changes, plus every synthetic output.
- GUI: the Release EXE was driven by window messages on a synthetic library of six 150 s, 192 kbps AAC noise songs and a simulated shuffle:
  - the setting was saved per device;
  - the window answered within 27 ms during encoding;
  - Cancel wrote nothing and left no partial file;
  - the next sync's review showed "AAC 128 kbps · 6 new · 0 kept" and +15 MB;
  - all six device files passed `check_m4a.py`, the records were written, the cache was released and the library files were unchanged.

  The gallery checked the device page and review in both languages. Evidence is in `.phase0/transcode-probe`.
- Read-only estimates for the real shuffle on E:, using `.phase0/transcode-probe/real_estimate.cpp` (development only) against the library copy in `.phase0/capacity-review/local-preview`. Free space stayed 53,772,288 bytes:

| Setting | Allocated after sync | Peak extra | Result |
| --- | ---: | ---: | --- |
| Off | 2,192,588,800 | 1,359,069,184 | Over capacity |
| 128 kbps | 1,382,178,816 | 5,496,832 | Fits |
| 192 kbps | 1,651,974,144 | 8,118,272 | Fits |
| 256 kbps | 1,962,483,712 | 499,712 | Fits, all 279 iTunes copies reused |

No physical iPod was written in this stage.

| Formal artifact | Bytes | SHA-256 |
| --- | ---: | --- |
| `dist/iPodManager/iPodManager.exe` | 2,305,024 | `e5db0daa32538a0cb61986265c9f07e4ce929e1e8c2c6b0750bdbbd7a37f2142` |
| `dist/iPodManager-v1.0.zip` | 73,979,790 | `f6a47d629be508202f5a951ab39701c3205d25597347143458ac2d1e2d1aebed` |
| `dist/iPodManager/README.md` | 7,179 | `ee56d2af24e5a3ded975c549bbe30671aa9492d18ce59a1c3b44055d785103cc` |

The stage came from `tools/package.ps1` with `-Dist .phase0/transcode-probe/staged-release` and passed the smoke check. `.phase0/transcode-probe/publish_local.py` replaced only these three files. It verified 891 other files by inventory, 839 personal and manual files and the 51 in-use VoiceOver files by SHA-256, and the 51 VoiceOver ZIP entries against the previous ZIP. The previous EXE and ZIP are in `.phase0/transcode-probe/previous-release`.

### Remaining

- Superseded on 17 December 2026: the first hardware sync of program-encoded songs failed to play, and the encoder layout was changed (see "Shuffle playback fault after the Playlist B sync"). Playback of the layout 2 copies still needs the owner's approved repair sync.
- Native 256 kbps encoding is not available from Windows. New copies for the 256 setting are 192 kbps.
- With conversion off, MP3 originals cannot replace AAC copies in place, because the extension differs. Off does not fit this shuffle in any case.

## Playlist management follow-up (16 December 2026)

Work started from `acdb03b`. Ctrl-click, Shift-click and the explicit selection view share one selection indexed by the managed playlist paths. Folder and section folds live in `settings.json`. Sidebar rebuilds keep the first surviving visible item and remap its path across moves and renames. Playlist deletion opens the next visible surviving playlist, then the previous one. Song deletion preserves the scroll anchor by managed track path and surviving occurrence. `playlist_files` keeps the existing directory and M3U8 layout and rebases relative song entries for moves across levels.

`library_delete` prepares a read-only plan, deduplicates audio by normalized managed track path and counts references in playlists outside the deletion scope. The confirmation defaults to preserving music. Its shared-song list presents the three outcomes together. The worker rechecks the plan before any writes. It uses Windows Shell recycling, stops before recycling audio if a reference edit fails, and restores references to music that could not be recycled. Failures are listed in the local `Cache/last-delete.txt` file. The results affect the portable library. Applying device changes remains a separate sync action.

Focused verification under `.phase0/playlist-management-validation` used original synthetic input and a private simulated device:

- `native-02.txt` passed the three deletion policies, duplicate occurrence handling, read-only planning, stale-plan rejection, nested folder moves, unwrapping and folder deletion. A locked file stayed in the library with its outside references, while an unlocked peer was recycled. A read-only plan for 10 playlists, 500 unique tracks and 80 shared tracks took 519 ms on the background path.
- `window-release.txt` uses the exact stripped release executable. It passed Ctrl and Shift selection, circles, right-click retention, selecting and clearing all, retaining hidden selections, batch and single drag, move up, and folder creation, rename and unwrap. It verified both confirmation levels, Back and Cancel, the three shared-song choices, the lower adjacent playlist and exact sidebar and song-list scroll retention. Folder and section folds independently survived restart. English and Chinese layouts were checked at 144 DPI and 720 and 960 DIPs. Captures are in `window-release/`.
- `formal-release.txt` verifies the deployed EXE and ZIP. The stage came from `tools/package.ps1` using a separate distribution directory. Only the EXE, stock README and ZIP were replaced. The prior versions remain in `previous-release/`. The populated formal folder retained 918 files by inventory and all 51 VoiceOver files by SHA-256. All 51 VoiceOver entries in the new clean ZIP matched the previous ZIP by SHA-256. The ZIP CRCs passed, and its inventory contains empty library directories without user state. No hardware or VoiceOver execution tests were repeated.

| Formal artifact | Bytes | SHA-256 |
| --- | ---: | --- |
| `dist/iPodManager/iPodManager.exe` | 2,190,848 | `d8135e7c3548ed34c8664fb573ad40356a005c9d2bdde3310124f4e64f73f39e` |
| `dist/iPodManager-v1.0.zip` | 73,929,932 | `b6496284d60e96d0f4b328d108c1ae6eea5bc043bd8daf6dbf27a38b156382cc` |

## v1.0 completion (16 December 2026)

The owner reported that physical writes, playback, original VoiceOver, the GUI layout and the main interactions passed acceptance, and asked for the remaining v1.0 work without repeating those tests. No physical iPod was written in this stage.

### Full playlist sync on iTunes-written shuffles

Previously `plan_sync` flagged any iTunesDB with more than the three sections this program writes, and the GUI refused a physical playlist sync on it, leaving only append. iTunes 12.13 writes six sections on the owner's shuffle: album list (4), tracks (1), both playlist tables (3, 2), two rule-only smart lists (5) and a Genius identifier string (9). Each track links to its album through the u32 at mhit offset 288, measured against all 279 tracks and 163 albums of the backup.

`ipod::rebuild_itunes_db` in `src/shuffle.cpp` replaces that restriction:

- The 244-byte header and sections 5 and 9 are copied unchanged, and the sections keep their order.
- Track records whose size, numbers, title, album, artist and path are unchanged stay byte for byte, with Apple's play data and album link. Changed tracks keep their numeric ID. New tracks link to a matching album, or to a new album record based on Apple's template.
- The album list drops albums no remaining track uses.
- Retained playlists keep their header and settings records (mhod 100 and 102). Both playlist tables are written identically, as Apple writes them. A list whose track sequence is unchanged keeps its member records, so an unchanged sync reproduces the database exactly and writes nothing.
- Layouts it was not validated on are refused: any other section kind, smart lists with members, unknown member layouts or a signed database.

`plan_sync` uses it whenever the old database has auxiliary sections. Adoption with automatic language still reuses Apple's original announcements. The test-stage limit that allowed one song in a first physical append was removed. The `preserves_companion` flag and the GUI refusal are gone.

Verification:

- `manager_tests` (CTest) passed. The new `check_apple_rebuild` turns a generated database into the iTunes layout, then checks an unchanged sync, an added track, a repeat and a dropped playlist.
- `shuffle_acceptance rehearse-rebuild` ran on a writable clone of the full backup in `.phase0/hardware-acceptance/20261216-153845/rebuild-rehearsal`; output is in `rehearsal.txt`.
  - Two imported playlists (35 entries) were adopted. That removed 244 unselected tracks, wrote only the three databases, deleted 494 files and copied no audio or VoiceOver.
  - An unchanged repeat staged nothing.
  - Adding the acceptance tone wrote 5 files: the audio, one announcement and the three databases. A repeat staged nothing.
  - Both transactions were then restored. All 646 files matched the original backup by SHA-256.
- `tests/check_shuffle_rebuild.py` independently compared the databases (`structural-check.txt`):
  - The header and sections 5 and 9 were unchanged, and the section order was kept.
  - All 35 retained track records were byte for byte. 26 albums stayed linked, and their records were unchanged.
  - Both playlist tables were identical, the three retained playlists kept their settings, and member IDs were unique and ordered.

Firmware playback of a rebuilt database was not tested on hardware in this stage. The shuffle firmware reads iTunesSD; the iTunesDB is the companion iTunes reads.

### VoiceOver kit: installer facts and the direct add

Apple's official `iPodVoiceOver64.msi` (VoiceOver Kit 1.43.128.3, 29,958,144 bytes, SHA-256 `e473e633…f357c`, Apple Inc. Authenticode signature) was copied from Windows Installer's cache to `third_party/apple-voiceover-kit/` with its provenance. Its tables show that it installs only `iPodVoiceOver.dll` into the iTunes folder. Its launch conditions require 64-bit Windows, administrator rights and an installed iTunes 10.5 or later. **Install now** therefore cannot help on a PC without iTunes; the bundled portable runtime is what makes the release work there. The file `.phase0/vo-installer/apple/…msi` used by earlier reviews is a renamed DLL test fixture, not the installer.

Adding songs directly to the shuffle now handles a missing kit like a sync does: the styled dialog, the optional installer, re-detection and a resumed add. The dialog and the failure notice say that Apple's installer needs iTunes and point to the portable folder. `tests/voiceover_review.ps1` (run `.phase0/vo-review/8c8aa791`, passed) covered no load at startup, the missing-kit dialog, the direct-add install offer, the still-missing notice and a resumed sync that loaded all eight Apple modules from the portable folder once (5 searches, 1 load, 1 initialization, 4 announcements, no new `%TEMP%` folders).

### Release package

`tools/package.ps1` builds `build/release` (Release, no tests) and assembles `dist/iPodManager` and `dist/iPodManager-v1.0.zip`; see README.md. The release contains only `iPodManager.exe`, `README.md` (from `tools/release`), `THIRD_PARTY_NOTICES.txt`, `VoiceOver/` (eight Apple DLLs, `vcruntime140.dll`, `msvcp140.dll`, `CoreFoundation.resources` with 38 files including 34 language folders, `MANIFEST.txt`, `README.txt`, `Installer/iPodVoiceOver64.msi`) and empty `Library/Music`, `Library/Playlists`, `Library/VoiceOver`. No settings, cache, backups, music, tests, logs or screenshots. ZIP entries use `/` separators (57 entries). The executable imports only Windows system DLLs and carries version 1.0.0.0.

| Item | Bytes |
| --- | ---: |
| `iPodManager.exe` (stripped) | 2,041,856 |
| VoiceOver runtime (DLLs and resources) | 79,422,240 |
| Official installer | 29,958,144 |
| Whole `dist/iPodManager` folder | 111,430,689 |
| `iPodManager-v1.0.zip` | 73,862,548 (SHA-256 `421129da7ca27b7c2f41af5147322159684dc9777b37bd5c905c2a6b8dcdcee0`) |

The executable's SHA-256 is `4bb63a2c730537f64e29a89fe400ed2fc1863303eb03e71bc950d64d31ecb1e5`. The migration test below used the previous ZIP; of the final release's 54 files only `README.md` differs from it (wording about the direct add).

The runtime DLLs come from the iTunes installation on this PC through `tools/make_portable_voiceover.ps1` (staged in `.phase0/vo-kit/VoiceOver`) and are not in Git, so building the release on another PC needs the kit installed there or that staged folder.

### Portable migration

A stored library of `"."` used to load as `<folder>\.`, which displayed and compared as a different folder; `load_settings` now normalizes it, and `manager_tests` checks the round trip. The migration run (`.phase0/migration-run.txt`):

1. The ZIP was extracted to `.phase0/migration/A`. `manager_tests --portable-fixture` built a library inside that folder with 5 songs (Chinese, Korean, unsafe and missing tags), "Daily Mix" with a repeated song, a nested "Folder 文件夹/K-pop" playlist, Chinese interface, sidebar 252 and both playlists selected, and synced a simulated shuffle using only the folder's own VoiceOver runtime (7 announcements).
2. `--portable-digest` hashes settings, tracks with tags and audio hashes, playlist order and the VoiceOver cache, and fails if `settings.json` or a playlist holds an absolute path or if the library root is not the application folder.
3. The folder was copied to a folder with a Chinese name and a space under `%TEMP%` on drive C:, and to a deep W: path with Chinese names and spaces. Both digests matched the original.
4. The C: copy synced 5 tracks and 2 playlists (7 entries) to a new simulated shuffle from its cache with no reachable kit; the engine was neither searched nor loaded.
5. The release `iPodManager.exe` in the C: copy passed `--smoke` and reported 5 tracks, 2 playlists, Chinese interface and sidebar 252.
6. `voiceover_probe portable … --isolate` on the C: copy (private empty registry, no Program Files or AppData paths) loaded every Apple module and both Microsoft runtimes from the copied `VoiceOver` folder, produced valid speech in 29 of 29 languages, chose en_US, zh_CN and ko_KR automatically, and wrote 0 registry values.

This PC has iTunes and Apple components installed. No separate Windows PC without Apple software was available, so the "clean PC" case is covered only by the isolated probe and the folder-only kit search above, not by a second machine.

### Performance (release executable, this PC)

`.phase0/measure-v1.0.txt` holds the launches. Startup: the window appeared in 118–154 ms and the message loop was idle in 189–214 ms for 213, 5,000 and 10,000 songs. The library itself is applied off the GUI thread: about 0.2 s for 213 songs, 1.2–2.0 s for 5,000 and 2.2–3.5 s for 10,000 (first run cold).

| Process state | Working set MiB | Private MiB |
| --- | ---: | ---: |
| 213 songs, visible, not activated | 12.9 | 2.9 |
| 10,000 songs, visible, not activated | 19.8 | 10.1 |
| 213 / 5,000 / 10,000 songs, hidden window | 12.3 / 16.7 / 18.7 | 2.7 / 7.6 / 9.8 |
| 213 / 5,000 / 10,000 songs, foreground with the Sogou IME | 46.1 / 50.6 / 52.6 | 29.3 / 34.4 / 35.8 |
| Control: Notepad not activated / foreground with the Sogou IME | 12.2 / 44.9 | 2.8 / 28.9 |

Of the working set, the app image is 0.7 MiB and Windows DLLs are 9.4–9.9 MiB (14.9 MiB in the foreground). Activating the window injects `SogouTSF.ime` and `SogouPY.ime` (6.1 MiB of images) and adds about 26 MiB of private memory. Notepad shows the same increase, so that memory belongs to the third-party IME. Library scale adds about 0.7 MiB private per 1,000 songs. Loading the Apple engine (`manager_tests --engine-memory`) took 654 ms with the first announcement and added about 46 MiB private and 58 MiB working set. The engine then stays loaded for reuse until the program exits, as specified. Idle CPU was 0–16 ms over 10 s (one scheduler tick). No timer runs while idle: progress, playback and device timers start only during a job, playback or a device change. The app has no services, telemetry or background tasks.

### Remaining limits

- A rebuilt iTunes-written database has not been written to the physical shuffle; that needs the owner's approval.
- Apple's installer needs iTunes and administrator rights (see above).
- No second, Apple-free Windows PC was available for the migration test.
- With the Sogou IME active, foreground memory is above 20 MiB; the app itself stays under it at 10,000 songs.

## Sidebar playlist add button (16 December 2026)

The playlist heading and its add button use the same TreeView row center. The button uses its native square bounds for the circular hover fill and the centered glyph. The rebuilt production window at 144 DPI showed a 36 px button with an 8 px right margin before and after moving the splitter by 96 px. Normal and hovered crops are in `.phase0/gui-interactions/plus-alignment`.

## Dynamic layout and playlist interactions (16 December 2026)

The production executable and the GUI review executable build with the existing LLVM-MinGW tools in `.phase0/app-build`. The application remains a native Win32 two-pane window. The 1-DIP vertical divider has a 10-DIP mouse target and saves the preferred width as `sidebarWidth` in the portable `settings.json`. The sidebar is limited to 144–340 DIPs, with at least 508 DIPs reserved for the content at supported window sizes. The client minimum is 720 × 540 DIPs. Narrow windows wrap toolbar buttons and compact the VoiceOver controls. Track columns keep any manually set widths for their column scheme during the session. The playback slider expands and contracts with the remaining width.

The sidebar plus opens the native name dialog and selects the new playlist. The playlist menu routes actions to the clicked node. A playlist has its own Add music, Add from library and Manage playlist actions and an explicit empty-state message. File and recursive folder drops use the playlist under the pointer or the active playlist content as the destination. The existing importer reuses managed audio by hash, appends playlist references in input order and reloads the track and playlist data off the GUI thread. The native library picker keeps selections through searches by title, artist and album. Playlist-only removals and library music deletion have separate commands. Track information, playback and Explorer reveal operate on an individual track. Bulk actions operate on selected rows. Device operations use the Device actions button and retain their existing synchronization path.

The final focused production-window run in `.phase0/gui-interactions/window-05.log` passed at 144 DPI. It used an isolated synthetic library and a simulated shuffle. It drove the physical mouse splitter and native header divider, restarted to verify sidebar width restoration, created two playlists through the plus button, and renamed and deleted the background playlist using its native context menu. The Windows multi-file chooser imported two songs into an empty playlist. The filtered library picker added two existing tracks without adding managed files. A track context-menu action removed both selected references and moved a remaining track while both managed music files stayed in place. Real Windows Explorer drags added one file to the visible playlist and recursively imported a folder into the inactive playlist under the pointer. The source file hashes stayed the same. Bounds and pairwise overlap checks passed on the welcome, Songs, empty and populated playlist, and device views at 720 × 540 through 1060 × 600 DIPs, including Chinese playlist and device views. The title column went from 199 to 281 pixels and stayed at 281 after resizing.

The navigation uses a native tracking tooltip for the actual clipped playlist row. The default TreeView tooltip failed to appear over that custom-drawn area in the focused test. `.phase0/gui-interactions/finishing.log` confirms the horizontal resize cursor, the plus tooltip, the full clipped playlist title, Ctrl+F, Ctrl+A, Ctrl+I, the filtered empty state and Explorer selecting the managed file from its context menu. Workflow screenshots are under `.phase0/gui-interactions/window-05`. Tooltip captures from the supplemental run are under `window-04`. The earlier GUI stress runs and physical device acceptance were outside this work.

## First physical shuffle write (16 December 2026)

The owner authorized the five paths in `FIRST_WRITE_PLAN.md`, recovery limited to those paths, and Windows safe ejection after verification. This approval covers the single append attempt recorded here. Obtain new approval for any later device write.

The private run directory is `.phase0/hardware-acceptance/20261216-153845/first-physical-write`. Preflight matched the saved USB identity and volume GUID, FAT32 geometry, 53,903,360 bytes free, all five approved before states, and all staged sizes and SHA-256 values. The attached volume and the full host backup each matched the original manifest across 648 files, 13 directories and 1,959,622,134 bytes. Neither iTunes nor Apple Devices was running.

The existing append transaction copied exactly two new files and replaced `iTunesStats`, `iTunesDB` and `iTunesSD` in that order. Write instrumentation recorded five successful file writes totaling 729,913 bytes in 270 ms and zero deletions. The host `transaction.json` and all three original database copies remain under `first-physical-write/host/Backups`; the original full backup and approved payloads remain alongside the run. Read-back with the native parser found 280 tracks and audio files, 280 track announcements, eight regular playlists plus the master list, 279 original ordered playlist entries, eight playlist announcements, and 280 statistics entries.

The independent read-back covered 650 files and 13 directories. The five approved files matched their staged hashes. The other 645 files matched the preflight sizes, SHA-256 values and modification times, including all previous music and VoiceOver and all system and battery cues. The structural checker preserved all 279 old track records, all eight regular playlist orders and the Apple auxiliary database sections. It verified track `ddc92c6ed2642211` against both its new media and its non-silent 22,050 Hz, 16-bit mono PCM announcement. `postflight-full.txt`, `postflight-native.txt` and `after-manifest.json` record the results. The transaction remains committed and recovery was unnecessary.

Windows `CM_Request_Device_EjectW` returned `CR_SUCCESS` and the confirmed `E:` mount and shuffle disappeared from the mounted device inventory. `eject-log.txt` records the result. The owner subsequently confirmed that physical sync and playback work and requested that the GUI work use no further hardware testing. Keep the backups and logs intact.

## Physical shuffle acceptance (16 December 2026)

GUI design and layout are frozen for this stage. Source started at the clean `f575378` checkpoint, whose only commit after `909233b` records the earlier regression and package. The 52.4 MiB foreground working set at 10,000 tracks remains an open measurement. Separate library scale, application memory and third-party input-method modules in a later pass. It is outside this hardware gate.

Windows identified one fourth-generation shuffle by USB parent `05AC:1303`. It is mounted at `E:\` as FAT32, with 2,016,387,072 bytes total and 53,903,360 free at acquisition. The private host record contains the USB and Windows volume identities. Neither iTunes nor Apple Devices was running during acquisition.

The complete file-level backup is under `.phase0/hardware-acceptance/20261216-153845/full`. Robocopy copied all 648 files with zero failures, including the hidden iPod folders, root log and both files in the Windows System Volume Information directory. Copy time was 149 seconds. `tests/verify_shuffle_backup.py` verified identical source and destination inventories, 13 directories below the root and 1,959,622,134 bytes. SHA-256 matched for every file. Verification took 155.4 seconds. The manifest, full log and device identifiers are private ignored artifacts. The full backup directory is the immutable source for the writable rehearsal clone.

Current parser inspection verified all 279 device tracks and paths, 8 regular playlists with 279 aggregate ordered entries, matching regular order in both iTunesDB sections, and consistent master membership despite Apple storing a different master order in each DB. All 279 track and 8 playlist WAV names resolve to current IDs. All 279 statistics entries match the measured record layout. Playback state and system resources are preserved as opaque bytes. This is file and parser verification. Real playback is pending.

### Incremental sync and recovery

The manager suite passed with the current code. The table comes from actual device-root copy and delete calls on NTFS. Surviving audio and VoiceOver files were checked by Windows file identity and modification time as well as by track and path identity. Times are one local run in `final-ctest.txt`.

| Simulated change | Files written | Bytes written | Files deleted | Music file writes | Music bytes written | Plan / apply |
|---|---:|---:|---:|---:|---:|---:|
| Add one | 4 | 82,791 | 0 | 1 | 11,497 | 138 / 51 ms |
| Share that track across playlists | 2 | 8,516 | 0 | 0 | 0 | 41 / 44 ms |
| Reorder a playlist | 2 | 8,516 | 0 | 0 | 0 | 48 / 44 ms |
| Remove its final reference | 2 | 6,564 | 2 | 0 | 0 | 41 / 64 ms |
| Repeat unchanged | 0 | 0 | 0 | 0 | 0 | 35 / 11 ms |

The two deletions were one audio file and its track announcement. All other files survived with the same identities and timestamps. Using a different explicit voice can still allocate a fresh track ID for the voice transition. A first automatic-language adoption reuses a structurally valid original announcement when the track text or playlist name agrees.

Import from the verified Apple backup copied 16 tracks in one playlist with matching hashes and stored order. The selected-playlist planner would reuse that audio and speech and remove 263 unselected tracks. The physical writer now blocks the selected-playlist rebuild on this Apple database shape because it would discard auxiliary sections. Append mode preserves those sections and leaves the unselected tracks and regular playlists in place.

The physical append preview staged five files on the host. The writable clone used identical old and new hashes, reached 280 tracks, performed zero writes on a repeated direct add and recovered through its own transaction journal. The 34.1-second rehearsal was followed by independent verification of all 648 restored files and 13 directories against the original backup. `tests/check_shuffle_append.py` confirmed the old record bytes, playlist order, auxiliary sections and new WAV format. On the still-connected physical device, both proposed new paths remained absent and all 358 files below Speakable and iTunes still matched the backup, including 24 Messages and 9 System clips.

The [first physical write plan](FIRST_WRITE_PLAN.md) records the five proposed changes, preflight and recovery steps as prepared at the end of read-only inspection. See the first physical write record above for the later authorized execution and safe ejection.

### Music management coverage

| Function | Status and evidence |
|---|---|
| Local single-file and multi-file import | Implemented. The existing native file dialog selects one or several files. The suite checked copying, reuse and a missing file. |
| Recursive folder import | Implemented under File → Import music folder. Folder drops use the same importer. The suite verified a nested song plus DRM and unsupported-format reports. Folder links are skipped. |
| Playlists | Create, rename, delete, add, remove and ordered drag are implemented. Managed music survives playlist-only removal and deletion. The regression suite covers duplicate entries, external M3U8 changes and multi-row order. |
| Multi-selection, context menu and shell drop | Implemented for track rows. The focused native-window test `music-window-review-708aa8` drove WM_DROPFILES with a file and folder, dragged a selection to a playlist, opened the context menu and removed a playlist entry. A manual gesture in a separate Windows Explorer process was outside that test. |
| Direct device add | Implemented through the Device menu, the track context menu and dragging managed songs onto the shuffle node. Uses append mode with no new regular playlist. Verified on simulated devices and the actual-format backup. Physical writing and playback are pending approval. |
| iTunes | Direct ITL and XML imports are implemented. Reused earlier real-ITL evidence and verified synthetic DRM, cloud-only, missing and incompatible error reporting in the current build. Folder import and native drop add compatible files to the same portable library. |
| Selected-playlist sync on Apple-owned hardware | Superseded: see "Full playlist sync on iTunes-written shuffles" at the top. At the time, a full rewrite that would lose Apple's auxiliary sections was gated on the physical device and the first write used append. |

The configured host library root contains `Library/Music`, `Library/Playlists`, `Library/VoiceOver`, `Cache` and `Backups`. Music uses Artist/Album directories and metadata sidecars, with relative UTF-8 M3U8 entries. `settings.json` lives in the portable application folder or in the explicitly supplied `--root`. Import details are in `Cache/last-import.txt`. Sync stages databases under `Cache/stage-*` and keeps its host transaction journals under `Backups/<device-id>/<transaction>`.

Keep VoiceOver portability and lazy-load sign-off, independent operation on a PC without iTunes, final performance and memory work, and release packaging and instructions on the follow-up list.

## GUI work recovered from Claude (16 December 2026)

Recovered the unstaged rendering, list-loading and stress-test changes on top of `f5227ca`. The index was empty. The existing build and CTest passed. No files were reset or removed. Earlier acceptance evidence remains valid for the modules it covered.

- The baseline in `.phase0/stress/before-1k/stress/stress.txt` reported 94 differing frames in 248 checks. The recent `fix6-1k` and `fix6-10k` reports recorded zero stale frames in 263 and 335 checks, respectively, and zero state mismatches. Those tests verified that their capture read the composition surface and ran with the existing pixel comparator. They predate the latest gallery investigation.
- Claude's last gallery outputs are under `.phase0/stress/gallery-{before,after,diff3}`. The gallery now selects K-pop when present, records the selected relative path per language and accepts `--gallery-playlist <relative.m3u8>`. Previously it picked a playlist by tree handle, so it could capture Daily Mix. Gallery capture now clears hover in the captured window. A deliberate hot first row changed 37,492 pixels in each language, all within that row.
- The archived Chinese Artists and Artist differences are each one row high. The dominant change is the exact hover color `RGB(236, 240, 245)` becoming white. The Chinese Songs capture contains that hover change as well as the column-width shift. The English Songs difference starts at its second column.
- Two neutral gallery runs of the same fixture produced a remaining Songs-page difference: the widths sometimes reflected two scroll gutters because the list's client area already excluded the native scrollbar. Sizing from the outer width with one reserved gutter made all 20 neutral screenshots match exactly. Evidence is in `.phase0/stress/confirmed-gallery-c53e02-{a,b}`. No comparison threshold was changed.
- The older 10,000-song report measured a full library reload at 2.27 s and a 5,000-entry playlist file read at a 26.3 ms median. The main window now loads its initial tracks and playlists on the existing worker and applies the result on the GUI thread. Playlist views reuse parsed entries until the M3U8 timestamp changes. Page switches clear the search once, and resize only moves or shows controls whose state changes.
- Release smoke measurements in `.phase0/stress/handoff-a9398e/startup.txt` reached the first idle GUI in 95–105 ms across the 213-, 5,000- and 10,000-song fixtures. The data was ready in 183, 1,677 and 3,135 ms respectively. After loading, hidden release working sets were 12.4, 16.5 and 18.8 MiB, with 0 ms CPU over each 750 ms idle sample. These are new-process tests with uncontrolled disk cache.

### Final rendering and performance checks

The suite in `.phase0/stress/handoff-a9398e` ran after the current source changes at 144 DPI on a 1920×1020 desktop work area. Each run verified its live composition capture with a marker before comparing it to a forced full repaint. The 10,000-song run included two minutes of mixed operations. The other two ran the fixed operation sequences. All three exited normally, with no stale pixels, state mismatches or inconclusive comparisons in 774 checked frames. The checker samples settled frames and does not sample every compositor frame.

| Fixture tracks | Operations | Frames checked | Playlist switch P95 | Scroll P95 | Resize P95 |
|---:|---:|---:|---:|---:|---:|
| 1,000 | 1,906 | 244 | 59.5 ms | 13.8 ms | 79.3 ms |
| 5,000 | 1,906 | 244 | 60.4 ms | 11.6 ms | 80.7 ms |
| 10,000 | 6,027 | 286 | 61.1 ms | 12.1 ms | 93.4 ms |

The 10,000-song run measured regular page switches at 20.5 ms median and 89.0 ms P95. Refreshing the 5,000-entry playlist took 9.6 ms median, down from 34.9 ms in `fix6-10k`. The worst sampled single resize was 124.1 ms across the three runs. Native window resizing remains the slowest operation under pressure. The original audio, Apple software and physical device were untouched.

The final gallery at this checkpoint matched the 20 neutral reference captures. The native childless control in `native-resize.txt` took 175–203 ms for the same 40 sizes, versus 1,830 ms median in the app. That isolates additional cost in the application's controls and rendering. Foreground release measurement reached idle in 236–256 ms. With SogouTSF.ime and SogouPY.ime loaded by Windows, the 213- and 10,000-song working sets were 45.6 and 57.9 MiB (28.7 and 41.3 MiB private), over the 20 MiB idle-memory target. The hidden smoke measurements above did not show that foreground footprint. Both foreground samples used 0 ms CPU over 750 ms.

### Resize follow-up

The layout now batches child placement and visibility changes together, leaves hidden controls in place and sets track columns in one redraw. No theme, dimensions or controls were added. Source revision `8cbc2e0` passed the three focused resize runs and the full fixed-sequence 10,000-song run in `.phase0/stress/resize-batch-c3c056`. The four runs recorded 592 comparisons with zero stale pixels, inconclusive captures or state mismatches. CTest passed and all 20 final gallery images matched the verified neutral baseline pixel for pixel.

| Final fixture | Resize P95 | Median for 40 consecutive sizes |
|---|---:|---:|
| 1,000 tracks, resize-only | 29.9 ms | 990 ms |
| 5,000 tracks, resize-only | 29.9 ms | 1,024 ms |
| 10,000 tracks, resize-only | 32.5 ms | 1,009 ms |
| 10,000 tracks, full fixed sequence | 34.1 ms | 1,117 ms |

The final 10,000-song fixed sequence reached 53.4 ms P95 switching playlists and 11.7 ms scrolling. Its 5,000-entry playlist row refresh took 8.9 ms median. Initial library scan and application took 2,177 ms on that run. The final visible production process reached its idle message loop in 251 ms. It used 52.4 MiB working set and 35.6 MiB private with SogouTSF.ime and SogouPY.ime loaded, and 0 ms of CPU over the 750 ms idle sample. The foreground memory target remains unmet on this PC. The unstripped development executable is 3,293,184 bytes.

### Regression and package at `909233b`

The build tree was already current with `909233b`.

- **Unit tests.** CTest passed.
- **VoiceOver review.** `tests/voiceover_review.ps1` with the staged kit in `.phase0/vo-kit/VoiceOver` passed in `.phase0/vo-review/fbc01c8f`.
  - Startup: no search, no load, no Apple module.
  - A missing kit without an installer gave one dialog, the sync was cancelled and the shuffle was unchanged.
  - An installer that installs nothing gave "still unavailable" and left the shuffle unchanged.
  - After the portable kit was installed, the resumed sync loaded all 8 Apple modules from the portable folder and synced 3 tracks and 1 playlist with VoiceOver: 5 searches, 1 load, 1 initialization and 4 announcements.
  - Zero new engine folders were created in %TEMP%.
- **Smoke runs.** The packaged and build-tree `--smoke` runs on `.phase0/ui-fixture` with its simulated shuffle both exited 0.

`tools/package.ps1` rebuilt the release:

| File | Bytes | SHA-256 |
|---|---|---|
| `out/portable/iPodManager.exe` | 1,906,176 | `ea2bf5835e3cf85ce0fa4912dac4a64c03568abc63412be9ff2e81993e47c8b8` |
| `out/iPodManager-win-x64.zip` | 779,285 | `d16046fa6a57ed94ba57118d45c603ef2d1083e593b8061da9da85dfb7c6bbf0` |

The ZIP holds only `iPodManager.exe`, `THIRD_PARTY_NOTICES.txt` and `VoiceOver/README.txt`, with no Apple files.

The tested GUI build is ready for read-only physical inspection and the next hardware acceptance stage. Sync, device playback, VoiceOver playback and ejection on hardware remain untested in this stage. The owner must separately authorize any physical write.

## Current state (recovered 16 December 2026)

Codex stopped mid-way through a UI refactor without updating this file. This section was reconstructed from `git status`, `git diff` and the source. Git is not on `PATH`. Use `.phase0/tools/mingit/cmd/git.exe -c safe.directory="W:/ipod manager"` because `.git` is owned by a different Windows account. Do not change global Git config.

Codex's uncommitted work below was preserved and committed together with the finished refactor as `7cc18e0 Finish native UI refactor in one visual language` (on top of `bec4c18`). Commits use the neutral identity `iPod Shuffle Manager <ipod-manager@localhost>` passed with `-c user.name/-c user.email`.

Codex's uncommitted work found on recovery:

- `src/win32_visuals.h` (new): palette, GDI rounded rectangles, vector sidebar icons, an iPod shuffle illustration and round checkmark state images.
- `src/main.cpp`: owner-drawn buttons, custom-drawn sidebar tree with LIBRARY/PLAYLISTS/DEVICES headings, a device page modelled on `design/ui-reference-0{1,2}.png.png`, capacity bar, Enable VoiceOver checkbox, empty-library state, import progress bar, per-monitor DPI fonts and layout.
- `src/itunes_dialog.{h,cpp}` (new) and `IDD_ITUNES` in `src/iPodManager.rc`: a hierarchical iTunes playlist chooser with select all, clear all, another-library and entire-library actions.
- `src/itunes.cpp`: `itunes_library_candidates()` auto-detects the remembered path and `Music\iTunes\iTunes Library.itl`.
- `src/library.{h,cpp}`: settings gain `itunesSource` and `voiceEnabled`. `import_itunes()` reports progress by stage.
- `src/sync.{h,cpp}`: `plan_sync(..., voice_enabled)` skips VoiceOver generation and keeps IDs stable when disabled.
- `src/iPodManager.manifest`: PerMonitorV2 DPI awareness.
- `tests/gui_review.h` and the `iPodManagerGuiReview` CMake target (`EXCLUDE_FROM_ALL`, `-DIPOD_GUI_REVIEW`): automated GUI review that auto-detects the real ITL read-only, imports four small real playlists into a project-local root, verifies the audio hashes, stored order and unchanged sources, captures screenshots and checks DPI layouts at 96/144/192.

Verified on recovery: the working tree builds with the local toolchain (`iPodManager`, `manager_tests`, `iPodManagerGuiReview`). Codex's last review run (`.phase0/app-fixtures/ui-review-3ff6bd5b`) failed with `A selected playlist was missing from the GUI import`; that message no longer exists in `gui_review.h`, and the current review passes (below).

UI acceptance references: `design/ui-reference-01.png.png` (primary) and `design/ui-reference-02.png.png` (native menu bar and status bar variant).

## UI refactor completed on Codex's base (16 December 2026, commit 7cc18e0)

The UI now follows reference 01 (round dark checks, pill dropdown and buttons, green Connected line, capacity bar, Apply & Sync) with reference 02's native menu bar and status bar. Every page and dialog uses one visual language.

- `src/win32_visuals.{h,cpp}`: shared palette, `Canvas` (anti-aliased rounded rectangles, circles, gradients, lines and paths), vector icons, round checks, the shuffle illustration, pill buttons (primary, secondary, quiet) with hover tracking, a subclassed pill combo box with owner-drawn items, rounded edit and list frames, check rows, the flat list header with sort arrows, the slider custom draw, and `dialog_init`/`dialog_message`, which restyle any resource dialog. Shapes use **GDI+** on the CPU and text stays on GDI ClearType. A software Direct2D target was tried first and dropped: it loads `D3D10Warp.dll`, `d3d11` and `dxgi` plus five worker threads.
- `src/main.cpp` (rewritten on Codex's logic; every feature kept): Library > Songs/Albums/Artists. Artists and Albums are grouped lists in the content area that drill down with a back button. The Playlists section, a Devices section and a welcome card for an empty library have a detected-iTunes "Choose playlists to import" primary action. The device page has a shuffle illustration, nominal capacity ("2 GB" for 2,016,387,072 bytes), status, a "Sync selected playlists" check list with song counts, an "Import from iTunes…" link, Enable VoiceOver with a language dropdown, "Estimated music size X / 2 GB" with a bar, "On iPod now: used · free", and Eject plus Apply & Sync buttons. Song rows are fully custom-drawn (pill selection, hover, playing-track marker, no theme column lines). The player band has a round play button. The status and progress are painted, and there is a Help > About menu and an app icon (`src/iPodManager.ico`, generated by the `make_icon` target from the same drawing code).
- `src/itunes_dialog.cpp` and `IDD_ITUNES`: restyled picker with round-check rows, folder headings, song counts, "Smart snapshot" labels, a "N / M playlists selected" header and pill buttons. iTunes built-in lists (distinguished kind ≠ 0: Music, Downloaded, Movies, TV Shows, Podcasts, Audiobooks…) are no longer offered. `IDD_CHOOSE`, `IDD_INPUT` and `IDD_TAGS` use the same styling, 10 pt Segoe UI and owner-drawn check rows.
- `src/itunes.{h,cpp}`: `SourceList::kind` records the ITL byte 0x239 or the XML `Distinguished Kind`. The real 702-track ITL probe confirmed that user lists are 0 and built-ins non-zero. Candidate paths now use native separators.
- `src/library.cpp`: an entire-library import silently skips built-in and master lists instead of creating playlists named "Music"/"Downloaded" or reporting them. Covered by a new XML case in `tests/manager_tests.cpp`.
- Development tools (not runtime): `tests/make_ui_fixture.ps1` builds a synthetic 213-track library with sparse MP3s and the reference playlists. `tests/gallery.ps1` drives `iPodManagerGuiReview --gallery` to capture every page and the dialogs in English and Chinese as PNGs. `tests/itl_probe.cpp` prints read-only playlist classification. The review build accepts `--gallery DIR`, `--sim-capacity N`, `--sim-free N`, `--size W H` and `--one-language`.

Verified after the refactor:

- `manager_tests` (ctest) passed, and the release `--smoke` run passed on the synthetic fixture.
- The gallery on `.phase0/ui-fixture` (`.phase0/gallery`) and on an empty root (`.phase0/gallery-empty`) was compared with both references.
- The full `iPodManagerGuiReview --review` on the real library (`.phase0/app-fixtures/ui-review-4b5fd225`) imported 4 real playlists (7 tracks) with matching audio hashes and stored order. Sources and the ITL were unchanged (SHA-256 and mtime). PerMonitorV2, Common Controls v6 and control bounds passed at 96, 144 and 192 DPI.
- Release exe is 3.1 MB. The window appears in about 390 ms. Idle: 3.2 MB private / 14.0 MB working set, 4 threads, 0 ms CPU per idle second; baseline `bec4c18` measured 2.7 / 12.9 MB the same way. When this PC's Sogou Pinyin IME activates in the foreground window, it injects `SogouTSF.ime`/`SogouPY.ime` and both builds rise to about 28.7 MB private. That memory belongs to the IME, not the app.

Remaining UI follow-ups: no screenshot yet of a real physical shuffle page (needs a connected device; read-only is fine), and Albums/Artists grouped lists have no artwork.

## Sync review, DPI row fix and release (16 December 2026, after 7cc18e0)

- `src/sync_dialog.{h,cpp}` and `IDD_SYNC` replace the plain MessageBox before sync with a styled review: device line (simulation or "backup is kept on this PC"), add/remove/update tiles, selected playlists, storage after sync with bar, peak extra space, first-sync backup note, and incompatible or missing songs (green "none" line or a scrollable list). Physical devices get "Write to iPod" as the primary label. Focus starts on Cancel, so Enter does not write. It covers every item in PROJECT_SPEC "Before synchronization, display". Insufficient capacity is still blocked earlier by `plan_sync` with an explanation. `size_text`/`capacity_text` moved there from main.cpp.
- DPI fix: a report-view list view never lowers its cached row height, so after a move from a higher-DPI monitor the device rows stayed tall (61 px instead of 46 px at 144 DPI). `fonts()` now creates the new fonts before deleting the old ones, sets the image lists before `WM_SETFONT` and toggles `LV_VIEW_LIST`/`LV_VIEW_DETAILS` to force re-measuring. The iTunes picker passes through the system font for the same reason. `review_dpi` now asserts the row height after the 96/144/192 round-trip.
- The automated review now continues after the DPI check. It applies the GUI sync to the simulated shuffle through the review dialog and verifies with `gui_review::verify_sync`: every selected playlist is on the device in stored order with byte-identical audio and a playlist VoiceOver file, and the iTunes sources are unchanged. Run `.phase0/app-fixtures/ui-review-ae3cd9a4` passed: 4 playlists and 7 tracks imported, 3 playlists and 7 tracks synced with VoiceOver, DPI passed, and the ITL SHA-256 and mtime are unchanged.
- `src/message_dialog.{h,cpp}` and `IDD_MESSAGE` replace the system MessageBox for errors, confirmations (Delete/Restore labels, Cancel focused), import results and About. The dialog has an icon, a heading, wrapped body text and pill buttons sized to their labels. If the dialog cannot open it falls back to MessageBox so an error is never lost. Only the fatal startup error, raised before any window exists, still uses MessageBox.
- `tools/package.ps1` rebuilds the release from `.phase0/app-build`. Current package: `out/portable/iPodManager.exe` is 1,787,904 bytes, SHA-256 `14380881d5f6341d0eea829b1a2eaa05463ee876232fe444ab9d6eb3e0a5134b`. `out/iPodManager-win-x64.zip` is 723,719 bytes, SHA-256 `09d5e96717e4b2c9e513fe32a0b0699dc23f4338c42afbb5003052c662dafa5c`. ctest, the build-tree and packaged `--smoke` runs, the gallery and the real-data review with simulated sync (`.phase0/app-fixtures/ui-review-63f6f9bd`, ITL unchanged) all passed on this build. `out/iPodManager-win-x64/` is an older extracted copy with run-time folders and was left untouched.

## Apple VoiceOver Kit: lazy loading, detection, portable folder and installer fallback (16 December 2026)

The owner asked for on-demand loading, ordered detection, a fully portable kit and an installer fallback (now in PROJECT_SPEC §12 "Loading, detection and portable deployment"). Real iPod writes are still not approved.

Implementation:

- `src/voiceover/apple_voiceover.{h,cpp}`: `voiceover::Engine::Shared()` replaces the per-call load in `GenerateAnnouncement` (which remains for the research demo).
  - Nothing happens until the first `Generate`/`Load`.
  - `Candidates()` returns the search order, with no disk scan:
    1. `<exe>\VoiceOver\iPodVoiceOver.dll`.
    2. Registry, read-only: the Apple "VoiceOver Kit" Uninstall entry's `InstallLocation`, `HKLM\SOFTWARE\Apple Computer, Inc.\iTunes\InstallDir`, and `…\iPod\AppPaths\InstallDir` + `bin`. These are the values found on this PC: product `{703D47B8-2869-4A50-B988-BDE18772A474}`, package `iPodVoiceOver64.msi`, installed in `C:\Program Files\iTunes\`.
    3. `%ProgramFiles%\iTunes` and `%ProgramFiles%\iPod\bin`.
    4. The user's chosen DLL.
  - A candidate is accepted only after these checks:
    - The three `CoreFoundation.resources` Unicode tables are present.
    - `LoadLibraryExW(DLL_LOAD_DIR|SYSTEM32)` succeeds. A 126 error names the missing DLLs of the measured closure.
    - CoreFoundation was loaded from the same folder.
    - All 7 engine and 9 CoreFoundation exports resolve.
    - The version is `0x01438003`.
    - `VVViTSLInitialize` succeeds.
    - `VVViTSLCopySupportedLanguages` returns languages.
  - The module and context are kept for the life of the process and never unloaded.
  - Failures are not cached, so the next request searches again.
  - `voiceover::Unavailable` carries every attempt and its reason.
  - `FindInstaller` accepts only an Authenticode-valid `iPodVoiceOver*.msi` signed by "Apple Inc.", verified offline. It looks in `<exe>\VoiceOver\Installer` and then `<exe>`. `RunInstaller` uses ShellExecuteEx `msiexec /i` and waits.
  - `Options::temp_root`: the engine unpacks about 3 MB of "conditioner" pronunciation rules into `%TMP%\<n>` during initialization and deletes them at exit. `TMP`/`TEMP` now point to `Library\Cache\VoiceOver\<pid>` only while loading. Folders of dead processes are removed at the next load.
- **Fixed crash.** Without `CoreFoundation.resources`, the first synthesis crashed the process (access violation). That folder is now part of the portable layout and checked before loading.
- `src/sync.cpp`: `cached()` uses the shared engine only on a cache miss. `voice_cache_file()` is exported. `plan_sync` throws `Unavailable` before staging, so a sync never proceeds without announcements.
- `src/main.cpp`:
  - The engine is configured at startup without touching the disk.
  - `snapshot_sync` catches `Unavailable`, writes `Cache/voiceover.txt` and calls `voiceover_missing()`. That shows the styled warning, with **Install now** and **Close and install myself**, or only the close button when no installer is found.
  - Install runs on the worker thread and then calls `snapshot_sync()` again. If the kit is still missing, a styled error with the installer's exit code is shown and the dialog is not offered again in that chain.
  - New menu item: **Device → Apple VoiceOver Kit location…**. It is saved as `voiceOverKit` in `settings.json`, relative to the settings folder when inside it, and checked on a worker.
  - About text updated.
- `tools/make_portable_voiceover.ps1` copies the measured closure (8 Apple DLLs, `vcruntime140`/`msvcp140` and `CoreFoundation.resources`) from the installed kit into a `VoiceOver` folder and writes `MANIFEST.txt`. It reads only and checks signatures. The result is 79.4 MB. `tools/package.ps1` adds `VoiceOver/README.txt` to the release ZIP and no Apple files.

Verified on this PC:

- **Unit tests.** `manager_tests` (ctest) passed. New cases:
  - a missing kit, a zero-filled DLL, a non-Apple DLL and a kit without CoreFoundation resources are all rejected with the right reasons, with no Apple module loaded, no staging and no device write
  - one load and one initialization across the English and Chinese syncs
  - a child process with no reachable kit plans a fully cached sync with zero searches and no Apple module
- **Installed kit.** `voiceover_probe installed` found the installed kit through the registry and loaded it in 88 ms.
  - All 29 languages produced valid 22,050 Hz speech at 133–231 ms each: en_US/GB/AU, fr_FR/CA, de, es_ES/MX, it, nl, pt_PT/BR, sv, sk, cs, tr, pl, zh_CN, ja, el, da, no, fi, yue_CN, hu, ko, ro, ru and th.
  - Automatic selection gave en_US, zh_CN and ko_KR for the sample texts.
  - A call from a second thread worked, with one load and one initialization for 33 announcements.
- **Portable kit.** `voiceover_probe portable .phase0/vo-kit` took the portable folder ahead of the installed kit. All 10 modules, including `vcruntime140`/`msvcp140`, came from that folder, and the same 29 languages passed.
- **Isolated run.** `voiceover_probe portable .phase0/vo-kit --isolate .phase0/vo-isolate` also passed all 29 languages, with nothing written.
  - The process had empty private registry hives for HKLM, HKCU, HKCR and HKU (`RegLoadAppKey` + `RegOverridePredefKey`; the system registry was not touched).
  - Program Files, ProgramData and AppData variables pointed nowhere, and PATH was System32 only.
  - The kit wrote zero registry values. Its only file writes were the conditioner files in the substitute TMP, removed at exit.
- **Installer check.** `voiceover_probe installer` rejected an unsigned and a Microsoft-signed `iPodVoiceOver64.msi`, offered an Apple-signed one through `msiexec /i`, and ran nothing.
- **GUI review.** `tests/voiceover_review.ps1` with `iPodManagerGuiReview --voice-review` on a 3-song English/Chinese/Korean library, with the registry and default folders excluded, passed. Run `.phase0/vo-review/e54c669a`:
  1. Startup: no search, no load, no Apple module.
  2. Sync without a kit or installer: one dialog, sync cancelled, shuffle unchanged, songs page working.
  3. Installer that installs nothing: the resumed sync showed "still unavailable", shuffle unchanged.
  4. Installer that copies the portable kit: the resumed sync loaded it from the portable folder (all 8 Apple modules there) and synced 3 tracks and 1 playlist with VoiceOver. 5 searches, 1 load, 1 initialization, 4 announcements. Engine files went to the library cache; zero new folders in %TEMP%.
  - Screenshots `voiceover-missing-1.png`, `voiceover-install-2.png`, `voiceover-still-missing.png`, `sync-review.png` and `voice-synced.png` match the app style.
- **Startup.** The release exe started with 65 modules and none of the kit or its runtime. The window appeared in about 340 ms, the same as the previous release measured the same way.
- **Cleanup.** Two 3 MB `%TEMP%\<n>\conditioner` folders, left by two probe runs that crashed before the resource fix, were removed.

Not verified:

- **True clean PC.** No clean Windows environment is available: Windows Sandbox is not installed and the session is not elevated. The portable folder is verified only with the in-process isolation above, on a PC that has iTunes. Copy the application folder with `VoiceOver\` to a PC that never had iTunes, Apple Devices or the kit, then sync to a simulated shuffle (`--simulate`). The likely gaps are dependencies already present on this Windows image, such as UCRT, which is part of Windows 10 and 11.
- **Running the real Apple MSI.** Not done: that is a system install. The fallback was tested with a stand-in installer (robocopy). The Apple MSI installs only `iPodVoiceOver.dll`; without iTunes' CoreFoundation the re-check reports the missing DLLs.
- **Location menu.** **Device → Apple VoiceOver Kit location…** was built and compiled but not driven through its file dialog.

Committed as `f5227ca`. The package rebuilt at that commit is superseded by the one in "Regression and package at `909233b`" above:

| File | Bytes | SHA-256 |
|---|---|---|
| `out/portable/iPodManager.exe` | 1,879,552 | `c7c53565977946cccfe39f1c7ca6c1b433530bcf4b66fdb80d4fbaee980c951b` |
| `out/iPodManager-win-x64.zip` | 765,655 | `5b0d27bdc64cf01846c788a4e246b61e55fe21151237c0f3b9d28fbad2d72f88` |

## Application development (as of commit bec4c18)

16 December 2026. The native Windows x64 application has a portable build. The owner authorized continuous development with the existing LLVM-MinGW. Any write to a real shuffle still needs explicit approval. The original Apple VoiceOver C++ module is unchanged.

- `src/itunes.cpp`, `src/library.cpp`, and `src/windows_media.cpp` implement direct ITL and XML, portable audio and playlists, local metadata sidecars, and Media Foundation. The native ITL reader matched the independent pytuneslib reader on all 70 playlist IDs and 2,807 ordered entries in a temporary copy of the 702-track library. The compared order is the saved order. The relationship to iTunes' temporary view sorting still has no real paired ITL/XML fixture.
- `src/shuffle.cpp`, `src/windows_device.cpp`, and `src/sync.cpp` implement database inspection, staged incremental sync, capacity checks, backup/recovery, and Windows PnP ejection. The original 279-track, 9-list `iTunesSD` snapshot reproduced byte for byte from its native parser. The original companion DB supplied metadata. The writer verifies both emitted companion playlist sections against the staged playback database before commit.
- `tests/manager_tests.cpp` passed with MP3 and AAC-LC playback, a nested XML playlist with repeated entries, deduplication, relocation and deletion, initial backup, no-op sync, insufficient-capacity rejection, incremental removal and restoration, stats reindexing, and a locked-database rollback. The test produced valid non-silent 22,050 Hz, 16-bit mono Apple VoiceOver WAVs for new tracks and playlists. Changing English to Mandarin kept the music paths and changed the associated IDs. A second run with the same language produced no changes. All writes went to simulation folders.
- `src/main.cpp` is the English and Simplified Chinese Win32 UI. Both packaged configurations passed native library, search, device view and simulated eject smoke checks. On this PC the new process reached an idle message loop in 89–93 ms with 10.9 MiB working set and 2.2–2.3 MiB private memory. Both sampled one-second idle intervals used 0 ms of CPU time. The process exited cleanly in both runs. These measurements use a small populated fixture and do not measure cold disk cache or a large library.

At bec4c18 the portable release was `out/iPodManager-win-x64.zip` (652,086 bytes) with the stripped executable at `out/portable/iPodManager.exe` (1,545,728 bytes). The ZIP contains only the executable and third-party notices. That package has since been rebuilt with `tools/package.ps1`; see the newer section above.

The immediate remaining acceptance check requires a real shuffle and the owner's explicit permission to write. Verify new music playback, playlist traversal, track and playlist VoiceOver, incremental sync, ejection and rollback. The generated `iTunesDB` includes the track table and both playlist tables. Apple's sample includes auxiliary sections 4, 5 and 9, and the offline checks do not establish firmware or iTunes re-open behavior with the reduced companion database. The first adoption creates a host-side copy of regular files, excluding Windows `System Volume Information` and `$RECYCLE.BIN`. Automatic recovery works on journaled managed files. Keep the full copy as a separate recovery source.

Use the build instructions in [README.md](README.md). The local build is `.phase0/app-build` with LLVM-MinGW `20261202-msvcrt-x86_64`, portable CMake 3.31.12, and Ninja 1.12.1. `manager_tests.exe --device .phase0/app-fixtures/apple` checks the local copy. `--itl <local-copy.itl>` reports counts and a SHA-256 digest of stored playlist sequences. Keep these personal fixtures and outputs out of Git and release packages. The default Windows shell sandbox reports a setup refresh error in this workspace. Scoped reviewed shell calls and project-local MinGit work.

## Verified VoiceOver and device research

16 December 2026. Detached synthesis is verified on the installed Windows x64 Apple VoiceOver Kit 1.43.128.3. See [the feasibility report](FEASIBILITY_REPORT.md#standalone-synthesis-result) for the measured ABI and PCM results.

- Disconnected-device tests generated new English, Mandarin and Korean audio while iTunes was closed. The tested C++ interface is `voiceover::GenerateAnnouncement` in `src/voiceover/apple_voiceover.h`. It loads the installed DLL by absolute path, verifies engine version `0x01438003`, resolves exports and returns a shuffle-format WAV with the selected locale. The probe measured 16 kHz raw mono PCM for 28 locales and 17 kHz for `ko_KR`; the module resamples before writing the 22,050 Hz WAV header.
- The reproduced English output is `.phase0/voiceover/Deep Purple, Burn.wav`. Windows waveaudio opened it and reported 1,768 ms. This file, the Mandarin and Korean checks, and the executable are local ignored artifacts. The earlier COM and existing-cache research remains in the feasibility report. Firmware playback of the new WAVs remains untested.
- The fourth-generation shuffle was identified by PnP parent `05AC:1303`. The local snapshot is in `.phase0/phase01/private-device/` and contains personal metadata and existing Apple audio. Keep it local and ignored by Git. All physical access this phase was read-only. A future agent can work from the snapshot without reconnecting the device.
- The captured `iTunesSD` has a 104-byte `hphs` with nine playlist offsets. All eight regular playlist sequences agree with Apple's `iTunesDB`. The current writer implements the fourth-generation prefix. The Phase 0 samples remain for comparison.

## Repeat the completed probes

Run these commands from the project root. The snapshot checks read local copies.

```powershell
python -I -B research/phase01/probe_voiceover_loader.py
python -I -B research/phase01/check_snapshot.py .phase0/phase01/private-device
python -I -B research/phase01/check_snapshot.py .phase0/simulated-shuffle/iPod_Control/iTunes
python -I -B research/phase01/inspect_itunes_typelib.py 'C:\Program Files\iTunes\iTunes.exe' 'C:\Program Files\iPod\bin\iPodService.exe' 'C:\Program Files\iPod\bin\iPodUpdaterExt.dll'
```

`inspect_voiceover_cache.py` accepts the local `iTunesSD` snapshot and a `Speakable` directory. For a live scan, first match the mounted disk to the `05AC:1303` USB parent, confirm iTunes is closed and compare the live `iTunesSD` hash with the snapshot. The script reads the WAVs without creating copies or changing files.

## Build and run the standalone demo

Run from the project root with the shuffle disconnected and iTunes closed. The first command is the MSVC Developer Command Prompt form and remains untested on this PC. The portable clang command is the verified local build.

```powershell
cl /nologo /std:c++17 /EHsc /O2 research/phase01/voiceover_demo.cpp src/voiceover/apple_voiceover.cpp /Fo:.phase0/voiceover/ /Fe:.phase0/voiceover/voiceover_demo.exe
& .phase0/voiceover-tools/compiler/llvm-mingw-20261202-msvcrt-x86_64/bin/clang++.exe -std=c++17 -O2 -Wall -Wextra -Werror -static -municode research/phase01/voiceover_demo.cpp src/voiceover/apple_voiceover.cpp -o .phase0/voiceover/voiceover_demo.exe
& .phase0/voiceover/voiceover_demo.exe 'C:\Program Files\iTunes\iPodVoiceOver.dll' '.phase0/voiceover/Deep Purple, Burn.wav' 'Deep Purple, Burn'
```

The final argument after the text can specify a locale such as `zh_CN` or `ko_KR`. Omit it to use the Apple engine’s language detection with `en_US` as the preferred locale.
