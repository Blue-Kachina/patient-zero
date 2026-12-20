<#
.SYNOPSIS
  M4 first recorded vertical slice (docs/08 M4, docs/09 T11 recording drill), harness level:
  the real Patient Zero VST3 (loaded by the SDK test host sb-vst3-host in place of Cubase)
  -> the real patient-zero-obs source in an ISOLATED portable OBS -> 16-bit WAV of mix track 1
  -> verification/audio_check.py.

.DESCRIPTION
  Two takes on the same host copy:
    take1  host restores route A from a fresh state, OBS loads the written scene collection.
    take2  "reopen": a new host process restores the state bytes saved by take1 (no --route),
           and a new OBS process loads the scene collection OBS itself saved when closing take1.
  In each take the driver records ~14.5 s of track 1 and asks for the clip ("want=play"); the
  12 s clip plays once, unity gain. OBS is then closed while the host keeps playing: the host
  must show a bit-exact monitor path, no process() call busy for 1 ms (thread cycles) and no error throughout
  ("removing OBS cannot interrupt Cubase").
  Nothing is installed. Never touches C:\Program Files\obs-studio, %APPDATA%\obs-studio,
  %ProgramData% or any VST3 folder. Refuses to start if route A is in use.
#>
param(
    [string]$HostRoot = 'out\hosts\obs-33.0.3',
    [string]$BinDir = 'out\ipc\tools\ipc\RelWithDebInfo',
    [ValidateSet(44100, 48000)][int]$MixRate = 48000,   # OBS Settings > Audio > Sample Rate (R5)
    [string]$SendDir = 'out\send',
    [int]$TimeoutSeconds = 240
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
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$outDir = Join-Path $repo "out\m4\trial-$hostName$(if ($MixRate -ne 48000) { "-mix$MixRate" })-$stamp"
New-Item -ItemType Directory -Force $outDir | Out-Null
$fail = [System.Collections.Generic.List[string]]::new()
function Check([bool]$c, [string]$what) { if ($c) { Write-Host "  ok    $what" } else { Write-Host "  FAIL  $what"; $script:fail.Add($what) } }

$inspect = & (Join-Path $BinDir 'sb-inspect.exe') --route A --json 2>$null | Select-Object -Last 1 | ConvertFrom-Json
if ($inspect.state -ne 'absent' -or $inspect.writer_lease_object -or $inspect.reader_lease_object) { throw "route A is in use in this logon session" }

# ---- build OBS adapter and driver (same template copy as M3a) ----------------------------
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

# ---- isolated host copy + scene collection -------------------------------------------------
$root = Join-Path $repo "out\m4\host-$hostName"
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
# One active scene, one Patient Zero source on route A at 0 dB, no filters, monitoring off; the
# global desktop/mic devices are absent from the collection (disabled).
$collection = [ordered]@{
    name = 'SBM4'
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
$collectionFile = Join-Path $cfg 'basic\scenes\SBM4.json'
$collection | ConvertTo-Json -Depth 20 | Set-Content $collectionFile -Encoding utf8NoBOM
$userIni = Join-Path $cfg 'user.ini'
$ini = Get-Content $userIni -Raw
$ini = $ini -replace '(?m)^SceneCollection=.*$', 'SceneCollection=SBM4' -replace '(?m)^SceneCollectionFile=.*$', 'SceneCollectionFile=SBM4.json'
Set-Content $userIni $ini -Encoding utf8BOM -NoNewline

# ---- OBS mix rate (decision R5: 44.1 or 48 kHz) -----------------------------------------------
$profileIni = Join-Path $cfg 'basic\profiles\Untitled\basic.ini'
$pini = Get-Content $profileIni -Raw
if ($pini -notmatch '(?m)^SampleRate=') { throw "no SampleRate in $profileIni" }
$pini = $pini -replace '(?m)^SampleRate=.*$', "SampleRate=$MixRate" -replace '(?m)^ChannelSetup=.*$', 'ChannelSetup=Stereo'
Set-Content $profileIni $pini -Encoding utf8BOM -NoNewline
$env:SB_DRV_MIX_HZ = "$MixRate"

# audio_check.py (the reference oracle) reads stereo PCM16 at 48 kHz only. A recording made with a
# 44.1 kHz OBS mix is converted first with the pinned obs-deps ffmpeg; the oracle is unchanged.
function ConvertTo-Check48k([string]$Wav) {
    if ($MixRate -eq 48000) { return $Wav }
    $ff = (Resolve-Path (Join-Path $repo 'adapters\obs\.deps\obs-deps-*-x64\bin\ffmpeg.exe') | Select-Object -First 1).Path
    $out = [IO.Path]::ChangeExtension($Wav, '.48k.wav')
    & $ff -hide_banner -loglevel error -y -i $Wav -ar 48000 -ac 2 -c:a pcm_s16le $out
    if ($LASTEXITCODE) { throw "ffmpeg conversion of $Wav failed" }
    return $out
}

# ---- drill input -----------------------------------------------------------------------------
$inputWav = Join-Path $outDir 'input.wav'
& python -I (Join-Path $repo 'verification\audio_check.py') generate $inputWav
if ($LASTEXITCODE) { throw 'generator failed' }

$bin = Join-Path $root 'bin\64bit'
$logs = Join-Path $cfg 'logs'
$vst3Scanner = Test-Path (Join-Path $root 'core\obs-vst3')

function Invoke-Take([string]$Take, [string[]]$StateArgs) {
    Write-Host "== $Take"
    $startFile = Join-Path $outDir "start-$Take"; $stopFile = Join-Path $outDir "stop-$Take"
    $hostOut = Join-Path $outDir "host-$Take.jsonl"
    $hargs = @('--plugin', $bundle, '--json', '--seconds', '300', '--block', '128', '--input-wav', $inputWav,
        '--start-file', $startFile, '--stop-file', $stopFile, '--save-state', (Join-Path $outDir "state-$Take.bin")) + $StateArgs
    $h = Start-Process -FilePath $vstHost -ArgumentList $hargs -PassThru -NoNewWindow -RedirectStandardOutput $hostOut -RedirectStandardError (Join-Path $outDir "host-$Take.err.txt")
    $null = $h.Handle
    Write-Host "  host pid $($h.Id): $($StateArgs -join ' ')"
    $env:SB_DRV_OUT = $outDir; $env:SB_DRV_MODE = 'm4'; $env:SB_DRV_TAKE = $Take; $env:SB_DRV_RECORD_MS = '14500'
    $obs = Start-Process -FilePath (Join-Path $bin 'obs64.exe') -WorkingDirectory $bin -PassThru `
        -ArgumentList '--portable', '--multi', '--disable-updater', '--disable-shutdown-check', '--disable-missing-files-check', '--collection', 'SBM4'
    $null = $obs.Handle
    'SB_DRV_OUT', 'SB_DRV_MODE', 'SB_DRV_TAKE', 'SB_DRV_RECORD_MS' | ForEach-Object { Remove-Item "Env:$_" }
    $obsStart = $obs.StartTime
    Write-Host "  OBS pid $($obs.Id)"
    $handled = @{}; $log = $null; $forced = $false; $closeRequested = $false
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    try {
        while ((Get-Date) -lt $deadline -and -not $obs.HasExited -and -not $h.HasExited) {
            Start-Sleep -Milliseconds 200
            if (-not $log) {
                $log = Get-ChildItem $logs -Filter *.txt -ErrorAction SilentlyContinue | Where-Object CreationTime -ge $obsStart.AddSeconds(-2) | Sort-Object CreationTime | Select-Object -Last 1
                continue
            }
            foreach ($w in @(Select-String -LiteralPath $log.FullName -Pattern 'SBDRV want=(\S+)' | ForEach-Object { $_.Matches[0].Groups[1].Value })) {
                if ($handled[$w]) { continue }
                $handled[$w] = $true
                Write-Host "  driver wants $w"
                if ($w -eq 'play') { New-Item -ItemType File $startFile | Out-Null }
                if ($w -eq 'close') { $closeRequested = $true }
            }
            if ($closeRequested -and (-not $vst3Scanner -or (Select-String -LiteralPath $log.FullName -Pattern 'VST3 Scanner\] Completed scan' -Quiet))) { break }
        }
    } finally {
        # Receiver close while the sender keeps processing.
        if (-not $obs.HasExited) {
            [void]$obs.CloseMainWindow()
            if (-not $obs.WaitForExit(30000)) { Stop-Process -Id $obs.Id; $forced = $true; Write-Host '  OBS did not close gracefully; stopped' }
        }
        Write-Host "  OBS closed; host still running: $(-not $h.HasExited)"
        Start-Sleep -Seconds 3
        New-Item -ItemType File -Force $stopFile | Out-Null
        if (-not $h.WaitForExit(15000)) { Stop-Process -Id $h.Id -Force; Write-Host '  host did not stop; killed' }
        $h.WaitForExit()
    }
    if (-not $log) { $script:fail.Add("$Take no OBS log"); return }
    Copy-Item $log.FullName (Join-Path $outDir "obs-log-$Take.txt")
    $text = Get-Content $log.FullName
    $text | Select-String 'SBDRV (ok|FAIL|stats|found|RESULT|failures|recorded)' | ForEach-Object { Write-Host "  $($_.Line -replace '^.*?SBDRV', 'SBDRV')" }
    Check ([bool]($text -match 'SBDRV RESULT=PASS')) "$Take driver RESULT=PASS"
    Check ($closeRequested) "$Take driver finished before the timeout"
    Check (-not $forced) "$Take OBS closed gracefully"
    Check ([bool]($text -match 'SBDRV driver unloaded') -and [bool]($text -match '\[patient-zero-obs\] unloaded')) "$Take modules unloaded"
    $crash = Get-ChildItem (Join-Path $cfg 'crashes') -ErrorAction SilentlyContinue | Where-Object LastWriteTime -gt $obsStart
    Check (-not [bool]$crash) "$Take no crash report"

    $ev = @(Get-Content $hostOut | Where-Object { $_ -like '{*}' } | ForEach-Object { $_ | ConvertFrom-Json })
    $s = $ev | Where-Object event -eq 'summary' | Select-Object -Last 1
    Check ($h.ExitCode -eq 0 -and $s) "$Take host exit 0 (got $($h.ExitCode))"
    if ($s) {
        Check ($s.null_mismatch -eq 0 -and $s.process_errors -eq 0) "$Take monitor path bit-exact for the whole run, before, during and after OBS closed ($($s.frames) frames)"
        $i = $ev | Where-Object event -eq 'instance' | Select-Object -Last 1
        if ($null -ne $i.busy_max_us) {
            # Same gate as T20 (Session 14): the harness thread runs at normal priority and Windows can
            # pre-empt it inside process(); the plug-in's own work is the thread's CPU time (cycles).
            Check ($i.busy_max_us -lt 1000) "$Take no process() call busy for 1 ms or more (busy max $([math]::Round($i.busy_max_us,1)) us; wall max $([math]::Round($s.process_max_us,1)) us, $($s.process_over_1ms) wall-clock pre-emptions over 1 ms); host late blocks $($s.late_blocks)"
        } else {
            Check ($s.process_over_1ms -eq 0) "$Take no process() call over 1 ms (max $([math]::Round($s.process_max_us,1)) us); host late blocks $($s.late_blocks)"
        }
        Check ($s.clip_complete -eq 1) "$Take clip played to the end"
        Check ($s.final_state -eq '53425354010010000100000000000000') "$Take plug-in state route A, bypass off"
    }
    $wav = Join-Path $outDir "t11-$Take.wav"
    if (Test-Path $wav) {
        $chk = & python -I (Join-Path $repo 'verification\audio_check.py') check (ConvertTo-Check48k $wav) 2>&1
        $chk | Set-Content (Join-Path $outDir "audio_check-$Take.json")
        $chk | ForEach-Object { Write-Host "  $_" }
        Check ($LASTEXITCODE -eq 0) "$Take recording passes audio_check.py"
    } else { Check $false "$Take recording exists" }
}

Invoke-Take 'take1' @('--route', 'A')
# "Reopen": OBS saved the collection on exit; the source must still be there on route A.
$saved = Get-Content $collectionFile -Raw | ConvertFrom-Json
$sbs = @($saved.sources | Where-Object id -eq 'patient_zero_audio_v1')
Check ($sbs.Count -eq 1 -and $sbs[0].settings.route -eq 1 -and $sbs[0].name -eq 'Patient Zero A') 'OBS-saved collection keeps one Patient Zero source on route A'
Copy-Item $collectionFile (Join-Path $outDir 'collection-after-take1.json')
Invoke-Take 'take2' @('--load-state', (Join-Path $outDir 'state-take1.bin'))
$loaded = Get-Content (Join-Path $outDir 'host-take2.jsonl') | Where-Object { $_ -like '*state_loaded*' } | ConvertFrom-Json
Check ($loaded -and $loaded.hex -eq '53425354010010000100000000000000') 'take2 plug-in route came from the saved state bytes (route A)'

Write-Host "evidence: $outDir"
if ($fail.Count) { $fail | ForEach-Object { Write-Host "FAIL  $_" }; Write-Host "M4 TRIAL FAIL ($hostName)"; exit 1 }
Write-Host "M4 TRIAL PASS ($hostName)"; exit 0
