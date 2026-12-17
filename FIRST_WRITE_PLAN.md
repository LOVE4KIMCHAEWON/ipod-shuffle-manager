# First physical shuffle write

The 16 December 2026 preview targets the fourth-generation USB device `05AC:1303` mounted at `E:\` during verification. The FAT32 volume held 2,016,387,072 bytes with 53,903,360 bytes free and 8,192-byte clusters. The private USB identity, volume ID, full backup manifest and prepared file hashes are recorded under `.phase0/hardware-acceptance/20261216-153845`. This is the proposed transaction for owner approval.

## Proposed files

The test song is **Shuffle Acceptance Tone**, a synthetic three-note AAC-LC clip about three seconds long. The installed Apple VoiceOver engine generated its English announcement as non-silent 22,050 Hz, 16-bit mono PCM. Both staged files refer to track ID `ddc92c6ed2642211`.

| Operation | Path on the shuffle | Original bytes | Prepared bytes |
|---|---|---:|---:|
| Add | `iPod_Control/Music/F01/ddc92c6ed264.M4A` | 0 | 46,159 |
| Add | `iPod_Control/Speakable/Tracks/ddc92c6ed2642211.wav` | 0 | 80,830 |
| Replace | `iPod_Control/iTunes/iTunesStats` | 8,936 | 8,968 |
| Replace | `iPod_Control/iTunes/iTunesDB` | 484,718 | 485,856 |
| Replace | `iPod_Control/iTunes/iTunesSD` | 107,720 | 108,100 |

The preview requires 753,664 bytes of temporary allocation. It uses two existing destination directories. The plan contains zero file deletions and zero changes to existing audio or announcement files. It retains the 279 original track records and their IDs and paths, the eight regular playlists and their exact order, and Apple iTunesDB sections 4, 5 and 9 byte for byte. The master collection gains one entry and the stats table gains one empty record. System and battery announcements, cache metadata, playback state and preference files are outside the change list.

The staged hashes in `live-preview.json` match the writable rehearsal's hashes for all five files. The rehearsal reached 280 tracks, repeated the same direct add with zero writes, and used transaction recovery to restore the full 648-file inventory to the original SHA-256 values. The verified full backup includes both files in the Windows System Volume Information directory.

## Approved commit and recovery

1. Confirm the USB parent and recorded volume ID, the absence of iTunes and Apple Devices, the available allocation and every pre-write hash. Both new paths must still be absent. A changed identity, file or plan requires a refreshed preview before proceeding.
2. Use the append operation with the exact approved paths and hashes. Record the pre-write copies and pending journal on the host. Copy and verify the two new files before replacing the stats and companion database. Replace the playback database last, then reopen both databases and verify the five resulting hashes and their references.
3. Request Windows safe ejection. On the disconnected shuffle, the owner checks original songs, the three-note clip, the new announcement, existing playlists and announcements, and the battery prompt.
4. If installation fails before ejection, recover the pending transaction for the same device. Use the journal to restore the original stats and databases from verified host copies, then remove the two files created by this test. Verify the original hashes. If the device disconnects, retain the journal and recheck identities and state when it returns.
5. If the firmware changes a file after ejection or while testing, capture the returned state before recovery. The restore guard halts on bytes outside the recorded pre-write and post-write hashes. Review that drift and confirm the exact recovery action before restoring from the full backup.

Physical playback, VoiceOver, battery announcements and safe ejection remain hardware acceptance checks. This document does not grant permission to write.
