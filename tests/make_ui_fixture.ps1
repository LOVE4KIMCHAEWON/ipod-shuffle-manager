# Builds a synthetic portable library for GUI screenshots and visual review.
# Usage: powershell -NoProfile -File tests/make_ui_fixture.ps1 <output-directory>
# The audio files are two silent MPEG frames extended as NTFS sparse files, so the
# library reports realistic sizes without using disk space. Nothing outside the
# output directory is touched.
param([Parameter(Mandatory = $true)][string]$Output)

$ErrorActionPreference = 'Stop'
Add-Type @'
using System;
using System.IO;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;
public static class SparseFile {
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool DeviceIoControl(SafeFileHandle h, uint code, IntPtr inBuf, uint inSize,
        IntPtr outBuf, uint outSize, out uint returned, IntPtr overlapped);
    public static void Write(string path, byte[] head, long length) {
        using (var stream = new FileStream(path, FileMode.Create, FileAccess.ReadWrite, FileShare.None)) {
            uint returned;
            if (!DeviceIoControl(stream.SafeFileHandle, 0x000900C4, IntPtr.Zero, 0, IntPtr.Zero, 0, out returned, IntPtr.Zero))
                throw new IOException("The fixture volume does not support sparse files");
            stream.Write(head, 0, head.Length);
            stream.SetLength(length);
        }
    }
}
'@

$root = [System.IO.Path]::GetFullPath($Output)
if (Test-Path $root) { throw "Choose a new fixture directory: $root already exists" }
$utf8 = New-Object System.Text.UTF8Encoding $false
$music = Join-Path $root 'Library\Music'
$lists = Join-Path $root 'Library\Playlists'
New-Item -ItemType Directory -Force -Path $music, $lists, (Join-Path $root 'Shuffle') | Out-Null

$frames = New-Object byte[] 834
foreach ($start in 0, 417) { $frames[$start] = 0xff; $frames[$start + 1] = 0xfb; $frames[$start + 2] = 0x90; $frames[$start + 3] = 0xc0 }

$words = 'Highway','Midnight','Silver','Burning','Electric','Velvet','Northern','Paper','Golden','Crystal','Distant',
         'Wild','Hollow','Neon','Morning','Winter','Ocean','Gravity','Echo','Shadow'
$nouns = 'Star','Rain','Heart','Road','Light','Sky','River','Dream','Fire','Garden','Signal','Mirror','Waves','Train','Moon'
$cjk = '晚风','星光','月亮','海边','慢慢','温柔','夜曲','回忆','微光','远方'
$script:serial = 0
function New-Title([bool]$chinese) {
    $script:serial++
    if ($chinese) { return $cjk[$script:serial % $cjk.Count] + $cjk[($script:serial * 7 + 3) % $cjk.Count] }
    return $words[($script:serial * 3) % $words.Count] + ' ' + $nouns[($script:serial * 5 + 1) % $nouns.Count]
}
function Get-Component([string]$value) { return ($value -replace '[<>:"/\\|?*]', '_').TrimEnd('. ') }

function New-Album([string]$artist, [string]$album, [int]$count, [bool]$chinese) {
    $folder = Join-Path (Join-Path $music (Get-Component $artist)) (Get-Component $album)
    New-Item -ItemType Directory -Force -Path $folder | Out-Null
    $created = @()
    for ($i = 1; $i -le $count; $i++) {
        $title = New-Title $chinese
        $name = '{0:D2} - {1}.mp3' -f $i, (Get-Component $title)
        $file = Join-Path $folder $name
        $bytes = 4200000 + (($script:serial * 7919) % 3600000)
        [SparseFile]::Write($file, $frames, $bytes)
        $tags = @{ tags = @{ title = $title; artist = $artist; album = $album; track = $i; disc = 1 } }
        [System.IO.File]::WriteAllText("$file.ipod.json", ($tags | ConvertTo-Json -Depth 4), $utf8)
        $created += $file.Substring($music.Length + 1).Replace('\', '/')
    }
    return ,$created
}

$hard = @()
foreach ($a in @(@('Deep Purple','Burn',8), @('Deep Purple','Machine Head',7), @('Led Zeppelin','IV',8),
                  @('AC/DC','Back in Black',10), @('Rainbow','Rising',6), @('Black Sabbath','Paranoid',8),
                  @('Whitesnake','Slip of the Tongue',10), @('Scorpions','Love at First Sting',9),
                  @('Judas Priest','British Steel',9), @('Uriah Heep','Demons and Wizards',11))) {
    $hard += New-Album $a[0] $a[1] $a[2] $false
}
$kpop = @()
foreach ($a in @(@('LE SSERAFIM','ANTIFRAGILE',5), @('LE SSERAFIM','UNFORGIVEN',13), @('NewJeans','Get Up',6),
                  @('IVE','I''ve IVE',11), @('aespa','MY WORLD',6), @('TWICE','Ready to Be',7),
                  @('Red Velvet','The ReVe Festival',8), @('BLACKPINK','BORN PINK',8))) {
    $kpop += New-Album $a[0] $a[1] $a[2] $false
}
$prog = @()
foreach ($a in @(@('Pink Floyd','Wish You Were Here',5), @('Yes','Close to the Edge',3), @('Genesis','Selling England by the Pound',8),
                  @('King Crimson','In the Court of the Crimson King',5), @('Rush','Moving Pictures',7))) {
    $prog += New-Album $a[0] $a[1] $a[2] $false
}
$sleep = @()
foreach ($a in @(@('陈绮贞','华丽的冒险',12), @('坂本龙一','async',9), @('Norah Jones','Come Away with Me',14))) {
    $sleep += New-Album $a[0] $a[1] $a[2] ($a[0] -eq '陈绮贞')
}
$daily = @()
for ($i = 0; $i -lt 42; $i++) {
    $pool = @($hard, $kpop, $prog, $sleep)[$i % 4]
    $daily += $pool[($i * 5) % $pool.Count]
}

function Write-Playlist([string]$name, [string[]]$entries) {
    $text = "#EXTM3U`n" + (($entries | ForEach-Object { "../Music/$_" }) -join "`n") + "`n"
    [System.IO.File]::WriteAllText((Join-Path $lists "$name.m3u8"), $text, $utf8)
}
Write-Playlist 'Hard Rock' $hard
Write-Playlist 'K-pop' $kpop
Write-Playlist 'Progressive Rock' $prog
Write-Playlist '睡前听' $sleep
Write-Playlist 'Daily Mix' $daily

$settings = @{ library = ''; uiLanguage = 'en'; voiceLanguage = ''; voiceEnabled = $true; itunesSource = '';
               selected = @('Hard Rock.m3u8', 'K-pop.m3u8', '睡前听.m3u8') }
[System.IO.File]::WriteAllText((Join-Path $root 'settings.json'), ($settings | ConvertTo-Json -Depth 3), $utf8)
"Fixture: $root"
"Tracks: $((Get-ChildItem -Recurse -Filter *.mp3 $music).Count)"
