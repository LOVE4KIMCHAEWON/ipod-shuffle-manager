# Observed iTunes behaviour on the 4th-generation shuffle

Each entry states what iTunes 12.13.1 did, the evidence, and how this program differs. "Confirmed" means seen in iTunes output. It does not mean the shuffle's firmware depends on it: that takes a playback experiment, listed under each open question.

Evidence comes from these samples (see [README.md](README.md)):

- R0: iTunes, September.
- F1: this program's faulty full sync.
- S01: iTunes' automatic sync at 10:32 on 17 December, which turned F1 back into R0's content.
- E1-nochange-2: an iTunes sync with nothing to change, with its event log.
- A1: iTunes syncing this program's 26 AAC files of F1 as playlist `TestB` in place of Playlist A, with its event log. It plays correctly.

The diffs are `samples/diff-fault-to-S01.txt` (F1 to S01), `samples/diff-ref0925-to-S01.txt` (R0 to S01), `samples/E1-nochange-2-diff.txt`, `samples/A1-itunes-our-aac-diff.txt` and `samples/A1-vs-F1.txt` (the same audio in A1 and F1).

## Result of A1: the fault is not in the audio

- iTunes copied the 26 files unchanged: each device file's SHA-256 equals the manifest. It kept their FAT creation times from the source.
- With iTunes' databases around them the files play in order, shuffle within the playlist and switch playlists (owner's test).
- Between F1 and A1 the `bdhs` header, the `hphs` header and the `lphs` record layout are identical. The differences are in the table order, the master order, the playlist order, the album and artist numbers, four per-track timing fields and the play state. The sections below give each.

## Applied in the application (18 December)

The full sync now writes:

- the track table in iTunes' order: tracks that stay keep their relative order, new tracks follow in the order they are first selected;
- the iTunesDB master in table order and the iTunesSD master longest first, ties in table order;
- regular playlists sorted by name with the computer's collation (`CompareStringEx`, user locale, case ignored), so the order on the owner's Chinese system matches iTunes';
- `album_id` and `artist_id` in iTunesSD copied from the iTunesDB track record (0x120 and 0x1E0). A new track gets the album number of its album list entry, and the artist number of an existing track by the same artist, or a new number;
- `iTunesPState` reset to its first word, with every database write, just before iTunesSD.

A sync with no change still writes nothing. A device written by an earlier version in table order is rewritten once. The application's iTunesSD writer reproduces R0, S01, E1-nochange-2 and A1 byte for byte.

Not changed, with the evidence for leaving them:

- the four timing fields below: T1 had the same zero gap fields and played;
- music file names: T1 used the same twelve-digit names and played;
- the append path: T1 played. It still appends to the end of iTunesDB's master and writes album and artist number 0 in both databases, consistent with each other;
- the iTunesDB records iTunes writes for new playlists and tracks (last section): they matter to iTunes reading the device, not to playback, and need a test with "Manually manage music" first;
- `iTunesLock`, `VoiceOverDB`, `CacheInfo.plist` and the prefs files (see "Sync protocol").

## Sync mode and what iTunes shows

- **Sync mode (confirmed).** The shuffle is set to sync selected playlists. `iTunesPrefs.plist` lists eight playlist IDs under `MusicPlaylistIDs`; the first is Playlist A.
- **What the 10:32 sync did (confirmed).** When the owner opened iTunes, it made the device match those eight playlists:
  - It deleted the 26 tracks, 26 track announcements and the Playlist B playlist and announcement that this program had added.
  - It restored Playlist A's 31 tracks and the Playlist A announcement.
  - It also deleted `Speakable/Messages/nv09.wav` and `nv0a.wav`, which R0 had.

  So iTunes not showing Playlist B is iTunes' own sync removing a playlist that is not in its library. On its own, it does not show that iTunes cannot read this program's iTunesDB. Testing that needs "Manually manage music", where iTunes shows the device as it is.
- **iTunes read this program's track list (confirmed).** The 248 tracks kept from F1 kept F1's relative order in iTunes' new track table, and the same 64-bit IDs. iTunes therefore parsed F1's iTunesDB track list and built on it.

## iTunesSD

- **Track table order (confirmed).** The table is the iTunesDB track list (mhlt) order. In an incremental sync, kept tracks keep their relative order and new tracks are appended at the end: indexes 248 to 278 in S01. This program regroups the whole table by playlist, which put Playlist B at indexes 0 to 25.
- **Master playlist order (confirmed in R0, S01, E1-nochange-2 and A1).** The iTunesSD master list is sorted by `stop_ms` (offset 12) in descending order. The one tie (two tracks of equal length) is in ascending table order. The iTunesDB master (both playlist sections) is in table order instead. A1 placed its 26 new tracks at master positions 29 to 246 by length. F1 wrote the iTunesSD master in table order, so "All Songs" began with Playlist B.
- **Playlist order (confirmed in S01 and A1).** Normal playlists follow their names in the Chinese collation iTunes uses: first names in Latin letters, then Chinese names by pinyin (the owner's eight playlist names are not reproduced here). In A1, `TestB` took Playlist A's first place. The iTunesDB playlist order is the same, and each regular list has the same members in the same order in both databases. This program placed Playlist B first and kept its own library order for the others.
- **Playlist records (confirmed).** iTunes' new Playlist A record has the same layout as this program's Playlist B record:
  - type 2;
  - songs and non-podcast count both equal to the member count;
  - 16 zero bytes;
  - members as table indexes in playlist order (not sorted).

  The `hphs` fixed part is unchanged between all three samples.
- **Album and artist IDs (confirmed).** `album_id` (offset 312) and `artist_id` (offset 336) equal the iTunesDB track record's album number (mhit 0x120, which is the mhia number at 0x10) and artist number (mhit 0x1E0), for every track of R0, S01 and A1. They can be renumbered in a sync that changes the library (R0 to S01); E1-nochange-2 and A1 kept every kept track's values. iTunes never uses 0. R0 has 168 artist numbers; S01 and A1, written by this computer's iTunes, use one number (5227) for every track. F1 wrote 0 in iTunesSD for its 26 new tracks while its own iTunesDB gave them album numbers, so the two databases disagreed. The appended tone had 0 in both and played.
- **Timing fields (confirmed in A1 against F1, same files).** iTunes reads the encoder delay from the file: `pregap` (288) 2112, `postgap` (292) the end padding, `samples` (296) the playable samples, and `stop_ms` the length without the delay. F1 wrote `pregap` 0, `postgap` 0, `samples` from the length, and a `stop_ms` 58 to 60 ms longer. In every sample iTunesSD `stop_ms` equals the iTunesDB length (mhit 0x28).
- **Track and disc numbers.** Both databases carry the same values. A1's files have no tags, so iTunes wrote 0; F1 wrote the numbers from the library's tags.
- **Track records otherwise (confirmed).** A kept track's record is byte-identical apart from the two IDs and, when iTunes re-copies the file, its name. `dontskip` (284) is 1 for new tracks in both.

## Companion files

- **iTunesPState (confirmed, also in E1-nochange-2 and A1).** iTunes deletes and recreates it at every sync, even one with nothing to change, right after iTunesDB and before iTunesSD. The 136 bytes are zero except word 0, the volume (17). Two things this resets:
  - the current playlist (word 4), track (word 28), position (word 16) and shuffle flag (word 12);
  - words 20 and 32, which the firmware fills in later.

  Word 20 is 108,511 under R0's database and 106,741 under both of this program's databases. It is not the total length, total size or sample count. This program never writes PState, so the firmware starts on a new database with the old state. Open question: does the stale state affect playlist selection?
- **iTunesStats (confirmed).** Header: track count, then 4 zero bytes. Then one 32-byte entry per table index, and new tracks get a zero entry with length word 0x20. iTunes rewrote the entries of 73 to 74 kept tracks after F1, which had been played. These are most likely play counts it imported and cleared; not yet verified. In E1-nochange-2 and A1 (no playback between) no kept entry changed. This program's reindexing by path gives the same layout.
- **iTunesPrefs and iTunesPrefs.plist (confirmed).** Rewritten with identical content.

## Files and announcements

- **Music file names (confirmed).** iTunes names new files with four random capital letters and a lower-case extension (`HATK.m4a`, `FFZX.mp3`), spread over F00 to F02. This program uses twelve lower-case hex digits and `.M4A`, which needs a long-name entry. The tone used the same scheme and played.
- **Announcement names (confirmed).** Announcements are the byte-reversed 64-bit ID in upper-case hex, e.g. `Speakable/Playlists/BE76930BC65789A5.wav`. This program writes lower case. FAT ignores case, and the shuffle announced Playlist B.
- **Write order (confirmed, from FAT creation times in S01):**
  1. the new playlist announcement;
  2. the audio files: three created in the same 10 ms, then one at a time;
  3. the track announcements;
  4. `iTunesDB` and `iTunesSD`, created anew near the end, while the last announcements are still being written;
  5. `iTunesPState`, `iTunesStats` and both prefs files, overwritten in place last.

  The restored MP3 files carry creation dates from 2023 and 2024, not the sync time. The files iTunes converted carry the sync time.
- **Transfers (confirmed in the logs of E1-nochange and A1).** iTunes writes each song under its source name in the target `Fxx` folder (`F01\17 Catch the Moment.m4a`), then renames it to the four-letter name. Songs it converts are written in parallel, three at a time.

## Sync protocol (confirmed in the logs of E1-nochange-2 and A1)

A sync with nothing to change runs, in this order:

1. create `iTunes/iTunesLock`;
2. recreate `Speakable/Messages/nv01.wav` to `nv08.wav`, `Speakable/CacheInfo.plist` and `Speakable/VoiceOverDB`;
3. write `iTunesDB.tmp`, rename it to `iT.tmp`, rename `iTunesDB` to `iTunesDB.tmp`, rename `iT.tmp` to `iTunesDB`, delete `iTunesDB.tmp`;
4. delete and recreate `iTunesPState`;
5. replace `iTunesSD` the same way as `iTunesDB`;
6. recreate `iTunesPrefs`, `iTunesPrefs.plist` and `iTunesStats`;
7. delete `iTunesLock`.

In E1-nochange-2 iTunesSD, iTunesStats, iTunesPState and both prefs files came out identical. iTunesDB changed only in the words at mhyp 0x14, 0x3C and 0x40 of every playlist record.

A1 adds deletions of removed songs and announcements after step 2, writes the databases (steps 3 to 6) early while the new songs are still being copied, and then once more at the end, after the new announcements.

This program replaces iTunesDB, iTunesPState and iTunesSD through its own journal, iTunesSD last. It does not create `iTunesLock` or maintain iTunes' VoiceOver cache (`VoiceOverDB`, `CacheInfo.plist`); those concern iTunes, not playback.

## iTunesDB records for new items

This affects iTunes reading the device, not the firmware. A1 confirms the earlier sample: iTunes' new `TestB` record has header length 184 and mhods 1, 100 and 102, and its new tracks have mhods 1, 6 and 2.

- **New playlist (mhyp).** iTunes writes mhods 1 (title), 100 (648 bytes) and 102 (356 bytes). It also fills these header words:
  - timestamps at 0x18 and 0x58;
  - IDs at 0x3C and 0x40;
  - the playlist ID again at 0x44;
  - 0x54 = 0x01000000 and 0x98 = 0x00010000.

  This program writes only mhod 1 and leaves those words zero.
- **Playlist item (mhip).** iTunes fills a timestamp at 0x1C, the track's 64-bit ID at 0x2C and another ID at 0x3C. This program leaves them zero.
- **New track (mhit).** About forty header words that iTunes sets are zero in this program's records. Examples:
  - 0x88 holds 44100.0 as a float;
  - dates at 0x20, 0x58 and 0x68;
  - IDs at 0xA0 and 0x124 to 0x12C.

  iTunes wrote mhods 1, 6 and 2 for a converted track; this program wrote 1, 2, 3, 4 and 6.
