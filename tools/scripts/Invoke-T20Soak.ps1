<#
.SYNOPSIS
  T20 soak (docs/09), harness level: the real Patient Zero VST3 in the SDK test host (in place of
  Cubase) sends a continuous stereo-id tone on route A to the real patient-zero-obs source in an
  ISOLATED portable OBS, which encodes (obs_x264 + AAC into MKV) while the test driver writes one
  CSV row per second (receiver status, OBS process CPU, memory, handles, threads, lagged/dropped
  frames).

.DESCRIPTION
  Pass criteria (after priming): LIVE at every sample, zero gaps, starvations, overruns, suspected
  starvations, converter faults, reattaches, tail pads and timing discontinuities (re-anchors);
  monitor path bit-exact for the whole run; no process() call busy for 1 ms or more (thread cycles; wall-clock pre-emptions reported); no crash; OBS closes
  gracefully; no growth trend in handles, threads or private memory (last 10 min vs first 10 min
  after priming, limits below). The audio clock is the host's QPC pacing, so this run cannot show
  drift against an independent interface clock (that needs Cubase on real hardware).
  Nothing is installed. Never touches C:\Program Files\obs-studio, %APPDATA%\obs-studio,
  %ProgramData% or any VST3 folder. Refuses to start if route A is in use.
#>
param(
    [int]$Seconds = 7200,
    [double]$Rate = 48000,
    [int]$Block = 128,
    [string]$HostRoot = 'out\hosts\obs-33.0.3',
    [string]$BinDir = 'out\ipc\tools\ipc\RelWithDebInfo',
    [string]$SendDir = 'out\send',
    [string]$Tag = '',
    [switch]$NoEncode
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Set-Location $repo
$HostRoot = (Resolve-Path $HostRoot).Path
$BinDir = (Resolve-Path $BinDir).Path
if ($HostRoot -like "$env:ProgramFiles*" -or $HostRoot -like "$env:APPDATA*") { throw "refusing non-isolated host $HostRoot" }
if (-not (Test-Path (Join-Path $HostRoot 'portable_mode.txt'))) { throw "$HostRoot is not a portable OBS" }
$vstHost = (Resolve-Path (Join-Path $SendDir 'bin\Release\sb-vst3-host.exe')).Path
$bundle = (Resolve-Path (Join-Path $SendDir 'VST3\Release\patient-zero.vst3')).Path
$hostName = Split-Path $HostRoot -Leaf
if (-not $Tag) { $Tag = "r$([int]($Rate/100)/10)k-b$Block-$($Seconds)s" }
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$outDir = Join-Path $repo "out\m7\t20-$hostName-$Tag-$stamp"
New-Item -ItemType Directory -Force $outDir | Out-Null
$fail = [System.Collections.Generic.List[string]]::new()
function Check([bool]$c, [string]$what) { if ($c) { Write-Host "  ok    $what" } else { Write-Host "  FAIL  $what"; $script:fail.Add($what) } }

$inspect = & (Join-Path $BinDir 'sb-inspect.exe') --route A --json 2>$null | Select-Object -Last 1 | ConvertFrom-Json
if ($inspect.state -ne 'absent' -or $inspect.writer_lease_object -or $inspect.reader_lease_object) { throw "route A is in use in this logon session" }

# ---- build OBS adapter and driver ----------------------------------------------------------
Push-Location (Join-Path $repo 'adapters\obs')
try {
    cmake --build --preset windows-x64-local *> (Join-Path $outDir 'adapter-build.log')
    if ($LASTEXITCODE) { throw 'adapter build failed; see adapter-build.log' }
} finally { Pop-Location }
$drv = Join-Path $repo 'out\m3a\obs-driver'
if (-not (Test-Path (Join-Path $drv 'build_x64'))) { throw "driver tree $drv missing: run tools\scripts\Invoke-ObsM3aTrial.ps1 once first" }
Copy-Item (Join-Path $repo 'tools\probes\obs-m3a-driver\driver-main.c') (Join-Path $drv 'src\plugin-main.c') -Force
Push-Location $drv
try {
    cmake --build --preset windows-x64-local *> (Join-Path $outDir 'driver-build.log')
    if ($LASTEXITCODE) { throw 'driver build failed; see driver-build.log' }
} finally { Pop-Location }

# ---- isolated host copy + scene collection ---------------------------------------------------
$root = Join-Path $repo "out\m7\host-soak-$hostName"
robocopy $HostRoot $root /MIR /NFL /NDL /NJH /NJS /XD (Join-Path $HostRoot 'config\obs-studio\logs') (Join-Path $HostRoot 'config\obs-studio\crashes') (Join-Path $HostRoot 'config\obs-studio\profiler_data') | Out-Null
if ($LASTEXITCODE -ge 8) { throw "host copy failed ($LASTEXITCODE)" }
foreach ($m in @(
        @{ Dll = 'adapters\obs\build_x64\RelWithDebInfo\patient-zero-obs.dll'; Name = 'patient-zero-obs'; Locale = 'adapters\obs\data\locale\en-US.ini' },
        @{ Dll = 'out\m3a\obs-driver\build_x64\RelWithDebInfo\patient-zero-m3a-driver.dll'; Name = 'patient-zero-m3a-driver'; Locale = 'out\m3a\obs-driver\data\locale\en-US.ini' })) {
    New-Item -ItemType Directory -Force (Join-Path $root 'obs-plugins\64bit'), (Join-Path $root "data\obs-plugins\$($m.Name)\locale") | Out-Null
    Copy-Item (Join-Path $repo $m.Dll) (Join-Path $root 'obs-plugins\64bit\') -Force
    Copy-Item (Join-Path $repo $m.Locale) (Join-Path $root "data\obs-plugins\$($m.Name)\locale\") -Force
}
$cfg = Join-Path $root 'config\obs-studio'
$sceneUuid = [guid]::NewGuid().ToString(); $srcUuid = [guid]::NewGuid().ToString()
$collection = [ordered]@{
    name = 'SBT20'
    sources = @(
        [ordered]@{ name = 'Scene'; uuid = $sceneUuid; id = 'scene'; versioned_id = 'scene'
            settings = [ordered]@{ id_counter = 1; custom_size = $false
                items = @([ordered]@{ name = 'Patient Zero A'; source_uuid = $srcUuid; visible = $true; locked = $false; id = 1 }) }
            mixers = 0; enabled = $true; muted = $false },
        [ordered]@{ name = 'Patient Zero A'; uuid = $srcUuid; id = 'patient_zero_audio_v1'; versioned_id = 'patient_zero_audio_v1'
            settings = [ordered]@{ route = 1 }; mixers = 255; volume = 1.0; balance = 0.5; enabled = $true; muted = $false
            monitoring_type = 0 })
    groups = @(); scene_order = @([ordered]@{ name = 'Scene' })
    current_scene = 'Scene'; current_program_scene = 'Scene'; current_transition = 'Fade'; transition_duration = 300
    transitions = @()
}
$collection | ConvertTo-Json -Depth 20 | Set-Content (Join-Path $cfg 'basic\scenes\SBT20.json') -Encoding utf8NoBOM
$userIni = Join-Path $cfg 'user.ini'
$ini = Get-Content $userIni -Raw
$ini = $ini -replace '(?m)^SceneCollection=.*$', 'SceneCollection=SBT20' -replace '(?m)^SceneCollectionFile=.*$', 'SceneCollectionFile=SBT20.json'
Set-Content $userIni $ini -Encoding utf8BOM -NoNewline

$bin = Join-Path $root 'bin\64bit'
$logs = Join-Path $cfg 'logs'
$vst3Scanner = Test-Path (Join-Path $root 'core\obs-vst3')

# ---- run -----------------------------------------------------------------------------------
$stopFile = Join-Path $outDir 'stop-host'
$hostOut = Join-Path $outDir 'host.jsonl'
$hargs = @('--plugin', $bundle, '--json', '--route', 'A', '--signal', 'stereo-id', '--rate', "$Rate", '--block', "$Block",
    '--seconds', "$($Seconds + 900)", '--stop-file', $stopFile)
$h = Start-Process -FilePath $vstHost -ArgumentList $hargs -PassThru -NoNewWindow -RedirectStandardOutput $hostOut -RedirectStandardError (Join-Path $outDir 'host.err.txt')
$null = $h.Handle
Write-Host "host pid $($h.Id): rate $Rate block $Block"
$env:SB_DRV_OUT = $outDir; $env:SB_DRV_MODE = 'soak'; $env:SB_DRV_TAKE = $Tag; $env:SB_DRV_SOAK_S = "$Seconds"
if ($NoEncode) { $env:SB_DRV_NO_ENCODE = '1' }
$obs = Start-Process -FilePath (Join-Path $bin 'obs64.exe') -WorkingDirectory $bin -PassThru `
    -ArgumentList '--portable', '--multi', '--disable-updater', '--disable-shutdown-check', '--disable-missing-files-check', '--collection', 'SBT20'
$null = $obs.Handle
'SB_DRV_OUT', 'SB_DRV_MODE', 'SB_DRV_TAKE', 'SB_DRV_SOAK_S', 'SB_DRV_NO_ENCODE' | ForEach-Object { Remove-Item "Env:$_" -ErrorAction SilentlyContinue }
$obsStart = $obs.StartTime
Write-Host "OBS pid $($obs.Id); soak $Seconds s; evidence $outDir"
$log = $null; $forced = $false; $closeRequested = $false
$deadline = (Get-Date).AddSeconds($Seconds + 600)
try {
    while ((Get-Date) -lt $deadline -and -not $obs.HasExited -and -not $h.HasExited) {
        Start-Sleep -Seconds 2
        if (-not $log) {
            $log = Get-ChildItem $logs -Filter *.txt -ErrorAction SilentlyContinue | Where-Object CreationTime -ge $obsStart.AddSeconds(-2) | Sort-Object CreationTime | Select-Object -Last 1
            continue
        }
        if (Select-String -LiteralPath $log.FullName -Pattern 'SBDRV want=close' -Quiet) { $closeRequested = $true }
        if ($closeRequested -and (-not $vst3Scanner -or (Select-String -LiteralPath $log.FullName -Pattern 'VST3 Scanner\] Completed scan' -Quiet))) { break }
    }
} finally {
    $obsExitedEarly = $obs.HasExited
    $hostExitedEarly = $h.HasExited
    if (-not $obs.HasExited) {
        [void]$obs.CloseMainWindow()
        if (-not $obs.WaitForExit(60000)) { Stop-Process -Id $obs.Id; $forced = $true; Write-Host 'OBS did not close gracefully; stopped' }
    }
    Start-Sleep -Seconds 3
    New-Item -ItemType File -Force $stopFile | Out-Null
    if (-not $h.WaitForExit(15000)) { Stop-Process -Id $h.Id -Force; Write-Host 'host did not stop; killed' }
    $h.WaitForExit()
}

# ---- evaluate ------------------------------------------------------------------------------
Check (-not $obsExitedEarly) 'OBS ran until the driver finished'
Check (-not $hostExitedEarly) 'host ran until OBS closed'
if (-not $log) { Check $false 'OBS log found'; Write-Host "T20 SOAK FAIL ($hostName $Tag)"; exit 1 }
Copy-Item $log.FullName (Join-Path $outDir 'obs-log.txt')
$text = Get-Content $log.FullName
$text | Select-String 'SBDRV (ok|FAIL|soak summary|soak video|RESULT|failures|recorded)' | ForEach-Object { Write-Host "  $($_.Line -replace '^.*?SBDRV', 'SBDRV')" }
Check ([bool]($text -match 'SBDRV RESULT=PASS')) 'driver RESULT=PASS'
Check $closeRequested 'driver finished before the timeout'
Check (-not $forced) 'OBS closed gracefully'
Check ([bool]($text -match 'SBDRV driver unloaded') -and [bool]($text -match '\[patient-zero-obs\] unloaded')) 'modules unloaded'
$crash = Get-ChildItem (Join-Path $cfg 'crashes') -ErrorAction SilentlyContinue | Where-Object LastWriteTime -gt $obsStart
Check (-not [bool]$crash) 'no crash report'
$buffering = @($text | Select-String 'adding (\d+) milliseconds of audio buffering' | ForEach-Object { [int]$_.Matches[0].Groups[1].Value })
Write-Host "  OBS audio buffering additions: $(if ($buffering.Count) { ($buffering -join ', ') + ' ms' } else { 'none' })"
$warnings = @($text | Select-String '\[patient-zero-obs\].*(warn|error|fail)' -CaseSensitive:$false)
Write-Host "  patient-zero-obs warning/error lines: $($warnings.Count)"
$ev = @(Get-Content $hostOut | Where-Object { $_ -like '{*}' } | ForEach-Object { $_ | ConvertFrom-Json })
$s = $ev | Where-Object event -eq 'summary' | Select-Object -Last 1
Check ($h.ExitCode -eq 0 -and $s) "host exit 0 (got $($h.ExitCode))"
if ($s) {
    Check ($s.null_mismatch -eq 0 -and $s.process_errors -eq 0) "monitor path bit-exact for the whole run ($($s.frames) frames)"
    $i = $ev | Where-Object event -eq 'instance' | Select-Object -Last 1
    Write-Host ("  process() wall time: p50 {0} us, p99 {1} us, p99.9 {2} us, max {3} us; calls over 1 ms {4}; host late blocks {5}" -f `
        $i.cost_p50_us, $i.cost_p99_us, $i.cost_p999_us, [math]::Round($s.process_max_us, 1), $s.process_over_1ms, $s.late_blocks)
    if ($null -ne $i.busy_max_us) {
        # The harness thread runs at normal priority, so Windows may pre-empt it inside process().
        # The gate is the plug-in's own work: CPU time the thread spent in process() (thread cycles).
        Write-Host ("  process() busy time (thread cycles): max {0} us; worst busy time among the wall-clock >1 ms calls {1} us" -f `
            [math]::Round($i.busy_max_us, 1), [math]::Round($i.over_1ms_busy_max_us, 1))
        Check ($i.busy_max_us -lt 1000) "no process() call busy for 1 ms or more (busy max $([math]::Round($i.busy_max_us,1)) us; $($s.process_over_1ms) wall-clock pre-emptions over 1 ms)"
    } else {
        Check ($s.process_over_1ms -eq 0) "no process() call over 1 ms (max $([math]::Round($s.process_max_us,1)) us)"
    }
}
$csvPath = Join-Path $outDir "t20-$Tag.csv"
if (Test-Path $csvPath) {
    $rows = @(Import-Csv $csvPath)
    if ($rows.Count -ge 1200) {
        $first = $rows[0..599]; $last = $rows[($rows.Count - 600)..($rows.Count - 1)]
        $avg = { param($set, $col) ($set | Measure-Object -Property $col -Average).Average }
        $hd = (& $avg $last 'handles') - (& $avg $first 'handles')
        $td = (& $avg $last 'threads') - (& $avg $first 'threads')
        $md = ((& $avg $last 'private_kb') - (& $avg $first 'private_kb')) / 1024
        Write-Host ("  trend (last 10 min - first 10 min): handles {0:+0.0;-0.0}, threads {1:+0.0;-0.0}, private {2:+0.0;-0.0} MiB" -f $hd, $td, $md)
        Check ($hd -le 20 -and $td -le 2 -and $md -le 64) 'no resource growth trend (handles <= +20, threads <= +2, private <= +64 MiB)'
    }
    $buf = $rows | ForEach-Object { [double]$_.buffered }
    $ppm = $rows | ForEach-Object { [double]$_.correction_ppm }
    $cpu = $rows | ForEach-Object { [double]$_.cpu_pct }
    $m = { param($v) $v | Measure-Object -Minimum -Maximum -Average }
    $b = & $m $buf; $p = & $m $ppm; $c = & $m $cpu
    Write-Host ("  buffered frames per second sample: min {0} max {1} avg {2:N1}" -f $b.Minimum, $b.Maximum, $b.Average)
    Write-Host ("  correction ppm: min {0:N2} max {1:N2} avg {2:N2}" -f $p.Minimum, $p.Maximum, $p.Average)
    Write-Host ("  OBS process CPU (% of machine): avg {0:N1} max {1:N1}" -f $c.Average, $c.Maximum)
} else { Check $false 'per-second CSV exists' }
Get-Item (Join-Path $outDir '*.mkv') -ErrorAction SilentlyContinue | ForEach-Object { Write-Host "  recording $($_.Name) $([math]::Round($_.Length/1MB)) MiB" }
Write-Host "evidence: $outDir"
if ($fail.Count) { $fail | ForEach-Object { Write-Host "FAIL  $_" }; Write-Host "T20 SOAK FAIL ($hostName $Tag)"; exit 1 }
Write-Host "T20 SOAK PASS ($hostName $Tag)"; exit 0
