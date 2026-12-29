# SPDX-License-Identifier: GPL-3.0-or-later
<#
.SYNOPSIS
  Pack a Windows build into the release zip.

.DESCRIPTION
  Puts gvusb2-dshow.dll and gvusb2-capture.exe from a build folder together with
  install-windows.ps1, packaging\windows\README.txt, the licences and a
  SHA256SUMS.txt into a folder GV-USB2-Universal-<version>-windows-x64 and zips
  that folder. The version comes from CMakeLists.txt unless given.

.PARAMETER Build
  Folder holding gvusb2-dshow.dll and gvusb2-capture.exe (default: .\build).

.PARAMETER Out
  Folder for the zip (default: .\dist).

.PARAMETER Version
  Version in the names (default: project VERSION in CMakeLists.txt).

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\windows\package-windows.ps1 -Build build -Out dist
#>
param(
    [string]$Build = "build",
    [string]$Out = "dist",
    [string]$Version = ""
)

$ErrorActionPreference = "Stop"

$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
if (-not $Version) {
    $m = Select-String -Path (Join-Path $repo "CMakeLists.txt") -Pattern 'project\(GV-USB2-Universal VERSION ([0-9.]+)'
    if (-not $m) { throw "no project VERSION in CMakeLists.txt" }
    $Version = $m.Matches[0].Groups[1].Value
}
$name = "GV-USB2-Universal-$Version-windows-x64"
$src = (Resolve-Path $Build).Path
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$outDir = (Resolve-Path $Out).Path
$stage = Join-Path $outDir $name
$zip = "$stage.zip"
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
if (Test-Path $zip) { Remove-Item -Force $zip }
New-Item -ItemType Directory -Path $stage | Out-Null

foreach ($f in @("gvusb2-dshow.dll", "gvusb2-capture.exe")) {
    $p = Join-Path $src $f
    if (-not (Test-Path $p)) { throw "missing $f in $src (build first)" }
    Copy-Item $p $stage
}
Copy-Item (Join-Path $repo "scripts\windows\install-windows.ps1") $stage

# text files with Windows line ends, so Notepad shows them right everywhere
$utf8 = New-Object System.Text.UTF8Encoding($false)
function Write-Text([string]$from, [string]$to, [hashtable]$replace = @{}) {
    $t = [IO.File]::ReadAllText($from)
    foreach ($k in $replace.Keys) { $t = $t.Replace($k, $replace[$k]) }
    $t = $t -replace "`r`n", "`n"
    # a title underlined with ==== keeps an underline as long as the title
    $t = [regex]::Replace($t, '^([^\n]+)\n=+\n', { param($m) $m.Groups[1].Value + "`n" + ('=' * $m.Groups[1].Value.Length) + "`n" })
    $t = $t -replace "`n", "`r`n"
    [IO.File]::WriteAllText((Join-Path $stage $to), $t, $utf8)
}
Write-Text (Join-Path $repo "packaging\windows\README.txt") "README.txt" @{ "@VERSION@" = $Version }
Write-Text (Join-Path $repo "LICENSE") "LICENSE.txt"
Write-Text (Join-Path $repo "packaging\windows\COPYING.libusb") "LICENSE-libusb.txt"

$sums = Get-ChildItem $stage -File | Sort-Object Name | ForEach-Object {
    "{0}  {1}" -f (Get-FileHash -Algorithm SHA256 $_.FullName).Hash.ToLower(), $_.Name
}
[IO.File]::WriteAllText((Join-Path $stage "SHA256SUMS.txt"), (($sums -join "`r`n") + "`r`n"), $utf8)

Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::CreateFromDirectory($stage, $zip, [IO.Compression.CompressionLevel]::Optimal, $true)
Write-Host "packed $zip"
Write-Host ("sha256 {0}" -f (Get-FileHash -Algorithm SHA256 $zip).Hash.ToLower())