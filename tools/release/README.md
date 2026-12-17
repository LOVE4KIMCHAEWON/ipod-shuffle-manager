# iPod Manager 1.1

A small portable Windows program for the fourth-generation iPod shuffle (2010). It keeps your music library in this folder, manages playlists, syncs selected playlists to the shuffle with the original Apple VoiceOver announcements and ejects the device safely. It does not need iTunes or Apple Devices, installs nothing, and sends no data anywhere.

Requirements: Windows 10 or 11, 64-bit.

## Start

Run `iPodManager.exe`. There is no setup. The program keeps everything in this folder:

| Path | Contents |
|---|---|
| `Library\Music` | Your music, copied in as `Artist\Album\Track`. Original files are never moved or changed. |
| `Library\Playlists` | Playlists as UTF-8 `.m3u8` files with relative paths. |
| `Library\VoiceOver` | Generated announcements, reused until the text or voice changes. |
| `Backups` | Device backups made by earlier versions. This version writes none; after one sync with it, the folder can be deleted while the program is closed. |
| `Cache` | Converted songs, song details, import reports, the record of what each shuffle holds (`DeviceSync`), and the files an interrupted sync needs for recovery. While the program is closed and no sync waits for recovery it can be deleted; the next sync then reads song details and converts songs again. |
| `settings.json` | Language, window and sync settings (created on first start). |
| `VoiceOver` | The Apple VoiceOver speech engine, and its official installer in `VoiceOver\Installer`. |

**View** switches between English and Simplified Chinese.

## Import music

- **File → Import songs…** or **Import music folder…** copies MP3 and AAC (`.m4a`) files into the library. You can also drag files and folders onto the window or onto a playlist. Files already in the library are reused, not copied twice.
- **File → Import from iTunes…** reads an iTunes library (`.itl` or `.xml`) without changing it. Choose some playlists or the entire library. Folders, playlist order and repeated entries are kept. Protected, cloud-only, missing and unsupported songs are skipped and listed in the import report.
- **Device → Import from shuffle…** copies songs and playlists from a shuffle that iTunes managed.

Import does not convert audio. Convert other formats to MP3 or AAC first, for example with foobar2000.

## Playlists

- Click **+** next to **Playlists** to create a playlist or folder. Use the chevrons to fold the section or individual folders. Their state is saved in `settings.json`.
- Right-click a playlist to add music, add songs from the library, rename or delete it.
- Drag songs onto a playlist to add them. Drag rows inside a playlist to change their order. Select several rows with Ctrl or Shift.
- Ctrl-click or Shift-click playlist names to select several. The selection icon and **Select multiple playlists** menu command open the same selection mode. Use the right pane to review the selection, select or clear all, or delete the batch. Collapsed folders keep their selected playlists.
- Drag playlists to a folder or the **Playlists** heading to move them. The context menu also offers a destination chooser and moving up one level. Deleting a nonempty folder can lift its contents up one level or delete the playlists inside.
- When deleting songs from a playlist or deleting playlists, the default keeps the music files. If you choose to delete music shared with other playlists, the next dialog lets you keep all music, delete only unshared files, or delete all and clear the other references. Files are sent to the Windows Recycle Bin where supported. Reported failures are listed in `Cache/last-delete.txt`.
- **Edit → Track info…** (Ctrl+I) edits title, artist, album, track and disc number.

## Sync with the iPod shuffle

1. Close iTunes and Apple Devices, then connect the shuffle. It appears under **Devices**.
2. Select the shuffle. Tick the playlists to put on it, choose the VoiceOver setting and language, and whether to convert higher bit rate songs.
3. Click **Apply & Sync**. The sync starts at once; the status bar shows each step.
4. Click **Eject** before unplugging.

The storage bar under the shuffle follows the ticked playlists as you tick them. When they do not fit, it says how much space is missing, and Apply & Sync stops before writing anything.

The shuffle then holds exactly the ticked playlists. Songs shared by several playlists are stored once. Only changed songs and announcements are converted, generated and copied; a sync with no changes reads no songs and writes nothing.

Normally a sync copies the new files, then writes the new song database, then deletes the files the shuffle no longer needs. When the shuffle is nearly full and the new files only fit once the old ones are gone, the sync switches to the low-space order by itself: it deletes first, then copies the new files, and writes the song database last. A sync keeps on this PC, until it finishes, the files it replaces and, in the low-space order, the files it deletes. If a sync stops part way, the program puts those files back, or finishes the deletions when the new database was already written. After an unplugged shuffle, **Device → Recover interrupted sync…** does the same, and a new sync waits until then. A sync whose songs do not fit on the shuffle at all is refused.

To put a few songs on the shuffle without changing its playlists, select them and use **Device → Add selected songs to shuffle…**, or drag them onto the shuffle in the sidebar.

### Convert higher bit rate songs

**Convert higher bit rate songs to 128, 192 or 256 kbps AAC** is saved for each shuffle and is off by default. Off, the shuffle receives the library files unchanged. On, songs above the chosen bit rate are copied to the shuffle as AAC (`.m4a`) at that rate, and songs at or below it are copied unchanged. Only the copy on the shuffle is converted; the files in `Library\Music` are never changed.

- The AAC encoder built into Windows makes 128 or 192 kbps. With 256 kbps, new copies are made at 192 kbps, and 256 kbps copies already on the shuffle, for example from iTunes, are kept.
- A copy already on the shuffle is reused when it was made from the same song at the chosen setting. After a change of setting, copies are converted again and replace the old ones in place, so a nearly full shuffle can move to a lower bit rate.
- Copies are made at 44.1 kHz in the same layout as iTunes' AAC files. Copies made by versions before 17 December 2026 did not play on the shuffle. The next full sync converts them again and replaces them, and it also restores the correct length of songs kept on the shuffle.
- Conversion runs in the background with its progress in the status bar. **Cancel** stops it without writing to the shuffle; finished copies wait in `Cache\Converted` for the next sync.
- The storage figure counts songs not yet converted at their expected size. After converting, the sync checks the exact file sizes before writing.

## Apple VoiceOver

Announcements use the original Apple VoiceOver voice in this folder's `VoiceOver` folder. The engine is loaded only when a sync or a direct add needs a new announcement. Announcements that were made before are reused without loading it.

If the engine cannot be loaded (for example after the `VoiceOver` folder was removed), and no Apple VoiceOver Kit is installed on the PC, the program offers:

- **Install now** runs Apple's official installer from `VoiceOver\Installer`. Windows asks for administrator permission. Apple's installer only works on a PC that has iTunes, and installs only the speech engine.
- **Close and install myself** cancels that sync or add. Nothing is written to the iPod.

After **Install now** finishes, the program looks for the engine again and continues the same task.

On a PC without iTunes, restore the `VoiceOver` folder from the release ZIP instead. **Device → Apple VoiceOver Kit location…** can point to a kit elsewhere.

## Move to another computer

Close the program and copy this entire folder, for example to a USB drive or another PC. Music, playlists and their order, track information, VoiceOver announcements, converted songs, the shuffle records and settings come along. Paths are relative, so the drive letter, folder and user name do not matter, and the original iTunes library is not needed.

**File → Library location…** keeps the library in a different folder. A library outside this folder must be copied separately.
