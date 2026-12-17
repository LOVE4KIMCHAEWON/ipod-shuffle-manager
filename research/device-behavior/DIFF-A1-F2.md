# A1 (plays) against F2 (fails): every device file

- **A1** (`samples/A1-itunes-our-aac-after`): written by iTunes. Playlist `TestB` at list index 1 plays in order, shuffles within itself and switches.
- **F2** (`samples/F2-ours-7cdbce3`): written by this program's release 7cdbce3, snapshot taken after the owner's failed test. Selecting `Playlist B` (list index 1) falls back to All Songs.

Both hold the same 26 AAC files, byte for byte (SHA-256 against `A1-our-aac-manifest.tsv`: 26 of 26 in each). The full machine report is `samples/structure-A1-vs-F2.txt` (`tools/structure.py`). Record-level detail is in `samples/A1-vs-F2.txt` (`tools/pair.py`) and `samples/diff-A1-to-F2.txt` (`tools/diffsnap.py`).

## 1. File inventory (all files on the volume)

| Folder | Only in A1 | Only in F2 | Changed | Unchanged |
| --- | --- | --- | --- | --- |
| `Music/Fxx` | 26 songs, iTunes names | 26 songs, this program's names (same bytes) | 0 | 254 |
| `Speakable/Tracks` | 26 announcements, upper-case names | 26 announcements, lower-case names | 0 | 248 |
| `Speakable/Playlists` | `59752B1F972B4A1F.wav` (TestB) | `b9017e977b75a952.wav` (Playlist B) | 0 | 7 |
| `Speakable/Messages` | none | `nv09.wav`, `nv0a.wav` | 0 | 22 |
| `Speakable` (VoiceOverDB, CacheInfo.plist, 29 language plists) | none | none | 0 | 31 |
| `Speakable/System` | none | none | 0 | 9 |
| `Device` | none | none | `PData` | `SysInfo` |
| `iTunes` | none | none | iTunesDB, iTunesSD, iTunesPState, iTunesStats, iTunesPrefs, iTunesPrefs.plist | iTunesControl |
| `System Volume Information`, root | none | none | 0 | 3 |

Folders are the same set in both.

## 2. Differences in how data is organised

These follow a different rule in F2, not just different values.

| # | Where | A1 (iTunes) | F2 (this program) |
| --- | --- | --- | --- |
| R1 | Song file names, and iTunesSD `rths` path field (offset 24) | 4 upper-case letters + lower-case extension (`F00/CUUE.m4a`). An 8.3 entry with the lower-case flag, no long-name entry. | 12 lower-case hex digits + `.M4A` (`F00/5e469aec12a8.M4A`). Needs a long-name entry; 8.3 name `5E469A~1.M4A`. |
| R2 | Announcement file names in `Speakable/Tracks` and `Playlists` | Byte-reversed ID in upper-case hex | The same digits in lower case |
| R3 | `rths` timing fields of new tracks | `pregap` (288) 2112; `postgap` (292) the end padding (12 to 1504); `samples` (296) the playable samples; `stop_ms` (12) = (total − pregap) / 44.1 | `pregap` 0, `postgap` 0, `samples` = `stop_ms` × 44.1, `stop_ms` 58 to 60 ms longer. Ours exceeds the file's own sample count: iTunes' `pregap` + `samples` + `postgap` is `frames` × 1,024, ours is 442 to 494 more, because our `stts` has one 1,509-sample frame (README, R3). |
| R4 | `Speakable/VoiceOverDB` ([VOICEOVERDB.md](VOICEOVERDB.md)) | One `SSRT` record per iTunesSD track (274 of 274) and one `SSLP` per playlist (8 of 8), each holding the 8-byte ID and a hash of the spoken phrase; records of what a sync deletes are removed | Never written by this program: no record for the 26 new tracks or for Playlist B, while TestB's 27 records remain |
| R5 | iTunesDB new playlist (`mhyp`) | Header 184 bytes; mhods 1, 100, 102; words 0x18, 0x3C, 0x40, 0x44/0x48 (ID again), 0x54 = 0x01000000, 0x58 set | mhod 1 only; those words zero |
| R6 | iTunesDB new track (`mhit`) | 35 non-zero header words; mhods 1, 6, 2 | 16 non-zero header words; mhods 1, 2, 3, 4, 6 |

### R5 and R6 in full (iTunes' records, from A1, R0 and S01)

Playlist `mhyp`, 184-byte header. Every normal playlist iTunes wrote has these fields:

| Offset | Value | This program (new list) |
| --- | --- | --- |
| 0x10 | item count | same |
| 0x18 | created, Mac seconds | 0 |
| 0x1C | 64-bit playlist ID | same |
| 0x28, 0x2C | 1, 1 | same |
| 0x3C | 64-bit library ID, equal to `mhbd`+0x24 | 0 |
| 0x44 | the playlist ID again | 0 |
| 0x54 | 0x01000000 | 0 |
| 0x58 | modified, Mac seconds | 0 |
| 0x98 | 0x10000 on older lists. Absent on TestB. | 0 |

The mhods are 1 (name), 100 (624-byte body: view columns and widths, one shared value per database for normal lists, another for the master) and 102 (332-byte body, one shared value). This program writes mhod 1 only.

Playlist item `mhip` (76-byte header and a 44-byte mhod 100):

| Offset | Value | This program |
| --- | --- | --- |
| 0x14 | item number | same |
| 0x18 | track number (`mhit`+0x10) | same |
| 0x1C | date added, Mac seconds | 0 |
| 0x2C | the track's 64-bit ID (`mhit`+0x70) | 0 |
| 0x3C | a 64-bit value that is not the track ID | 0 |
| mhod 100, first word | the item number (normal lists; master items keep older values) | same |

Item rules hold in every iTunes sample (R0, S01, E1-nochange-2, A1; 1,664 of 1,664 items):

- Datasets 2 and 3 hold byte-identical items.
- +0x1C equals the track's date added (`mhit`+0x68).
- +0x2C is the track ID.
- +0x3C is unique to the item record. It is not shared by the same track's master and list items, and it is replaced whenever the item gets a new number.
- In regular lists, mhod 100 equals the item number.

How numbers change:

- iTunes renumbers every regular list item on each sync, even with nothing to change (E1-nochange-2: 279 items × 2 datasets, new number and new +0x3C).
- It leaves existing master items untouched and appends new master items whose mhod 100 equals their number. Older master items carry a different mhod 100 value, from 12,019 upward in R0 and 13,126 upward in A1, which is consecutive in A1's master order.

This program also rebuilt every master item in F2, because the master order changed, so the dates, track IDs and 0x3C values of all 274 master items are now zero. F2's kept lists show item numbers (0x14 from 9959) that disagree with their mhod 100 (8634 on). That pair came from the base database written at about 02:12 (U1), since this program keeps the member records of an unchanged list. No iTunes sample has such a pair.

New track `mhit`: iTunes sets at least these fields, which this program leaves zero:

| Offset | Value |
| --- | --- |
| 0x20 | file date |
| 0x68 | date added |
| 0x7C | 0xFFFF0000 |
| 0x88 | 44100.0 as a float |
| 0x90 | 0x1000033 |
| 0xA4 | 2 |
| 0xB0 | 0x10000 or 0x20000 |
| 0xB8 | pregap, 2112 |
| 0xBC | playable samples |
| 0xC8 | end padding |
| 0xCC | 0x2000003 |
| 0x100 | 1 |
| 0x124 | library ID |
| 0x12C | file size again |
| 0x134 | 0x80808080 |
| 0x138 | 0x8080 |
| 0x168 | 0x20 |
| 0x194 | 0x100 |
| 0x1F4 | an ID two above the track number |
| 0x20C | 2 |

Its mhods are 1, 6 and 2 (title, kind, path) when the file has no tags. 0xB8 to 0xC8 are R3's timing values again, in iTunesDB.

## 3. The same rule in both, with different values

- **iTunesSD container.** The `bdhs` header, the track offset table, the `hphs` header and every `lphs` offset, count, type and tail are identical. The playlist at index 1 has 26 songs (26 non-podcast) in both, at offset 104352.
- **iTunesSD All Songs.** Longest first in both. Three new tracks sit one position apart because R3 changed their length.
- **Playlist B member order.** A1: table 264–273, then 248–263, which is the playlist order the owner set in iTunes. F2: 248–273, in the local playlist's order. Each follows its playlist.
- **IDs.** The playlist IDs (`1f4a2b97…` and `52a9757b…`) and the 26 track IDs differ. Each is consistent across iTunesSD, iTunesDB and the announcement file name, apart from the case in R2.
- **Album and artist numbers.** The new tracks have 1 album and 1 artist in A1 (the copies carry no tags) and 22 albums and 3 artists in F2 (from the library's tags). Both databases agree in each sample.
- **Track and disc numbers.** Taken from tags. iTunes' own records also have disc 1 (35 tracks) and disc 2 (6 tracks).
- **The 248 kept tracks.** Their iTunesSD records differ only in album and artist numbers. Their iTunesDB records differ in mhit 0x10, 0x120, 0x1E0 and 0x1F4, and all 153 album records are renumbered. This program never writes mhit 0x1F4. So these records come from an iTunes write after the A1 snapshot, and F2 copied them unchanged. `iTunesPrefs` and `iTunesStats` were written 306 s after A1's last announcement, about 02:12:38, while the A1 snapshot was taken at 02:09:01. The state iTunes left then was not captured.

## 4. Cross-file references: all resolve in both samples

- Every iTunesSD path names an existing file with the exact case. iTunesDB paths equal iTunesSD paths, and the two databases hold the same track IDs.
- Every album link resolves, and no playlist item points to an unknown track. Stats has 274 entries, the same as iTunesSD.
- In both samples six songs in `Music` have no iTunesSD record, for example `Comfortably Numb.m4a` and `One More Chance.m4a`. They are iTunes' long-named transfer files from 18 December.
- Path fields are ASCII and zero-padded in both.
- Announcement WAVs are PCM, mono, 22,050 Hz, 16-bit in both, ours and iTunes'.

## 5. Not explained yet

- **U1.** The iTunes write at about 02:12:38 between A1 and F2 (section 3).
- **U2.** `nv09.wav` and `nv0a.wav` (`Speakable/Messages`), created during the F2 test. Their FAT creation time is the 1980 epoch, which marks a file created by the shuffle, which has no clock. iTunes had deleted them on 17 December. Recorded only.
- **U3.** `Device/PData` (16 bytes, `b15aa5a5 00000000 4ea55a5a 00000000`, created 1980). It was rewritten in the same second as iTunesPState during the F2 test. Firmware-owned. No earlier copy exists to compare.
- **U4.** VoiceOverDB also holds records for items that are no longer on the device: 57 tracks and 3 playlists in A1. Stale records and missing records are different conditions. iTunes never leaves a current item without a record.
- **U5.** iTunesPState word 20 = 106,741 after the F2 test, the same value as after the F1 test. Word 4 (the current playlist) is 0, which is All Songs.

## 6. Why reproducing iTunesSD byte for byte did not prevent F2

`manager_tests --device` ran `make_sd(read_sd(x)) == x` on four iTunes samples. `read_sd` keeps every 372-byte track record as it is. The writer then rewrote only the length, type, path, track, disc, album, artist and ID fields with the values just read. That test therefore covers the container: headers, offsets, list records and the All Songs order. That part is indeed identical in F2 (section 3).

It never built a track record from the local library. Those records take `pregap`, `postgap`, `samples` and `stop_ms` from this program's own media inspection (R3). It also covered none of R1, R2, R4, R5 or R6. Every difference that remains between A1 and F2 lies outside what it tested.

## 7. Candidates for "selecting Playlist B falls back to All Songs"

The shuffle can only be reacting to R1 to R6 or to the content differences in section 3. Evidence from T1 (one tone appended by this program, played from All Songs) touches some of them:

- R1: T1 used the same naming and played. It was not selected through a playlist.
- R3: T1 had `pregap` 0 and `postgap` 0 and played, also from All Songs only.

Nothing yet separates "the shuffle cannot play Playlist B's tracks as this program described them" (R1, R3, tags) from "the shuffle rejects the playlist itself" (R2, R4, the playlist ID). R5 and R6 matter only if the firmware reads iTunesDB. The single-variable plan in README.md separates them.

Update, 18 December: the owner found that every older playlist plays and only All Songs and Playlist B fail, the two lists that hold the 26 new tracks. R4 did not help. The track-level side (R3, then R1, then the record numbers) now leads; README.md gives the order.

## 8. Outcome (18 December)

- **R3 was the fault.** With only the 26 records' four timing values replaced by iTunes' (on F2 + R4 + R5), playback is fully normal (owner's test, sample `G1-ours-r3-plays`). The firmware does not play a record that promises samples past the last frame, and refuses a list made only of such records. R4 and R5 changed nothing for playback.
- The application now follows R1 to R6 (HANDOFF.md, "iTunes' data rules in the sync"). R3 is computed from each file's frames (`pregap` 2,112 + `samples` = `frames` × 1,024, `postgap` 0), not copied from A1; iTunes' split of the tail into `samples` and `postgap` is not reproduced.
- R6, mhods: A1's 26 new records hold only mhods 1, 6, 2 because the files carried no tags (this program's encoder output then had none): their track and disc numbers are 0 and they share one album and one artist number. Every tagged record iTunes writes has its strings in the order 1, 4, 3, (others), 6, 2; strings are absent for absent tags. The application writes 1, 4, 3, 6, 2 and leaves out empty tags.
- R6 table, correction: `mhit` +0x124 is the library ID of `mhbd` +0x24 (also in new `mhyp` +0x3C), not `mhbd` +0x18.
- **Accepted (18 December):** release 1.1.0, built on these rules, passed the owner's hardware test: playback and announcements are correct.
