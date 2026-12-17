# Project: Lightweight Native Windows iPod Shuffle Manager

## 1. Project Objective

Build a small, lightweight, portable, native Windows desktop application dedicated to managing the fourth-generation Apple iPod shuffle (2010).

The application should reproduce the useful iPod management functionality of classic iTunes without requiring the full iTunes application for everyday music management and synchronization.

The intended workflow is:

1. Import an existing iTunes music library or local music files.
2. Create and manage playlists.
3. Connect an iPod shuffle.
4. Select the playlists to synchronize.
5. Click Apply & Sync.
6. Safely eject the device.

The application is not intended to replace Apple Music or become a general-purpose media platform.

All product requirements below have already been discussed and finalized. Do not introduce additional features or change the architecture without explicit approval.

## 2. CRITICAL: Protect the Existing Computer and iTunes Installation

This computer has intentionally been preserved because its existing iTunes installation works correctly with the owner's iPod shuffle.

Preserving this working environment is more important than completing the new application.

Strict requirements:

- Do not uninstall, update, downgrade, repair, reinstall, or replace iTunes.
- Do not install Apple Music or Apple Devices.
- Do not modify existing Apple software components.
- Do not modify Apple-related registry entries.
- Do not change existing Windows services, drivers, or system settings.
- Do not modify the original iTunes library, playlists, music files, or configuration.
- Do not launch iTunes automatically if doing so could trigger device synchronization.
- Do not reset, restore, format, or update the firmware of the iPod.
- Do not write anything to the physical iPod without explicit user approval.
- Do not stop or disable Apple services without explicit approval.
- Do not install system-wide dependencies without approval.
- Do not upload personal music libraries, device contents, or personal information to external services.

All initial inspection must be read-only.

Use an isolated project directory. Keep research tools, experimental code, fixtures, and build outputs inside that directory whenever possible.

If administrator privileges, system modifications, additional Apple components, or potentially destructive operations become necessary, stop and explain the exact requirement before proceeding.

## 3. Core Engineering Philosophy

The application must follow these principles:

- Lightweight
- Native Windows
- Portable
- File-based
- Offline-first
- Minimal dependencies
- Simple implementation
- Reliable device synchronization

Prefer existing Windows APIs, standard libraries, and small proven libraries over frameworks.

Do not introduce unnecessary abstraction layers, microservices, dependency injection frameworks, complex architectural patterns, or frontend/backend separation.

Use the simplest reliable implementation.

## 4. Mandatory Technology Stack

- Language: C++17
- GUI: Native Win32 API and Windows Common Controls
- Compiler: MSVC
- Build system: CMake
- Distribution: Portable Windows executable
- Storage: Filesystem, M3U8 playlists, JSON configuration
- Architecture: Single desktop application process, with background worker threads only where necessary

Prefer native Windows controls:

- TreeView
- ListView
- CheckBox
- Button
- ProgressBar
- TrackBar
- Native menus
- Native file dialogs
- Native drag-and-drop

Do not use:

- Electron
- Tauri
- WebView or WebView2
- HTML/CSS-based interfaces
- JavaScript or TypeScript frontend
- Python runtime in the distributed application
- Qt
- Node.js
- Local HTTP servers
- Background services
- Cloud services
- Telemetry
- Automatic update services
- SQLite or another persistent database engine

Python or other scripting languages may be used for isolated development research and test utilities, but must not become runtime dependencies of the final application.

Small third-party C/C++ libraries are acceptable when justified. Record their licenses, purpose, and approximate contribution to binary size.

Do not reinvent complicated audio decoders or metadata parsers merely to eliminate a small dependency.

## 5. Performance Requirements

Engineering targets:

- Core application distribution size: no more than 5 MB where practical.
- Idle memory usage: no more than 20 MB.
- Cold startup: approximately one second or less on the target computer.
- Idle CPU usage: approximately zero.
- No background processes after the application exits.
- No continuous aggressive USB polling.
- No browser rendering engine.

These targets exclude user music files, backups, generated VoiceOver files, and separately installed Apple VoiceOver components.

Measure actual performance on the target computer. Report any missed targets and their causes rather than silently relaxing them.

Use lazy loading and virtual list controls where appropriate.

Never load complete music files into memory unnecessarily.

### Rendering and responsiveness

- **No stale pixels.** Once an operation's messages are handled, the window must look exactly like a full repaint. That includes resizing, maximizing, restoring, switching pages, selecting, scrolling and closing dialogs. No outline of an earlier size, selection or hover may remain.
- **Full-width rows.** Custom drawing that spans a control's whole row (pills, chevrons, right-aligned details) must be repainted with the whole row, and whenever the control's width changes. Use `visuals::full_width_rows`.
- **Resized children.** A child whose size changes must not reuse its old pixels. Move children in one batch.
- **Painting.** Painting is double-buffered, and backgrounds are not erased before a paint that covers them. Do not paint under child windows.
- **Threads.** Background threads never touch windows: they post their results, which the GUI thread applies. Work that would block the GUI thread for a noticeable time on a 10,000-song library must be made fast or moved off it.
- **Regression test.** `tests/gui_stress.ps1` checks this on synthetic libraries of 1,000, 5,000 and 10,000 songs. Run it after any change to painting, layout or list handling.

## 6. Portable Music Library

The music library must be independent of iTunes and fully portable.

Use the following logical directory structure:

```
iPodManager/
    iPodManager.exe
    Library/
        Music/
            Artist/
                Album/
                    Track.mp3
                    Track.m4a
        Playlists/
            Rock.m3u8
            K-pop.m3u8
        VoiceOver/
    Backups/
    Cache/
    settings.json
```

Allow the user to choose a different library root.

The entire library must remain functional after being copied to another directory, drive, or computer.

### Music storage rules

- Store music under Artist / Album / Track.
- Copy imported files into the managed library.
- Never move or delete the original source files.
- Preserve original audio data.
- Support Unicode filenames.
- Sanitize Windows-invalid filenames safely.
- Handle filename collisions without overwriting unrelated tracks.
- Handle missing artist and album metadata using appropriate Unknown Artist and Unknown Album directories.
- Use file hashes for exact-file deduplication.
- Preserve different recordings, remasters, and album versions.
- Do not duplicate audio files merely because they appear in multiple playlists.

Metadata edits must apply only to managed library copies.

If editing metadata changes a managed file path, update all affected playlist references safely.

### Persistent data rules

The filesystem and playlist files are the authoritative data sources.

Any cache or search index must be disposable and rebuildable.

Do not make the music library dependent on a proprietary database.

## 7. Playlist Format and Management

Use UTF-8 M3U8 files with relative paths.

Example:

```
#EXTM3U
../Music/Deep Purple/Burn/01 - Burn.mp3
../Music/LE SSERAFIM/ANTIFRAGILE/02 - ANTIFRAGILE.m4a
```

Paths must resolve relative to the actual playlist file location, including playlists inside subdirectories.

Support:

- Creating playlists
- Deleting playlists
- Renaming playlists
- Adding and removing tracks
- Drag-and-drop track reordering
- Preserving exact playlist order
- Importing existing playlists
- Multiple playlists referencing the same music file
- Repeated track entries where supported
- Playlist folders imported from iTunes

Removing a track from a playlist must not delete the underlying music file.

Deleting a track from the entire music library requires confirmation and must update affected playlists.

Do not implement dynamic smart playlist rules in V1.

Imported smart playlists may be represented as static snapshots of their current contents.

## 8. iTunes Library Import

Direct import of existing iTunes ITL libraries is a mandatory feature.

Also support iTunes XML library import as an alternative.

Investigate the actual iTunes version installed on this computer before selecting an ITL parsing implementation.

The importer must extract and preserve:

- Track identity
- Original file location
- Track title
- Artist
- Album
- Track number
- Disc number
- Playlist names
- Playlist hierarchy
- Playlist membership
- Exact stored playlist order
- Repeated playlist entries
- Shared tracks across multiple playlists

Allow importing the entire library or selected playlists.

Do not assume that all music files are located inside the iTunes Media directory.

Handle music stored on different drives and directories.

Handle Unicode paths and correctly decode file URLs.

Copy compatible music files into the new independent library and generate corresponding relative-path M3U8 playlists.

Do not modify the source ITL file or source music files.

If iTunes metadata differs from embedded audio metadata, preserve the relevant iTunes metadata in the managed copy where practical, without re-encoding audio.

Clearly distinguish stored playlist order from temporary UI sorting order. Investigate and validate how the installed iTunes version represents these states.

Do not claim exact order preservation until verified against real test data.

Skip and report:

- Missing source files
- Unsupported audio formats
- DRM-protected tracks
- Cloud-only tracks
- Unsupported playlist types

Generate a concise import report showing successful imports, skipped items, errors, and any ordering or metadata limitations.

Do not silently lose tracks or playlist entries.

### Research starting points

Investigate the following projects and documentation:

- https://github.com/nova77/musicdb_parser
- https://pypi.org/project/pytuneslib/
- https://home.vollink.com/gary/playlister/ituneslib.html
- https://github.com/dhowden/itl

These are research leads, not pre-approved dependencies.

Verify that each resource exists, inspect its actual implementation, confirm its license, and determine its compatibility with the installed iTunes version.

Prefer reusing or porting the necessary proven parsing logic over reverse-engineering everything from scratch.

The final application must not require Python.

Also investigate whether the existing iTunes COM automation interface can provide an additional reliable read-only import mechanism or validation reference.

Do not make COM automation the only import method. Direct ITL import remains a product requirement.

## 9. Supported Music Formats

Support:

- MP3
- AAC in device-compatible containers and encoding configurations

Validate actual device compatibility instead of relying only on filename extensions.

Do not implement user music transcoding, except the sync conversion below.

Do not bundle FFmpeg.

Do not implement audio format conversion workflows.

If a track is incompatible, report it and allow the user to convert it externally using software such as foobar2000.

Sync conversion (added at the owner's request after v1.0): like iTunes, each shuffle has a setting "Convert higher bit rate songs to 128, 192 or 256 kbps AAC", off by default. When it is on, supported songs above the chosen rate are written to the shuffle as AAC-LC in M4A, encoded by the AAC encoder that ships with Windows (Media Foundation). Only the device copy is converted; library and source files never change. It does not convert unsupported formats, add codecs or bundle an encoder.

Never attempt to bypass DRM.

VoiceOver-specific audio generation and formatting are separate from user music transcoding and remain required.

## 10. Basic Desktop Music Playback

Provide only:

- Play
- Pause
- Playback progress
- Seeking through a progress slider
- Current track information

Prefer existing Windows multimedia APIs, such as Media Foundation, after verifying support on the target Windows version.

Do not implement:

- Equalizers
- DSP effects
- Streaming
- Lyrics
- Recommendations
- Visualizers
- Advanced playback queues
- A full-featured music player

Release playback resources when they are no longer needed.

## 11. Fourth-Generation iPod Shuffle Support

The only mandatory device is the fourth-generation iPod shuffle released in 2010.

Do not expand scope to other iPod models.

Investigate and implement the required device-specific functionality:

- Device detection
- Device identification
- Capacity reporting
- Reading existing device contents
- Music file placement
- Database parsing
- Database generation
- Playlist representation
- Playlist ordering
- Track identifiers
- VoiceOver associations
- Required checksums and integrity fields
- Safe device ejection

### Research starting points

- https://github.com/nims11/IPod-Shuffle-4g
- https://github.com/arthuraltino/ipod
- https://github.com/fadingred/libgpod
- https://github.com/nims11/IPod-Shuffle-4g/blob/master/docs/iTunesSD3gen.md

Verify the actual repositories, documentation, implementation completeness, supported device models, and licenses.

Prefer porting the relevant existing implementation into C++ rather than developing a new database format implementation without references.

Do not assume that all iPod generations use identical database formats.

Do not assume that an existing project correctly implements every fourth-generation feature.

Validate against actual device fixtures and iTunes-generated data.

## 12. Apple VoiceOver — Mandatory Original Apple Voice

This is a strict product requirement.

The application must use the original Apple VoiceOver voice for iPod shuffle.

Do not substitute:

- Windows SAPI voices
- Microsoft neural voices
- Edge TTS
- Google TTS
- Open-source speech engines
- AI-generated imitations

Investigate the Apple VoiceOver Kit and other relevant Apple components already installed on the target computer.

Determine:

- Installed component versions
- Available executables and libraries
- Supported invocation interfaces
- Available languages
- Required runtime dependencies
- Whether independent invocation is possible
- Whether the component can operate without launching iTunes
- Required output audio format
- Device-side filename conventions
- Track and playlist ID associations
- Existing system announcement handling
- Licensing and redistribution restrictions

Use existing installed Apple components where technically and legally appropriate.

Redistribute proprietary Apple binaries only as the owner approved for the v1.0 release (see below).

Support:

- Track title announcements
- Artist announcements
- Playlist name announcements
- Automatic language selection where supported by the original Apple engine
- Manual language selection where supported
- Preservation of existing system and battery announcements

Cache generated VoiceOver files and regenerate them only when relevant content or voice settings change.

If the original Apple VoiceOver engine cannot be invoked independently, stop and report the blocker.

Do not silently replace it with another speech engine.

### Loading, detection and portable deployment

Startup and non-VoiceOver features must not detect, scan or load the kit. Detect and load it only when a new announcement must be generated; a valid cached clip needs no engine. After a successful load, reuse the DLL handle and engine instance within the process.

Locate the kit in this order, without scanning disks:

1. The portable `VoiceOver` folder next to the executable.
2. Installation records in the Windows registry.
3. Known default install folders.
4. A location the user chose earlier.

Accept a location only after its dependencies, required exports, language resources and engine initialization all check out. A file's presence is not enough. Portable paths are relative to the executable's folder.

When a needed kit is unavailable, show a modal dialog in the application's visual style. It offers to run the official installer placed in the program folder (**Install now**) or to cancel (**Close and install myself**). Install only after that click, never download in the background, and re-detect afterwards to continue the task without a restart. Report a failed installation clearly. Cancelling stops only the task that needed VoiceOver, does not prompt again until the user starts another such task, and never syncs with announcements silently skipped.

The portable folder is the preferred deployment and the installer is the fallback. Copying the whole application folder to a PC without iTunes, Apple Devices or the VoiceOver Kit must allow original Apple announcements without administrator rights, registry entries, Apple services or system-wide installation. Do not modify Apple components. Detection, loading, installer waits and generation run off the GUI thread.

The owner approved one complete portable release: `dist/iPodManager` and `dist/iPodManager-v1.0.zip` contain the portable runtime with its dependencies and language resources (`VoiceOver/`) and Apple's official VoiceOver Kit installer (`VoiceOver/Installer/iPodVoiceOver64.msi`). The official installer is committed under `third_party/apple-voiceover-kit/`; the runtime DLLs are not committed and are staged from Apple components on the build PC. There is no separate personal or public package. Their size is counted separately from the 5 MB application target. Apple's installer requires administrator rights and an installed iTunes, so on a PC without iTunes the bundled portable runtime is what provides the voice.

The implementation, layout and verification are described in README.md and HANDOFF.md.

Do not claim that the original Apple voice requirement has been satisfied until the generated announcements have been verified.

## 13. Synchronization Behavior

The main device interface must reproduce the classic iTunes selected-playlist synchronization workflow.

The user selects one or more playlists and clicks Apply & Sync.

The desired device contents are derived from the selected playlists.

Synchronization must be incremental:

- Copy newly required tracks.
- Reuse unchanged tracks already present.
- Preserve shared tracks referenced by multiple selected playlists.
- Remove tracks no longer required by any selected playlist.
- Update playlist membership and order.
- Generate or reuse required VoiceOver files.
- Update the device databases.
- Preserve unrelated device files and system resources.

Do not perform a full device rebuild on every synchronization unless technically necessary and explicitly justified.

Before synchronization, display:

- Number of tracks to add
- Number of tracks to remove
- Number of tracks to update
- Selected playlists
- Estimated final storage usage
- Any incompatible or missing tracks

If capacity is insufficient, block synchronization and explain the problem.

Do not automatically remove arbitrary tracks or compress music to make it fit.

Synchronization must be manually initiated.

Do not automatically synchronize when the device is connected.

### First-time device adoption

When connecting an iPod containing an existing iTunes-managed library:

- Inspect it without writing.
- Identify existing music and playlists.
- Offer to import existing compatible contents into the managed library.
- Keep on the computer only the device files a sync needs for its own recovery. The owner replaced the complete device backup with this incremental transaction on 17 December 2026.
- Clearly explain any data that cannot be preserved.
- Apply & Sync is the owner's approval to write; it opens no confirmation window (owner decision, 17 December 2026).

Do not erase existing device contents simply because they are not recognized.

## 14. Device Write Safety

Device safety is mandatory.

Use a staged synchronization plan:

1. Inspect current device state.
2. Calculate desired device state.
3. Validate all required files.
4. Check available storage.
5. Save on the computer the device files the commit sequence replaces, or deletes before the new databases are written.
6. Prepare new database and VoiceOver files in an isolated staging directory.
7. Validate generated files.
8. Start writing when the owner clicks Apply & Sync.
9. Apply changes using a carefully designed commit sequence.
10. Verify each transfer's length and the staged databases; audio is not read back.
11. Report success or failure.

Owner decision, 17 December 2026: the device side of a sync works from the Apple databases, file attributes and the local library's metadata. It does not scan the whole device, hash device files, keep a complete device backup, or audit device contents. Content hashes and integrity checks belong to the local library.

Do not assume that FAT filesystem operations provide full transactional guarantees.

Investigate appropriate write ordering, flushing, temporary files, database replacement, interruption recovery, and rollback strategies.

Account for:

- Device disconnection
- Power loss
- Insufficient storage
- Locked files
- Failed file copies
- Database generation errors
- Partial synchronization
- Concurrent access by iTunes or another application

Do not delete files required by the previous valid database before a safe transition has been established.

Never test destructive failure scenarios on the owner's real iPod.

Use offline fixtures and simulated device directories first.

## 15. User Interface

Use a classic, clean, light-themed iTunes-inspired layout implemented with native Windows controls.

Support English and Simplified Chinese.

Do not implement a dark theme in V1.

### Main window layout

Left sidebar:

- Library
  - Songs
  - Artists
  - Albums
- Playlists
  - User-created playlists
  - Imported playlists
- Devices
  - Connected iPod shuffle

Main content area:

- Music table or playlist table
- Search field
- Sorting
- Track metadata
- Drag-and-drop support
- Playlist management

Device view:

- Device name
- Device model
- Capacity information
- Connected status
- List of playlists with checkboxes
- VoiceOver settings
- Storage usage bar
- Apply & Sync button
- Eject button

Playback area:

- Current track
- Play/Pause button
- Playback progress slider

Use native controls and minimal custom drawing.

Prioritize usability, responsiveness, and low resource consumption over animation or visual effects.

Do not spend time building a custom design system.

## 16. Development Workflow

Development must proceed through explicit phases.

Do not attempt to implement the entire application immediately.

### Phase 0 — Environment Inspection and Technical Feasibility

This is the only phase initially authorized.

Perform read-only inspection of the development environment.

Determine:

- Windows version and architecture
- Available compiler and build tools
- Existing iTunes version
- Existing iTunes library locations
- Existing Apple VoiceOver components
- Relevant Apple services and device access mechanisms
- Available Windows multimedia APIs
- Compatibility of existing open-source projects

If the iPod is connected, inspect it read-only.

If it is not connected, continue all research that does not require it.

Research the three mandatory technical feasibility areas:

1. Direct ITL import with reliable playlist order preservation.
2. Original Apple VoiceOver generation.
3. Fourth-generation iPod shuffle database and synchronization compatibility.

Create small isolated proof-of-concept programs where useful.

Use copied fixtures rather than original personal data.

Do not begin formal application implementation.

Do not install or modify system components without approval.

Produce a concise `FEASIBILITY_REPORT.md` containing:

- Actual environment findings
- Verified source references
- Relevant source code files and functions
- Licensing findings
- Recommended implementation approach for each subsystem
- Proof-of-concept results
- Remaining uncertainties
- Required user actions
- Any blocking technical limitations
- Expected dependency and binary size impact

Clearly distinguish:

- Verified by source inspection
- Verified by local execution
- Verified against copied device data
- Verified on actual hardware
- Not yet verified

Never invent successful test results.

If a mandatory feature cannot be implemented with the agreed constraints, present the blocker and available options.

Stop after completing Phase 0 and wait for explicit approval.

### Phase 1 — Core Device Engine

After approval:

- Implement device-independent database parsing and generation.
- Port relevant proven open-source logic.
- Establish offline device fixtures.
- Implement read-only device inspection.
- Implement database integrity tests.
- Validate playlist order and VoiceOver references.

No unauthorized physical device writes.

### Phase 2 — Music Library and iTunes Import

- Implement portable music storage.
- Implement M3U8 management.
- Implement metadata handling.
- Implement direct ITL import.
- Implement XML import.
- Implement import validation and reporting.
- Test Unicode paths, duplicates, missing files, and exact playlist ordering.

### Phase 3 — Synchronization and Apple VoiceOver

- Implement synchronization planning.
- Implement incremental file management.
- Integrate the verified original Apple VoiceOver engine.
- Implement staging, backup, and recovery.
- Validate against offline device fixtures.
- Request approval before the first real-device write.

### Phase 4 — Native Windows GUI

- Implement the classic iTunes-inspired interface.
- Connect the GUI to the tested core modules.
- Implement basic music playback.
- Implement English and Simplified Chinese localization.
- Implement device selection and synchronization controls.

### Phase 5 — Hardware Validation and Release

- Validate music playback on the actual iPod.
- Validate playlist selection and ordering.
- Validate original Apple VoiceOver announcements.
- Validate incremental synchronization.
- Validate safe ejection.
- Validate backup and recovery procedures.
- Verify that the existing iTunes installation remains unchanged and functional.
- Measure startup time, memory usage, CPU usage, and distribution size.
- Produce the portable release.

Stop at the end of each phase and provide a concise implementation and validation report before proceeding.

## 17. Project Documentation

Keep documentation minimal and practical.

Maintain:

- `PROJECT_SPEC.md`
- `AGENTS.md`
- `FEASIBILITY_REPORT.md`
- `README.md`

Additional technical documents are acceptable only when genuinely necessary.

Write source code, comments, and technical documentation in English.

The application UI must support both English and Simplified Chinese.

Maintain a Git repository with meaningful commits.

Do not commit personal music files, original iTunes libraries, device backups, proprietary Apple components, or personal information.

Configure `.gitignore` accordingly.

## 18. Acceptance Criteria

The project is successful only when:

- The original iTunes installation remains functional and unchanged.
- The application runs as a lightweight native Windows program.
- No browser or heavyweight application runtime is required.
- The music library can be moved between computers.
- ITL and XML imports preserve supported tracks and playlist order.
- Playlists can be created and edited independently.
- Basic desktop music playback works.
- Selected playlists synchronize correctly.
- Shared tracks do not consume duplicate device storage.
- Incremental synchronization works.
- The iPod plays synchronized music correctly.
- Playlist selection works on the iPod.
- Original Apple VoiceOver announcements work.
- Existing system announcements remain functional.
- Safe ejection works.
- No unsupported feature is silently substituted.
- No destructive device operation occurs without authorization.

## 19. Out of Scope

Do not implement:

- Apple Music streaming
- Online accounts
- Cloud synchronization
- User music transcoding, other than the sync conversion in section 9
- FFmpeg integration
- Dynamic smart playlists
- Music recommendations
- Lyrics downloading
- Online album artwork fetching
- Advanced audio processing
- Other iPod models
- Firmware modification
- Device restoration or factory reset
- Mobile applications
- macOS or Linux support
- Automatic software updates
- Background services
- Telemetry

## 20. Initial Instruction

Start with Phase 0 only.

First inspect the existing computer and project directory without modifying the system.

Then investigate the existing open-source implementations, installed iTunes environment, and Apple VoiceOver components.

Prioritize resolving all three mandatory technical uncertainties before committing to implementation details.

Do not ask me to manually collect information that you can safely inspect yourself.

Do not ask me to reconsider finalized product requirements.

Ask questions only when:

- A mandatory feature is technically blocked.
- A system modification requires permission.
- Access to a physical device requires my assistance.
- A potentially destructive action requires approval.
- An unavoidable architectural decision materially conflicts with the finalized requirements.

If the current directory is empty, initialize the project documentation and Git repository, but do not start full application development.

Complete the feasibility report and present the findings for review.

Preserving the existing working iTunes installation and the owner's iPod is the highest priority.

Begin now.