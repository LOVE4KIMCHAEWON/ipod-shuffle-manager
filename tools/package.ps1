# Builds the v1.1 portable release:
#   dist\iPodManager\           ready-to-run folder
#   dist\iPodManager-v1.1.zip   the same folder as a ZIP
# Configures and builds a Release tree in build\release with the project-local LLVM-MinGW,
# strips the executable, and adds the portable Apple VoiceOver runtime, Apple's official
# VoiceOver Kit installer, the user README and empty library folders.
# The runtime comes from -VoiceOver (default .phase0\vo-kit\VoiceOver); when that folder is
# missing it is copied read-only from the kit installed with iTunes by
# tools\make_portable_voiceover.ps1. Nothing outside the project changes.
# dist\iPodManager is replaced only when it holds nothing but files this script writes, so
# a library someone keeps there is never deleted or overwritten.
# Usage: powershell -NoProfile -File tools\package.ps1 [-Build build\release] [-Dist dist] [-VoiceOver <folder>]
param(
    [string]$Build = 'build/release',
    [string]$Dist = 'dist',
    [string]$VoiceOver = '.phase0/vo-kit/VoiceOver'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$Build = [IO.Path]::GetFullPath((Join-Path $root $Build))
$Dist = [IO.Path]::GetFullPath((Join-Path $root $Dist))
$VoiceOver = [IO.Path]::GetFullPath((Join-Path $root $VoiceOver))
$compiler = Join-Path $root '.phase0/voiceover-tools/compiler/llvm-mingw-20261202-msvcrt-x86_64/bin'
$cmake = Join-Path $root '.phase0/app-tools/cmake-3.31.12-windows-x86_64/bin/cmake.exe'
$ninja = Join-Path $root '.phase0/app-tools/ninja/ninja.exe'
$installerHash = 'e473e633e16dcc2a1ce532f7af63d1b4a8b57bd2fcd063e21fbb92005cff357c'
$version = '1.1'

# $publisher is a pattern for the signer certificate subject.
function Assert-Signed([string]$file, [string]$publisher) {
    $signature = Get-AuthenticodeSignature $file
    if ($signature.Status -ne 'Valid') { throw "$file does not have a valid signature" }
    if ($signature.SignerCertificate.Subject -notmatch $publisher) { throw "$file is not signed by $publisher" }
}

function Get-Size([string]$path) {
    if (Test-Path $path -PathType Leaf) { return (Get-Item $path).Length }
    return [int64](Get-ChildItem $path -Recurse -File | Measure-Object -Sum Length).Sum
}

# Release build outside the development tree.
$env:PATH = "$compiler;$env:PATH"
if (-not (Test-Path (Join-Path $Build 'CMakeCache.txt'))) {
    # CMake reads backslashes in these values as escapes.
    $tools = $compiler.Replace('\', '/')
    & $cmake -S $root -B $Build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF "-DCMAKE_MAKE_PROGRAM=$($ninja.Replace('\', '/'))" `
        "-DCMAKE_C_COMPILER=$tools/clang.exe" "-DCMAKE_CXX_COMPILER=$tools/clang++.exe" "-DCMAKE_RC_COMPILER=$tools/windres.exe"
    if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed' }
}
& $cmake --build $Build --target iPodManager
if ($LASTEXITCODE -ne 0) { throw 'The Release build failed' }
$exe = Join-Path $Build 'iPodManager.exe'

# The portable VoiceOver runtime: the measured Apple closure, the app-local Visual C++
# runtime and CoreFoundation's Unicode tables.
$apple = 'iPodVoiceOver.dll', 'CoreFoundation.dll', 'ASL.dll', 'objc.dll', 'libdispatch.dll', 'libicuuc.dll', 'libicuin.dll', 'icudt62.dll'
$microsoft = 'vcruntime140.dll', 'msvcp140.dll'
if (-not (Test-Path (Join-Path $VoiceOver 'iPodVoiceOver.dll'))) {
    & powershell -NoProfile -File (Join-Path $PSScriptRoot 'make_portable_voiceover.ps1') $VoiceOver
    if ($LASTEXITCODE -ne 0) { throw 'Could not copy the installed VoiceOver Kit' }
}
foreach ($name in $apple) { Assert-Signed (Join-Path $VoiceOver $name) '^CN=Apple Inc\.,' }
# Copies from System32 carry a Windows catalog signature.
foreach ($name in $microsoft) { Assert-Signed (Join-Path $VoiceOver $name) 'O=Microsoft Corporation,' }
$engineVersion = (Get-Item (Join-Path $VoiceOver 'iPodVoiceOver.dll')).VersionInfo.FileVersion
if ($engineVersion -ne '1.43.128.3') { throw "iPodVoiceOver.dll $engineVersion is not the verified 1.43.128.3" }
if (-not (Test-Path (Join-Path $VoiceOver 'CoreFoundation.resources\CFCharacterSetBitmaps.bitmap'))) { throw 'CoreFoundation.resources is missing' }

$installer = Join-Path $root 'third_party/apple-voiceover-kit/iPodVoiceOver64.msi'
Assert-Signed $installer '^CN=Apple Inc\.,'
if ((Get-FileHash -Algorithm SHA256 $installer).Hash.ToLowerInvariant() -ne $installerHash) { throw 'The VoiceOver Kit installer is not the recorded file' }

# Replace dist\iPodManager only when it holds nothing but this script's own output.
$app = Join-Path $Dist 'iPodManager'
if (Test-Path $app) {
    $shipped = 'iPodManager.exe', 'README.md', 'THIRD_PARTY_NOTICES.txt', 'VoiceOver', 'Library'
    $foreign = @(Get-ChildItem -Force $app | Where-Object { $shipped -notcontains $_.Name })
    $music = @(Get-ChildItem -Force -Recurse -File (Join-Path $app 'Library') -ErrorAction SilentlyContinue)
    if ($foreign.Count -or $music.Count) {
        throw "$app contains files from use (settings, library, backups or cache). Move them elsewhere before packaging."
    }
    Remove-Item -Recurse -Force $app
}
New-Item -ItemType Directory -Force -Path $app | Out-Null

Copy-Item $exe (Join-Path $app 'iPodManager.exe')
& (Join-Path $compiler 'llvm-strip.exe') --strip-all (Join-Path $app 'iPodManager.exe')
if ($LASTEXITCODE -ne 0) { throw 'llvm-strip failed' }
Copy-Item (Join-Path $root 'tools/release/README.md') (Join-Path $app 'README.md')

$notices = New-Object System.Text.StringBuilder
[void]$notices.Append("iPod Manager third-party notices`r`n")
foreach ($name in 'miniz', 'json', 'pytuneslib') {
    $license = (Get-Content -Raw -Encoding UTF8 (Join-Path $root "third_party/$name/LICENSE")) -replace "`r?`n", "`r`n"
    [void]$notices.Append("`r`n$name`r`n").Append($license.TrimEnd()).Append("`r`n")
}
$utf8 = New-Object Text.UTF8Encoding $false
[IO.File]::WriteAllText((Join-Path $app 'THIRD_PARTY_NOTICES.txt'), $notices.ToString(), $utf8)

$voice = Join-Path $app 'VoiceOver'
New-Item -ItemType Directory -Force -Path (Join-Path $voice 'Installer') | Out-Null
foreach ($name in $apple + $microsoft + 'MANIFEST.txt') {
    if (Test-Path (Join-Path $VoiceOver $name)) { Copy-Item (Join-Path $VoiceOver $name) $voice }
}
Copy-Item -Recurse (Join-Path $VoiceOver 'CoreFoundation.resources') $voice
Copy-Item $installer (Join-Path $voice 'Installer')
$note = @'
Apple VoiceOver (portable)

iPod Manager loads the original Apple VoiceOver speech engine from this folder the first time
a sync needs a new announcement. Nothing here is installed or registered. Keep this folder
next to iPodManager.exe when you copy the program to another PC.

  iPodVoiceOver.dll       Apple VoiceOver Kit 1.43.128.3 speech engine and voices
  CoreFoundation.dll, ASL.dll, objc.dll, libdispatch.dll, libicuuc.dll, libicuin.dll,
  icudt62.dll, CoreFoundation.resources\
                          Apple support libraries the engine needs (from iTunes 12.13)
  vcruntime140.dll, msvcp140.dll
                          Microsoft Visual C++ runtime used by the Apple libraries
  MANIFEST.txt            versions, sizes and SHA-256 of the files above
  Installer\iPodVoiceOver64.msi
                          Apple's official VoiceOver Kit installer. iPod Manager runs it only
                          when this folder is unusable and you click Install now. It requires
                          iTunes and administrator rights and installs only iPodVoiceOver.dll.
'@
[IO.File]::WriteAllText((Join-Path $voice 'README.txt'), ($note -replace "`r?`n", "`r`n"), $utf8)
foreach ($folder in 'Library\Music', 'Library\Playlists', 'Library\VoiceOver') {
    New-Item -ItemType Directory -Force -Path (Join-Path $app $folder) | Out-Null
}

$zip = Join-Path $Dist "iPodManager-v$version.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
Add-Type -AssemblyName System.IO.Compression.FileSystem
# Entries are written one by one: ZipFile.CreateFromDirectory on .NET Framework stores
# backslashes, which the ZIP format does not allow as separators.
$archive = [IO.Compression.ZipFile]::Open($zip, 'Create')
try {
    foreach ($item in Get-ChildItem -Recurse -Force $app) {
        $name = 'iPodManager/' + $item.FullName.Substring($app.Length + 1).Replace('\', '/')
        if ($item.PSIsContainer) {
            if (-not (Get-ChildItem -Force $item.FullName)) { [void]$archive.CreateEntry("$name/") }
        } else {
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $item.FullName, $name, 'Optimal')
        }
    }
} finally { $archive.Dispose() }

$runtime = (Get-Size $voice) - (Get-Size (Join-Path $voice 'Installer'))
'Release folder: {0}' -f $app
'  iPodManager.exe          {0,13:N0} bytes  SHA-256 {1}' -f (Get-Size (Join-Path $app 'iPodManager.exe')), (Get-FileHash -Algorithm SHA256 (Join-Path $app 'iPodManager.exe')).Hash.ToLowerInvariant()
'  VoiceOver runtime        {0,13:N0} bytes' -f $runtime
'  VoiceOver installer      {0,13:N0} bytes' -f (Get-Size (Join-Path $voice 'Installer'))
'  Whole folder             {0,13:N0} bytes' -f (Get-Size $app)
'{0}  {1,13:N0} bytes  SHA-256 {2}' -f (Split-Path -Leaf $zip), (Get-Size $zip), (Get-FileHash -Algorithm SHA256 $zip).Hash.ToLowerInvariant()
