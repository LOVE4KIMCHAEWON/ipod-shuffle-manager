# Apple VoiceOver Kit installer

`iPodVoiceOver64.msi` is Apple's unmodified installer for VoiceOver Kit 1.43.128.3 (product code `{703D47B8-2869-4A50-B988-BDE18772A474}`). The owner approved keeping it in this repository and in the release.

| Item | Value |
|---|---|
| Size | 29,958,144 bytes |
| SHA-256 | `e473e633e16dcc2a1ce532f7af63d1b4a8b57bd2fcd063e21fbb92005cff357c` |
| Signature | Authenticode, valid, signer Apple Inc., with a timestamp |
| Source | The development PC's Windows Installer cache, `C:\ProgramData\Apple\Installer Cache\iPodVoiceOver 1.43.128.3\`, where iTunes left it when it installed the kit (dated 6 March 2024). Copied read-only. |

Read from the MSI tables:

- It installs one file, `iPodVoiceOver.dll` (44,002,088 bytes), into `%ProgramFiles%\iTunes`.
- Its launch conditions require 64-bit Windows, administrator rights and an installed iTunes 10.5 or later.
- It uses iTunes' `CoreFoundation.dll` and related Apple libraries, which it does not contain.

`tools/package.ps1` copies it to `VoiceOver\Installer` in the release. iPod Manager runs it only after the user clicks **Install now**. The portable engine in the release's `VoiceOver` folder is the main deployment.
