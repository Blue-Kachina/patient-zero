# SPDX-License-Identifier: MIT
<#
.SYNOPSIS
  M8 split-on-replay trial ("new file each time Cubase plays", docs/12) in an ISOLATED portable OBS.
.DESCRIPTION
  1. Copies the extracted portable host (-HostRoot) to out/m8/host-<name>, without its logs, and
     stages patient-zero-obs and patient-zero-follow from adapters/obs/build_x64/RelWithDebInfo.
     Writes a scene collection "SBM8" with one "Patient Zero" source on route C, and turns follow
     and split on OBS-wide in user.ini ([PatientZero], decision R9). Puts the profile in Advanced output mode, MKV, into
     this trial's folder, with manual file splitting on (off with -NoObsSplit) and x264 keyframes
     every second.
  2. Starts sb-publish on route C with the transport
       stop@1s, play@10s, stop@16s, play@17s, none@23s, play@24s, stop@30s
     The 1 s stop and the 1 s unknown gap (Cubase restarting the plug-in between export ranges,
     trial M8-O2) each come back to playing during the take.
  3. Closes OBS gracefully after the companion's stop, then checks: two "new file requested"
     lines and three files of about 7, 7 and 7.5 s (MKV Duration elements); with -NoObsSplit, one
     refusal line and one file; one Recording Start and Stop; companion unload; no crash.
  Never touches C:\Program Files\obs-studio, %APPDATA%\obs-studio or %ProgramData%. Route C must
  be free (checked with sb-inspect).
#>
param(
    [string]$HostRoot = 'out\hosts\obs-33.1.0-beta1',
    [string]$BinDir = 'out\ipc\tools\ipc\RelWithDebInfo',
    [switch]$NoObsSplit,
    [int]$TimeoutSeconds = 120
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
$variant = if ($NoObsSplit) { 'nosplit' } else { 'split' }
$outDir = Join-Path $repo "out\m8\split-$variant-$hostName-$stamp"
$recDir = Join-Path $outDir 'recordings'
New-Item -ItemType Directory -Force $outDir, $recDir | Out-Null

$inspect = & (Join-Path $BinDir 'sb-inspect.exe') --route C --json 2>$null | Select-Object -Last 1 | ConvertFrom-Json
if ($inspect.state -ne 'absent' -or $inspect.writer_lease_object -or $inspect.reader_lease_object) { throw "route C is in use in this logon session; the trial needs it free" }

# ---- isolated host copy ------------------------------------------------------------------
$root = Join-Path $repo "out\m8\host-$hostName"
robocopy $HostRoot $root /MIR /NFL /NDL /NJH /NJS /XD (Join-Path $HostRoot 'config\obs-studio\logs') (Join-Path $HostRoot 'config\obs-studio\crashes') (Join-Path $HostRoot 'config\obs-studio\profiler_data') | Out-Null
if ($LASTEXITCODE -ge 8) { throw "host copy failed ($LASTEXITCODE)" }
$build = Join-Path $repo 'adapters\obs\build_x64\RelWithDebInfo'
New-Item -ItemType Directory -Force (Join-Path $root 'obs-plugins\64bit'), (Join-Path $root 'data\obs-plugins\patient-zero-obs\locale') | Out-Null
foreach ($m in 'patient-zero-obs', 'patient-zero-follow') { Copy-Item (Join-Path $build "$m.dll") (Join-Path $root 'obs-plugins\64bit\') -Force }
Copy-Item (Join-Path $repo 'adapters\obs\data\locale\en-US.ini') (Join-Path $root 'data\obs-plugins\patient-zero-obs\locale\') -Force

$cfg = Join-Path $root 'config\obs-studio'
$sceneUuid = [guid]::NewGuid().ToString(); $srcUuid = [guid]::NewGuid().ToString()
$collection = [ordered]@{
    name = 'SBM8'
    sources = @(
        [ordered]@{ name = 'Scene'; uuid = $sceneUuid; id = 'scene'; versioned_id = 'scene'
            settings = [ordered]@{ id_counter = 1; custom_size = $false
                items = @([ordered]@{ name = 'Patient Zero'; source_uuid = $srcUuid; visible = $true; locked = $false; id = 1 }) }
            mixers = 0; enabled = $true; muted = $false },
        [ordered]@{ name = 'Patient Zero'; uuid = $srcUuid; id = 'patient_zero_audio_v1'; versioned_id = 'patient_zero_audio_v1'
            settings = [ordered]@{ route = 3 }
            mixers = 255; volume = 1.0; balance = 0.5; enabled = $true; muted = $false; monitoring_type = 0 })
    groups = @(); scene_order = @([ordered]@{ name = 'Scene' })
    current_scene = 'Scene'; current_program_scene = 'Scene'; current_transition = 'Fade'; transition_duration = 300
    transitions = @()
}
$collectionFile = Join-Path $cfg 'basic\scenes\SBM8.json'
$collection | ConvertTo-Json -Depth 20 | Set-Content $collectionFile -Encoding utf8NoBOM
$userIni = Join-Path $cfg 'user.ini'
$ini = Get-Content $userIni -Raw
$ini = $ini -replace '(?m)^SceneCollection=.*$', 'SceneCollection=SBM8' -replace '(?m)^SceneCollectionFile=.*$', 'SceneCollectionFile=SBM8.json'
# R9 (docs/15): follow and split are OBS-wide settings of the companion, in the user config.
$ini = $ini -replace '(?ms)^\[PatientZero\]\r?\n(?:[^\[].*?\r?\n)*', ''
$ini = $ini.TrimEnd() + "`r`n`r`n[PatientZero]`r`nFollowTransport=true`r`nFollowSplit=true`r`n"
Set-Content $userIni $ini -Encoding utf8BOM -NoNewline

# Profile: Advanced output, MKV into the trial folder, manual splitting, 1 s keyframes.
$profDir = Join-Path $cfg 'basic\profiles\Untitled'
$profileIni = Join-Path $profDir 'basic.ini'
$lines = [System.Collections.Generic.List[string]](Get-Content $profileIni)
function Set-Ini([string]$Section, [string]$Key, [string]$Value) {
    $start = $lines.IndexOf("[$Section]")
    if ($start -lt 0) { $lines.Add("[$Section]"); $start = $lines.Count - 1 }
    $end = $start + 1
    while ($end -lt $lines.Count -and -not $lines[$end].StartsWith('[')) { $end++ }
    for ($i = $start + 1; $i -lt $end; $i++) { if ($lines[$i] -like "$Key=*") { $lines[$i] = "$Key=$Value"; return } }
    $lines.Insert($end, "$Key=$Value")
}
$recPathIni = $recDir -replace '\\', '\\'
Set-Ini 'Output' 'Mode' 'Advanced'
Set-Ini 'AdvOut' 'RecType' 'Standard'
Set-Ini 'AdvOut' 'RecFilePath' $recPathIni
Set-Ini 'AdvOut' 'RecFormat2' 'mkv'
Set-Ini 'AdvOut' 'RecEncoder' 'none'
Set-Ini 'AdvOut' 'Encoder' 'obs_x264'
Set-Ini 'AdvOut' 'RecSplitFile' $(if ($NoObsSplit) { 'false' } else { 'true' })
Set-Ini 'AdvOut' 'RecSplitFileType' 'Manual'
Set-Ini 'Audio' 'SampleRate' '48000'
$lines | Set-Content $profileIni -Encoding utf8BOM
'{"rate_control":"CBR","bitrate":2500,"keyint_sec":1,"preset":"veryfast"}' | Set-Content (Join-Path $profDir 'streamEncoder.json') -Encoding utf8NoBOM

# ---- run ---------------------------------------------------------------------------------
$schedule = 'stop@1s,play@10s,stop@16s,play@17s,none@23s,play@24s,stop@30s'
$pubOut = Join-Path $outDir 'publish.jsonl'
$pub = Start-Process -FilePath (Join-Path $BinDir 'sb-publish.exe') -PassThru -NoNewWindow -RedirectStandardOutput $pubOut `
    -RedirectStandardError (Join-Path $outDir 'publish.err.txt') `
    -ArgumentList '--route', 'C', '--rate', '48000', '--block', '128', '--signal', 'stereo-id', '--seconds', '45', '--transport', $schedule, '--json'
$null = $pub.Handle
$bin = Join-Path $root 'bin\64bit'
$obs = Start-Process -FilePath (Join-Path $bin 'obs64.exe') -WorkingDirectory $bin -PassThru `
    -ArgumentList '--portable', '--multi', '--disable-updater', '--disable-shutdown-check', '--disable-missing-files-check', '--collection', 'SBM8'
$null = $obs.Handle
Write-Host "OBS pid $($obs.Id) host $root; publisher pid $($pub.Id); $variant"
$logs = Join-Path $cfg 'logs'
$log = $null; $forced = $false
$deadline = (Get-Date).AddSeconds($TimeoutSeconds)
try {
    while ((Get-Date) -lt $deadline -and -not $obs.HasExited) {
        Start-Sleep -Milliseconds 500
        if (-not $log) { $log = Get-ChildItem $logs -Filter *.txt -ErrorAction SilentlyContinue | Where-Object CreationTime -ge $obs.StartTime.AddSeconds(-2) | Sort-Object CreationTime | Select-Object -Last 1; continue }
        $stopped = Select-String -LiteralPath $log.FullName -Pattern 'Recording Stop' -Quiet
        $age = ((Get-Date) - $obs.StartTime).TotalSeconds
        if (($stopped -and $age -gt 33) -or $age -gt 50) {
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
$text = Get-Content $log.FullName
$text | Select-String '\[patient-zero-(follow|obs)\]|==== Recording|split|Changing output|Writing file|stopped$' | ForEach-Object { $_.Line } | Set-Content (Join-Path $outDir 'module-lines.txt')

# MKV Segment Info Duration (ID 0x4489, float64 or float32) times TimecodeScale (default 1 ms).
function Get-MkvSeconds([string]$Path) {
    $fs = [IO.File]::OpenRead($Path)
    try { $buf = New-Object byte[] ([Math]::Min(65536, $fs.Length)); [void]$fs.Read($buf, 0, $buf.Length) } finally { $fs.Dispose() }
    $scale = 1000000.0
    for ($i = 0; $i -lt $buf.Length - 8; $i++) {
        if ($buf[$i] -eq 0x2A -and $buf[$i + 1] -eq 0xD7 -and $buf[$i + 2] -eq 0xB1) {
            $n = $buf[$i + 3] -band 0x0F; $v = 0
            for ($k = 0; $k -lt $n; $k++) { $v = $v * 256 + $buf[$i + 4 + $k] }
            if ($v -gt 0) { $scale = [double]$v }
            break
        }
    }
    for ($i = 0; $i -lt $buf.Length - 10; $i++) {
        if ($buf[$i] -eq 0x44 -and $buf[$i + 1] -eq 0x89 -and ($buf[$i + 2] -eq 0x88 -or $buf[$i + 2] -eq 0x84)) {
            $len = $buf[$i + 2] -band 0x0F
            $b = $buf[($i + 3)..($i + 2 + $len)]; [array]::Reverse($b)
            $d = if ($len -eq 8) { [BitConverter]::ToDouble([byte[]]$b, 0) } else { [BitConverter]::ToSingle([byte[]]$b, 0) }
            return [Math]::Round($d * $scale / 1e9, 3)
        }
    }
    return -1
}

# ---- checks ------------------------------------------------------------------------------
$checks = [System.Collections.Generic.List[object]]::new()
function Check([string]$Name, [bool]$Ok, [string]$Detail = '') { $script:checks.Add([pscustomobject]@{ Check = $Name; Result = $(if ($Ok) { 'PASS' } else { 'FAIL' }); Detail = $Detail }) }
function Count([string]$Pattern) { @($text | Select-String -Pattern $Pattern).Count }
Check 'follow loaded' ((Count '\[patient-zero-follow\] loaded') -eq 1)
Check 'follow and split read from user.ini (R9)' ((Count '\[patient-zero-follow\] loaded.*follow=on split=on') -eq 1)
Check 'one Recording Start' ((Count '==== Recording Start') -eq 1) "$(Count '==== Recording Start')"
Check 'one Recording Stop' ((Count '==== Recording Stop') -eq 1) "$(Count '==== Recording Stop')"
Check 'stop after the hold' ((Count 'follow: stop requested \(Cubase stopped for the hold time\)') -eq 1)
$recs = @(Get-ChildItem $recDir -File -Filter *.mkv -ErrorAction SilentlyContinue | Sort-Object Name)
$durs = @($recs | ForEach-Object { Get-MkvSeconds $_.FullName })
$durText = ($durs | ForEach-Object { '{0:0.000}' -f $_ }) -join ' / '
if ($NoObsSplit) {
    Check 'split asked at each replay' ((Count 'follow: new file requested') -eq 2) "$(Count 'follow: new file requested')"
    Check 'refusal logged once' ((Count 'OBS did not split the file') -eq 1) "$(Count 'OBS did not split the file')"
    Check 'one file' ($recs.Count -eq 1) "$($recs.Count) file(s): $durText s"
    Check 'take kept going (~22 s)' ($recs.Count -eq 1 -and [Math]::Abs($durs[0] - 22) -lt 2) "$durText s"
} else {
    Check 'two splits requested' ((Count 'follow: new file requested') -eq 2) "$(Count 'follow: new file requested')"
    Check 'no refusal' ((Count 'OBS did not split the file') -eq 0)
    Check 'three files' ($recs.Count -eq 3) "$($recs.Count) file(s): $durText s"
    if ($recs.Count -eq 3) {
        Check 'file 1 ~7 s (play to replay after stop)' ([Math]::Abs($durs[0] - 7) -lt 1.2) "$($durs[0]) s"
        Check 'file 2 ~7 s (replay to replay after unknown)' ([Math]::Abs($durs[1] - 7) -lt 1.2) "$($durs[1]) s"
        Check 'file 3 ~6-9 s (last range plus hold)' ($durs[2] -gt 6 -and $durs[2] -lt 9.5) "$($durs[2]) s"
    }
}
Check 'follow unloaded' ((Count '\[patient-zero-follow\] unloaded') -eq 1)
$crashes = @(Get-ChildItem (Join-Path $cfg 'crashes') -File -ErrorAction SilentlyContinue | Where-Object LastWriteTime -ge $obs.StartTime)
Check 'no crash report' ($crashes.Count -eq 0) "$($crashes.Count)"
Check 'graceful close' (-not $forced)
$checks | Format-Table -AutoSize | Out-String -Width 200 | Write-Host
$checks | ConvertTo-Json | Set-Content (Join-Path $outDir 'checks.json')
$failed = @($checks | Where-Object Result -eq 'FAIL').Count
Write-Host ("RESULT={0} ({1} checks, {2} failed) -> {3}" -f $(if ($failed) { 'FAIL' } else { 'PASS' }), $checks.Count, $failed, $outDir)
exit $failed
