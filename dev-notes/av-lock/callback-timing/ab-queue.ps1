# ab-queue.ps1: the capture chain (gvusb2-capture --mkv --audio-lock resample | ffmpeg), instrumented,
# alternating the number of audio transfers in flight: 8 (64 ms) and 32 (256 ms). 10 min each, 3 rounds.
$d = Join-Path $env:TEMP 'opencode\avtest\dbg\cap'
$ff = Join-Path $env:LOCALAPPDATA 'Programs\vrecord\bin\ffmpeg-ma.exe'
$log = Join-Path $d 'ab.log'
$vsrc = "color=c=black:s=720x576:r=25,drawbox=x=180:y=144:w=360:h=288:color=white:t=fill:enable='lt(mod(n,50),1)',setfield=tff"
$asrc = "aevalsrc=exprs='0.5*sin(2*PI*1000*t)*lt(mod(n,96000),1920)|0.25*sin(2*PI*997*t)':s=48000"
$play = Start-Process -FilePath $ff -ArgumentList "-nostdin -hide_banner -loglevel error -f lavfi -i `"$vsrc`" -f lavfi -i `"$asrc`" -c:v v210 -c:a pcm_s16le -f decklink `"Intensity Pro 4K`"" -WindowStyle Hidden -PassThru -RedirectStandardError (Join-Path $d 'play-err.txt')
Start-Sleep 8
try {
    foreach ($round in 1..3) { foreach ($n in 8, 32) {
        $tag = "r$round-q$n"
        $env:GVUSB2_DBG_CSV = Join-Path $d "cb-$tag.csv"
        Push-Location $d
        $line = "`"$d\cap$n.exe`" --mkv --standard pal --audio-lock resample -t 600 --stats-interval 0 2>tool-$tag.txt | `"$ff`" -nostdin -hide_banner -loglevel error -thread_queue_size 1024 -f matroska -i - -map 0:v:0 -vf `"crop=64:64:328:256,signalstats`" -f null - -map 0:a:0 -c:a flac -f null - 2>ff-$tag.txt"
        cmd /c "`"$line`"" | Out-Null
        Pop-Location
        Add-Content $log ("{0} {1}: {2}" -f (Get-Date -Format 'HH:mm:ss'), $tag, ((Get-Content (Join-Path $d "tool-$tag.txt") -Tail 1).Trim()))
        Add-Content $log (& py -I (Join-Path $d '..\cbstats.py') (Join-Path $d "cb-$tag.csv") 2>&1 | Select-String 'cb to|no callback|gaps >|zero-length|per transfer|missing' | ForEach-Object { $_.Line })
        Start-Sleep 3
    } }
} finally { Stop-Process -Id $play.Id -Force -ErrorAction SilentlyContinue; $env:GVUSB2_DBG_CSV = $null }