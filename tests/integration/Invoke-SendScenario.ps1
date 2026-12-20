<#
.SYNOPSIS
  M3b two-process scenarios: StreamBridge Send loaded by the SDK test host (sb-vst3-host) and an
  independent reader process (sb-consume). docs/08 M3b, docs/09 T09/T10 (harness level).

.DESCRIPTION
  The plug-in has no test namespace, so these scenarios use the product route names in this
  logon session. Each scenario refuses to start if route A or B already exists, and stops every
  process it starts. Nothing is installed: the bundle is loaded by path from the build tree.
#>
param(
    [Parameter(Mandatory)][string]$Scenario,
    [string]$SendDir = 'out\send',
    [string]$BinDir = 'out\ipc\tools\ipc\RelWithDebInfo',
    [string]$WorkRoot = 'out\m3b\itest'
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Set-Location $repo
$host_exe = (Resolve-Path (Join-Path $SendDir 'bin\Release\sb-vst3-host.exe')).Path
$bundle = (Resolve-Path (Join-Path $SendDir 'VST3\Release\streambridge-send.vst3')).Path
$BinDir = (Resolve-Path $BinDir).Path
$dir = Join-Path $repo (Join-Path $WorkRoot ("{0}-{1}" -f (Get-Date -Format 'yyyyMMdd-HHmmss'), $Scenario))
New-Item -ItemType Directory -Force $dir | Out-Null
$tools = [System.Collections.Generic.List[object]]::new()
$failures = [System.Collections.Generic.List[string]]::new()

foreach ($r in 'A', 'B') {
    $i = & (Join-Path $BinDir 'sb-inspect.exe') --route $r --json | Select-Object -Last 1 | ConvertFrom-Json
    if ($i.state -ne 'absent' -or $i.writer_lease_object -or $i.reader_lease_object) { throw "route $r is in use in this logon session" }
}

function Start-Proc([string]$Exe, [string]$Label, [string[]]$ArgList) {
    $out = Join-Path $dir "$Label.jsonl"; $err = Join-Path $dir "$Label.err.txt"
    $p = Start-Process -FilePath $Exe -ArgumentList $ArgList -RedirectStandardOutput $out -RedirectStandardError $err -PassThru -NoNewWindow
    $null = $p.Handle
    $t = [pscustomobject]@{ P = $p; Out = $out; Label = $Label }
    $script:tools.Add($t)
    Write-Host ("  start {0,-9} pid {1,-6} {2}" -f $Label, $p.Id, ($ArgList -join ' '))
    return $t
}
function Start-Host([string[]]$ArgList) { Start-Proc $host_exe 'host' (@('--plugin', $bundle, '--json') + $ArgList) }
function Start-Consumer([string]$Route, [string[]]$Extra, [string]$Label = 'consumer') {
    Start-Proc (Join-Path $BinDir 'sb-consume.exe') $Label (@('--route', $Route, '--json') + $Extra)
}
function Get-Events($t) {
    if (-not (Test-Path $t.Out)) { return @() }
    @(Get-Content -LiteralPath $t.Out | Where-Object { $_ -like '{*}' } | ForEach-Object { $_ | ConvertFrom-Json })
}
function Wait-Exit($t, [double]$Sec) {
    if (-not $t.P.WaitForExit([int]($Sec * 1000))) { throw "$($t.Label) did not exit within $Sec s" }
    $t.P.WaitForExit(); return $t.P.ExitCode
}
function Summary($t) { $s = @(Get-Events $t | Where-Object event -eq 'summary'); if (-not $s.Count) { throw "$($t.Label): no summary" }; $s[-1] }
function Check([bool]$c, [string]$what) { if ($c) { Write-Host "  ok    $what" } else { Write-Host "  FAIL  $what"; $script:failures.Add($what) } }
function Wait-Ready($t) {
    $deadline = (Get-Date).AddSeconds(10)
    while ((Get-Date) -lt $deadline) { if (@(Get-Events $t | Where-Object event -eq 'ready').Count) { return }; Start-Sleep -Milliseconds 50 }
    throw "$($t.Label) not ready"
}
function Assert-Host($h, $code) {
    Check ($code -eq 0) "host exit 0 (got $code)"
    Check ($h.null_mismatch -eq 0) "null test: every output sample bit-identical to its input, silence flags propagated (mismatch=$($h.null_mismatch))"
    Check ($h.process_errors -eq 0) "process() returned kResultOk on every valid call"
}
function Assert-Consumer($c, [string]$who = 'consumer') {
    Check ($c.mismatched_frames -eq 0 -and $c.lr_swaps -eq 0) "$who exact content (mismatched=$($c.mismatched_frames) swaps=$($c.lr_swaps); $($c.first_mismatch))"
    Check ($c.faults -eq 0 -and $c.decode_faults -eq 0) "$who no faults"
}

Write-Host "scenario $Scenario  work $dir"
$sw = [Diagnostics.Stopwatch]::StartNew()
try {
    switch ($Scenario) {
        'm3b-basic' {
            $c = Start-Consumer 'A' @('--signal', 'counter', '--counter-offset', '--seconds', '9', '--exit-on-closing')
            Start-Sleep -Milliseconds 300
            $h = Start-Host @('--route', 'A', '--seconds', '6', '--block', '128', '--sample-size', '32', '--signal', 'counter', '--checks')
            $hc = Wait-Exit $h 30; $cc = Wait-Exit $c 30
            $hs = Summary $h; $cs = Summary $c
            Assert-Host $hs $hc
            Check ($hs.checks_failed -eq 0 -and $hs.checks_passed -ge 22) "contract checks $($hs.checks_passed) passed"
            $sp = @(Get-Events $h | Where-Object event -eq 'status_param')
            Check ($sp.Count -eq 1 -and $sp[0].last -eq 'Sending' -and $sp[0].updates -le 6) "read-only Status reached the host and ended at Sending (seen $($sp[0].seen), $($sp[0].updates) updates)"
            Assert-Consumer $cs
            $hostPid = (@(Get-Events $h | Where-Object event -eq 'ready'))[0].pid
            Check (@($cs.writer_pids).Count -eq 1 -and $cs.writer_pids[0] -eq $hostPid) "independent reader saw exactly one writer: the host process ($hostPid)"
            Check ($cs.frames_verified -ge $hs.frames - 48000) "reader verified $($cs.frames_verified) of $($hs.frames) frames (attach skips earlier data)"
            Check ($cs.gaps -eq 0 -and $cs.ipc_drop_delta -eq 0) "no gaps or IPC drops after attach (gaps=$($cs.gaps))"
            Check ($cs.offset_runs -eq 1) "one run for the whole take"
        }
        'm3b-double-variable' {
            $c = Start-Consumer 'A' @('--signal', 'counter', '--counter-offset', '--seconds', '9', '--exit-on-closing')
            Start-Sleep -Milliseconds 300
            $h = Start-Host @('--route', 'A', '--seconds', '6', '--sample-size', '64', '--blocks', '1,32,64,127,128,256,511,512,513,1024,2048', '--signal', 'counter')
            $hc = Wait-Exit $h 30; $cc = Wait-Exit $c 30
            $hs = Summary $h; $cs = Summary $c
            Assert-Host $hs $hc
            Assert-Consumer $cs
            Check ($cs.gaps -eq 0 -and $cs.frames_verified -ge $hs.frames - 48000) "64-bit host, variable blocks up to 2048 (split into <=512-frame records): $($cs.frames_verified) frames exact, gaps=$($cs.gaps)"
        }
        'm3b-modes' {
            $c = Start-Consumer 'A' @('--signal', 'counter', '--counter-offset', '--seconds', '11', '--exit-on-closing')
            Start-Sleep -Milliseconds 300
            $h = Start-Host @('--route', 'A', '--seconds', '8', '--block', '256', '--signal', 'counter',
                '--at', '2000:mode=prefetch', '--at', '3000:mode=offline', '--at', '4000:mode=realtime',
                '--at', '5000:processing=0', '--at', '6000:processing=1')
            $hc = Wait-Exit $h 30; $cc = Wait-Exit $c 30
            $hs = Summary $h; $cs = Summary $c
            Assert-Host $hs $hc
            Assert-Consumer $cs
            Check ($cs.frames_verified -le $hs.realtime_frames) "no kPrefetch/kOffline frame reached the reader (reader $($cs.frames_verified) <= realtime $($hs.realtime_frames); prefetch $($hs.prefetch_frames), offline $($hs.offline_frames))"
            Check ($cs.frames_verified -ge $hs.realtime_frames - 48000) "real-time frames delivered ($($cs.frames_verified) of $($hs.realtime_frames))"
            Check ($cs.offset_runs -ge 3) "each mode/processing transition started a new run ($($cs.offset_runs) runs)"
            Check ($cs.gaps -eq 0) "no gap inside any run"
        }
        'm3b-bypass' {
            $c = Start-Consumer 'A' @('--signal', 'counter', '--counter-offset', '--seconds', '10', '--exit-on-closing')
            Start-Sleep -Milliseconds 300
            $h = Start-Host @('--route', 'A', '--seconds', '7', '--block', '128', '--signal', 'counter',
                '--at', '1500:bypass=1', '--at', '3500:bypass=0', '--at', '4500:bypass-toggle', '--at', '5500:route-ramp=C,A')
            $hc = Wait-Exit $h 30; $cc = Wait-Exit $c 30
            $hs = Summary $h; $cs = Summary $c
            Assert-Host $hs $hc
            Assert-Consumer $cs
            $missing = $hs.frames - $cs.frames_verified
            Check ($missing -ge 96000 - 4800 -and $missing -le 96000 + 48000) "bypass stopped sending for ~2 s ($missing frames not sent; host output unchanged)"
            Check ($cs.offset_runs -ge 4) "bypass on/off, the double toggle and the A->C->A ramp each invalidated the run ($($cs.offset_runs) runs)"
            Check ($hs.final_state -eq '53425354010010000100000000000000') "final state route A, bypass off ($($hs.final_state))"
        }
        'm3b-level' {
            $c = Start-Consumer 'A' @('--signal', 'none', '--levels', '--seconds', '9', '--exit-on-closing')
            Start-Sleep -Milliseconds 300
            $h = Start-Host @('--route', 'A', '--seconds', '6', '--block', '128', '--signal', 'stereo-id', '--at', '3000:gain=0.5')
            $hc = Wait-Exit $h 30; $cc = Wait-Exit $c 30
            $hs = Summary $h
            Assert-Host $hs $hc
            $lv = @(Get-Events $c | Where-Object event -eq 'level')
            $first = $lv | Select-Object -First 2 | Select-Object -Last 1
            $last = $lv | Select-Object -Last 1
            Write-Host ("  levels: " + (($lv | ForEach-Object { '{0:N2}' -f $_.peak_l_dbfs }) -join ' '))
            Check ([math]::Abs($first.peak_l_dbfs + 20) -lt 0.2 -and [math]::Abs($first.peak_r_dbfs + 20) -lt 0.2) "before the fader change: -20 dBFS both channels ($($first.peak_l_dbfs))"
            Check ([math]::Abs($last.peak_l_dbfs + 26.02) -lt 0.2 -and [math]::Abs($last.peak_r_dbfs + 26.02) -lt 0.2) "after gain 0.5 upstream of the insert: -26.02 dBFS ($($last.peak_l_dbfs))"
        }
        'm3b-duplicate' {
            $c = Start-Consumer 'A' @('--signal', 'counter', '--counter-offset', '--seconds', '9', '--exit-on-closing')
            Start-Sleep -Milliseconds 300
            $h = Start-Host @('--route', 'A', '--route2', 'A', '--instances', '2', '--stagger-ms', '500', '--signal2', 'stereo-id', '--seconds', '6', '--block', '128', '--signal', 'counter')
            $hc = Wait-Exit $h 30; $cc = Wait-Exit $c 30
            $hs = Summary $h; $cs = Summary $c
            Assert-Host $hs $hc
            Assert-Consumer $cs
            # The first instance is active 500 ms before the duplicate. (With simultaneous activation either
            # worker may win the lease; the contract is one publisher and no takeover, not creation order.)
            Check ($cs.offset_runs -eq 1 -and $cs.gaps -eq 0) "duplicate sender activated later on the same route never mixed into or took over the stream (one run, exact counter)"
            Check ($cs.frames_verified -ge $hs.frames - 48000) "first sender delivered $($cs.frames_verified) frames"
            $sp = @(Get-Events $h | Where-Object event -eq 'status_param' | Sort-Object instance)
            Check ($sp.Count -eq 2 -and $sp[0].last -eq 'Sending' -and $sp[1].last -eq 'Route in use') "the losing duplicate shows 'Route in use' on its own Status; the winner shows Sending ($($sp[0].last) / $($sp[1].last))"
        }
        'm3b-restore' {
            $ca = Start-Consumer 'A' @('--signal', 'counter', '--counter-offset', '--seconds', '10', '--exit-on-closing') 'consumerA'
            $cb = Start-Consumer 'B' @('--signal', 'counter', '--counter-offset', '--seconds', '10') 'consumerB'
            Start-Sleep -Milliseconds 300
            $h = Start-Host @('--route', 'A', '--seconds', '7', '--block', '128', '--signal', 'counter', '--at', '3000:restore=B')
            $hc = Wait-Exit $h 30; $null = Wait-Exit $ca 30; $null = Wait-Exit $cb 30
            $hs = Summary $h; $sa = Summary $ca; $sb = Summary $cb
            Assert-Host $hs $hc
            Assert-Consumer $sa 'reader A'; Assert-Consumer $sb 'reader B'
            Check ($sa.detach_closing -ge 1) "route A mapping closed after the restore (A detach_closing=$($sa.detach_closing))"
            Check ($sb.frames_verified -gt 96000) "route B carried the stream after setState from another thread during processing ($($sb.frames_verified) frames)"
            Check ($hs.final_state -eq '53425354010010000200000000000000') "getState reflects the restored route B"
        }
        'm3b-reactivate' {
            $c = Start-Consumer 'A' @('--signal', 'counter', '--counter-offset', '--seconds', '9')
            Start-Sleep -Milliseconds 300
            $h = Start-Host @('--route', 'A', '--seconds', '6', '--block', '128', '--signal', 'counter', '--at', '3000:reactivate')
            $hc = Wait-Exit $h 30; $cc = Wait-Exit $c 30
            $hs = Summary $h; $cs = Summary $c
            Assert-Host $hs $hc
            Assert-Consumer $cs
            Check (@($cs.generations).Count -eq 2) "deactivate/activate retired the mapping and created a fresh generation ($(@($cs.generations).Count))"
            Check ($cs.frames_verified -ge $hs.frames - 96000) "reader followed the new generation ($($cs.frames_verified) of $($hs.frames))"
        }
        'm3b-flush' {
            $c = Start-Consumer 'A' @('--signal', 'counter', '--counter-offset', '--seconds', '7', '--exit-on-closing')
            $h = Start-Host @('--seconds', '5', '--block', '128', '--signal', 'counter', '--at', '1000:flush=A')
            $hc = Wait-Exit $h 30; $cc = Wait-Exit $c 30
            $hs = Summary $h; $cs = Summary $c
            Assert-Host $hs $hc
            Assert-Consumer $cs
            Check ($hs.final_state -eq '53425354010010000100000000000000') "a parameter-only zero-frame flush selected route A"
            Check ($cs.frames_verified -gt 96000 -and $cs.frames_verified -le $hs.frames - 48000) "publishing began after the flush ($($cs.frames_verified) of $($hs.frames) frames)"
        }
        default { throw "unknown scenario $Scenario" }
    }
} catch {
    $failures.Add("ERROR $($_.Exception.Message)")
    Write-Host "  ERROR $($_.Exception.Message)"
} finally {
    foreach ($t in $tools) { if (-not $t.P.HasExited) { Stop-Process -Id $t.P.Id -Force; $t.P.WaitForExit() } }
}
$verdict = if ($failures.Count) { 'FAIL' } else { 'PASS' }
Write-Host ("scenario {0}: {1} in {2:N1} s  (logs {3})" -f $Scenario, $verdict, $sw.Elapsed.TotalSeconds, (Resolve-Path -Relative $dir))
exit ([int]($failures.Count -gt 0))
