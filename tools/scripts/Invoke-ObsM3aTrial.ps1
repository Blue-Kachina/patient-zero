<#
.SYNOPSIS
  M3a host trial (docs/09 T08 + OBS lifecycle part of T12) in an ISOLATED portable OBS.

.DESCRIPTION
  1. Builds adapters/obs (patient-zero-obs.dll) and the test-only driver
     tools/probes/obs-m3a-driver from a clean copy of the pinned template (out/m3a/obs-driver).
  2. Copies the already-extracted portable host (-HostRoot, default out/hosts/obs-33.0.3) to
     out/m3a/host-<name>, without its logs, and writes a scene collection "SBM3a" whose program
     scene holds one "Patient Zero A" source (route A). Global audio devices are absent from the
     collection, so they are disabled: mix track 1 carries only Patient Zero.
  3. Launches obs64.exe --portable --multi from that copy with SB_DRV_OUT set, and answers the
     driver's "SBDRV want=..." log lines by starting sb-publish (counter / bursts / counter).
  4. Closes OBS gracefully, checks RESULT=PASS, module unload lines, and runs
     verification/audio_check.py on the recorded track-1 WAV.
  Never touches C:\Program Files\obs-studio, %APPDATA%\obs-studio or %ProgramData%.
  The receiver uses the production route names (it has no test namespace); a writer on route A in
  the same logon session would collide, so the trial refuses to start if route A is in use.
#>
param(
    [string]$HostRoot = 'out\hosts\obs-33.0.3',
    [string]$BinDir = 'out\ipc\tools\ipc\RelWithDebInfo',
    [ValidateSet(44100, 48000)][int]$MixRate = 48000,   # OBS Settings > Audio > Sample Rate (R5)
    [int]$TimeoutSeconds = 420
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Set-Location $repo
$HostRoot = (Resolve-Path $HostRoot).Path
$BinDir = (Resolve-Path $BinDir).Path
if ($HostRoot -like "$env:ProgramFiles*" -or $HostRoot -like "$env:APPDATA*") { throw "refusing non-isolated host $HostRoot" }
if (-not (Test-Path (Join-Path $HostRoot 'portable_mode.txt'))) { throw "$HostRoot is not a portable OBS" }
$hostName = Split-Path $HostRoot -Leaf
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$outDir = Join-Path $repo "out\m3a\trial-$hostName$(if ($MixRate -ne 48000) { "-mix$MixRate" })-$stamp"
New-Item -ItemType Directory -Force $outDir | Out-Null

# ---- route A must be free ----------------------------------------------------------------
$inspect = & (Join-Path $BinDir 'sb-inspect.exe') --route A --json 2>$null | Select-Object -Last 1 | ConvertFrom-Json
if ($inspect.state -ne 'absent' -or $inspect.writer_lease_object -or $inspect.reader_lease_object) { throw "route A is in use in this logon session; trial needs it free ($($inspect | ConvertTo-Json -Compress))" }

# ---- build adapter and driver -----------------------------------------------------------
Push-Location (Join-Path $repo 'adapters\obs')
try {
    cmake --build --preset windows-x64-local *> (Join-Path $outDir 'adapter-build.log')
    if ($LASTEXITCODE) { throw 'adapter build failed; see adapter-build.log' }
} finally { Pop-Location }
$stock = Join-Path $repo 'out\m0\obs-template-stock'
$drv = Join-Path $repo 'out\m3a\obs-driver'
if (-not (Test-Path $drv)) {
    robocopy $stock $drv /E /NFL /NDL /NJH /NJS /XD build_x64 (Join-Path $stock '.deps\obs-studio-31.1.1\build_x64') (Join-Path $stock '.deps\obs-studio-31.1.1\build_x86') | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "robocopy failed ($LASTEXITCODE)" }
    Copy-Item (Join-Path $repo 'out\m0\obs-probe\CMakeUserPresets.json') $drv -Force
    $bs = Get-Content (Join-Path $drv 'buildspec.json') -Raw | ConvertFrom-Json
    $bs.name = 'patient-zero-m3a-driver'; $bs.displayName = 'Patient Zero M3a driver (test only)'
    $bs | ConvertTo-Json -Depth 20 | Set-Content (Join-Path $drv 'buildspec.json') -Encoding utf8NoBOM
    Add-Content (Join-Path $drv 'CMakeLists.txt') "`ntarget_link_libraries(`${CMAKE_PROJECT_NAME} PRIVATE psapi)`n"
}
Copy-Item (Join-Path $repo 'tools\probes\obs-m3a-driver\driver-main.c') (Join-Path $drv 'src\plugin-main.c') -Force
Push-Location $drv
try {
    if (-not (Test-Path 'build_x64')) {
        cmake --preset windows-x64-local *> (Join-Path $outDir 'driver-configure.log')
        if ($LASTEXITCODE) { throw 'driver configure failed; see driver-configure.log' }
    }
    cmake --build --preset windows-x64-local *> (Join-Path $outDir 'driver-build.log')
    if ($LASTEXITCODE) { throw 'driver build failed; see driver-build.log' }
} finally { Pop-Location }

# ---- isolated host copy -----------------------------------------------------------------
$root = Join-Path $repo "out\m3a\host-$hostName"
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
    name = 'SBM3a'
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
$collection | ConvertTo-Json -Depth 20 | Set-Content (Join-Path $cfg 'basic\scenes\SBM3a.json') -Encoding utf8NoBOM
$userIni = Join-Path $cfg 'user.ini'
$ini = Get-Content $userIni -Raw
$ini = $ini -replace '(?m)^SceneCollection=.*$', 'SceneCollection=SBM3a' -replace '(?m)^SceneCollectionFile=.*$', 'SceneCollectionFile=SBM3a.json'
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

# ---- run --------------------------------------------------------------------------------
$bin = Join-Path $root 'bin\64bit'
$logs = Join-Path $cfg 'logs'
$env:SB_DRV_OUT = $outDir
$pubs = [System.Collections.Generic.List[object]]::new()
function Start-Pub([string]$Signal, [int]$Seconds, [string]$Label, [int]$Rate = 48000, [int]$LeadMs = 0) {
    $o = Join-Path $outDir "$Label.jsonl"; $e = Join-Path $outDir "$Label.err.txt"
    $p = Start-Process -FilePath (Join-Path $BinDir 'sb-publish.exe') -PassThru -NoNewWindow -RedirectStandardOutput $o -RedirectStandardError $e `
        -ArgumentList '--route', 'A', '--rate', "$Rate", '--block', '128', '--signal', $Signal, '--seconds', "$Seconds", '--lead-ms', "$LeadMs", '--json'
    $null = $p.Handle
    $script:pubs.Add([pscustomobject]@{ P = $p; Label = $Label; Out = $o })
    Write-Host ("  publisher {0} pid {1} signal {2} for {3} s" -f $Label, $p.Id, $Signal, $Seconds)
}
$obs = Start-Process -FilePath (Join-Path $bin 'obs64.exe') -WorkingDirectory $bin -PassThru `
    -ArgumentList '--portable', '--multi', '--disable-updater', '--disable-shutdown-check', '--disable-missing-files-check', '--collection', 'SBM3a'
$null = $obs.Handle
Remove-Item Env:SB_DRV_OUT
Write-Host "OBS pid $($obs.Id) host $root"
$handled = @{}; $log = $null; $forced = $false; $closeRequested = $false
$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
try {
    while ((Get-Date) -lt $deadline -and -not $obs.HasExited) {
        Start-Sleep -Milliseconds 250
        # Only this launch's log: the isolated host keeps earlier runs' logs.
        if (-not $log) { $log = Get-ChildItem $logs -Filter *.txt -ErrorAction SilentlyContinue | Where-Object CreationTime -ge $obs.StartTime.AddSeconds(-2) | Sort-Object CreationTime | Select-Object -Last 1; continue }
        $wants = @(Select-String -LiteralPath $log.FullName -Pattern 'SBDRV want=(\S+)' | ForEach-Object { $_.Matches[0].Groups[1].Value })
        foreach ($w in $wants) {
            if ($handled[$w]) { continue }
            $handled[$w] = $true
            Write-Host "  driver wants $w"
            switch ($w) {
                { $_ -like 'tones-*' -and $_ -notlike '*-stop' } {
                    $hz = [int]($_ -replace '^tones-', '')
                    Start-Pub 'stereo-id' $(if ($hz -eq 48000) { 20 } else { 7 }) "pub-tones-$hz" $hz
                }
                # tones-<rate>-stop needs no action: the publisher retires on its own (7 s, or 20 s at 48 kHz)
                # 20 s of zeros first, like T11's "allow both sides to connect": the drift controller
                # sheds the priming overshoot (<= one tick, at up to 500 ppm) before the markers.
                'bursts' { Start-Pub 'bursts' 32 'pub-bursts' 48000 20000 }
                'lifecycle' { Start-Pub 'counter' 300 'pub-lifecycle' }
                'close' { $closeRequested = $true }
            }
        }
        if ($closeRequested) {
            $vst3 = Test-Path (Join-Path $root 'core\obs-vst3')
            if (-not $vst3 -or (Select-String -LiteralPath $log.FullName -Pattern 'VST3 Scanner\] Completed scan' -Quiet)) { break }
        }
    }
} finally {
    if (-not $obs.HasExited) {
        [void]$obs.CloseMainWindow()
        if (-not $obs.WaitForExit(30000)) { Stop-Process -Id $obs.Id; $forced = $true; Write-Host 'OBS did not close gracefully; stopped' }
    }
    foreach ($t in $pubs) { if (-not $t.P.HasExited) { Stop-Process -Id $t.P.Id -Force; $t.P.WaitForExit() } }
}
if (-not $log) { throw 'no OBS log found' }
Copy-Item $log.FullName (Join-Path $outDir 'obs-log.txt')
$text = Get-Content $log.FullName
$text | Select-String 'SBDRV|\[patient-zero-obs\]' | ForEach-Object { $_.Line } | Set-Content (Join-Path $outDir 'driver-lines.txt')
$text | Select-String 'SBDRV (ok|FAIL|stats|worst|found|RESULT|failures)' | ForEach-Object { Write-Host $_.Line }

$fail = [System.Collections.Generic.List[string]]::new()
if (-not ($text -match 'SBDRV RESULT=PASS')) { $fail.Add('driver RESULT not PASS') }
if (-not ($text -match 'SBDRV driver unloaded')) { $fail.Add('driver did not unload') }
if (-not ($text -match '\[patient-zero-obs\] unloaded')) { $fail.Add('patient-zero-obs did not unload') }
if (-not $closeRequested) { $fail.Add('driver never asked to close (timeout?)') }
if ($forced) { $fail.Add('OBS forced stop') }
$joins = @($text | Select-String 'worker joined in (\d+) us' | ForEach-Object { [long]$_.Matches[0].Groups[1].Value })
if ($joins.Count) {
    $mx = ($joins | Measure-Object -Maximum).Maximum
    Write-Host "  source destroys: $($joins.Count), worst worker join $mx us"
    if ($mx -ge 2000000) { $fail.Add("worker join $mx us >= 2 s") }
}
$crash = Get-ChildItem (Join-Path $cfg 'crashes') -ErrorAction SilentlyContinue | Where-Object LastWriteTime -gt $obs.StartTime
if ($crash) { $fail.Add("crash report written: $($crash.Name -join ', ')") }

$wav = Join-Path $outDir 't08-track1.wav'
if (Test-Path $wav) {
    $chk = & python -I (Join-Path $repo 'verification\audio_check.py') check (ConvertTo-Check48k $wav) 2>&1
    $chk | Set-Content (Join-Path $outDir 'audio_check.json')
    $chk | ForEach-Object { Write-Host "  $_" }
    if ($LASTEXITCODE) { $fail.Add('audio_check failed') }
} else { $fail.Add('no T08 recording') }

Write-Host "evidence: $outDir"
if ($fail.Count) { $fail | ForEach-Object { Write-Host "FAIL  $_" }; Write-Host 'M3a HOST TRIAL FAIL'; exit 1 }
Write-Host 'M3a HOST TRIAL PASS'; exit 0
