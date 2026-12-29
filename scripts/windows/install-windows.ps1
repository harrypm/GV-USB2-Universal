# SPDX-License-Identifier: GPL-3.0-or-later
<#
.SYNOPSIS
  Install, check or remove the GV-USB2 DirectShow capture filters on Windows.

.DESCRIPTION
  Copies gvusb2-dshow.dll and gvusb2-capture.exe from a build folder to
  %LOCALAPPDATA%\Programs\GV-USB2-Universal (per user, no admin), or to
  %ProgramFiles%\GV-USB2-Universal with -Machine (admin), and registers the
  two DirectShow devices "GV-USB2" (video; Composite and S-Video are its two
  inputs) and "GV-USB2 Audio". Then reports the USB driver on the stick's Interface 0
  (video: needs libusbK, WinUSB cannot start there) and Interface 2 (audio:
  libusbK or WinUSB): that binding is a one-time step done with Zadig (see
  docs/INSTALL-WINDOWS.md).

.PARAMETER Build
  Folder holding gvusb2-dshow.dll and gvusb2-capture.exe. Default: the folder
  this script is in when they are next to it (the release download), otherwise
  .\build.

.PARAMETER Machine
  Install for all users (run from an elevated PowerShell).

.PARAMETER Uninstall
  Unregister and remove the installed files.

.PARAMETER Check
  Only report: files, registration, USB driver binding. Changes nothing.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File .\install-windows.ps1
  In the folder extracted from the release zip.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts\windows\install-windows.ps1 -Build build
  From the top folder of the repository, after building.
#>
param(
    [string]$Build = "",
    [switch]$Machine,
    [switch]$Uninstall,
    [switch]$Check
)

$ErrorActionPreference = "Stop"

$dest = if ($Machine) { Join-Path $env:ProgramFiles "GV-USB2-Universal" }
        else { Join-Path $env:LOCALAPPDATA "Programs\GV-USB2-Universal" }
$scope = if ($Machine) { "machine" } else { "user" }
$dll = Join-Path $dest "gvusb2-dshow.dll"
$regsvr = Join-Path $env:SystemRoot "System32\regsvr32.exe"

function Test-Elevated {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    (New-Object Security.Principal.WindowsPrincipal $id).IsInRole(
        [Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Invoke-Regsvr([string]$mode) {
    # /n /i:<scope> calls DllInstall: the scope is explicit, not guessed
    $regArgs = @("/s", "/n", "/i:$scope")
    if ($mode -eq "unregister") { $regArgs = @("/s", "/u", "/n", "/i:$scope") }
    $p = Start-Process -FilePath $regsvr -ArgumentList ($regArgs + "`"$dll`"") -Wait -PassThru
    return $p.ExitCode
}

function Show-Registration {
    $root = if ($Machine) { "HKLM:\Software\Classes\CLSID" } else { "HKCU:\Software\Classes\CLSID" }
    $video = "{860BB310-5D01-11D0-BD3B-00A0C911CE86}"
    $audio = "{33D9A762-90C8-11D0-BD43-00A0C911CE86}"
    $inst = @(
        @("$video\Instance\{045009BC-8E03-494A-BC1A-7169E84DC60D}", "video"),
        @("$audio\Instance\{25D89FD6-6583-48B2-9DBA-5E81BA2B4681}", "audio"))
    foreach ($i in $inst) {
        $k = Join-Path $root $i[0]
        if (Test-Path $k) {
            $p = Get-ItemProperty $k
            Write-Host ("  registered: {0}{1}" -f $p.FriendlyName, $(if ($p.FilterData) { "" } else { " (no FilterData)" }))
        } else {
            Write-Host ("  NOT registered: {0} device" -f $i[1])
        }
    }
    # one device per input up to 2026-12-08: the S-Video one is gone after a
    # (re)registration with this version
    if (Test-Path (Join-Path $root "$video\Instance\{616DAB4B-4E50-43CE-87FE-9A03B5948D22}")) {
        Write-Host "  old device still registered: GV-USB2 S-Video (an older DLL registered it; install again)"
    }
    $chosen = (Get-ItemProperty "HKCU:\Software\GV-USB2-Universal" -ErrorAction SilentlyContinue).Input
    Write-Host ("  video input: {0}" -f $(if ($chosen -eq 1) { "S-Video" } else { "Composite" }))
    $srv = Join-Path $root "{045009BC-8E03-494A-BC1A-7169E84DC60D}\InprocServer32"
    if (Test-Path $srv) { Write-Host ("  filter DLL: {0}" -f (Get-ItemProperty $srv)."(default)") }
}

function Show-WinUsb {
    $devs = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue |
        Where-Object { $_.InstanceId -match '^USB\\VID_04BB&PID_0532' }
    if (-not $devs) {
        Write-Host "  GV-USB2 not plugged in (USB 04BB:0532 not present)"
        return
    }
    foreach ($mi in @(@("MI_00", "Interface 0 (video)"), @("MI_02", "Interface 2 (audio)"))) {
        $d = $devs | Where-Object { $_.InstanceId -match "&$($mi[0])\\" } | Select-Object -First 1
        if (-not $d) { Write-Host ("  {0}: not found" -f $mi[1]); continue }
        $props = Get-PnpDeviceProperty -InstanceId $d.InstanceId -ErrorAction SilentlyContinue `
                 -KeyName DEVPKEY_Device_Service, DEVPKEY_Device_ProblemCode
        $svc = ($props | Where-Object KeyName -eq DEVPKEY_Device_Service).Data
        $problem = ($props | Where-Object KeyName -eq DEVPKEY_Device_ProblemCode).Data
        if (-not $svc) {
            Write-Host ("  {0}: NO DRIVER - install libusbK with Zadig (docs/INSTALL-WINDOWS.md)" -f $mi[1])
        } elseif ($svc -notin @("libusbK", "WinUSB")) {
            Write-Host ("  {0}: driver '{1}' - the filters need libusbK here (Zadig)" -f $mi[1], $svc)
        } elseif ($problem -and $problem -ne 0) {
            # code 10 + WinUSB on Interface 0: its default setting declares an
            # interrupt endpoint with wMaxPacketSize 0 and WinUSB refuses to start
            Write-Host ("  {0}: {1} is bound but CANNOT START (Device Manager code {2}) - use libusbK in Zadig" `
                        -f $mi[1], $svc, $problem)
        } else {
            Write-Host ("  {0}: {1} - ok" -f $mi[1], $svc)
        }
    }
}

if ($Machine -and -not $Check -and -not (Test-Elevated)) {
    throw "-Machine needs an elevated PowerShell (Run as administrator)."
}

if ($Check) {
    Write-Host "GV-USB2 install check ($scope scope, $dest)"
    foreach ($f in @("gvusb2-dshow.dll", "gvusb2-capture.exe")) {
        $p = Join-Path $dest $f
        Write-Host ("  {0}: {1}" -f $f, $(if (Test-Path $p) { "present" } else { "missing" }))
    }
    Show-Registration
    Show-WinUsb
    exit 0
}

if ($Uninstall) {
    if (Test-Path $dll) {
        $code = Invoke-Regsvr "unregister"
        Write-Host "unregistered ($scope), regsvr32 exit $code"
    }
    try {
        Remove-Item -Recurse -Force $dest
        Write-Host "removed $dest"
    } catch {
        Write-Host "could not remove $dest (a program still has the DLL loaded? close it and rerun): $_"
        exit 1
    }
    exit 0
}

if (-not $Build) {
    # the release zip has the files next to this script; a checkout builds to .\build
    $Build = if (Test-Path (Join-Path $PSScriptRoot "gvusb2-dshow.dll")) { $PSScriptRoot } else { "build" }
}
$src = (Resolve-Path $Build).Path
foreach ($f in @("gvusb2-dshow.dll", "gvusb2-capture.exe")) {
    if (-not (Test-Path (Join-Path $src $f))) {
        throw "missing $f in $src (build first, or run the install-windows.ps1 in the folder extracted from the release zip)"
    }
}
New-Item -ItemType Directory -Force -Path $dest | Out-Null
# copies moved aside by earlier runs: gone once nothing has them loaded
Get-ChildItem -Path $dest -Filter "*.old" -ErrorAction SilentlyContinue |
    ForEach-Object { Remove-Item -Force $_.FullName -ErrorAction SilentlyContinue }
foreach ($f in @("gvusb2-dshow.dll", "gvusb2-capture.exe")) {
    $target = Join-Path $dest $f
    try {
        Copy-Item -Force (Join-Path $src $f) $target
    } catch {
        # in use (a capture is running): Windows lets a loaded file be
        # renamed, so move it aside; running captures keep the old code,
        # new ones load the new file
        try {
            $aside = "$target.$(Get-Date -Format yyyyMMdd-HHmmss).old"
            Move-Item -Force $target $aside
            Copy-Item -Force (Join-Path $src $f) $target
            Write-Host "  $f was in use: old copy moved to $(Split-Path -Leaf $aside)"
        } catch {
            throw "cannot replace $f in $dest - close every program using the GV-USB2 (Vrecord, ffmpeg, OBS) and rerun. ($_)"
        }
    }
    # files extracted from a downloaded zip carry the "from the internet" mark
    Unblock-File -Path $target -ErrorAction SilentlyContinue
}
Write-Host "installed to $dest"

$code = Invoke-Regsvr "register"
if ($code -ne 0) { throw "regsvr32 failed (exit $code)" }
Write-Host "registered for the $scope"
Show-Registration
Show-WinUsb
