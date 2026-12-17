# Phase 0 feasibility report

16 December 2026

**Latest VoiceOver result.** The installed Apple engine generated new spoken audio in a detached x64 process. The reusable C++ module and WAV validation are recorded in [Standalone synthesis result](#standalone-synthesis-result).

**Phase 0 complete. Release feasibility remains open.** The installed iTunes version's stored playlist order was recovered from a local copy. A fourth-generation shuffle database layout passed a synthetic check. Independent generation with the original Apple VoiceOver engine remains the blocking requirement.

[Phase 0.1](#phase-01--detached-voiceover-and-real-device-snapshot) adds the detached DLL load, the kit-specific license finding and the read-only hardware results.

[VoiceOver follow-up](#voiceover-follow-up--itunes-automation-and-existing-clips) records the installed COM interfaces, the iTunes cooperation boundary and the complete device cache check.

| Evidence | Result |
| --- | --- |
| Source inspection | ITL and XML readers, two shuffle writer families, Apple VoiceOver documentation and installed PE metadata |
| Local execution | Direct ITL import, synthetic ITL/XML round-trip, synthetic `iTunesSD` structure and ID associations, Windows Media Foundation and device enumeration |
| Copied real data | A temporary copy of the owner's desktop ITL. Apple-generated device databases and announcement audio are still needed. |
| Actual hardware | Pending. Windows did not enumerate a connected shuffle. |

## Environment

| Check | Finding |
| --- | --- |
| Windows | Windows 10 Enterprise 22H2 x64, build 19045.6456. PowerShell 7.6.9 and Python 3.10 were available. |
| Native build tools | `vswhere` returned no registered installation. Searches of the standard Visual Studio and Windows Kits directories and `PATH` found no usable MSVC compiler, Windows SDK headers or CMake. Git was provisioned as project-local MinGit. |
| iTunes | Classic desktop install at `C:\Program Files\iTunes`, version 12.13.1.3 in both installer registration and `iTunes.exe`. |
| Library | Windows' Music known folder contains `iTunes\iTunes Library.itl`, `iTunes Media`, and `Previous iTunes Libraries`. The ITL header reports 12.13.1.3. The library root contains no XML export. |
| Apple components | iPod Support 12.11.3.7, Apple Mobile Device Support 17.0.0.28, VoiceOver Kit 1.43.128.3, and Bonjour 3.1.0.1. The iPod and Apple Mobile Device services were running. Bonjour was already stopped and disabled. |
| Device visibility | The installed Apple INF lists `USB\VID_05AC&PID_1303`. The registry has historical entries for this ID. `CM_Get_Device_ID_ListW` with the present-only filter succeeded and found zero matching Apple USB or iPod storage interfaces. Windows exposed zero removable volumes. |
| Multimedia | `MFStartup` succeeded. `MFTEnumEx` reported one software decoder each for MP3 and AAC. Basic playback, pause and seeking can use Media Foundation's media session. Decoder registration establishes desktop support. |

The inspection used read-only registry, filesystem and device queries. After parsing, the ITL probe removed the temporary copy and verified the original file's bytes, size and modification time. Windows tool and fixture writes were confined to the project. Playback and iTunes sync behavior are pending hardware validation. [Microsoft Media Foundation media sessions](https://learn.microsoft.com/en-us/windows/win32/medfound/media-session)

## Direct ITL, XML and stored playlist order

**Verified locally on copied iTunes 12.13.1.3 data.** An unmodified `pytuneslib` 0.2.0 reader recovered 702 tracks and 70 playlist records, including 12 smart records and 13 empty records. An independent walk of the decrypted playlist section compared all 2,807 ordered membership entries with the reader's output. All 70 sequences agreed and every membership ID resolved to a primary track record. The isolated `musicdb_parser` playlist reader agreed on all 57 nonempty sequences after two Python 3.10 compatibility edits in a separate source copy. The real copy contained zero nested folders and zero repeats within any one playlist. A synthetic ITL/XML pair exercised a nested folder, an intentionally non-sorted sequence with a repeat, a track shared by two playlists, Unicode and escaped characters, two drive letters, and title, artist, album, disc and track metadata.

| Reference | Source and compatibility |
| --- | --- |
| `pytuneslib` 0.2.0 | MIT in the verified source archive. `itl/crypto.py` implements the ITL envelope. `itl/chunks.py` walks sections and records. `itl/reader.py` implements `track_from_chunk()` and `playlist_from_chunk()` with persistent IDs, folder and parent IDs, URLs and ordered `hptm` entries. Upstream reports testing the Store version 12.13.11.1. Phase 0 verified the reader on desktop version 12.13.1.3. [PyPI release](https://pypi.org/project/pytuneslib/0.2.0/) [Format notes](https://github.com/AlexRodry/pytuneslib/blob/main/docs/FORMAT.md) |
| `nova77/musicdb_parser` | MIT. `src/itl/parsing.py` contains `parse_library()`, `_itlp_parse_miph()` and `_itlp_parse_mtph()`. Stock upstream expects Python 3.13 or newer. The local Python 3.10 compatibility copy exposes a separate whole-file limitation on this ITL, unsupported `msdh` subtype 22. The direct playlist section read works and omits empty playlists. [Pinned parser](https://github.com/nova77/musicdb_parser/blob/bc176c1325b11407cab02cd00acc28bdfe462808/src/itl/parsing.py) [License](https://github.com/nova77/musicdb_parser/blob/bc176c1325b11407cab02cd00acc28bdfe462808/LICENSE) |
| Gary Vollink | The indexed ITL format notes describe the big-endian header, encrypted/compressed payload and inner section tags. Direct retrieval timed out during inspection. The page's reuse license could not be verified. Its companion Playlister C project declares CDDL 1.0 and handles XML. [ITL format notes](https://home.vollink.com/gary/playlister/ituneslib.html) [Playlister](https://home.vollink.com/gary/playlister/) |
| `dhowden/itl` | BSD-2-Clause. `itl.go` implements `ReadFromXML()` and maps `Location`, playlist folder and parent fields, and `PlaylistItems` as a slice. Applicable to XML parsing. [Pinned Go source](https://github.com/dhowden/itl/blob/9fbe21093131b89eda7ac73d28e90d140f6afa0d/itl.go) [License](https://github.com/dhowden/itl/blob/9fbe21093131b89eda7ac73d28e90d140f6afa0d/LICENSE) |

**Recommended implementation.** Port the MIT reader subset to C++17 and retain its notices. Use CNG for the AES-128-ECB prefix of the metadata container and a bounded zlib inflate for the payload. Walk the `miph` playlists and their `mtph` child entries in file order, keyed by persistent IDs where applicable. Treat view sorting as separate state. Use XmlLite to read the XML property list and consume `Playlist Items` arrays in sequence. Decode `file:` URLs into wide Windows paths, including UNC and multiple volumes. Preserve duplicates, emit unsupported and missing entries in the import report, and validate codec and protection metadata before copying. [Windows CNG decryption API](https://learn.microsoft.com/en-us/windows/win32/api/bcrypt/nf-bcrypt-bcryptdecrypt) [XmlLite](https://learn.microsoft.com/en-us/windows/win32/xmllite/xmllite-portal)

**Ordering verification pending.** Stored record order is established for this ITL. The relationship to iTunes' temporary column sorting still needs a paired ITL/XML fixture from the same revision and a known manual order. Test a playlist with an intentional order, a different view sort, repeated entries where iTunes allows them, and nested folders.

**COM as a possible comparison.** The registered `iTunes.Application` local server is `iTunes.exe`. The Apple COM reference distinguishes collection `ItemByPlayOrder()` from ordinary `Item()` enumeration. Activation can launch iTunes, so execution was deferred. A comparison on a separate, device-disconnected test environment could use `IITPlaylist::Tracks` and `IITTrackCollection::ItemByPlayOrder` to obtain an additional order reference. [Apple SDK documentation mirror](https://documentation.help/iTunesCOM/interfaceIITTrackCollection.html)

## Original Apple VoiceOver

**Installed component verified. Independent synthesis is unresolved.** The cached Apple MSI has one payload file, `iPodVoiceOver.dll`. The copies under `iTunes` and `iPod\bin` are byte-identical x64 builds of the Apple iPod Speech Library, version 1.43.128.3, 44,002,088 bytes. Its normal imports include the installed `CoreFoundation.dll` and Windows system DLLs. Its 24 exports include `VVViTSLInitializeLibrary`, `VVViTSLCopySupportedLanguages`, `VVViTSLCopyLanguageForString`, `VVViTSLGeneratePCM`, and `VVViTSLGeneratePCMData`. `iTunes.exe` contains a reference to the DLL name. Apple documents the iTunes-managed VoiceOver Kit path and lists its 64-bit 1.4.3 release as compatible with the fourth-generation shuffle. The research found no documented standalone executable or public calling contract for those exports. The installed DLL language identifiers, initialization and licensing requirements for a third-party host, PCM parameters, and independence from iTunes remain unverified. [Apple VoiceOver Kit compatibility](https://support.apple.com/en-us/103522)

Apple lists 29 VoiceOver language variants for the device, including Mandarin, Cantonese and Australian, UK and US English. Apple documents per-track language overrides in iTunes and describes built-in messages such as battery announcements. This provides a device reference for manual language selection and preservation of system announcements. Automatic language choices from the installed DLL still need a synthesis test. [Apple specifications](https://support.apple.com/en-us/112422) [Apple VoiceOver instructions](https://support.apple.com/en-ca/101953)

**Output and associations.** The shuffle writers derive `.wav` names from 64-bit track and playlist database IDs and place them in `iPod_Control/Speakable/Tracks` and `iPod_Control/Speakable/Playlists`. The nims11 macOS speech path explicitly requests WAVE with 16-bit little-endian PCM. The fixture probe intercepted five target paths and confirmed their associations with serialized IDs. Exact Apple-produced RIFF/WAVE fields, established system files, and on-device playback require a real device snapshot. Preserve existing system resources verbatim. If a permitted local interface is established, cache verified outputs by text, voice, language and engine version. [Pinned writer](https://github.com/nims11/IPod-Shuffle-4g/blob/a97a99ab8623f0eccc5adcb8ebbdb2e626c6c703/ipod-shuffle-4g.py#L178)

**Blocking limitation.** The installed iTunes license restricts reverse engineering and redistribution, subject to its stated exceptions, and describes update checks for VoiceOver pronunciation rules. Treat the installed proprietary binaries and voice assets as host-provided. Before integrating any engine, establish a permitted invocation contract and run an offline test with synthetic English and Chinese track and playlist names. Verify the resulting audio is from Apple and compare the file headers with original device data. Release requires independent, offline synthesis. [Apple software license agreements](https://www.apple.com/legal/sla/)

## Fourth-generation shuffle database and synchronization

| Reference | Source and compatibility |
| --- | --- |
| `nims11/IPod-Shuffle-4g` | GPL version 2 in `COPYING`. `TunesSD.construct()`, `TrackHeader.construct()`, `Track.populate()`, `PlaylistHeader.construct()`, and `Playlist.construct()` emit a fourth-generation-style `iTunesSD`. The supplied spec covers the third-generation layout the project uses on fourth-generation models. Its CLI builds from a directory, and `Shuffler.initialize()` clears existing track and playlist speech folders. Its speech implementations use other engines. [Writer](https://github.com/nims11/IPod-Shuffle-4g/blob/a97a99ab8623f0eccc5adcb8ebbdb2e626c6c703/ipod-shuffle-4g.py) [Format notes](https://github.com/nims11/IPod-Shuffle-4g/blob/a97a99ab8623f0eccc5adcb8ebbdb2e626c6c703/docs/iTunesSD3gen.md) [License](https://github.com/nims11/IPod-Shuffle-4g/blob/a97a99ab8623f0eccc5adcb8ebbdb2e626c6c703/COPYING) |
| `arthuraltino/ipod` | GPL version 2 in `COPYING`. The fork retains the shuffle writer and speech ID scheme. It also includes optional Last.fm integration and other-platform speech tools. Relevant as a cross-reference for layout and side effects. [Writer](https://github.com/arthuraltino/ipod/blob/cecee3f7846a2d30eaae38950ee284f266cd4044/ipod-shuffle-4g.py) [License](https://github.com/arthuraltino/ipod/blob/cecee3f7846a2d30eaae38950ee284f266cd4044/COPYING) |
| `fadingred/libgpod` | `itdb_device.c` identifies fourth-generation models. `itdb_itunesdb.c` contains `itdb_parse()` for the main database and `itdb_shuffle_write_file()` with a newer `iTunesSD` branch calling `write_bdhs()`, `write_hths()` and `write_hphs()`. The file header specifies LGPL-2.1-or-later, while repository `COPYING` contains the GNU Library GPL version 2 text. Confirm applicable terms for each file considered for reuse. The README warns about third- and fourth-generation support. [Writer and file notice](https://github.com/fadingred/libgpod/blob/4a8a33ef4bc58eee1baca6793618365f75a5c3fa/src/itdb_itunesdb.c) [Device models and checksum policy](https://github.com/fadingred/libgpod/blob/4a8a33ef4bc58eee1baca6793618365f75a5c3fa/src/itdb_device.c) [README](https://github.com/fadingred/libgpod/blob/4a8a33ef4bc58eee1baca6793618365f75a5c3fa/README) |

**Verified locally on synthetic data.** The nims11 record writer produced a 1,024-byte `iTunesSD` with two tracks, a master list and two selected lists. A separate reader checked the little-endian tags `bdhs`, `hths`, `rths`, `hphs`, and `lphs`, offsets and lengths, UTF-8 device paths, and ordered index sequences `[0, 1]`, `[1, 0, 1]`, and `[0]`. The selected lists reference the same two device track records. The probe invoked record construction only and intercepted speech paths.

**Integrity and compatibility pending.** The reference writers emit the newer `iTunesSD` without a separate checksum routine. Libgpod's main-database checksum fallback for shuffle 4 is `NONE`, and extended SysInfo can override that result. A copied iTunes-generated device fixture is needed to check integrity requirements, identify the database set and companion files, verify stable IDs and filename conventions, and validate the correct write sequence. Test the device's actual MP3/AAC codec limits and repeated-track playback in hardware validation. Apple specifies MP3 and AAC audio support with a published bitrate range of 8 to 320 kbps. [Apple specifications](https://support.apple.com/en-us/112422)

**Recommended approach.** Start with a small bounds-checked C++ reader and writer, using the documented layout and libgpod routines as format references and the offline writer as a comparison oracle. Establish exact file and version recognition using a copied snapshot before considering a port. Match a volume to its present Apple USB device and verify model and device identity before reading databases or reporting capacity. Use device arrival notifications and `GetDiskFreeSpaceEx`. After closing volume and file handles, use Configuration Manager ejection for the matched devnode and surface any veto. [Windows `CM_Request_Device_EjectW`](https://learn.microsoft.com/en-us/windows/win32/api/cfgmgr32/nf-cfgmgr32-cm_request_device_ejectw)

**Synchronization sequence to validate.** Capture the full first-adoption backup and validate its manifest. Recheck the device identity, previous database, available space for old plus staged files, and access by iTunes immediately before commit. Prepare and validate the new databases and speech on the host. With first-write approval, copy new media to unused names, flush completed files and verify their contents. Leave previous database references usable until the new files are ready. Record the replacement steps and pre-write hashes in a host-side recovery record. Replace the active database in the order established by the real fixture, then reopen and verify the committed database and referenced files. Collect obsolete managed files only after that verification. Exercise interruption, disconnect, insufficient space and locked-file recovery first on a simulated volume. [Windows `FlushFileBuffers`](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-flushfilebuffers)

## Dependencies and size

Carry forward C++17, MSVC, CMake and Win32 Common Controls. CNG, XmlLite, Media Foundation and Configuration Manager use Windows system components. A static Release build is the starting point for the 5 MB goal. The following sizes are planning allowances pending an MSVC build.

| Candidate | Purpose and approximate contribution |
| --- | --- |
| zlib | ITL inflation under the zlib license. Allow roughly 50–150 KB for linked code. [zlib license](https://www.zlib.net/zlib_license.html) |
| TagLib, if selected | Managed-copy MP3 and MP4 metadata reading and editing, with MPL/LGPL terms. Budget roughly 0.5–2 MB depending on configuration and linkage. Measure before selecting a release build. [TagLib](https://taglib.org/) |
| Apple VoiceOver | The installed speech DLL is about 42 MiB. A permitted host integration would use the installed Apple component, contributing zero bundled bytes. |

The reference Python parsers, their development dependencies, and MinGit are project-local research tools. Executable size, idle memory and CPU, and cold startup remain to be measured on the target after a native build exists.

## Resume and approval

1. Obtain explicit approval before starting Phase 1. Keep first physical writes subject to separate approval. The first device follow-up is a read-only snapshot of an already synchronized fourth-generation shuffle or an existing local backup. Copy the device database, model information, and representative VoiceOver headers and filenames locally. Validate that snapshot against the known track and playlist order before building a writer.
2. Resolve the VoiceOver blocker with a documented or otherwise permitted standalone Apple interface and offline synthesis verification. Keep the existing working setup for checking reference data. The approved original-voice requirement remains a release gate.
3. Use a configured MSVC, Windows SDK, and CMake environment for native build work. Any system-wide provisioning on this PC requires explicit approval. To confirm iTunes play order beyond the stored records, obtain a paired controlled ITL/XML sample with a known manual order and a different temporary view sort.

The same workspace retains the probe scripts and pinned public source snapshots under `.phase0/`. Run `python -I -B .phase0/probe_itl.py` for the synthetic ITL/XML check, and `python -I -B .phase0/probe_shuffle.py` for the simulated shuffle check. To rerun the copied ITL verification, pass the path found via Windows' Music known folder. Set `IPOD_PHASE0_NOVA_PY310=1` to use the separate Python 3.10 compatibility copy.

The project-local Git executable is `.phase0/tools/mingit/cmd/git.exe`. Its MinGit 2.56.1.2 archive was verified against the published SHA-256. Repository ownership differed from the sandbox account. Use the command-local option `-c "safe.directory=W:/ipod manager"` if needed. After Git initialization the default Windows sandbox reported `setup refresh had errors` when launching terminal commands. Scoped, reviewed terminal commands allowed the phase to finish. [MinGit release](https://github.com/git-for-windows/git/releases/tag/v2.56.1.windows.2)

## Phase 0.1 — Detached VoiceOver and real device snapshot

16 December 2026. Phase 1 remains pending explicit approval.

### Original Apple PCM interface and architecture

- **Executed locally.** An independent x64 Python process loaded the installed VoiceOver Kit 1.43.128.3 DLL using `LoadLibraryExW` with the DLL directory and System32 as search locations. It observed `CoreFoundation.dll` loaded, resolved eight initialization, language, PCM and cleanup exports, and released the module. `iTunes.exe` remained closed. The two Apple DLLs are PE machine `0x8664`, so native in-process code must be x64. The Microsoft x64 ABI defines register and stack argument passing. The PE export names establish entry points only. [Microsoft x64 calling convention](https://learn.microsoft.com/en-us/cpp/build/x64-calling-convention?view=msvc-170)
- **Dependencies verified on this PC.** `iPodVoiceOver.dll` directly imports `CoreFoundation.dll`, `KERNEL32`, `USER32`, `ADVAPI32` and `SHELL32`. `CoreFoundation.dll` links to the local Apple `objc`, `ASL`, `libdispatch`, `libicuin` and `libicuuc` libraries, as well as the system VC/UCRT dependencies. CoreFoundation imports associated with the Kit include CF strings, collections and data buffers. Those imports do not establish argument types, buffer ownership or return values for any particular export.
- **Synthesis blocked.** Apple’s dedicated VoiceOver Kit license §2.A limits clip generation to use in conjunction with authorized iTunes use. §2.B limits audio use and redistribution. §2.C restricts reverse engineering subject to applicable law. Public sources yielded no independently authorized interface or callable declarations for these exports. The experiment stopped at loader and symbol resolution. The function prototypes, initialization sequence, language parameter representation and raw export PCM contract remain unverified. No new “Deep Purple, Burn” audio was generated. Continue independent synthesis research only if permission and an interface are established. [Apple VoiceOver Kit Software License, §2](https://www.apple.com/legal/sla/docs/VoiceOverKitSoftwareLicense.pdf#page=1)

### Fourth-generation device read-only verification

Windows mapped the USB `05AC:1303` parent to the iPod disk and its FAT32 volume. Capacity was 2,016,387,072 bytes, with 53,903,360 bytes free. Read-only acquisition copied `iTunesSD`, `iTunesDB`, `iTunesStats`, `iTunesPState` and one sample each from `Speakable/Tracks`, `Playlists`, `System`, and `Messages` to the ignored local fixture directory. The first three WAVs and all four database copies matched their source SHA-256 values on read-back. `iTunes.exe` was closed throughout acquisition.

| Check | Real Apple fixture | Phase 0 offline writer |
| --- | --- | --- |
| `iTunesSD` main format | `bdhs`, version word `0x02010001`, 107,720 bytes | `bdhs`, version word `0x02000003`, 1,024 bytes |
| Track table | 279 `rths` records of 372 bytes | Two `rths` records of 372 bytes |
| Playlists | One master and eight regular lists. `hphs` is 104 bytes. Nine absolute `lphs` offsets start at `hphs + 68`. | One master and two regular lists. `hphs` is 32 bytes. Three offsets start at `hphs + 20`. |
| Membership | `lphs` entries are 32-bit track indexes in stored order. All indexes were in range. The Apple master sequence differed from sequential track-table order. | Index encoding matches. The synthetic master follows track-table order. |

An offline cross-check of `iTunesDB` (`mhbd`, 484,718 bytes) matched all 279 track IDs against `iTunesSD` and matched the exact stored sequences of all eight regular playlists by list ID in both playlist sections 2 and 3. The master list was outside that ID-based comparison. The real playlist offset extension and header version must be accounted for before treating output from the Phase 0 writer as equivalent to Apple’s. The snapshot contains zero repeated track indexes within a playlist, so hardware behavior for repeated entries remains open.

| Original WAV samples | Observed file format |
| --- | --- |
| Track, playlist, message | RIFF/WAVE PCM format 1, mono, 22,050 Hz, 16-bit. Each sample had `fmt `, a 4,044-byte `FLLR` payload, and `data`. Audio begins at file byte 4,096. |
| System | RIFF/WAVE PCM format 1, stereo, 22,050 Hz, 16-bit. This sample had `fmt ` and `data`. |

The track and playlist sample names have 16 hex digits and match the corresponding 64-bit database IDs. The Apple-written WAV files establish the observed device format. The requirement for `FLLR`, firmware acceptance of generated files and the writer's reserved-field and checksum behavior remain untested.

### Minimal Windows toolchain proposal awaiting approval

| Required item | Choice | Disk allowance |
| --- | --- | --- |
| MSVC and build infrastructure | Visual Studio Build Tools 2022 17.14, `Microsoft.VisualStudio.Workload.VCTools` and `Microsoft.VisualStudio.Component.VC.Tools.x86.x64`. Dependency resolution provides MSBuild, core C++ tools and the shared VC redistributable. | Allow 2–4 GiB for this selection and its required components. |
| One Windows SDK | `Microsoft.VisualStudio.Component.Windows11SDK.26100`. Microsoft’s 17.14 catalog estimates 1,718,181,284 installed bytes for the SDK. Microsoft documents SDK hosting on Windows 10. | About 1.60 GiB installed, plus setup working space. |
| Standalone CMake | Kitware `cmake-3.31.12-windows-x86_64.zip`. Use `bin/cmake.exe` by its full path. Configure with `-G "Visual Studio 17 2022" -A x64` and use the included MSBuild backend. | 46,666,397-byte download. Allow 0.25 GiB to unpack and retain the archive. |

Plan on approximately 4–7 GiB installed and keep 10 GiB of free space on `C:` for setup and temporary files. `C:` had 59 GiB free at inspection. Confirm the selected components and space estimate in Visual Studio Installer before applying. On approval, use the official VS 2022 Build Tools bootstrapper and add the three listed workload/component IDs, with `--nocache --norestart --wait` and the default Build Tools location. The component selection includes the shared Microsoft VC redistributable, which may be serviced by setup. Unpack the CMake ZIP under `.phase0/phase01/tools` after verifying the official SHA-256, `0c4baa40f28b3f8225eb3fdf6946c987b4fe901403b4eaf2fbbd9378100aaa0c`. Installation is still pending approval. [Microsoft Build Tools components](https://learn.microsoft.com/en-us/visualstudio/install/workload-component-id-vs-build-tools?view=visualstudio) [VS 2022 bootstrapper links](https://learn.microsoft.com/en-us/visualstudio/releases/2022/release-history) [Windows SDK requirements](https://learn.microsoft.com/en-us/windows/apps/windows-sdk/) [Kitware CMake release](https://github.com/Kitware/CMake/releases/tag/v3.31.12)

## VoiceOver follow-up — iTunes automation and existing clips

16 December 2026. Original Apple synthesis for newly added tracks and playlists remains a release requirement. The owner confirmed that this investigation should continue read-only and that a separate writable test setup is unavailable.

### Installed interfaces and helpers

| Surface checked | Observed result |
| --- | --- |
| VoiceOver Kit 1.43.128.3 | The DLL exposes private native `VVViTSL*` functions and a detached x64 process can resolve them, as measured in Phase 0.1. iTunes itself contains exact names for the PCM functions, open-sync-session, regenerate/sync checks and sync-info updates. No public caller contract was found. The kit MSI declares no COM class, ProgID, type library, registry table or service installation. It contains custom actions, so the MSI tables alone do not establish all installation behavior. |
| Windows speech registrations | Checked the 32-bit and 64-bit Desktop and OneCore token views under both machine and user hives. All observed tokens were Microsoft. No registered Apple/Nuance VoiceOver provider appeared. |
| `iTunes.exe` 12.13.1.3 COM | Loaded the exact embedded type library with `LoadTypeLibEx(REGKIND_NONE)` and enumerated 70 types and 976 function/property/constant entries. No speech-named entry was present. The registered iTunes class was absent from the Running Object Table (`0x800401E3`) and the process stayed closed. |
| `iPodService.exe` COM | 21 types, 186 member entries. `GetVoiceNotesFolderName` is the sole speech-name match and returns a voice-notes folder. Other relevant operations cover device discovery, transfer, preferences and update management. The generic `RequestExtendedFunction` has no verified speech selector or public speech contract. No service methods were invoked. |
| `iPodUpdaterExt.dll` and other executables | The updater extension type library has three types and eight member entries, including `IiPodUpdaterInterface::Execute`. `iTunesHelper.exe` and `defaults.exe` have no embedded COM type library or matching synthesis export markers. |

Two fixed WAVE resources in `iTunes.exe` were read in memory. One is 22,050 Hz, 16-bit mono and the other is 44,100 Hz, 16-bit stereo. Neither matched the PCM of the four captured announcements. A format match by itself does not establish that a file is Apple VoiceOver output for a particular text.

### Cooperation with installed iTunes

The installed automation interface declares `IITLibraryPlaylist::AddFile`, `IiTunes::CreatePlaylist` and `IITIPodSource::UpdateIPod`. Those methods can submit song files and playlist names to iTunes and request a device sync. `UpdateIPod` takes no text argument and returns no audio bytes or output path. `ConvertFile` operates on media input. Apple documents generating/updating announcements through Voice Feedback and Apply/Sync on a connected shuffle. This establishes a supported iTunes environment and output destination, but the end-to-end workflow from our program through a COM-initiated sync to a fresh WAV is untested. In the confirmed read-only session, triggering that sync would violate the device boundary. [Apple shuffle VoiceOver instructions](https://support.apple.com/en-us/101953) [iTunes COM application reference](https://documentation.help/iTunesCOM/interfaceIiTunes.html) [iPod source reference](https://documentation.help/iTunesCOM/interfaceIITIPodSource.html)

The kit-specific license addresses VoiceOver clip generation in conjunction with authorized use of iTunes and limits audio use and distribution. That finding is separate from the technical absence of a callable synthesis method in the inspected COM interfaces. The documented iTunes workflow stays relevant. A supported way to initiate clip generation, receive a file before device synchronization, or use an off-device iTunes cache has not been established. [VoiceOver Kit Software License, §2](https://www.apple.com/legal/sla/docs/VoiceOverKitSoftwareLicense.pdf#page=1)

### Real cache and database associations

- Revalidated the mounted disk against its `05AC:1303` USB ancestor and the copied `iTunesSD`. Decoded every existing WAV directly from read-only file handles. All 279 track files and eight regular-playlist files contained non-silent 22,050 Hz, 16-bit mono PCM. Every 16-digit hex basename matched its `rths` or `lphs` 64-bit ID. The sole playlist record without a named clip is the master record with ID zero. There were zero orphan track or playlist clips. The four group inventories also included 24 mono message WAVs and nine system WAVs (six stereo, three mono), all at 22,050 Hz and 16 bits. The original `iTunesSD` retained its snapshot SHA-256 after the scan.
- Checked the normal Apple app-data/store cache directories, Apple installer data and the iTunes album-art cache while iTunes was closed. Found the installer but no WAV, AIFF or identified host-side speech cache. This leaves temporary files during an active iTunes sync unverified. Export names such as `IsRegenerateRequired` and `UpdateSyncInfo` are evidence of internal cache operations, not their specific keys or triggers.
- The measured device cache is keyed by database ID and announcement kind. Reuse on the owner's device can preserve an existing clip and its ID when title/artist or playlist name and voice settings are unchanged. A cache of verified originals should include provenance and the text, voice settings and engine/rules version where known, to avoid assigning old speech to edited metadata. The observed associations do not supply clips for new text. Neither repackaging old audio as new speech nor publishing original Apple samples is part of this workflow.

### Third-party implementation evidence

- **foobar2000 iPod Manager (`foo_dop`).** Its changelog advertises shuffle VoiceOver. The pinned `speech.h` creates `CLSID_SpVoice` and the pinned `speech.cpp` calls `ISpVoice::Speak` and resamples output. This independently confirms Windows SAPI synthesis rather than a call to Apple’s kit. [Changelog](https://github.com/reupen/ipod_manager/blob/main/CHANGELOG.md) [Pinned speech implementation](https://github.com/reupen/ipod_manager/blob/08e0657b5ee09bd05cdb60273e1a139205d4d3f6/foo_dop/speech.cpp)
- **MediaMonkey and CopyTrans Manager.** A historical MediaMonkey forum report describes a Microsoft voice after a sync, some existing Apple announcements surviving, and regenerating the original voice through iTunes. The same user reports missing track announcements after CopyTrans Manager. This is field evidence from one user, not a current vendor guarantee. The vendor material inspected did not document original Apple synthesis. [MediaMonkey forum report](https://www.mediamonkey.com/forum/viewtopic.php?p=406698) [CopyTrans Manager documentation](https://www.copytrans.net/support/gettingstarted-copytrans-manager/)
- **Clickwheel and the `nims11` shuffle scripts.** Clickwheel documents generation as unsupported on shuffle 3/4. The shuffle script documents eSpeak, PicoSpeaker, RHVoice and macOS `say`. No verified third-party instance that submitted arbitrary text to the original Windows Apple kit was found in this set. [Clickwheel compatibility](https://github.com/dstaley/clickwheel#compatibility) [Shuffle script speech dependencies](https://github.com/nims11/IPod-Shuffle-4g#dependencies)

**Result.** Existing Apple announcements pass the device-format and association checks. New original Apple speech for a chosen song title or playlist name remains ungenerated in this read-only session. The outstanding experiment is an iTunes-owned sync from an isolated library to a separately authorized writable shuffle, with new metadata and a before/after WAV comparison by device database ID. That experiment would determine whether the available sync automation triggers the expected speech for both input types and whether host-side observation can capture it. It would not establish support for device-free synthesis without separate evidence.

## Standalone synthesis result

The owner disconnected the shuffle. A Windows present-device check found zero iPod matches and iTunes remained closed. In an x64 subprocess, `iPodVoiceOver.dll` 1.43.128.3 initialized, detected `en_US` for the new text `Deep Purple, Burn`, returned 56,576 bytes of raw PCM and closed with status zero. `VVViTSLGetVersionNumber` returned `0x01438003`. The independent legacy initializer needs only the output context pointer on this build.

| Verified export | Argument layout on the Windows x64 ABI |
| --- | --- |
| `VVViTSLGetVersionNumber` | `uint32_t*` output |
| `VVViTSLInitialize` | `void**` output context |
| `VVViTSLCopySupportedLanguages` | Context and `CFArrayRef*` output. It returned 29 locale strings. |
| `VVViTSLCopyLanguageForString` | Context, text `CFStringRef`, preferred language `CFStringRef`, null optional argument, `CFStringRef*` output |
| `VVViTSLIsSupportedLanguage` | Context and language `CFStringRef`. Status zero indicates support. |
| `VVViTSLGeneratePCM` | Context, text `CFStringRef`, language `CFStringRef`, null optional argument, `CFDataRef*` output |
| `VVViTSLClose` | Context |

The tested exports return a 32-bit status. Copied strings, arrays and PCM buffers are released with the same loaded CoreFoundation's `CFRelease`. Argument layouts were checked against the narrow export paths and exercised in the standalone process. The C++ module guards the measured runtime version.

**Raw rate measured before writing WAV.** Using the unconditioned PCM export, known-duration pause controls changed the output by about 16,000 samples per additional second for 28 locales and by 17,000 samples per second for `ko_KR`, with small block-rounding differences. Both generation paths feed the same PCM-producing routine. The module converts signed little-endian mono samples to 22,050 Hz with windowed-sinc interpolation and emits 16-bit PCM RIFF/WAVE. It reproduces the observed zero-filled `FLLR` chunk and 4,096-byte PCM alignment. [Vocalizer pause control](https://docs.nuance.com/speech-suite/voc-dev/ww-ctrl.html#inserting-a-pause)

| Generated in the C++ demo | Locale | Result |
| --- | --- | --- |
| `Deep Purple, Burn` | `en_US` selected automatically | 38,984 samples, 1.768 s, 82,064 WAV bytes |
| `你好，这是苹果语音测试。` | `zh_CN` explicitly selected | 64,210 samples, 2.912 s |
| `안녕하세요. 음성 실험입니다.` | `ko_KR` explicitly selected | 55,301 samples, 2.508 s |

All three WAVs had nonzero PCM and validated as 22,050 Hz, 16-bit, mono. Windows waveaudio opened every file and reported its expected duration. For the English clip, the output duration matches 28,288 raw samples at 16,000 Hz. A second C++ process checked rejection of an unsupported locale and successful repeated synthesis with different text in the same process. No physical playback test was performed.

The C++17 API is `voiceover::GenerateAnnouncement` in `src/voiceover/apple_voiceover.h`. It returns the selected language and the serialized WAV. The demo is `research/phase01/voiceover_demo.cpp`. A hash-verified portable LLVM-MinGW toolchain compiled and ran it on the host with warnings treated as errors. MSVC build validation remains pending. The audio and executables are under the ignored `.phase0/voiceover/` directory. The Apple DLL and dependencies are loaded from the installed software and are outside the source commit.
