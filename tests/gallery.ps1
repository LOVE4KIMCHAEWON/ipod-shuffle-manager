# Captures the GUI pages from the review build into PNG files for visual comparison.
# Usage: powershell -NoProfile -File tests/gallery.ps1 <review-exe> <fixture-root> <output-dir> [extra args...]
param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [Parameter(Mandatory = $true)][string]$Fixture,
    [Parameter(Mandatory = $true)][string]$Output,
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$Extra
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$Output = [System.IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $Output) { throw "Choose a new output folder: $Output exists" }
New-Item -ItemType Directory -Force -Path $Output | Out-Null
$arguments = @('--root', $Fixture, '--gallery', $Output, '--sim-capacity', '2016387072', '--sim-free', '816387072') + $Extra
if (Test-Path (Join-Path $Fixture 'Shuffle')) { $arguments += @('--simulate', (Join-Path $Fixture 'Shuffle')) }
$process = Start-Process -FilePath $Exe -ArgumentList ($arguments | ForEach-Object { '"' + $_ + '"' }) -PassThru
if (-not $process.WaitForExit(60000)) { $process.Kill(); throw 'The gallery run timed out' }
if (Test-Path (Join-Path $Output 'error.txt')) { throw (Get-Content -Raw (Join-Path $Output 'error.txt')) }
if ($process.ExitCode -ne 0) { throw "Gallery exited with status $($process.ExitCode)" }
Get-ChildItem $Output -Filter *.bmp | ForEach-Object {
    $image = [System.Drawing.Image]::FromFile($_.FullName)
    $image.Save([System.IO.Path]::ChangeExtension($_.FullName, '.png'), [System.Drawing.Imaging.ImageFormat]::Png)
    $image.Dispose()
    Remove-Item $_.FullName
}
Get-ChildItem $Output -Filter *.png | ForEach-Object { $_.Name }
