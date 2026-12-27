# avtest-run.ps1: one measured capture of the GV-USB2 against a DeckLink reference.
#
#   playout  ffmpeg -> DeckLink "Intensity Pro 4K" analog out -> GV-USB2 composite + line in
#            picture: black, a white box for one frame every 50 (PAL) / 60 (NTSC) frames
#            left:    a 40 ms 1 kHz beep starting with the flash frame
#            right:   a continuous 997 Hz tone
#            The DeckLink clocks its audio and its video from one clock.
#   capture  -Path dshow:   ffmpeg dshow "video=GV-USB2:audio=GV-USB2 Audio" (Vrecord's flags);
#                           the lock is set with the AudioLock registry value
#            -Path capture: gvusb2-capture --mkv --audio-lock ... | ffmpeg -f matroska
#            The picture is reduced to the mean luma of a 64x64 patch per frame while
#            capturing (no video file); the audio is kept as FLAC until it is reduced.
#   result   RUN\result.txt (avtest-stats.py), RUN\curve.csv, RUN\driver.log
#
# Only processes this script started are stopped. The AudioLock value is put back.
param(
    [Parameter(Mandatory = $true)][string]$Label,
    [ValidateSet('pal', 'ntsc')][string]$Standard = 'pal',
    [ValidateSet('off', 'resample', 'slip')][string]$Lock = 'off',
    [int]$Seconds = 60,
    [ValidateSet('dshow', 'capture')][string]$Path = 'dshow',
    [string]$Base = (Join-Path $env:TEMP 'opencode\avtest'),
    [switch]$KeepAudio
)
$ErrorActionPreference = 'Stop'
$tools = $PSScriptRoot
$out = Join-Path $Base "runs\$Label"
$ff = Join-Path $env:LOCALAPPDATA 'Programs\vrecord\bin\ffmpeg-ma.exe'
$fp = Join-Path $env:LOCALAPPDATA 'Programs\vrecord\bin\ffprobe-ma.exe'
$cap = Join-Path $env:LOCALAPPDATA 'Programs\GV-USB2-Universal\gvusb2-capture.exe'
$dlog = Join-Path $env:LOCALAPPDATA 'GV-USB2-Universal\gvusb2-dshow.log'
$key = 'HKCU:\Software\GV-USB2-Universal'
New-Item -ItemType Directory -Force $out | Out-Null
Get-ChildItem $out -File | Remove-Item -Force
function Ev([string]$m) { Add-Content -LiteralPath (Join-Path $out 'events.log') -Value ("{0} {1}" -f (Get-Date -Format 'HH:mm:ss.fff'), $m) }

if ($Standard -eq 'pal') {
    $vsrc = "color=c=black:s=720x576:r=25,drawbox=x=180:y=144:w=360:h=288:color=white:t=fill:enable='lt(mod(n,50),1)',setfield=tff"
    $beepEvery = 96000; $cropY = 256
} else {
    $vsrc = "color=c=black:s=720x486:r=30000/1001,drawbox=x=180:y=99:w=360:h=288:color=white:t=fill:enable='lt(mod(n,60),1)',setfield=bff"
    $beepEvery = 96096; $cropY = 208
}
$asrc = "aevalsrc=exprs='0.5*sin(2*PI*1000*t)*lt(mod(n,$beepEvery),1920)|0.25*sin(2*PI*997*t)':s=48000"

$lockValue = @{ off = 0; resample = 1; slip = 2 }[$Lock]
$before = (Get-ItemProperty -Path $key -Name AudioLock -ErrorAction SilentlyContinue).AudioLock
$play = $null
try {
    if ($Path -eq 'dshow') {
        if (-not (Test-Path $key)) { New-Item -Path $key -Force | Out-Null }
        Set-ItemProperty -Path $key -Name AudioLock -Value $lockValue -Type DWord
    }
    Ev "run $Label standard=$Standard lock=$Lock seconds=$Seconds path=$Path"
    $logStart = if (Test-Path $dlog) { @(Get-Content $dlog).Count } else { 0 }

    $playArgs = "-nostdin -hide_banner -loglevel info -stats_period 60 -f lavfi -i `"$vsrc`" -f lavfi -i `"$asrc`" -c:v v210 -c:a pcm_s16le -f decklink `"Intensity Pro 4K`""
    $play = Start-Process -FilePath $ff -ArgumentList $playArgs -WorkingDirectory $out -WindowStyle Hidden -PassThru `
        -RedirectStandardError (Join-Path $out 'play-err.txt') -RedirectStandardOutput (Join-Path $out 'play-out.txt')
    Ev "playout started (pid $($play.Id))"
    Start-Sleep -Seconds 8
    if ($play.HasExited) { throw "playout exited at once: see play-err.txt" }

    $vf = "settb=AVTB,crop=64:64:328:${cropY},signalstats,metadata=mode=print:key=lavfi.signalstats.YAVG:file=video.txt"
    $outs = "-map 0:v:0 -vf `"$vf`" -an -t $Seconds -f null - -map 0:a:0 -vn -c:a flac -t $Seconds -f nut audio.nut"
    Ev "capture start"
    $sw = [Diagnostics.Stopwatch]::StartNew()
    if ($Path -eq 'dshow') {
        $capArgs = "-nostdin -hide_banner -loglevel info -stats_period 60 -f dshow -rtbufsize 1024M -thread_queue_size 1024 -i `"video=GV-USB2:audio=GV-USB2 Audio`" $outs"
        $c = Start-Process -FilePath $ff -ArgumentList $capArgs -WorkingDirectory $out -WindowStyle Hidden -PassThru -Wait `
            -RedirectStandardError (Join-Path $out 'capture-err.txt') -RedirectStandardOutput (Join-Path $out 'capture-out.txt')
        $code = $c.ExitCode
    } else {
        $line = "`"$cap`" --mkv --standard $Standard --audio-lock $Lock -t $Seconds --stats-interval 60 2>tool-err.txt | `"$ff`" -nostdin -hide_banner -loglevel info -stats_period 60 -thread_queue_size 1024 -f matroska -i - $outs 2>capture-err.txt"
        Push-Location $out
        try { cmd /c "`"$line`"" | Out-Null; $code = $LASTEXITCODE } finally { Pop-Location }
    }
    Ev ("capture exited ({0}) after {1:N1} s" -f $code, $sw.Elapsed.TotalSeconds)
    Ev ("playout still running: {0}" -f (-not $play.HasExited))
} finally {
    if ($play -and -not $play.HasExited) { Stop-Process -Id $play.Id -Force -ErrorAction SilentlyContinue }
    if ($Path -eq 'dshow') {
        if ($null -eq $before) { Remove-ItemProperty -Path $key -Name AudioLock -ErrorAction SilentlyContinue }
        else { Set-ItemProperty -Path $key -Name AudioLock -Value $before -Type DWord }
    }
}
if (Test-Path $dlog) { @(Get-Content $dlog) | Select-Object -Skip $logStart | Set-Content -LiteralPath (Join-Path $out 'driver.log') -Encoding utf8 }

# ---- reduce and report
Push-Location $out
try {
    & $fp -v error -select_streams a:0 -show_entries stream=time_base -of csv=p=0 audio.nut | Set-Content atb.txt
    & $fp -v error -select_streams a:0 -show_entries packet=pts,duration -of csv=p=0 audio.nut | Set-Content apkts.csv
    function Reduce([string]$af) {
        cmd /c "`"`"$ff`" -v error -i audio.nut $af -f s16le -ac 2 - | `"$tools\avtest-reduce.exe`" 997 beeps.csv tone.csv 2>reduce-err.txt`""
        $script:red = $LASTEXITCODE
        return @(Get-Content beeps.csv -ErrorAction SilentlyContinue | Where-Object { $_ -notmatch '^#' }).Count
    }
    # The stick can deliver the two channels swapped (seen 2026-12-27, a state of the stick that
    # outlasts a capture): then the beep is on the right. Swapped back for the analysis, and said so.
    $chan = 'channels: as sent (beep on the left)'
    $nb = Reduce ''
    if ($nb -lt 2) {
        $nb2 = Reduce '-af "pan=stereo|c0=c1|c1=c0"'
        if ($nb2 -gt $nb) { $chan = "channels: SWAPPED by the capture (beep on the right, $nb2 beeps there, $nb on the left); swapped back for the analysis" }
        else { $nb = Reduce '' }
    }
    $head = @("run ${Label}: standard $Standard, lock $Lock, path $Path, $Seconds s, $(Get-Date -Format 'yyyy-MM-dd HH:mm')",
        "capture exit code $code; audio.nut $((Get-Item audio.nut).Length) bytes; reduce exit $red", $chan)
    $rep = & py -I "$tools\avtest-stats.py" . $Standard 2>&1 | ForEach-Object { "$_" }
    $drv = @()
    if (Test-Path driver.log) { $drv = @("driver log, lines about the lock, errors and drops:") + @(Select-String -Path driver.log -Pattern 'lock|error|drop|desync|overrun|lost' | ForEach-Object { "  " + $_.Line }) }
    $tool = @()
    if (Test-Path tool-err.txt) { $tool = @("gvusb2-capture, last lines:") + @(Get-Content tool-err.txt -Tail 8 | ForEach-Object { "  $_" }) }
    $pl = @("playout, last line: " + ((Get-Content play-err.txt -Raw) -split "[\r\n]+" | Where-Object { $_ -match '\S' } | Select-Object -Last 1))
    $capLines = @("capture ffmpeg, warnings: " + (@(Select-String -Path capture-err.txt -Pattern 'rror|drop|buffer|too full|Non-mono|discontinu' | ForEach-Object { $_.Line.Trim() } | Select-Object -First 6) -join ' | '))
    ($head + $rep + $drv + $tool + $pl + $capLines) | Set-Content -LiteralPath result.txt -Encoding utf8
    if (-not $KeepAudio -and $red -eq 0) { Remove-Item audio.nut -Force }
} finally { Pop-Location }
Get-Content (Join-Path $out 'result.txt')
