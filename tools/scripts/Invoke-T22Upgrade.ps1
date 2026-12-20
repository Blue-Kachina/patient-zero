# SPDX-License-Identifier: MIT
<#
.SYNOPSIS
  T22 upgrade / rollback / uninstall (docs/09), harness level, on a FRESH isolated portable OBS
  copy and an isolated VST3 folder. The SDK test host (sb-vst3-host) stands in for Cubase.

.DESCRIPTION
  1  previous pair (pre-R3 StreamBridge build) installed; one session saves its state and the
     OBS scene collection is backed up
  2  upgrade: previous files removed, the staged release pair installed from the release stage
     (hashes checked against SHA256SUMS.txt)
  3  the saved pre-upgrade sender state opens in the new bundle (route A kept: FUIDs and SBST
     unchanged); the old collection's source is missing in OBS as decision R3 says
  4  re-added source; normal launch order (sender, then OBS) reaches a consuming reader
  5  reverse order (OBS, then sender) reaches a consuming reader; the sender closes first and
     OBS keeps running
  6  mismatched protocol: every header mutation in verification/vectors/cases.json served live
     through sb-publish --poke is never consumed; a valid publisher afterwards is consumed
  7  rollback: release pair removed, previous pair and backed-up collection restored, the state
     saved by the new bundle opens in the previous bundle, consuming again
  8  uninstall: no product binary left in the isolated profile or VST3 folder, no mapping left,
     and the user's normal OBS and VST3 locations unchanged (metadata snapshot before/after)
  "Consuming" = sb-inspect sees the reader lease and the read cursor advancing (both namespaces).
  Portable OBS loads third-party modules only from obs-plugins\64bit (docs/07, measured M0), so
  the staged %ProgramData% tree is installed into that legacy layout here; the ProgramData path
  itself is not exercised (it would write outside the repository).
#>
param(
    [string]$HostRoot = 'out\hosts\obs-33.0.3',
    [Parameter(Mandatory)][string]$Stage,        # staged release folder (New-ReleaseStage.ps1)
    [Parameter(Mandatory)][string]$PrevSend,     # previous pair: send build dir (bundle, host, inspect)
    [Parameter(Mandatory)][string]$PrevObs,      # previous pair: adapters\obs build_x64\RelWithDebInfo + locale root
    [string]$NewSend = 'out\send',
    [string]$BinDir = 'out\ipc\tools\ipc\RelWithDebInfo'
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Set-Location $repo
$HostRoot = (Resolve-Path $HostRoot).Path; $Stage = (Resolve-Path $Stage).Path
$PrevSend = (Resolve-Path $PrevSend).Path; $PrevObs = (Resolve-Path $PrevObs).Path
$BinDir = (Resolve-Path $BinDir).Path
if (-not (Test-Path (Join-Path $HostRoot 'portable_mode.txt'))) { throw "$HostRoot is not a portable OBS" }
$hostName = Split-Path $HostRoot -Leaf
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$ev = Join-Path $repo "out\m7\t22-$hostName-$stamp"
$root = Join-Path $ev 'obs'; $vst = Join-Path $ev 'vst3'
New-Item -ItemType Directory -Force $ev, $vst | Out-Null
$fail = [System.Collections.Generic.List[string]]::new()
function Check([bool]$c, [string]$what) { if ($c) { Write-Host "  ok    $what" } else { Write-Host "  FAIL  $what"; $script:fail.Add($what) } }

$newHost = (Resolve-Path (Join-Path $NewSend 'bin\Release\sb-vst3-host.exe')).Path
$prevHost = (Resolve-Path (Join-Path $PrevSend 'bin\Release\sb-vst3-host.exe')).Path
$newInspect = Join-Path $BinDir 'sb-inspect.exe'; $publish = Join-Path $BinDir 'sb-publish.exe'
$prevInspect = (Get-ChildItem $PrevSend -Recurse -Filter sb-inspect.exe | Select-Object -First 1).FullName
$prevBundle = (Resolve-Path (Join-Path $PrevSend 'VST3\Release\streambridge-send.vst3')).Path
$prevDll = (Resolve-Path (Join-Path $PrevObs 'build_x64\RelWithDebInfo\streambridge-obs.dll')).Path
$prevLocale = (Resolve-Path (Join-Path $PrevObs 'data\locale\en-US.ini')).Path

# ---- normal-profile snapshot (metadata only, read-only) -----------------------------------
$normal = @((Join-Path $env:APPDATA 'obs-studio'), (Join-Path $env:ProgramData 'obs-studio\plugins'),
    (Join-Path $env:LOCALAPPDATA 'Programs\Common\VST3'), (Join-Path $env:CommonProgramFiles 'VST3'),
    (Join-Path $env:ProgramFiles 'obs-studio\obs-plugins\64bit'))
function Get-NormalSnapshot {
    foreach ($p in $normal) {
        if (-not (Test-Path $p)) { "$p <absent>"; continue }
        Get-ChildItem $p -Recurse -File -Force -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -notmatch '\\obs-studio\\(logs|crashes|profiler_data|updates)\\' } |
            Sort-Object FullName | ForEach-Object { "{0}|{1}|{2:o}" -f $_.FullName, $_.Length, $_.LastWriteTimeUtc }
    }
}
$before = @(Get-NormalSnapshot); $before | Set-Content (Join-Path $ev 'normal-before.txt')

foreach ($i in @($newInspect, $prevInspect)) {
    $x = & $i --route A --json 2>$null | Select-Object -Last 1 | ConvertFrom-Json
    if ($x.state -ne 'absent' -or $x.writer_lease_object -or $x.reader_lease_object) { throw "route A is in use ($i)" }
}

# ---- fresh profile -----------------------------------------------------------------------------
robocopy $HostRoot $root /MIR /NFL /NDL /NJH /NJS /XD (Join-Path $HostRoot 'config\obs-studio\logs') (Join-Path $HostRoot 'config\obs-studio\crashes') (Join-Path $HostRoot 'config\obs-studio\profiler_data') | Out-Null
if ($LASTEXITCODE -ge 8) { throw "host copy failed ($LASTEXITCODE)" }
Get-ChildItem (Join-Path $root 'obs-plugins\64bit') -Filter '*.dll' | Where-Object Name -match '^(patient-zero|streambridge)' | Remove-Item -Force
Get-ChildItem (Join-Path $root 'data\obs-plugins') -Directory | Where-Object Name -match '^(patient-zero|streambridge)' | Remove-Item -Recurse -Force
$cfg = Join-Path $root 'config\obs-studio'; $scenes = Join-Path $cfg 'basic\scenes'
$bin = Join-Path $root 'bin\64bit'; $logs = Join-Path $cfg 'logs'
$vst3Scanner = Test-Path (Join-Path $root 'core\obs-vst3')

function Write-Collection([string]$Name, [string]$SourceName, [string]$SourceId) {
    $su = [guid]::NewGuid().ToString(); $sc = [guid]::NewGuid().ToString()
    $c = [ordered]@{ name = $Name
        sources = @(
            [ordered]@{ name = 'Scene'; uuid = $sc; id = 'scene'; versioned_id = 'scene'
                settings = [ordered]@{ id_counter = 1; custom_size = $false
                    items = @([ordered]@{ name = $SourceName; source_uuid = $su; visible = $true; locked = $false; id = 1 }) }
                mixers = 0; enabled = $true; muted = $false },
            [ordered]@{ name = $SourceName; uuid = $su; id = $SourceId; versioned_id = $SourceId
                settings = [ordered]@{ route = 1 }; mixers = 255; volume = 1.0; balance = 0.5; enabled = $true; muted = $false; monitoring_type = 0 })
        groups = @(); scene_order = @([ordered]@{ name = 'Scene' }); current_scene = 'Scene'; current_program_scene = 'Scene'
        current_transition = 'Fade'; transition_duration = 300; transitions = @() }
    $c | ConvertTo-Json -Depth 20 | Set-Content (Join-Path $scenes "$Name.json") -Encoding utf8NoBOM
}
function Use-Collection([string]$Name) {
    $u = Join-Path $cfg 'user.ini'
    $ini = (Get-Content $u -Raw) -replace '(?m)^SceneCollection=.*$', "SceneCollection=$Name" -replace '(?m)^SceneCollectionFile=.*$', "SceneCollectionFile=$Name.json"
    Set-Content $u $ini -Encoding utf8BOM -NoNewline
}
function Start-Obs([string]$Collection) {
    $p = Start-Process -FilePath (Join-Path $bin 'obs64.exe') -WorkingDirectory $bin -PassThru `
        -ArgumentList '--portable', '--multi', '--disable-updater', '--disable-shutdown-check', '--disable-missing-files-check', '--collection', $Collection
    $null = $p.Handle
    $t0 = $p.StartTime; $log = $null
    for ($k = 0; $k -lt 300 -and -not $log; $k++) {
        Start-Sleep -Milliseconds 200
        $log = Get-ChildItem $logs -Filter *.txt -ErrorAction SilentlyContinue | Where-Object CreationTime -ge $t0.AddSeconds(-2) | Sort-Object CreationTime | Select-Object -Last 1
    }
    [pscustomobject]@{ Proc = $p; Log = $log; Start = $t0 }
}
function Wait-LogText($o, [string]$Pattern, [int]$Seconds) {
    for ($k = 0; $k -lt $Seconds * 5; $k++) {
        if ($o.Log -and (Select-String -LiteralPath $o.Log.FullName -Pattern $Pattern -Quiet)) { return $true }
        Start-Sleep -Milliseconds 200
    }
    return $false
}
function Stop-Obs($o, [string]$Tag) {
    if ($vst3Scanner) { [void](Wait-LogText $o 'VST3 Scanner\] (Completed scan|Scan failed)' 90) }
    $forced = $false
    if (-not $o.Proc.HasExited) {
        [void]$o.Proc.CloseMainWindow()
        if (-not $o.Proc.WaitForExit(60000)) { Stop-Process -Id $o.Proc.Id; $forced = $true }
    }
    if ($o.Log) { Copy-Item $o.Log.FullName (Join-Path $ev "obs-log-$Tag.txt") }
    $crash = Get-ChildItem (Join-Path $cfg 'crashes') -ErrorAction SilentlyContinue | Where-Object LastWriteTime -gt $o.Start
    Check (-not $forced -and -not $crash) "$Tag OBS closed gracefully, no crash report"
}
function Start-Sender([string]$Exe, [string]$Bundle, [string]$Tag, [string[]]$StateArgs) {
    $stop = Join-Path $ev "stop-$Tag"
    $a = @('--plugin', $Bundle, '--json', '--signal', 'stereo-id', '--seconds', '900', '--block', '128', '--stop-file', $stop,
        '--save-state', (Join-Path $ev "state-$Tag.bin")) + $StateArgs
    $p = Start-Process -FilePath $Exe -ArgumentList $a -PassThru -NoNewWindow -RedirectStandardOutput (Join-Path $ev "host-$Tag.jsonl") -RedirectStandardError (Join-Path $ev "host-$Tag.err.txt")
    $null = $p.Handle
    [pscustomobject]@{ Proc = $p; Stop = $stop; Tag = $Tag; Out = (Join-Path $ev "host-$Tag.jsonl") }
}
function Stop-Sender($s) {
    New-Item -ItemType File -Force $s.Stop | Out-Null
    if (-not $s.Proc.WaitForExit(15000)) { Stop-Process -Id $s.Proc.Id -Force }
    $s.Proc.WaitForExit()
    $sum = Get-Content $s.Out | Where-Object { $_ -like '*"summary"*' } | Select-Object -Last 1 | ConvertFrom-Json
    Check ($s.Proc.ExitCode -eq 0 -and $sum -and $sum.null_mismatch -eq 0 -and $sum.process_errors -eq 0) "$($s.Tag) sender exit 0, monitor path bit-exact"
}
function Get-Inspect([string]$Exe) { & $Exe --route A --json 2>$null | Select-Object -Last 1 | ConvertFrom-Json }
function Wait-Consuming([string]$Exe, [int]$Seconds) {
    $last = $null
    for ($k = 0; $k -lt $Seconds * 4; $k++) {
        $x = Get-Inspect $Exe
        if ($x.reader_lease_object -and $x.writer_lease_object -and $null -ne $x.read_cursor) {
            if ($null -ne $last -and [uint64]$x.read_cursor -gt [uint64]$last) { return $true }
            $last = $x.read_cursor
        }
        Start-Sleep -Milliseconds 250
    }
    return $false
}
function Install-Prev {
    Copy-Item $prevDll (Join-Path $root 'obs-plugins\64bit\') -Force
    New-Item -ItemType Directory -Force (Join-Path $root 'data\obs-plugins\streambridge-obs\locale') | Out-Null
    Copy-Item $prevLocale (Join-Path $root 'data\obs-plugins\streambridge-obs\locale\') -Force
    Copy-Item $prevBundle $vst -Recurse -Force
}
function Remove-Prev {
    Remove-Item (Join-Path $root 'obs-plugins\64bit\streambridge-obs.dll') -Force
    Remove-Item (Join-Path $root 'data\obs-plugins\streambridge-obs') -Recurse -Force
    Remove-Item (Join-Path $vst 'streambridge-send.vst3') -Recurse -Force
}
$sums = @{}
Get-Content (Join-Path $Stage 'SHA256SUMS.txt') | ForEach-Object { $h, $f = $_ -split '  ', 2; $sums[$f] = $h }
function Install-New {
    Copy-Item (Join-Path $Stage 'obs\patient-zero-obs\bin\64bit\patient-zero-obs.dll') (Join-Path $root 'obs-plugins\64bit\') -Force
    New-Item -ItemType Directory -Force (Join-Path $root 'data\obs-plugins\patient-zero-obs\locale') | Out-Null
    Copy-Item (Join-Path $Stage 'obs\patient-zero-obs\data\locale\en-US.ini') (Join-Path $root 'data\obs-plugins\patient-zero-obs\locale\') -Force
    Copy-Item (Join-Path $Stage 'vst3\patient-zero.vst3') $vst -Recurse -Force
    $ok = ((Get-FileHash (Join-Path $root 'obs-plugins\64bit\patient-zero-obs.dll')).Hash.ToLowerInvariant() -eq $sums['obs/patient-zero-obs/bin/64bit/patient-zero-obs.dll']) -and
          ((Get-FileHash (Join-Path $vst 'patient-zero.vst3\Contents\x86_64-win\patient-zero.vst3')).Hash.ToLowerInvariant() -eq $sums['vst3/patient-zero.vst3/Contents/x86_64-win/patient-zero.vst3'])
    Check $ok 'installed release binaries match SHA256SUMS.txt'
}
function Remove-New {
    Remove-Item (Join-Path $root 'obs-plugins\64bit\patient-zero-obs.dll') -Force
    Remove-Item (Join-Path $root 'data\obs-plugins\patient-zero-obs') -Recurse -Force
    Remove-Item (Join-Path $vst 'patient-zero.vst3') -Recurse -Force
}
$newBundle = Join-Path $vst 'patient-zero.vst3'
$prevBundleInst = Join-Path $vst 'streambridge-send.vst3'

# ---- 1 previous pair ---------------------------------------------------------------------
Write-Host "== 1 previous pair ($hostName)"
Install-Prev
Write-Collection 'SBT22old' 'StreamBridge A' 'streambridge_audio_v1'; Use-Collection 'SBT22old'
$s = Start-Sender $prevHost $prevBundleInst 'prev' @('--route', 'A')
$o = Start-Obs 'SBT22old'
Check (Wait-LogText $o '\[streambridge-obs\] loaded' 60) 'previous OBS module loaded'
Check (Wait-Consuming $prevInspect 45) 'previous pair: reader consuming route A'
Stop-Obs $o 'prev'; Stop-Sender $s
Copy-Item (Join-Path $scenes 'SBT22old.json') (Join-Path $ev 'collection-prev-backup.json')

# ---- 2 upgrade -----------------------------------------------------------------------------
Write-Host '== 2 upgrade to the release pair'
Remove-Prev; Install-New
Check (-not (Test-Path $prevBundleInst) -and -not (Test-Path (Join-Path $root 'obs-plugins\64bit\streambridge-obs.dll'))) 'previous binaries removed (never installed side by side: shared class IDs)'

# ---- 3 old state and old collection with the new pair ------------------------------------
Write-Host '== 3 pre-upgrade state and collection'
$s = Start-Sender $newHost $newBundle 'u1' @('--load-state', (Join-Path $ev 'state-prev.bin'))
Start-Sleep -Seconds 2
$loaded = Get-Content $s.Out | Where-Object { $_ -like '*state_loaded*' } | ConvertFrom-Json
Check ($loaded -and $loaded.hex -eq '53425354010010000100000000000000') 'pre-upgrade state bytes open in the new bundle with route A'
$o = Start-Obs 'SBT22old'
Check (Wait-LogText $o '\[patient-zero-obs\] loaded' 60) 'release OBS module loaded'
Start-Sleep -Seconds 8
$x = Get-Inspect $newInspect
Check ($x.writer_lease_object -and -not $x.reader_lease_object) 'old collection: its source type is missing, nothing reads route A (R3)'
$missing = @(Select-String -LiteralPath $o.Log.FullName -Pattern 'streambridge_audio_v1' | ForEach-Object Line)
Write-Host "  OBS log lines naming the old source type: $($missing.Count)"; $missing | Select-Object -First 3 | ForEach-Object { Write-Host "    $_" }
Stop-Obs $o 'u1'; Stop-Sender $s

# ---- 4 re-added source, normal order -------------------------------------------------------
Write-Host '== 4 normal order (sender, then OBS)'
Write-Collection 'SBT22' 'Patient Zero A' 'patient_zero_audio_v1'; Use-Collection 'SBT22'
$s = Start-Sender $newHost $newBundle 'u2' @('--load-state', (Join-Path $ev 'state-prev.bin'))
$o = Start-Obs 'SBT22'
Check (Wait-Consuming $newInspect 45) 'release pair, normal order: reader consuming route A'
Stop-Obs $o 'u2'
Start-Sleep -Seconds 2
Check (-not $s.Proc.HasExited) 'sender keeps running after OBS closed'
Stop-Sender $s

# ---- 5 reverse order -----------------------------------------------------------------------
Write-Host '== 5 reverse order (OBS, then sender; sender closes first)'
$o = Start-Obs 'SBT22'
Check (Wait-LogText $o 'vector A: \S+ -> WAIT' 60) 'OBS waits for a sender on vector A'
$s = Start-Sender $newHost $newBundle 'u3' @('--load-state', (Join-Path $ev 'state-u2.bin'))
Check (Wait-Consuming $newInspect 45) 'release pair, reverse order: reader consuming route A'
Stop-Sender $s
Start-Sleep -Seconds 3
Check (-not $o.Proc.HasExited) 'OBS keeps running after the sender closed'

# ---- 6 mismatched protocol fixtures --------------------------------------------------------
Write-Host '== 6 mismatched protocol fixtures served live'
$cases = (Get-Content (Join-Path $repo 'verification\vectors\cases.json') -Raw | ConvertFrom-Json).tests |
    Where-Object { $null -ne $_.offset -and $_.offset -ge 0 -and ($_.offset + $_.width) -le 4096 -and $_.width -gt 0 }
foreach ($c in $cases) {
    $tag = "case$($c.id)-$($c.expect)"
    $p = Start-Process -FilePath $publish -ArgumentList @('--route', 'A', '--rate', '48000', '--block', '128', '--seconds', '6', '--json', '--poke', "$($c.offset):$($c.width):$($c.value)") `
        -PassThru -NoNewWindow -RedirectStandardOutput (Join-Path $ev "publish-$tag.jsonl") -RedirectStandardError (Join-Path $ev "publish-$tag.err.txt")
    $null = $p.Handle
    # Oracle: the fixture's mapping exists and the read cursor never
    # moves off the value the fixture left (case 6 plants 258 there on purpose). A publisher that
    # refuses its own poked header at once (cases 5-6) still created the mapping; its "ready" line
    # proves that, and a reader can only consume while it runs. The reader lease is not an oracle:
    # an active receiver holds it while it waits on the vector.
    $sawWriter = $false; $sawReader = $false; $cursors = [System.Collections.Generic.HashSet[string]]::new()
    for ($k = 0; $k -lt 20; $k++) {
        Start-Sleep -Milliseconds 250
        $x = Get-Inspect $newInspect
        if ($x.writer_lease_object) { $sawWriter = $true }
        if ($x.reader_lease_object) { $sawReader = $true }
        if ($null -ne $x.read_cursor -and $x.state -ne 'absent') { [void]$cursors.Add([string]$x.read_cursor) }
    }
    [void]$p.WaitForExit(15000)
    $lines = @(Get-Content (Join-Path $ev "publish-$tag.jsonl") | ForEach-Object { try { $_ | ConvertFrom-Json } catch { } })
    $poked = $lines | Where-Object event -eq 'poked'
    $ready = $lines | Where-Object event -eq 'ready'
    $fault = $lines | Where-Object { $_.event -eq 'fault' }
    $planted = if ($c.offset -eq 192) { [string]$c.value } else { '0' }
    $moved = @($cursors | Where-Object { $_ -ne $planted }).Count
    Write-Host ("  {0}: writer seen {1}, publisher fault {2}, reader lease {3}, read cursors seen [{4}]" -f $tag, $sawWriter, [bool]$fault, $sawReader, ($cursors -join ','))
    Check ($poked -and $ready -and ($sawWriter -or $fault) -and $moved -eq 0) "$tag (offset $($c.offset), width $($c.width), value $($c.value)) published and never consumed"
    Start-Sleep -Seconds 1
}
$p = Start-Process -FilePath $publish -ArgumentList @('--route', 'A', '--rate', '48000', '--block', '128', '--seconds', '8', '--json') -PassThru -NoNewWindow -RedirectStandardOutput (Join-Path $ev 'publish-valid.jsonl')
$null = $p.Handle
Check (Wait-Consuming $newInspect 7) 'a valid publisher after the fixtures is consumed'
[void]$p.WaitForExit(15000)
Check (-not $o.Proc.HasExited) 'OBS survived every fixture'
$codes = @(Select-String -LiteralPath $o.Log.FullName -Pattern 'vector A: (\S+) -> (\S+)' | ForEach-Object { $_.Matches[0].Groups[2].Value }) | Select-Object -Unique
Write-Host "  receiver states seen in this OBS session: $($codes -join ', ')"
Stop-Obs $o 'u3'

# ---- 7 rollback ----------------------------------------------------------------------------
Write-Host '== 7 rollback to the previous pair'
Remove-New; Install-Prev
Copy-Item (Join-Path $ev 'collection-prev-backup.json') (Join-Path $scenes 'SBT22old.json') -Force; Use-Collection 'SBT22old'
$s = Start-Sender $prevHost $prevBundleInst 'rb' @('--load-state', (Join-Path $ev 'state-u3.bin'))
Start-Sleep -Seconds 2
$loaded = Get-Content $s.Out | Where-Object { $_ -like '*state_loaded*' } | ConvertFrom-Json
Check ($loaded -and $loaded.hex -eq '53425354010010000100000000000000') 'state saved by the release bundle opens in the previous bundle with route A'
$o = Start-Obs 'SBT22old'
Check (Wait-Consuming $prevInspect 45) 'rolled-back pair: reader consuming route A'
Stop-Obs $o 'rb'; Stop-Sender $s

# ---- 8 uninstall -----------------------------------------------------------------------------
Write-Host '== 8 uninstall'
Remove-Prev
$left = @(Get-ChildItem $root, $vst -Recurse -File -Force -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^(patient-zero|streambridge)' -and $_.Extension -in '.dll', '.vst3', '.ini' })
Check ($left.Count -eq 0) "no product binary or locale left ($($left.Count))"
Start-Sleep -Seconds 1
foreach ($i in @($newInspect, $prevInspect)) {
    $x = Get-Inspect $i
    Check ($x.state -eq 'absent' -and -not $x.writer_lease_object -and -not $x.reader_lease_object) "no mapping or lease left ($(Split-Path (Split-Path $i) -Leaf))"
}
$after = @(Get-NormalSnapshot); $after | Set-Content (Join-Path $ev 'normal-after.txt')
$diff = Compare-Object $before $after
Check (-not $diff) "normal OBS and VST3 locations unchanged ($($before.Count) entries compared)"
if ($diff) { $diff | Select-Object -First 10 | ForEach-Object { Write-Host "    $($_.SideIndicator) $($_.InputObject)" } }

Write-Host "evidence: $ev"
if ($fail.Count) { $fail | ForEach-Object { Write-Host "FAIL  $_" }; Write-Host "T22 FAIL ($hostName)"; exit 1 }
Write-Host "T22 PASS ($hostName)"; exit 0
