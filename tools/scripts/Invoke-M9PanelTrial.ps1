# SPDX-License-Identifier: MIT
<#
.SYNOPSIS
  M9/M10 dock trial (docs/13 steps 2-5; docs/14 and docs/15 for the R9 list) in an ISOLATED
  portable OBS.
.DESCRIPTION
  1. Copies the extracted portable host (-HostRoot) to out/m9/host-<name>, without its logs, and
     stages patient-zero-obs, patient-zero-follow and patient-zero-panel from
     adapters/obs/build_x64/RelWithDebInfo. Writes a scene collection "SBM9" with one
     "Patient Zero" source set to Off (route 0), removes any [PatientZero] section from the copied
     user.ini (so follow starts off), and points the profile's recording path at this trial's
     output folder.
  2. Starts sb-publish on route C (48 kHz) with a scripted transport, then launches
     obs64.exe --portable --multi with SB_PANEL_TRIAL=<folder>. The dock shows itself, opens the
     first row and clicks C after 5 s, clicks the follow switch in the gear popover after 8 s,
     and logs each view change (and saves a PNG of it).
  3. Closes OBS gracefully once the transport has stopped and the companion's stop hold has run,
     then checks: module load lines and runtime Qt; the dock's view sequence; route 3 saved in the
     collection; [PatientZero] FollowTransport=true saved in user.ini (R9); the row marked as
     followed; exactly one recording in the output folder;
     panel and companion unload lines; no crash report.
  Never touches C:\Program Files\obs-studio, %APPDATA%\obs-studio or %ProgramData%. Route C must
  be free (checked with sb-inspect).
#>
param(
    [string]$HostRoot = 'out\hosts\obs-33.0.3',
    [string]$BinDir = 'out\ipc\tools\ipc\RelWithDebInfo',
    [int]$TimeoutSeconds = 180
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
$outDir = Join-Path $repo "out\m9\trial-$hostName-$stamp"
$recDir = Join-Path $outDir 'recordings'
New-Item -ItemType Directory -Force $outDir, $recDir | Out-Null

$inspect = & (Join-Path $BinDir 'sb-inspect.exe') --route C --json 2>$null | Select-Object -Last 1 | ConvertFrom-Json
if ($inspect.state -ne 'absent' -or $inspect.writer_lease_object -or $inspect.reader_lease_object) { throw "route C is in use in this logon session; the trial needs it free ($($inspect | ConvertTo-Json -Compress))" }

# ---- isolated host copy ------------------------------------------------------------------
$root = Join-Path $repo "out\m9\host-$hostName"
robocopy $HostRoot $root /MIR /NFL /NDL /NJH /NJS /XD (Join-Path $HostRoot 'config\obs-studio\logs') (Join-Path $HostRoot 'config\obs-studio\crashes') (Join-Path $HostRoot 'config\obs-studio\profiler_data') | Out-Null
if ($LASTEXITCODE -ge 8) { throw "host copy failed ($LASTEXITCODE)" }
$build = Join-Path $repo 'adapters\obs\build_x64\RelWithDebInfo'
New-Item -ItemType Directory -Force (Join-Path $root 'obs-plugins\64bit'), (Join-Path $root 'data\obs-plugins\patient-zero-obs\locale') | Out-Null
foreach ($m in 'patient-zero-obs', 'patient-zero-follow', 'patient-zero-panel') {
    Copy-Item (Join-Path $build "$m.dll") (Join-Path $root 'obs-plugins\64bit\') -Force
}
Copy-Item (Join-Path $repo 'adapters\obs\data\locale\en-US.ini') (Join-Path $root 'data\obs-plugins\patient-zero-obs\locale\') -Force

$cfg = Join-Path $root 'config\obs-studio'
$sceneUuid = [guid]::NewGuid().ToString(); $srcUuid = [guid]::NewGuid().ToString()
$collection = [ordered]@{
    name = 'SBM9'
    sources = @(
        [ordered]@{ name = 'Scene'; uuid = $sceneUuid; id = 'scene'; versioned_id = 'scene'
            settings = [ordered]@{ id_counter = 1; custom_size = $false
                items = @([ordered]@{ name = 'Patient Zero'; source_uuid = $srcUuid; visible = $true; locked = $false; id = 1 }) }
            mixers = 0; enabled = $true; muted = $false },
        [ordered]@{ name = 'Patient Zero'; uuid = $srcUuid; id = 'patient_zero_audio_v1'; versioned_id = 'patient_zero_audio_v1'
            settings = [ordered]@{ route = 0 }; mixers = 255; volume = 1.0; balance = 0.5; enabled = $true; muted = $false
            monitoring_type = 0 })
    groups = @(); scene_order = @([ordered]@{ name = 'Scene' })
    current_scene = 'Scene'; current_program_scene = 'Scene'; current_transition = 'Fade'; transition_duration = 300
    transitions = @()
}
$collectionFile = Join-Path $cfg 'basic\scenes\SBM9.json'
$collection | ConvertTo-Json -Depth 20 | Set-Content $collectionFile -Encoding utf8NoBOM
$userIni = Join-Path $cfg 'user.ini'
$ini = Get-Content $userIni -Raw
$ini = $ini -replace '(?m)^SceneCollection=.*$', 'SceneCollection=SBM9' -replace '(?m)^SceneCollectionFile=.*$', 'SceneCollectionFile=SBM9.json'
$ini = $ini -replace '(?ms)^\[PatientZero\]\r?\n(?:[^\[].*?\r?\n)*', ''  # R9: follow starts off
Set-Content $userIni $ini -Encoding utf8BOM -NoNewline
$profileIni = Join-Path $cfg 'basic\profiles\Untitled\basic.ini'
$pini = Get-Content $profileIni -Raw
if ($pini -notmatch '(?m)^FilePath=') { throw "no SimpleOutput FilePath in $profileIni" }
$pini = $pini -replace '(?m)^FilePath=.*$', ('FilePath=' + ($recDir -replace '\\', '\\\\')) -replace '(?m)^SampleRate=.*$', 'SampleRate=48000'
Set-Content $profileIni $pini -Encoding utf8BOM -NoNewline

# ---- run ---------------------------------------------------------------------------------
# Timeline (s from OBS start): panel clicks C at ~5, follow at ~8; Cubase "plays" 20-30.
$pubOut = Join-Path $outDir 'publish.jsonl'
$pub = Start-Process -FilePath (Join-Path $BinDir 'sb-publish.exe') -PassThru -NoNewWindow -RedirectStandardOutput $pubOut `
    -RedirectStandardError (Join-Path $outDir 'publish.err.txt') `
    -ArgumentList '--route', 'C', '--rate', '48000', '--block', '128', '--signal', 'stereo-id', '--seconds', '45', '--transport', 'stop@1s,play@20s,stop@30s', '--json'
$null = $pub.Handle
$shots = Join-Path $outDir 'panel'
New-Item -ItemType Directory -Force $shots | Out-Null
$env:SB_PANEL_TRIAL = $shots  # the panel saves a PNG per view change here
$bin = Join-Path $root 'bin\64bit'
$obs = Start-Process -FilePath (Join-Path $bin 'obs64.exe') -WorkingDirectory $bin -PassThru `
    -ArgumentList '--portable', '--multi', '--disable-updater', '--disable-shutdown-check', '--disable-missing-files-check', '--collection', 'SBM9'
$null = $obs.Handle
Remove-Item Env:SB_PANEL_TRIAL
Write-Host "OBS pid $($obs.Id) host $root; publisher pid $($pub.Id)"
$logs = Join-Path $cfg 'logs'
$log = $null; $forced = $false
$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
try {
    while ((Get-Date) -lt $deadline -and -not $obs.HasExited) {
        Start-Sleep -Milliseconds 500
        if (-not $log) { $log = Get-ChildItem $logs -Filter *.txt -ErrorAction SilentlyContinue | Where-Object CreationTime -ge $obs.StartTime.AddSeconds(-2) | Sort-Object CreationTime | Select-Object -Last 1; continue }
        # Done once the companion has stopped its take (or 40 s have passed since start).
        $stopped = Select-String -LiteralPath $log.FullName -Pattern 'Recording Stop' -Quiet
        $age = ((Get-Date) - $obs.StartTime).TotalSeconds
        if (($stopped -and $age -gt 34) -or $age -gt 50) {
            $vst3 = Test-Path (Join-Path $root 'core\obs-vst3')
            if (-not $vst3 -or (Select-String -LiteralPath $log.FullName -Pattern 'VST3 Scanner\] Completed scan' -Quiet)) { break }
        }
    }
} finally {
    if (-not $obs.HasExited) {
        [void]$obs.CloseMainWindow()
        if (-not $obs.WaitForExit(30000)) { Stop-Process -Id $obs.Id; $forced = $true; Write-Host 'OBS did not close gracefully; stopped' }
    }
    if (-not $pub.HasExited) { Stop-Process -Id $pub.Id -Force; $pub.WaitForExit() }
}
if (-not $log) { throw 'no OBS log found' }
Copy-Item $log.FullName (Join-Path $outDir 'obs-log.txt')
Copy-Item $collectionFile (Join-Path $outDir 'SBM9.json')
$text = Get-Content $log.FullName
$lines = $text | Select-String '\[patient-zero-(panel|follow)\]|\[patient-zero-obs\]|Recording Start|Recording Stop|==== Recording' | ForEach-Object { $_.Line }
$lines | Set-Content (Join-Path $outDir 'module-lines.txt')

# ---- checks ------------------------------------------------------------------------------
$checks = [System.Collections.Generic.List[object]]::new()
function Check([string]$Name, [bool]$Ok, [string]$Detail = '') { $script:checks.Add([pscustomobject]@{ Check = $Name; Result = $(if ($Ok) { 'PASS' } else { 'FAIL' }); Detail = $Detail }) }
$loaded = $text | Select-String '\[patient-zero-panel\] loaded' | Select-Object -First 1
Check 'panel loaded' ([bool]$loaded) $(if ($loaded) { $loaded.Line.Trim() })
Check 'follow loaded' ([bool]($text | Select-String '\[patient-zero-follow\] loaded' -Quiet))
Check 'trial clicked C' ([bool]($text | Select-String 'patient-zero-panel\] trial: click C' -Quiet))
Check 'trial clicked follow' ([bool]($text | Select-String 'patient-zero-panel\] trial: click follow' -Quiet))
$views = @($text | Select-String 'trial view: (.*)$' | ForEach-Object { $_.Matches[0].Groups[1].Value })
$views | Set-Content (Join-Path $outDir 'views.txt')
function Seen([string]$Pattern) { [bool]($views | Where-Object { $_ -match $Pattern } | Select-Object -First 1) }
Check 'view OFF before click' (Seen 'big=\S+ status=OFF ')
Check 'view HEARING on C' (Seen 'big=C status=HEARING')
Check 'view follow ready' (Seen 'switch=on cubase=STOPPED rec=READY')
Check 'view our take' (Seen 'switch=on cubase=PLAYING rec=REC . STARTED BY PATIENT ZERO')
Check 'view stop hold' (Seen 'rec=REC . STOPS IN')
Check 'never shown as a manual take' (-not (Seen 'YOURS')) 'the trial starts no recording by hand'
$hold = [array]::FindIndex([string[]]$views, [Predicate[string]] { param($v) $v -match 'rec=REC . STOPS IN' })
$after = if ($hold -ge 0 -and $hold -lt $views.Count - 1) { @($views[($hold + 1)..($views.Count - 1)] | Where-Object { $_ -match 'STARTED BY PATIENT ZERO' }) } else { @() }
Check 'no restart view after hold' ($hold -ge 0 -and $after.Count -eq 0) "$($after.Count) view(s)"
$saved = Get-Content $collectionFile -Raw | ConvertFrom-Json
$src = $saved.sources | Where-Object { $_.id -eq 'patient_zero_audio_v1' } | Select-Object -First 1
Check 'route C saved' ($src.settings.route -eq 3) "route=$($src.settings.route)"
$uini = Get-Content $userIni -Raw
$followSaved = $uini -match '(?ms)^\[PatientZero\][^\[]*^FollowTransport=true'
Check 'follow saved in user.ini (R9)' $followSaved $(if (-not $followSaved) { 'no [PatientZero] FollowTransport=true' })
Check 'no per-source follow key written' ($null -eq $src.settings.follow_transport) "follow_transport=$($src.settings.follow_transport)"
Check 'row marked as followed' (Seen 'rows=\[Patient Zero:C:HEARING:followed\]')
$recs = @(Get-ChildItem $recDir -File -ErrorAction SilentlyContinue)
Check 'one recording' ($recs.Count -eq 1) "$($recs.Count) file(s)"
Check 'panel unloaded' ([bool]($text | Select-String '\[patient-zero-panel\] unloaded' -Quiet))
Check 'follow unloaded' ([bool]($text | Select-String '\[patient-zero-follow\] unloaded' -Quiet))
$crashes = @(Get-ChildItem (Join-Path $cfg 'crashes') -File -ErrorAction SilentlyContinue | Where-Object LastWriteTime -ge $obs.StartTime)
Check 'no crash report' ($crashes.Count -eq 0) "$($crashes.Count)"
Check 'graceful close' (-not $forced)
$checks | Format-Table -AutoSize | Out-String -Width 200 | Write-Host
$checks | ConvertTo-Json | Set-Content (Join-Path $outDir 'checks.json')
$failed = @($checks | Where-Object Result -eq 'FAIL').Count
Write-Host ("RESULT={0} ({1} checks, {2} failed) -> {3}" -f $(if ($failed) { 'FAIL' } else { 'PASS' }), $checks.Count, $failed, $outDir)
exit $failed
