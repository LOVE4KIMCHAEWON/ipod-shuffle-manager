# GUI review of the VoiceOver Kit flow on a small synthetic library and a simulated shuffle:
# no kit at startup, the missing-kit dialog without an installer, a direct add of songs with
# an installer that installs nothing, then a sync with an installer that installs the portable
# kit and the resumed sync.
# The registry and default install folders are excluded (--vo-no-system), so the installed
# kit on this PC is not used. Nothing outside the output folder is written, apart from the
# engine's own temporary files, which the review requires to stay in the library cache.
# Usage: powershell -NoProfile -File tests/voiceover_review.ps1 <iPodManagerGuiReview.exe> <staged VoiceOver folder> <output folder>
param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [Parameter(Mandatory = $true)][string]$Kit,
    [Parameter(Mandatory = $true)][string]$Output
)
$ErrorActionPreference = 'Stop'
$out = [IO.Path]::GetFullPath($Output)
if (Test-Path $out) { throw "Choose a new output folder: $out exists" }
$fixture = Join-Path $out 'fixture'
$music = Join-Path $fixture 'Library\Music'
$lists = Join-Path $fixture 'Library\Playlists'
New-Item -ItemType Directory -Force -Path $music, $lists, (Join-Path $fixture 'Shuffle') | Out-Null
$utf8 = New-Object System.Text.UTF8Encoding $false

# Forty silent MPEG-1 Layer III frames (128 kbit/s, 44.1 kHz): about one second.
$frame = New-Object byte[] 417
$frame[0] = 0xff; $frame[1] = 0xfb; $frame[2] = 0x90; $frame[3] = 0xc0
$audio = New-Object System.Collections.Generic.List[byte]
for ($i = 0; $i -lt 40; $i++) { $audio.AddRange($frame) }
$songs = @(@('Deep Purple', 'Burn', 'Burn'), @('陈绮贞', '华丽的冒险', '旅行的意义'), @('아이유', 'Palette', '밤편지'))
$entries = @()
$n = 0
foreach ($s in $songs) {
    $n++
    $folder = Join-Path (Join-Path $music $s[0]) $s[1]
    New-Item -ItemType Directory -Force -Path $folder | Out-Null
    $file = Join-Path $folder ('{0:D2} - {1}.mp3' -f $n, $s[2])
    # A different length per song keeps the files distinct after deduplication.
    $bytes = New-Object System.Collections.Generic.List[byte]
    $bytes.AddRange($audio)
    for ($i = 0; $i -lt $n; $i++) { $bytes.AddRange($frame) }
    [IO.File]::WriteAllBytes($file, $bytes.ToArray())
    $tags = @{ tags = @{ title = $s[2]; artist = $s[0]; album = $s[1]; track = $n; disc = 1 } }
    [IO.File]::WriteAllText("$file.ipod.json", ($tags | ConvertTo-Json -Depth 4), $utf8)
    $entries += '../Music/' + $file.Substring($music.Length + 1).Replace('\', '/')
}
[IO.File]::WriteAllText((Join-Path $lists 'VoiceOver Test.m3u8'), "#EXTM3U`n" + ($entries -join "`n") + "`n", $utf8)
$settings = @{ library = ''; uiLanguage = 'zh'; voiceLanguage = ''; voiceEnabled = $true; itunesSource = ''; selected = @('VoiceOver Test.m3u8') }
[IO.File]::WriteAllText((Join-Path $fixture 'settings.json'), ($settings | ConvertTo-Json -Depth 3), $utf8)

function Get-EngineTemp { Get-ChildItem ([IO.Path]::GetTempPath()) -Directory -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -match '^\d+$' -and (Test-Path (Join-Path $_.FullName 'conditioner')) } | ForEach-Object Name }
$tempBefore = @(Get-EngineTemp)

$review = Join-Path $out 'review'
New-Item -ItemType Directory -Force -Path $review | Out-Null
$arguments = @('--root', "`"$fixture`"", '--simulate', "`"$fixture\Shuffle`"", '--voice-review', "`"$review`"",
               '--vo-root', "`"$out\portable`"", '--vo-kit', "`"$([IO.Path]::GetFullPath($Kit))`"", '--vo-no-system', '--size', '960', '660')
$process = Start-Process -FilePath $Exe -ArgumentList $arguments -PassThru
if (-not $process.WaitForExit(300000)) { $process.Kill(); throw 'The VoiceOver review timed out' }
$tempAfter = @(Get-EngineTemp)
$newTemp = @($tempAfter | Where-Object { $tempBefore -notcontains $_ })

Add-Type -AssemblyName System.Drawing
foreach ($bmp in Get-ChildItem $review -Filter *.bmp) {
    $image = [Drawing.Image]::FromFile($bmp.FullName)
    $image.Save([IO.Path]::ChangeExtension($bmp.FullName, '.png'), [Drawing.Imaging.ImageFormat]::Png)
    $image.Dispose(); Remove-Item $bmp.FullName
}
"Exit code: $($process.ExitCode)"
if (Test-Path "$review\error.txt") { 'Error: ' + (Get-Content -Raw "$review\error.txt") }
foreach ($name in 'voice.txt', 'sync.txt') { if (Test-Path "$review\$name") { "== $name"; Get-Content "$review\$name" } }
"New engine folders in %TEMP%: $($newTemp.Count)"
Get-ChildItem $review -Filter *.png | ForEach-Object Name
if ($process.ExitCode -ne 0 -or $newTemp.Count -ne 0 -or -not (Test-Path "$review\voice.txt")) { exit 1 }
