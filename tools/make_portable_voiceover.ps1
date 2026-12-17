# Copies the original Apple VoiceOver Kit and the files it loads into a portable
# "VoiceOver" folder, for use next to iPodManager.exe on a PC without iTunes.
# Reads the installed files only; nothing on this PC is changed. The output contains
# proprietary Apple files and Microsoft runtime DLLs: keep it out of Git and do not
# publish it.
# Usage: powershell -NoProfile -File tools/make_portable_voiceover.ps1 <output VoiceOver folder> [-Source <kit folder>]
param(
    [Parameter(Mandatory = $true)][string]$Output,
    [string]$Source
)
$ErrorActionPreference = 'Stop'

if (-not $Source) {
    # The VoiceOver Kit's own Windows Installer entry, then the iTunes folder.
    $uninstall = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall'
    foreach ($key in Get-ChildItem $uninstall) {
        $p = Get-ItemProperty $key.PSPath
        if ($p.DisplayName -eq 'VoiceOver Kit' -and "$($p.Publisher)".StartsWith('Apple') -and $p.InstallLocation) {
            $Source = $p.InstallLocation; break
        }
    }
    if (-not $Source) { $Source = Join-Path $env:ProgramW6432 'iTunes' }
}
$Source = [IO.Path]::GetFullPath($Source)
$target = [IO.Path]::GetFullPath($Output)

# Import closure of iPodVoiceOver.dll 1.43.128.3, measured with llvm-readobj on iTunes 12.13.
$apple = 'iPodVoiceOver.dll', 'CoreFoundation.dll', 'ASL.dll', 'objc.dll', 'libdispatch.dll',
         'libicuuc.dll', 'libicuin.dll', 'icudt62.dll'
# Microsoft Visual C++ runtime imported by the Apple DLLs. Windows 10 and 11 do not include
# it, so it is deployed beside the DLLs (app-local deployment).
$runtime = 'vcruntime140.dll', 'msvcp140.dll'

foreach ($name in $apple) {
    if (-not (Test-Path (Join-Path $Source $name))) { throw "$name is missing from $Source" }
}
$version = (Get-Item (Join-Path $Source 'iPodVoiceOver.dll')).VersionInfo.FileVersion
if ($version -ne '1.43.128.3') { throw "iPodVoiceOver.dll $version is not the verified 1.43.128.3" }

New-Item -ItemType Directory -Force -Path $target | Out-Null
$manifest = @()
foreach ($name in $apple + $runtime) {
    $from = if ($apple -contains $name) { Join-Path $Source $name } else {
        $local = Join-Path $Source $name
        if (Test-Path $local) { $local } else { Join-Path $env:windir "System32\$name" }
    }
    if (-not (Test-Path $from)) { throw "$name was not found in $Source or System32" }
    $signature = Get-AuthenticodeSignature $from
    if ($signature.Status -ne 'Valid') { throw "$from does not have a valid signature" }
    Copy-Item -Force $from (Join-Path $target $name)
    $item = Get-Item (Join-Path $target $name)
    $manifest += '{0}  {1}  {2:N0} bytes  SHA-256 {3}  {4}' -f $name, $item.VersionInfo.FileVersion, $item.Length,
        (Get-FileHash -Algorithm SHA256 $item.FullName).Hash.ToLowerInvariant(), ($signature.SignerCertificate.Subject -replace ',.*$', '')
}
# CoreFoundation reads its Unicode tables from this folder beside the DLL the first time it
# processes text; without them synthesis crashes.
$resources = Join-Path $Source 'CoreFoundation.resources'
if (-not (Test-Path (Join-Path $resources 'CFCharacterSetBitmaps.bitmap'))) { throw "CoreFoundation.resources is missing from $Source" }
Copy-Item -Recurse -Force $resources $target
$manifest += 'CoreFoundation.resources\  {0} files  {1:N0} bytes' -f (Get-ChildItem -Recurse -File $resources).Count,
    (Get-ChildItem -Recurse -File $resources | Measure-Object -Sum Length).Sum
[IO.File]::WriteAllLines((Join-Path $target 'MANIFEST.txt'), [string[]]$manifest)
$total = (Get-ChildItem $target -Recurse -File | Measure-Object -Sum Length).Sum
"Portable VoiceOver folder: $target"
"Source: $Source"
$manifest
'Total: {0:N0} bytes' -f $total
