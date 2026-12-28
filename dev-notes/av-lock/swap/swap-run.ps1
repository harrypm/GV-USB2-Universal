# swap-run.ps1: the left/right swap against the way the audio stops.
# PAL test pattern from the DeckLink (beep left every 2 s, steady 997 Hz tone right), then
# swaptest with 16 and with 8 audio transfers, each with the stop as it is (mode 0) and with
# the I2S input switched off before the transfers are cancelled (mode 1).
param([int]$Cycles = 40, [double]$Seconds = 3, [int]$IdleMs = 3000)
$y = Split-Path -Parent $MyInvocation.MyCommand.Path
$ff = Join-Path $env:LOCALAPPDATA 'Programs\vrecord\bin\ffmpeg-ma.exe'
$vsrc = "color=c=black:s=720x576:r=25,drawbox=x=180:y=144:w=360:h=288:color=white:t=fill:enable='lt(mod(n,50),1)',setfield=tff"
$asrc = "aevalsrc=exprs='0.5*sin(2*PI*1000*t)*lt(mod(n,96000),1920)|0.25*sin(2*PI*997*t)':s=48000"
$play = Start-Process -FilePath $ff -ArgumentList "-nostdin -hide_banner -loglevel error -f lavfi -i `"$vsrc`" -f lavfi -i `"$asrc`" -c:v v210 -c:a pcm_s16le -f decklink `"Intensity Pro 4K`"" -WindowStyle Hidden -PassThru -RedirectStandardError (Join-Path $y 'swap-play-err.txt')
Start-Sleep 8
try {
    foreach ($v in @(@{q = 16; m = '0'}, @{q = 16; m = '1'}, @{q = 8; m = '0'}, @{q = 8; m = '1'})) {
        $tag = "swap-q$($v.q)-m$($v.m)"
        $env:GVUSB2_DBG_STOPMODE = $v.m
        "{0} start {1}" -f (Get-Date -Format 'HH:mm:ss'), $tag
        & (Join-Path $y "swaptest$($v.q).exe") $Cycles $Seconds $IdleMs > (Join-Path $y "$tag.txt") 2> (Join-Path $y "$tag-err.txt")
        "{0} done {1} (exit {2}): {3}" -f (Get-Date -Format 'HH:mm:ss'), $tag, $LASTEXITCODE, ((Get-Content (Join-Path $y "$tag.txt") -Tail 1))
    }
} finally {
    Stop-Process -Id $play.Id -Force -ErrorAction SilentlyContinue
    Remove-Item Env:GVUSB2_DBG_STOPMODE -ErrorAction SilentlyContinue
}
