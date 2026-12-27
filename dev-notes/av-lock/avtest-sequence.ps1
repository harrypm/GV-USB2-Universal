# avtest-sequence.ps1: the long runs, one after the other. Progress in runs\sequence.log.
$run = Join-Path $PSScriptRoot 'avtest-run.ps1'
$base = Join-Path $env:TEMP 'opencode\avtest'
$log = Join-Path $base 'runs\sequence.log'
$list = @(
    @('long-pal-resample-60m', 'pal', 'resample', 'dshow', 3600),
    @('long-pal-off-20m', 'pal', 'off', 'dshow', 1200),
    @('long-pal-slip-20m', 'pal', 'slip', 'dshow', 1200),
    @('long-ntsc-resample-30m', 'ntsc', 'resample', 'dshow', 1800),
    @('long-ntsc-off-10m', 'ntsc', 'off', 'dshow', 600),
    @('long-cap-pal-resample-10m', 'pal', 'resample', 'capture', 600),
    @('start-pal-1', 'pal', 'off', 'dshow', 20), @('start-pal-2', 'pal', 'off', 'dshow', 20),
    @('start-pal-3', 'pal', 'off', 'dshow', 20), @('start-pal-4', 'pal', 'off', 'dshow', 20),
    @('start-pal-5', 'pal', 'off', 'dshow', 20), @('start-pal-6', 'pal', 'off', 'dshow', 20),
    @('start-ntsc-1', 'ntsc', 'off', 'dshow', 20), @('start-pal-7', 'pal', 'off', 'dshow', 20),
    @('start-ntsc-2', 'ntsc', 'off', 'dshow', 20), @('start-pal-8', 'pal', 'off', 'dshow', 20)
)
Add-Content $log ("{0} sequence start" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))
foreach ($c in $list) {
    Add-Content $log ("{0} start {1}" -f (Get-Date -Format 'HH:mm:ss'), $c[0])
    try {
        & pwsh -NoProfile -ExecutionPolicy Bypass -File $run -Label $c[0] -Standard $c[1] -Lock $c[2] -Path $c[3] -Seconds $c[4] *> (Join-Path $base "runs\$($c[0]).console.txt")
        Add-Content $log ("{0} done  {1} (exit {2})" -f (Get-Date -Format 'HH:mm:ss'), $c[0], $LASTEXITCODE)
    } catch {
        Add-Content $log ("{0} FAILED {1}: {2}" -f (Get-Date -Format 'HH:mm:ss'), $c[0], $_)
    }
    Start-Sleep -Seconds 3
}
Add-Content $log ("{0} sequence end" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'))