# GUI stress test on a synthetic library: builds the library (tiny silent MP3s with sidecar
# tags, nested playlists) and runs iPodManagerGuiReview --stress on it with a simulated shuffle.
# Nothing outside the output folder is written. The window is placed topmost while the test
# runs because the stale-pixel check reads the screen.
# Usage: powershell -NoProfile -File tests/gui_stress.ps1 <iPodManagerGuiReview.exe> <output folder> [-Songs 10000] [-Minutes 5]
#        [-Library <fixture folder of an earlier run>] [-LegacyPaint] [-PrepareOnly]
param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [Parameter(Mandatory = $true)][string]$Output,
    [int]$Songs = 1000,
    [double]$Minutes = 5,
    [string]$Library = '',
    [switch]$LegacyPaint,
    [switch]$ResizeOnly,
    [switch]$PrepareOnly
)
$ErrorActionPreference = 'Stop'
$out = [IO.Path]::GetFullPath($Output)
if (Test-Path $out) { throw "Choose a new output folder: $out exists" }
New-Item -ItemType Directory -Force -Path $out | Out-Null
$utf8 = New-Object System.Text.UTF8Encoding $false

# A library can be reused between runs: -Library names a folder made by an earlier run.
$fixture = if ($Library) { [IO.Path]::GetFullPath($Library) } else { Join-Path $out 'fixture' }
if (-not (Test-Path (Join-Path $fixture 'settings.json'))) {
    $music = Join-Path $fixture 'Library\Music'
    $lists = Join-Path $fixture 'Library\Playlists'
    New-Item -ItemType Directory -Force -Path $music, $lists, (Join-Path $fixture 'Shuffle') | Out-Null
    $frame = New-Object byte[] 417
    $frame[0] = 0xff; $frame[1] = 0xfb; $frame[2] = 0x90; $frame[3] = 0xc0
    $audio = New-Object System.Collections.Generic.List[byte]
    for ($i = 0; $i -lt 8; $i++) { $audio.AddRange($frame) }
    $bytes = $audio.ToArray()
    $words = @('Silver', 'Night', 'River', 'Glass', 'Morning', 'Echo', 'Paper', 'Velvet', 'Harbor', 'Static',
               '星空', '旅行', '夏天', '月光', '海边', '夜曲', '사랑', '바다', '봄날', 'さくら', '夜明け', '風')
    function Name([int]$seed, [int]$count) {
        $parts = for ($k = 0; $k -lt $count; $k++) { $words[($seed * 7 + $k * 13) % $words.Count] }
        ($parts -join ' ')
    }
    function Escape([string]$s) { $s.Replace('\', '\\').Replace('"', '\"') }
    $artists = [Math]::Max(5, [int]($Songs / 40))
    $entries = New-Object System.Collections.Generic.List[string]
    for ($n = 0; $n -lt $Songs; $n++) {
        $artistIndex = $n % $artists
        $albumIndex = [int]($n / 12)
        $artist = "Artist $artistIndex " + (Name $artistIndex 1)
        $album = "Album $albumIndex " + (Name ($albumIndex + 3) 2)
        $title = (Name ($n + 11) 3) + " $n"
        $folder = Join-Path (Join-Path $music ("a{0:D4}" -f $artistIndex)) ("b{0:D5}" -f $albumIndex)
        if (-not (Test-Path $folder)) { New-Item -ItemType Directory -Force -Path $folder | Out-Null }
        $file = Join-Path $folder ('{0:D5}.mp3' -f $n)
        [IO.File]::WriteAllBytes($file, $bytes)
        $track = ($n % 12) + 1
        $json = '{"tags":{"title":"' + (Escape $title) + '","artist":"' + (Escape $artist) + '","album":"' + (Escape $album) +
                '","track":' + $track + ',"disc":1}}'
        [IO.File]::WriteAllText("$file.ipod.json", $json, $utf8)
        $entries.Add($file.Substring($music.Length + 1).Replace('\', '/'))
    }
    # Twelve playlists from 20 songs to half the library, four of them in nested folders.
    $sizes = @(20, 50, 100, 200, 500, 1000, 2000, 5000)
    $made = @()
    for ($p = 0; $p -lt 12; $p++) {
        $size = [Math]::Min($Songs, $sizes[$p % $sizes.Count])
        $dir = if ($p -ge 8) { Join-Path $lists ("Folder {0}\Sub {1}" -f ($p % 2), $p) } else { $lists }
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        $depth = ($dir.Substring($lists.Length).Split('\', [StringSplitOptions]::RemoveEmptyEntries)).Count
        $prefix = ('../' * ($depth + 1)) + 'Music/'
        $lines = for ($k = 0; $k -lt $size; $k++) { $prefix + $entries[($k * 37 + $p * 101) % $Songs] }
        $name = "Playlist $p " + (Name $p 2) + '.m3u8'
        [IO.File]::WriteAllText((Join-Path $dir $name), "#EXTM3U`n" + ($lines -join "`n") + "`n", $utf8)
        if ($p -lt 3) { $made += $name }
    }
    $settings = @{ library = ''; uiLanguage = 'zh'; voiceLanguage = ''; voiceEnabled = $true; itunesSource = ''; selected = $made }
    [IO.File]::WriteAllText((Join-Path $fixture 'settings.json'), ($settings | ConvertTo-Json -Depth 3), $utf8)
}

if ($PrepareOnly) { "Library ready: $fixture"; exit 0 }
$report = Join-Path $out 'stress'
New-Item -ItemType Directory -Force -Path $report | Out-Null
$arguments = @('--root', "`"$fixture`"", '--simulate', "`"$fixture\Shuffle`"", '--stress', "`"$report`"",
               '--stress-minutes', "$Minutes", '--size', '1100', '720')
if ($LegacyPaint) { $arguments += '--legacy-paint' }
if ($ResizeOnly) { $arguments += '--resize-only' }
$started = Get-Date
$process = Start-Process -FilePath $Exe -ArgumentList $arguments -PassThru
if (-not $process.WaitForExit([int](($Minutes + 20) * 60000))) { $process.Kill(); throw 'The stress test timed out' }
"Exit code: $($process.ExitCode) after $([int]((Get-Date) - $started).TotalSeconds) s"
if (Test-Path "$report\error.txt") { 'Error: ' + (Get-Content -Raw -Encoding UTF8 "$report\error.txt") }
Add-Type -AssemblyName System.Drawing
foreach ($bmp in Get-ChildItem $report -Filter *.bmp) {
    $image = [Drawing.Image]::FromFile($bmp.FullName)
    $image.Save([IO.Path]::ChangeExtension($bmp.FullName, '.png'), [Drawing.Imaging.ImageFormat]::Png)
    $image.Dispose(); Remove-Item $bmp.FullName
}
# Contact sheets of the consecutive frames: one per page, in order, a quarter of full size.
foreach ($group in Get-ChildItem $report -Filter 'seq-*.png' | Group-Object { $_.Name.Split('-')[1] }) {
    $frames = @($group.Group | Sort-Object Name)
    $cell = 0.25; $columns = 4; $label = 22
    $first = [Drawing.Image]::FromFile($frames[0].FullName)
    $w = [int]($first.Width * $cell); $first.Dispose()
    $rows = [Math]::Ceiling($frames.Count / $columns)
    $heights = foreach ($f in $frames) { $i = [Drawing.Image]::FromFile($f.FullName); [int]($i.Height * $cell); $i.Dispose() }
    $h = ($heights | Measure-Object -Maximum).Maximum + $label
    $sheet = New-Object Drawing.Bitmap ($w * $columns + 8 * ($columns - 1)), ($h * $rows + 8 * ($rows - 1))
    $g = [Drawing.Graphics]::FromImage($sheet); $g.Clear([Drawing.Color]::FromArgb(60, 60, 60))
    $g.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $font = New-Object Drawing.Font 'Segoe UI', 10
    for ($k = 0; $k -lt $frames.Count; $k++) {
        $x = ($k % $columns) * ($w + 8); $y = [Math]::Floor($k / $columns) * ($h + 8)
        $i = [Drawing.Image]::FromFile($frames[$k].FullName)
        $g.DrawString($frames[$k].BaseName, $font, [Drawing.Brushes]::White, $x + 2, $y + 2)
        $g.DrawImage($i, $x, $y + $label, [int]($i.Width * $cell), [int]($i.Height * $cell)); $i.Dispose()
    }
    $g.Dispose(); $sheet.Save((Join-Path $report "sequence-$($group.Name).png"), [Drawing.Imaging.ImageFormat]::Png); $sheet.Dispose()
}if (Test-Path "$report\stress.txt") { Get-Content -Encoding UTF8 "$report\stress.txt" }
if ($process.ExitCode -ne 0) { exit 1 }
