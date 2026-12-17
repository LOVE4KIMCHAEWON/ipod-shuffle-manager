# iPod Shuffle Manager

A portable, native Windows application that manages the fourth-generation iPod shuffle (2010) without iTunes. It keeps a music library and playlists on the PC, syncs selected playlists to the shuffle, and writes the device databases the way iTunes writes them. Song and playlist announcements come from Apple's original VoiceOver engine.

**Version 1.1.0** passed the owner's acceptance on a real fourth-generation shuffle on 18 December 2026: in-order and shuffled playback, playback within a playlist, playlist switching, and VoiceOver announcements ("title – artist" for songs, the name for playlists). See [RELEASE_NOTES.md](RELEASE_NOTES.md).

![Songs](docs/screenshots/songs.png)

## Features

- **Library.** Import MP3 and AAC files, folders, M3U playlists, and iTunes `.itl` or XML libraries with their playlists. Imports are de-duplicated. You can edit tags, play songs, search, and sort by column.
- **Playlists.** Create, rename and reorder playlists, drag songs in, and nest playlists in folders. You can select several at once for batch operations. Deleting a playlist keeps the music unless you choose otherwise.
- **Sync.** Pick the playlists to sync. A live capacity bar shows the result before you write. You get a review of songs added, removed and updated, then **Apply & Sync**.
  - The sync is incremental and works from metadata: it reads only the Apple databases and the attributes of the files they name. It does no full-device scan and no file hashing.
  - It writes in a low-space order when the device is nearly full.
  - Songs above a chosen bit rate can be converted to AAC (Media Foundation, 44.1 kHz, in iTunes' file layout).
  - An interrupted sync can be recovered.
- **VoiceOver.** Announcements are generated with Apple's VoiceOver Kit, either a portable runtime next to the program or the kit installed with iTunes. They are cached and regenerated only when the text, language or engine changes. `Speakable/VoiceOverDB` is maintained by iTunes' rule.
- **iTunes-compatible device data.** iTunesSD, iTunesDB, VoiceOverDB, iTunesPState and iTunesStats follow the rules measured on iTunes' own writes, including:
  - track timing;
  - file names;
  - record fields;
  - table and playlist order.

  A shuffle that iTunes wrote keeps iTunes' records for everything that does not change.
- **Portable.** The executable is about 2.5 MB and uses built-in Windows DLLs only. Every path is stored relative to the application folder. The interface is available in English and Chinese.

| Playlist | Sync review |
| --- | --- |
| ![Playlist](docs/screenshots/playlist.png) | ![Sync review](docs/screenshots/sync-review.png) |

Screenshots show a synthetic test library.

## Download and use

Download `iPodManager-v1.1.zip` from the [latest release](../../releases/latest). It needs Windows 10 or 11 (x64) with Media Foundation.

1. Extract the package into a writable folder and open `iPodManager.exe`. The library lives next to the executable; **File → Library location** chooses another one.
2. Import music with **Import songs**, **Import folder** or **Import from iTunes**. Imports copy compatible audio into the managed library. Skipped items are listed in `Cache/last-import.txt`.
3. Create playlists from the sidebar. Drag songs onto a playlist or reorder its entries. Double-click a song to play it.
4. Connect the shuffle and select it under **Devices**. Tick the playlists to sync, choose the VoiceOver language and, if wanted, AAC conversion. Click **Apply & Sync**, review the plan, and confirm. Use **Eject** when finished.

**Device → Import from shuffle** copies the device's songs and playlists into the library. To carry the library to another PC, move the whole application folder: `iPodManager.exe`, `VoiceOver`, `Library`, `Backups`, `Cache` and `settings.json`.

The user guide in the package ([tools/release/README.md](tools/release/README.md)) describes every option.

## Build and test

Requirements: CMake 3.20+, Ninja, and the LLVM-MinGW toolchain (x86_64, msvcrt). From PowerShell, set `$llvm` to the LLVM-MinGW `bin` directory, `$ninja` to Ninja, and `$cmake` to the CMake `bin` directory. Use forward slashes in compiler paths passed to CMake.

```powershell
& "$cmake/cmake.exe" -S . -B build -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninja" `
  "-DCMAKE_C_COMPILER=$llvm/clang.exe" "-DCMAKE_CXX_COMPILER=$llvm/clang++.exe" `
  "-DCMAKE_RC_COMPILER=$llvm/windres.exe" -DCMAKE_BUILD_TYPE=Release
& "$cmake/cmake.exe" --build build
& "$cmake/ctest.exe" --test-dir build --output-on-failure
```

The tests run against generated audio fixtures and an isolated simulated shuffle. The integration test also uses the installed Apple voice engine. They cover:

- the sync planner, capacity, low-space order and recovery;
- conversion;
- the iTunes database rules;
- VoiceOverDB maintenance;
- the missing-kit and invalid-DLL cases.

To try the GUI against a disposable directory, run `iPodManager.exe --root <library-directory> --simulate <existing-simulation-directory>`.

`powershell -NoProfile -File tools/package.ps1` builds the release. It configures a separate `build/release` tree when needed, then assembles `dist/iPodManager` with:

- the executable;
- the user guide;
- third-party notices;
- the portable VoiceOver runtime (staged with `tools/make_portable_voiceover.ps1` from a PC where the kit is installed);
- Apple's official VoiceOver Kit installer from `third_party/apple-voiceover-kit`;
- empty library folders.

It checks the Apple and Microsoft signatures and the installer hash, then writes `dist/iPodManager-v1.1.zip`.

`tests/gui_stress.ps1` is a development tool. It drives the GUI review build (`cmake --build build --target iPodManagerGuiReview`) through page switches, resizing, dialogs and random operations on a synthetic library. It compares each settled frame with a forced full repaint and reports stale pixels, latency and resource use.

## Technical notes

### Device data layer

The shuffle plays from `iPod_Control/iTunes/iTunesSD`; iTunes also keeps iTunesDB, VoiceOverDB, iTunesPState and iTunesStats. The rules this program follows were measured by black-box observation of iTunes 12.13 syncing the same device: no Apple binary was disassembled or modified. The study, its tools and the experiment record are in [research/device-behavior](research/device-behavior/README.md). The six rules that separated this program's output from iTunes' were:

| Rule | Subject | iTunes' behaviour, as implemented |
| --- | --- | --- |
| R1 | Song file names | Four capital letters and a lower-case extension (`F00/ABCD.m4a`), an 8.3 name |
| R2 | Announcement file names | The track or playlist ID in 16 capital hexadecimal digits |
| R3 | Track timing (`rths` +288/+292/+296, `mhit` +0xB8/+0xBC/+0xC8) | `pregap + samples + postgap` equals the decodable samples (frames × 1,024); `pregap` 2,112 without gapless metadata, else the iTunSMPB values; the stop time follows from them, in both databases |
| R4 | `Speakable/VoiceOverDB` | One record per song and playlist, keyed by ID and the FNV-1 hash of the spoken phrase `" title , artist "`; a sync removes the records of removed items and adds missing ones |
| R5 | iTunesDB playlists and items | iTunes' header fields and view settings; items carry their number, the track's date and ID |
| R6 | iTunesDB track records | iTunes' field table; strings only for tags present, in iTunes' order |

R3 was the cause of the playback fault before 1.1.0. Earlier releases declared up to 494 samples past the last AAC frame. The firmware skipped such tracks and refused a playlist made only of them. Field details are in [FIELDS.md](research/device-behavior/FIELDS.md), [DIFF-A1-F2.md](research/device-behavior/DIFF-A1-F2.md) and [VOICEOVERDB.md](research/device-behavior/VOICEOVERDB.md).

### Metadata-driven sync

- The library keeps each song's stable ID, revision, codec, duration and bit rate in sidecars and `Cache/library-media.json`. The revision is a content SHA-256 when one is recorded, otherwise the file stamp.
- The device side reads only the Apple databases and, folder by folder, the attributes of the files they name.
- `Cache/DeviceSync/<device>/bindings.json` records which library song, encoder setting and announcement each device track came from.
- A sync keeps on the computer only the device files it replaces, and in the low-space order those it deletes, until it finishes. **Recover interrupted sync** puts them back or completes the deletions.
- The AAC timing is read from the movie header of each transferred file, without decoding.

### Apple VoiceOver Kit

The kit is loaded only when a sync needs an announcement that is not cached. It is looked for, without scanning any disk, in this order:

1. `VoiceOver\iPodVoiceOver.dll` next to `iPodManager.exe` (portable runtime, about 79 MB);
2. the iTunes and VoiceOver Kit registry entries;
3. `%ProgramFiles%\iTunes` and `%ProgramFiles%\iPod\bin`;
4. a location chosen in **Device → Apple VoiceOver Kit location…**.

A location counts only when the DLL loads with its dependencies from the same folder, every export resolves, and the engine reports version 1.43.128.3. If none works, the sync stops before writing and offers Apple's installer (`VoiceOver\Installer\iPodVoiceOver64.msi`), which needs iTunes. Each checked location is logged to `Cache/voiceover.txt`.

### Dependencies

- miniz 3.0.2 (MIT), for ITL inflation;
- nlohmann/json 3.11.3 (MIT);
- a port of pytuneslib 0.2.0's metadata parsing (MIT), in `src/itunes.cpp`.

Notices are in `third_party`. The release package carries Apple's VoiceOver runtime and Apple's official VoiceOver Kit installer, both Apple's software.

## Documentation

- [RELEASE_NOTES.md](RELEASE_NOTES.md): versions and changes.
- [HANDOFF.md](HANDOFF.md): development record, verification and remaining work.
- [research/device-behavior](research/device-behavior/README.md): the iTunes behaviour study, the R1–R6 experiments and the final rules.
- [PROJECT_SPEC.md](PROJECT_SPEC.md): requirements.

## Known limitations

These items are non-blocking follow-ups:

- Two-way compatibility with iTunes is not verified on hardware: iTunes reading this program's playlists, and alternating management between iTunes and this program.
- VoiceOver details:
  - iTunes speaks `" title . artist "` for about 7 % of songs by a rule not yet known; this program always uses the comma form.
  - Language codes other than English, Chinese, Japanese and Korean take the file's default.
  - VoiceOverDB records carry no conditioned text.
- Without gapless metadata, iTunes splits the tail of a track between `samples` and `postgap` in a way not reproduced. The sum and the stop time are the same.

iPod, iTunes and VoiceOver are trademarks of Apple Inc. This project is not affiliated with or endorsed by Apple.
