# SPDX-License-Identifier: MIT
# Two-process SBIPC integration scenarios for M2 (docs/08, docs/09 T05-T07).
# Starts the test tools as separate processes, waits on their JSON event lines with bounded
# polling (never a blocking shell sequence), asserts on their summaries and always stops
# every process it started. Uses an isolated test namespace per run; never product names.
#
#   pwsh tests/integration/Invoke-IpcScenario.ps1 -Scenario t05-accelerated-wraps -BinDir out/core/tools/ipc/RelWithDebInfo
#   pwsh tests/integration/Invoke-IpcScenario.ps1 -Scenario list
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Scenario,
    [string]$BinDir = (Join-Path $PSScriptRoot '..\..\out\core\tools\ipc\RelWithDebInfo'),
    [string]$WorkRoot = (Join-Path $PSScriptRoot '..\..\out\m2\itest'),
    [int]$RealtimeSeconds = 600,
    [int]$Wraps = 2000
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$scenarios = [ordered]@{
    't05-accelerated-wraps'   = 'T05 counter, paced/no-drop accelerated, >= -Wraps full ring wraps'
    't05-realtime'            = 'T05 counter at real time for -RealtimeSeconds (default 600 s = 10 min)'
    't05-stereo-id'           = 'M2 CLI contract: stereo-id 30 s publisher, 20 s consumer'
    't05-overload'            = 'T05 overload: slow reader, loss is counted and only ever a forward gap'
    't06-reader-first'        = 'T06 reader started before writer'
    't06-sender-first'        = 'T06 writer started before reader'
    't06-second-writer'       = 'T06 second writer / duplicate track: busy, no takeover'
    't06-second-reader'       = 'T06 second reader: busy, original stream unaffected'
    't06-inspector-running'   = 'T06 inspector polling during transfer: no consumption, stream unaffected'
    't06-restart'             = 'T06 same-account writer restart: fresh generation, reattach'
    't06-route-isolation'     = 'T06 routes A and B concurrently with different signals'
    't06-attach-detach'       = 'M2 repeated reader attach/detach (kill) while writer runs'
    't07-kill-writer-before-commit' = 'T07 writer terminated after filling a slot, before W store'
    't07-kill-writer-after-commit'  = 'T07 writer terminated right after a W store'
    't07-kill-reader-before-release' = 'T07 reader terminated after copying, before R store'
    't07-suspend-reader'      = 'T07 reader stalls 500 ms holding its view'
    't07-writer-hang'         = 'T07 writer stops heartbeat 1.5 s: reader detaches and reattaches'
    't07-existing-mapping'    = 'T07 Audio name already exists: writer waits, never reuses it'
    't07-denied-access'       = 'T07 Audio/lease objects denied: access_denied reported separately, recovery'
    'm3a-basic'               = 'M3a receiver engine: exact 10 ms grid, prime to B, continuous counter'
    'm3a-deactivate'          = 'M3a deactivate/reactivate: lease released, fresh data, no repeated timestamp'
    'm3a-route-change'        = 'M3a route A -> B while active: grid kept, old route flushed, new route primed'
    'm3a-publisher-restart'   = 'M3a publisher killed and restarted: STALE then live again, no stale replay'
    'm3a-format'              = 'M3a host mix 44.1 kHz: FORMAT, no attachment, no audio'
    'm3a-busy'                = 'M3a route already read by another reader: BUSY, no takeover'
    'm3a-host-stall'          = 'M3a host submission stalls 25 ms (catch-up) and 300 ms (re-anchor)'
    'm3a-quiet'               = 'M3a publisher stops producing (heartbeat alive): drains, QUIET, resumes'
    'm5-rates'                = 'M5 converter path: 44.1/48/96 kHz senders with drift, stereo-id level, isolation, continuity'
    'm5-quiet'                = 'M5 converter path: sender pauses 1.5 s, one tail pad, drain, QUIET, resumes cleanly'
    'm6-four-routes'          = 'T17 four routes A-D with distinct tones; duplicate sender; E->B(busy)->E hop; D publisher removed and restarted'
    'm6-route-storm'          = 'M6 route A/B flips every 40-90 ms for 6 s: no stale view use, continuity per span, clean stop (run under ASan too)'
    'm6-freeze-receiver'      = 'T18 receiver process frozen 5 s: no old queued audio after wake, forward-only resume'
    'm6-freeze-both'          = 'T18 sleep/resume approximation: publisher and receiver frozen 5 s together'
    'm6-rate-change'          = 'T18 sender restarts at another sample rate: reconfigures, no faults, rate reported'
    'm6-inject'               = 'M6 injected mapping errors (run mode, version, cursors): visible, never replayed, recovers'
    'm6-idle-cpu'             = 'M6 idle CPU constant while waiting/reconnecting (short vs long wait windows)'
    'm8-transport'            = 'M8 protocol 1.1 transport words: every scripted edge reaches the receiver in order, audio unaffected'
}
if ($Scenario -eq 'list') { $scenarios.GetEnumerator() | ForEach-Object { '{0,-34} {1}' -f $_.Key, $_.Value }; return }
if (-not $scenarios.Contains($Scenario)) { throw "unknown scenario '$Scenario' (use -Scenario list)" }

$BinDir = (Resolve-Path $BinDir).Path
$tag = "it$PID-$($Scenario -replace '[^a-z0-9]', '')"
$dir = Join-Path $WorkRoot "$(Get-Date -Format yyyyMMdd-HHmmss)-$Scenario"
New-Item -ItemType Directory -Force $dir | Out-Null
$script:tools = [System.Collections.Generic.List[object]]::new()
$script:failures = [System.Collections.Generic.List[string]]::new()

function Start-Tool([string]$Exe, [string]$Label, [string[]]$ToolArgs) {
    $out = Join-Path $dir "$Label.jsonl"
    $err = Join-Path $dir "$Label.err.txt"
    $all = @($ToolArgs) + @('--test-tag', $tag)
    if ($Exe -ne 'sb-testhelper') { $all += '--json' }
    $p = Start-Process -FilePath (Join-Path $BinDir "$Exe.exe") -ArgumentList $all -RedirectStandardOutput $out `
        -RedirectStandardError $err -PassThru -NoNewWindow
    $null = $p.Handle  # keeps ExitCode available after exit
    $t = [pscustomobject]@{ P = $p; Out = $out; Err = $err; Label = $Label; Started = Get-Date }
    $script:tools.Add($t)
    Write-Host ("  start {0,-10} pid {1,-6} {2} {3}" -f $Label, $p.Id, $Exe, ($ToolArgs -join ' '))
    return $t
}
function Get-Events($t) {
    if (-not (Test-Path $t.Out)) { return @() }
    $lines = @(Get-Content -LiteralPath $t.Out -ErrorAction SilentlyContinue | Where-Object { $_ -like '{*}' })
    return @($lines | ForEach-Object { $_ | ConvertFrom-Json })
}
function Wait-Event($t, [string]$Name, [double]$TimeoutSec = 10) {
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        $e = @(Get-Events $t | Where-Object { $_.event -eq $Name })
        if ($e.Count) { return $e[0] }
        if ($t.P.HasExited) {
            $e = @(Get-Events $t | Where-Object { $_.event -eq $Name })
            if ($e.Count) { return $e[0] }
            throw "$($t.Label) exited ($($t.P.ExitCode)) before '$Name'"
        }
        Start-Sleep -Milliseconds 50
    }
    throw "$($t.Label): no '$Name' within $TimeoutSec s"
}
function Wait-Exit($t, [double]$TimeoutSec) {
    if (-not $t.P.WaitForExit([int]($TimeoutSec * 1000))) { throw "$($t.Label) did not exit within $TimeoutSec s" }
    $t.P.WaitForExit()
    return $t.P.ExitCode
}
function Get-Summary($t) {
    $s = @(Get-Events $t | Where-Object { $_.event -eq 'summary' })
    if (-not $s.Count) { throw "$($t.Label): no summary" }
    return $s[-1]
}
function Stop-Tool($t) { if (-not $t.P.HasExited) { Stop-Process -Id $t.P.Id -Force; $t.P.WaitForExit() } }
function Check([bool]$Cond, [string]$What) {
    if ($Cond) { Write-Host "  ok    $What" } else { Write-Host "  FAIL  $What"; $script:failures.Add($What) }
}
function Assert-CleanConsumer($s, [string]$Who = 'consumer') {
    Check ($s.mismatched_frames -eq 0) "$Who mismatched_frames=0 (got $($s.mismatched_frames); $($s.first_mismatch))"
    Check ($s.lr_swaps -eq 0) "$Who lr_swaps=0"
    Check ($s.faults -eq 0 -and $s.decode_faults -eq 0) "$Who faults=0 decode_faults=0 (got $($s.faults)/$($s.decode_faults))"
    Check ($s.detach_future -eq 0) "$Who no future-stamp detaches"
}
function Common([string]$Route = 'A') { return @('--route', $Route) }
function Assert-CleanReceiver($s, [string]$Who = 'receiver') {
    Check ($s.mismatches -eq 0 -and $s.lr_swaps -eq 0) "$Who output counter continuous within spans (mismatches=$($s.mismatches) lr_swaps=$($s.lr_swaps))"
    Check ($s.nonmonotonic -eq 0) "$Who timestamps strictly increasing"
    Check ($s.bad_size -eq 0) "$Who every block exactly 480 frames"
    Check ($s.faults -eq 0) "$Who no faults"
    Check ($s.status_after_stop -eq 'INACTIVE' -and $s.stop_us -lt 2000000) "$Who stopped in $($s.stop_us) us"
}

Write-Host "scenario $Scenario  tag $tag  work $dir"
$sw = [Diagnostics.Stopwatch]::StartNew()
try {
    switch ($Scenario) {
        't05-accelerated-wraps' {
            $frames = [int64]$Wraps * 256 * 512 + 256 * 512 * 4  # margin: records skipped before attach
            $c = Start-Tool sb-consume cons ((Common) + '--signal', 'counter', '--seconds', '900', '--exit-on-closing')
            Start-Sleep -Milliseconds 300
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--block', '512', '--accelerated',
                '--frames', "$frames", '--seconds', '900')
            $first = Wait-Event $c 'first_record' 10
            $null = Wait-Exit $p 900
            $null = Wait-Exit $c 60
            $ps = Get-Summary $p; $cs = Get-Summary $c
            Assert-CleanConsumer $cs
            Check ($ps.faults -eq 0 -and $ps.full_drops -eq 0) "publisher no faults, no drops in paced mode (full_drops=$($ps.full_drops))"
            Check ($ps.wraps -ge $Wraps) "publisher completed $($ps.wraps) wraps >= $Wraps"
            $expect = [int64]$ps.frames - [int64]$first.first_frame
            Check ([int64]$cs.frames_verified -eq $expect) "every frame after attach verified exactly once ($($cs.frames_verified) = $($ps.frames) - $($first.first_frame))"
            Check ($cs.gaps -eq 0 -and $cs.stale_records -eq 0) "no gap, no stale (gaps=$($cs.gaps) stale=$($cs.stale_records))"
            Check ([int64]$cs.records -ge [int64]$Wraps * 256) "consumer read $($cs.records) records >= $([int64]$Wraps * 256)"
            Check ($cs.ipc_drop_delta -eq 0) 'ipc drop counter unchanged'
            Write-Host ("  rate  {0:N0} records/s" -f ($cs.records / $sw.Elapsed.TotalSeconds))
        }
        't05-realtime' {
            $c = Start-Tool sb-consume cons ((Common) + '--signal', 'counter', '--seconds', "$($RealtimeSeconds + 30)", '--exit-on-closing')
            Start-Sleep -Milliseconds 300
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--block', '128', '--rate', '48000', '--seconds', "$RealtimeSeconds")
            $first = Wait-Event $c 'first_record' 10
            $null = Wait-Exit $p ($RealtimeSeconds + 60)
            $null = Wait-Exit $c 60
            $ps = Get-Summary $p; $cs = Get-Summary $c
            Assert-CleanConsumer $cs
            Check ($ps.full_drops -eq 0) "no ring overflow at real time (full_drops=$($ps.full_drops))"
            Check ($cs.gaps -eq 0 -and $cs.stale_records -eq 0) "no gap/stale over $RealtimeSeconds s (gaps=$($cs.gaps) stale=$($cs.stale_records))"
            $expect = [int64]$ps.frames - [int64]$first.first_frame
            Check ([int64]$cs.frames_verified -eq $expect) "all $expect frames after attach verified"
            Check ($ps.seconds -ge $RealtimeSeconds - 1) "ran $($ps.seconds) s of real time"
            Write-Host ("  frames {0:N0}  wraps {1:N1}" -f $ps.frames, $ps.wraps)
        }
        't05-stereo-id' {
            $p = Start-Tool sb-publish pub ((Common) + '--rate', '48000', '--block', '128', '--signal', 'stereo-id', '--seconds', '30')
            $null = Wait-Event $p 'ready' 10
            $c = Start-Tool sb-consume cons ((Common) + '--seconds', '20', '--signal', 'stereo-id')
            $null = Wait-Exit $c 40; $null = Wait-Exit $p 40
            $cs = Get-Summary $c
            Assert-CleanConsumer $cs
            Check ($cs.frames_verified -ge 19 * 48000) "verified $($cs.frames_verified) stereo-id frames (>= 19 s)"
            Check ($cs.gaps -eq 0) 'no gaps'
        }
        't05-overload' {
            # Reader stalls longer than the ring (683 ms at 128/48k) twice: loss must be counted by
            # the writer, surface as forward gaps/stale skips, never as repeat, reorder or fault.
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--block', '128', '--seconds', '8')
            $null = Wait-Event $p 'ready' 10
            # Reader outlives the writer so both see the final drop word.
            $c = Start-Tool sb-consume cons ((Common) + '--signal', 'counter', '--seconds', '12', '--exit-on-closing', '--stall-at-ms', '2000', '--stall-ms', '1500')
            $null = Wait-Exit $c 20; $null = Wait-Exit $p 20
            $ps = Get-Summary $p; $cs = Get-Summary $c
            Assert-CleanConsumer $cs
            Check ($ps.full_drops -gt 0) "writer counted overflow (full_drops=$($ps.full_drops), frames $($ps.full_drop_frames))"
            Check ($cs.ipc_drop_baseline + $cs.ipc_drop_delta -eq $ps.ipc_drops_word) "drops before attach are a baseline: $($cs.ipc_drop_baseline) + reported delta $($cs.ipc_drop_delta) = header word $($ps.ipc_drops_word)"
            Check ($cs.gaps -ge 1) "loss surfaced as forward gap(s): $($cs.gaps) gaps, $($cs.gap_frames) frames, $($cs.stale_records) stale records"
            Check ([int64]$cs.gap_frames -eq [int64]$cs.ipc_drop_delta + [int64]$cs.stale_frames) "every skipped frame is accounted: gap $($cs.gap_frames) = dropped $($cs.ipc_drop_delta) + stale $($cs.stale_frames)"
        }
        { $_ -in 't06-reader-first', 't06-sender-first' } {
            if ($Scenario -eq 't06-reader-first') {
                $c = Start-Tool sb-consume cons ((Common) + '--signal', 'counter', '--seconds', '6')
                Start-Sleep -Seconds 1
                $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '4')
            } else {
                $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '5')
                Start-Sleep -Seconds 1
                $c = Start-Tool sb-consume cons ((Common) + '--signal', 'counter', '--seconds', '3')
            }
            $ready = Wait-Event $p 'ready' 10
            $first = Wait-Event $c 'first_record' 10
            $null = Wait-Exit $p 20; $null = Wait-Exit $c 20
            $cs = Get-Summary $c; $ps = Get-Summary $p
            Assert-CleanConsumer $cs
            Check ($cs.gaps -eq 0) 'no gaps'
            Check ($cs.frames_verified -gt 48000) "verified $($cs.frames_verified) frames"
            Check (@($cs.writer_pids).Count -eq 1 -and $cs.writer_pids[0] -eq $ps.pid) 'routed to the expected writer pid'
            Check ($first.ms -lt 2000 -or $Scenario -eq 't06-reader-first') "sender-first attach latency $([math]::Round($first.ms)) ms < 2000"
        }
        't06-second-writer' {
            $c = Start-Tool sb-consume cons ((Common) + '--signal', 'counter', '--seconds', '7')
            $p1 = Start-Tool sb-publish pub1 ((Common) + '--signal', 'counter', '--seconds', '8')
            $null = Wait-Event $p1 'ready' 10
            $null = Wait-Event $c 'first_record' 10
            $p2 = Start-Tool sb-publish pub2 ((Common) + '--signal', 'stereo-id', '--seconds', '3')
            $null = Wait-Event $p2 'writer_busy' 5
            $code2 = Wait-Exit $p2 10
            $null = Wait-Exit $c 20; $null = Wait-Exit $p1 20
            $cs = Get-Summary $c; $ps1 = Get-Summary $p1; $ps2 = Get-Summary $p2
            Assert-CleanConsumer $cs
            Check ($code2 -eq 3 -and -not $ps2.ready) "second writer never became ready (exit $code2, busy polls $($ps2.writer_busy_polls))"
            Check (@($cs.writer_pids).Count -eq 1 -and $cs.writer_pids[0] -eq $ps1.pid) 'consumer only ever saw the first writer'
            Check ($cs.gaps -eq 0 -and $cs.attaches -eq 1) "original stream unaffected (gaps=$($cs.gaps) attaches=$($cs.attaches))"
        }
        't06-second-reader' {
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '8')
            $null = Wait-Event $p 'ready' 10
            $c1 = Start-Tool sb-consume cons1 ((Common) + '--signal', 'counter', '--seconds', '7')
            $null = Wait-Event $c1 'first_record' 10
            $c2 = Start-Tool sb-consume cons2 ((Common) + '--signal', 'counter', '--seconds', '3')
            $null = Wait-Event $c2 'reader_busy' 5
            $null = Wait-Exit $c2 10; $null = Wait-Exit $c1 20; $null = Wait-Exit $p 20
            $s1 = Get-Summary $c1; $s2 = Get-Summary $c2
            Assert-CleanConsumer $s1 'cons1'
            Check ($s2.attaches -eq 0 -and $s2.records -eq 0 -and $s2.lease_busy_polls -gt 0) "second reader stayed 'in use' (polls $($s2.lease_busy_polls)), consumed nothing"
            Check ($s1.gaps -eq 0 -and $s1.attaches -eq 1) "first reader unaffected (gaps=$($s1.gaps))"
        }
        't06-inspector-running' {
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '7')
            $null = Wait-Event $p 'ready' 10
            $c = Start-Tool sb-consume cons ((Common) + '--signal', 'counter', '--seconds', '6')
            $null = Wait-Event $c 'first_record' 10
            $n = 0; $seen = 0; $badR = 0
            $until = (Get-Date).AddSeconds(4)
            while ((Get-Date) -lt $until) {
                $j = & (Join-Path $BinDir 'sb-inspect.exe') --json --route A --test-tag $tag | ConvertFrom-Json
                $n++
                if ($j.state -eq 'ready') { $seen++; if ($j.read_cursor -gt $j.write_cursor) { $badR++ } }
            }
            # Inspector on a route with no reader must never move R.
            $null = Wait-Exit $c 20
            $before = & (Join-Path $BinDir 'sb-inspect.exe') --json --route A --test-tag $tag | ConvertFrom-Json
            1..20 | ForEach-Object { $null = & (Join-Path $BinDir 'sb-inspect.exe') --json --route A --test-tag $tag }
            $after = & (Join-Path $BinDir 'sb-inspect.exe') --json --route A --test-tag $tag | ConvertFrom-Json
            $null = Wait-Exit $p 20
            $cs = Get-Summary $c
            Assert-CleanConsumer $cs
            Check ($seen -ge 10) "inspector ran $n times, saw ready $seen times"
            Check ($badR -eq 0) 'inspector never saw R > W'
            Check ($cs.gaps -eq 0 -and $cs.attaches -eq 1) "stream unaffected by inspector (gaps=$($cs.gaps))"
            Check ($before.read_cursor -eq $after.read_cursor) "21 inspections without a reader left R at $($after.read_cursor)"
        }
        't06-restart' {
            $c = Start-Tool sb-consume cons ((Common) + '--signal', 'counter', '--seconds', '9')
            $p1 = Start-Tool sb-publish pub1 ((Common) + '--signal', 'counter', '--seconds', '3')
            $null = Wait-Exit $p1 10
            $p2 = Start-Tool sb-publish pub2 ((Common) + '--signal', 'counter', '--seconds', '4')
            $r2 = Wait-Event $p2 'ready' 10
            $null = Wait-Exit $p2 10; $null = Wait-Exit $c 20
            $cs = Get-Summary $c
            Assert-CleanConsumer $cs
            Check ($cs.attaches -eq 2) "two attachments (got $($cs.attaches))"
            Check (@($cs.generations).Count -eq 2) 'fresh generation after restart'
            Check ($cs.max_reattach_ms -lt 2000) "reattached $([math]::Round($cs.max_reattach_ms)) ms after detach (< 2000)"
            Check ($r2.ms_to_ready -lt 2000) "restarted writer ready in $([math]::Round($r2.ms_to_ready)) ms"
        }
        't06-route-isolation' {
            $pa = Start-Tool sb-publish pubA ((Common 'A') + '--signal', 'counter', '--seconds', '6')
            $pb = Start-Tool sb-publish pubB ((Common 'B') + '--signal', 'stereo-id', '--seconds', '6')
            $ca = Start-Tool sb-consume consA ((Common 'A') + '--signal', 'counter', '--seconds', '5')
            $cb = Start-Tool sb-consume consB ((Common 'B') + '--signal', 'stereo-id', '--seconds', '5')
            foreach ($t in $ca, $cb, $pa, $pb) { $null = Wait-Exit $t 20 }
            $sa = Get-Summary $ca; $sb = Get-Summary $cb
            Assert-CleanConsumer $sa 'consA'; Assert-CleanConsumer $sb 'consB'
            Check ($sa.writer_pids[0] -eq (Get-Summary $pa).pid -and $sb.writer_pids[0] -eq (Get-Summary $pb).pid) 'each consumer bound to its own route writer'
            Check ($sa.frames_verified -gt 96000 -and $sb.frames_verified -gt 96000) "both verified their own signal ($($sa.frames_verified) / $($sb.frames_verified))"
        }
        't06-attach-detach' {
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '40')
            $null = Wait-Event $p 'ready' 10
            # Keep the reader-lease object alive so each killed owner leaves it abandoned.
            $hold = Start-Tool sb-testhelper hold @('hold-lease-name', '--route', 'A', '--role', 'reader', '--seconds', '60')
            $null = Wait-Event $hold 'ready' 5
            $abandoned = 0
            for ($i = 1; $i -le 15; $i++) {
                $c = Start-Tool sb-consume "cons$i" ((Common) + '--signal', 'counter', '--seconds', '30')
                $null = Wait-Event $c 'first_record' 5
                Start-Sleep -Milliseconds (Get-Random -Minimum 50 -Maximum 400)
                Stop-Tool $c
                if (@(Get-Events $c | Where-Object event -eq 'lease_abandoned').Count) { $abandoned++ }
            }
            $last = Start-Tool sb-consume final ((Common) + '--signal', 'counter', '--seconds', '3')
            $null = Wait-Exit $last 15
            $writerAlive = -not $p.P.HasExited
            Stop-Tool $p
            $fs = Get-Summary $last
            Assert-CleanConsumer $fs 'final'
            Check ($fs.gaps -eq 0 -and $fs.frames_verified -gt 96000) "final reader clean after 15 killed readers (frames $($fs.frames_verified))"
            Check ($abandoned -eq 14) "abandoned reader lease acquired and revalidated $abandoned/14 times"
            Check $writerAlive 'writer kept running throughout'
        }
        'm8-transport' {
            # docs/12 "IPC scenario": scripted transport edges through the receiver engine; the audio
            # span must not notice them (publication ignores the transport).
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--block', '128', '--seconds', '12',
                '--transport', 'play@2s,stop@6s,play@8s,stop@8.5s,none@9.5s')
            $null = Wait-Event $p 'ready' 10
            $r = Start-Tool sb-receive rx ((Common) + '--seconds', '11')
            $null = Wait-Exit $r 30; $null = Wait-Exit $p 30
            $s = Get-Summary $r
            Assert-CleanReceiver $s
            Check ($s.span_starts -eq 1 -and $s.dropouts -eq 0) "one continuous audio span across all edges (starts=$($s.span_starts) dropouts=$($s.dropouts))"
            Check ($s.transport_malformed -eq 0) 'no malformed transport words'
            $pub = @(Get-Events $p | Where-Object { $_.event -eq 'transport' -and $_.count -ge 1 })
            $rx = @(Get-Events $r | Where-Object { $_.event -eq 'transport' })
            $freq = [Diagnostics.Stopwatch]::Frequency
            $order = @($rx | ForEach-Object { $_.state }) -join ','
            Check ($order -match 'stopped,playing,stopped,playing,stopped,unknown') "receiver saw the scripted sequence ($order)"
            foreach ($e in $pub) {
                if ($e.state -eq 'unknown') { continue }  # an unknown reading reports count 0
                $o = @($rx | Where-Object { $_.count -eq $e.count -and $_.state -eq $e.state })
                if (-not $o.Count) { Check $false "edge $($e.count) ($($e.state)) observed"; continue }
                $ms = ([double]$o[0].qpc - [double]$e.qpc) * 1000.0 / $freq
                Check ($ms -ge 0 -and $ms -lt 100) ("edge {0} ({1}) observed after {2:N1} ms (< 100 ms)" -f $e.count, $e.state, $ms)
            }
        }
        'm3a-basic' {
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--block', '128', '--seconds', '14')
            $null = Wait-Event $p 'ready' 10
            $r = Start-Tool sb-receive rx ((Common) + '--seconds', '12')
            $null = Wait-Exit $r 30; $null = Wait-Exit $p 30
            $s = Get-Summary $r
            Assert-CleanReceiver $s
            Check ($s.grid_jumps -eq 0) "single exact grid: $($s.blocks) blocks, every stamp = previous + 10 ms"
            Check ($s.span_starts -eq 1 -and $s.dropouts -eq 0) "one continuous audio span (starts=$($s.span_starts) dropouts=$($s.dropouts))"
            Check ($s.silent_blocks -le 6) "primed within $($s.silent_blocks) silent blocks; first audio at $([math]::Round($s.first_audio_ms)) ms"
            Check ($s.audio_frames -ge 11 * 48000) "$($s.audio_frames) verified output frames"
            Check ($s.gaps -eq 0 -and $s.starvations -eq 0 -and $s.overruns -eq 0) 'no gap, starvation or overrun'
            Check ($s.buffered -ge 1300 -and $s.buffered -le 2600) "steady fill $($s.buffered) frames (target 1920 before pop)"
            Check ($s.timing_discontinuities -eq 0) 'no timing discontinuity'
            Write-Host "  late  p50 $($s.late_p50_us) us  p95 $($s.late_p95_us) us  p99 $($s.late_p99_us) us  max $($s.late_max_us) us; submit max $($s.submit_max_us) us"
        }
        'm3a-deactivate' {
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '16')
            $null = Wait-Event $p 'ready' 10
            # Long deactivation: the reader lease must be released, so another reader can take it.
            $r = Start-Tool sb-receive rx ((Common) + '--seconds', '7', '--deactivate-at-ms', '2500', '--reactivate-at-ms', '4500')
            $null = Wait-Event $r 'deactivate' 6
            Start-Sleep -Milliseconds 300
            $c = Start-Tool sb-consume probe ((Common) + '--signal', 'counter', '--seconds', '0.8')
            $null = Wait-Exit $c 10; $null = Wait-Exit $r 20
            $s = Get-Summary $r; $cs = Get-Summary $c
            Assert-CleanReceiver $s
            Check ($cs.attaches -eq 1 -and $cs.frames_verified -gt 0 -and $cs.lease_busy_polls -eq 0) "lease free while inactive: probe reader attached and verified $($cs.frames_verified) frames"
            Check (@(Get-Events $r | Where-Object { $_.event -eq 'status' -and $_.status -eq 'INACTIVE' }).Count -ge 1) 'INACTIVE reported'
            Check ($s.span_starts -eq 2 -and $s.attaches -eq 2) "fresh span from the live cursor after reactivation (starts=$($s.span_starts) attaches=$($s.attaches))"
            # Rapid reactivation (5 ms): timestamps continue forward, never repeat.
            $r2 = Start-Tool sb-receive rx2 ((Common) + '--seconds', '4', '--deactivate-at-ms', '2000', '--reactivate-at-ms', '2005')
            $null = Wait-Exit $r2 15; $null = Wait-Exit $p 20
            $s2 = Get-Summary $r2
            Assert-CleanReceiver $s2 'rapid'
            Check ($s2.grid_jumps -le 1 -and $s2.nonmonotonic -eq 0) "rapid reactivation: stamps strictly increasing, at most one forward re-anchor (jumps=$($s2.grid_jumps))"
        }
        'm3a-route-change' {
            $pa = Start-Tool sb-publish pubA ((Common 'A') + '--signal', 'counter', '--seconds', '10')
            $pb = Start-Tool sb-publish pubB ((Common 'B') + '--signal', 'counter', '--seconds', '10')
            $null = Wait-Event $pa 'ready' 10; $null = Wait-Event $pb 'ready' 10
            $r = Start-Tool sb-receive rx ((Common 'A') + '--seconds', '8', '--route-change-at-ms', '4000', '--route-to', 'B')
            $null = Wait-Exit $r 20; $null = Wait-Exit $pa 20; $null = Wait-Exit $pb 20
            $s = Get-Summary $r
            $st = @(Get-Events $r | Where-Object event -eq 'status')
            Assert-CleanReceiver $s
            Check ($s.grid_jumps -eq 0) "grid kept running across the route change ($($s.blocks) blocks, no jump)"
            Check ($s.span_starts -eq 2) "exactly two spans: A, then B after re-priming (starts=$($s.span_starts))"
            Check ($s.attaches -eq 2 -and $s.route -eq 1) 'one attachment per route'
            Check (@($st | Where-Object { $_.route -eq 2 -and $_.status -eq 'LIVE' }).Count -ge 1) 'LIVE on B after the change'
        }
        'm3a-publisher-restart' {
            $p1 = Start-Tool sb-publish pub1 ((Common) + '--signal', 'counter', '--seconds', '30')
            $null = Wait-Event $p1 'ready' 10
            $r = Start-Tool sb-receive rx ((Common) + '--seconds', '9')
            Start-Sleep -Seconds 3
            Stop-Tool $p1
            Start-Sleep -Milliseconds 1500
            $p2 = Start-Tool sb-publish pub2 ((Common) + '--signal', 'counter', '--seconds', '6')
            $null = Wait-Exit $r 20; $null = Wait-Exit $p2 20
            $s = Get-Summary $r
            $codes = @(Get-Events $r | Where-Object event -eq 'status' | ForEach-Object status)
            Assert-CleanReceiver $s
            Check ($codes -contains 'STALE') "STALE reported after the publisher died (sequence: $($codes -join ' > '))"
            Check ($codes[-1] -eq 'LIVE') 'LIVE again on the restarted publisher'
            Check ($s.span_starts -eq 2 -and $s.grid_jumps -eq 0) "two spans on one continuous grid (starts=$($s.span_starts) jumps=$($s.grid_jumps))"
        }
        'm3a-format' {
            # Decision R5: a 44.1 kHz host mix is accepted (libobs resamples the 48 kHz packets);
            # an unsupported mix rate (32 kHz) still shows FORMAT and never attaches.
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '9')
            $null = Wait-Event $p 'ready' 10
            $r = Start-Tool sb-receive rx ((Common) + '--seconds', '3', '--host-rate', '32000')
            $null = Wait-Exit $r 10
            $s = Get-Summary $r
            Check ($s.final_status -eq 'FORMAT') "32 kHz host: status FORMAT (got $($s.final_status))"
            Check ($s.attaches -eq 0 -and $s.blocks -eq 0) "32 kHz host: no attachment and no submission while unsupported (attaches=$($s.attaches) blocks=$($s.blocks))"
            $r = Start-Tool sb-receive rx44 ((Common) + '--seconds', '3', '--host-rate', '44100')
            $null = Wait-Exit $r 10; $null = Wait-Exit $p 10
            $s = Get-Summary $r
            Assert-CleanReceiver $s
            Check ($s.final_status -eq 'LIVE' -and $s.attaches -eq 1 -and $s.blocks -gt 0) "44.1 kHz host: LIVE with 48 kHz submissions (status $($s.final_status), attaches=$($s.attaches) blocks=$($s.blocks))"
        }
        'm3a-busy' {
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '7')
            $null = Wait-Event $p 'ready' 10
            $c = Start-Tool sb-consume holder ((Common) + '--signal', 'counter', '--seconds', '6')
            $null = Wait-Event $c 'first_record' 5
            $r = Start-Tool sb-receive rx ((Common) + '--seconds', '3')
            $null = Wait-Exit $r 10; $null = Wait-Exit $c 15; $null = Wait-Exit $p 15
            $s = Get-Summary $r; $cs = Get-Summary $c
            Check ($s.final_status -eq 'BUSY' -and $s.lease_busy -gt 0) "receiver reports BUSY ($($s.lease_busy) polls)"
            Check ($s.attaches -eq 0 -and $s.audio_frames -eq 0) 'no takeover, no audio'
            Check ($s.blocks -gt 250 -and $s.nonmonotonic -eq 0) "kept timed silence on its grid ($($s.blocks) blocks)"
            Assert-CleanConsumer $cs 'holder'
            Check ($cs.gaps -eq 0) 'original reader unaffected'
        }
        'm3a-host-stall' {
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '12')
            $null = Wait-Event $p 'ready' 10
            $r1 = Start-Tool sb-receive rx25 ((Common) + '--seconds', '5', '--stall-at-ms', '2500', '--stall-ms', '25')
            $null = Wait-Exit $r1 15
            $r2 = Start-Tool sb-receive rx300 ((Common) + '--seconds', '5', '--stall-at-ms', '2500', '--stall-ms', '300', '--trace-submits')
            $null = Wait-Exit $r2 15; $null = Wait-Exit $p 20
            $s1 = Get-Summary $r1; $s2 = Get-Summary $r2
            Assert-CleanReceiver $s1 'stall-25ms'
            Check ($s1.catch_up_blocks -ge 1 -and $s1.timing_discontinuities -eq 0) "25 ms stall: caught up with $($s1.catch_up_blocks) extra block(s), grid kept"
            Check ($s1.grid_jumps -eq 0 -and $s1.span_starts -eq 1) 'no re-anchor, no break in the counter'
            Assert-CleanReceiver $s2 'stall-300ms'
            Check ($s2.timing_discontinuities -eq 1) "300 ms stall: exactly one counted timing discontinuity (got $($s2.timing_discontinuities))"
            Check ($s2.grid_jumps -eq 1 -and $s2.nonmonotonic -eq 0) 're-anchored forward once, never backwards'
            # Bounded = at most one catch-up turn (docs/06: up to three submissions per turn). An
            # unrelated late wake on a loaded machine may add one; the 300 ms stall must add none.
            Check ($s2.catch_up_blocks -le 2) "no unbounded catch-up burst ($($s2.catch_up_blocks) catch-up block(s))"
        }
        'm3a-quiet' {
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '9', '--stall-at-ms', '3000', '--stall-ms', '1500')
            $null = Wait-Event $p 'ready' 10
            $r = Start-Tool sb-receive rx ((Common) + '--seconds', '7')
            $null = Wait-Exit $r 20; $null = Wait-Exit $p 20
            $s = Get-Summary $r
            $codes = @(Get-Events $r | Where-Object event -eq 'status' | ForEach-Object status)
            Assert-CleanReceiver $s
            Check ($codes -contains 'QUIET') "QUIET while the sender produced nothing (sequence: $($codes -join ' > '))"
            Check ($s.quiet_drains -ge 1 -and $s.starvations -eq 0) "queued audio drained, not counted as starvation (drains=$($s.quiet_drains))"
            Check ($s.span_starts -eq 2 -and $s.attaches -eq 1) 'resumed on the same attachment with a new span'
        }
        'm5-rates' {
            # Three routes at once, each with its own drift and block size (512 at 44.1 kHz is the
            # case that falsified the fixed 25 ms quiet rule, decision R1).
            $cases = @(@{ R = 'A'; Hz = 44100; Ppm = 150; Block = 512 }, @{ R = 'B'; Hz = 48000; Ppm = -120; Block = 128 },
                @{ R = 'C'; Hz = 96000; Ppm = 250; Block = 256 })
            $pubs = foreach ($c in $cases) {
                Start-Tool sb-publish "pub$($c.R)" ((Common $c.R) + '--rate', "$($c.Hz)", '--ppm', "$($c.Ppm)", '--block', "$($c.Block)", '--signal', 'stereo-id', '--seconds', '25')
            }
            foreach ($p in $pubs) { $null = Wait-Event $p 'ready' 10 }
            $rxs = foreach ($c in $cases) { Start-Tool sb-receive "rx$($c.R)" ((Common $c.R) + '--seconds', '22', '--src') }
            foreach ($r in $rxs) { $null = Wait-Exit $r 40 }
            foreach ($p in $pubs) { $null = Wait-Exit $p 40 }
            for ($i = 0; $i -lt 3; $i++) {
                $c = $cases[$i]; $s = Get-Summary $rxs[$i]
                $t = @(Get-Events $rxs[$i] | Where-Object event -eq 'tone_summary')[-1]
                $who = "$($c.Hz) Hz/$($c.Block)"
                Assert-CleanReceiver $s $who
                Check ($s.converting -and $s.input_rate -eq $c.Hz) "$who converted by libsamplerate (input_rate=$($s.input_rate))"
                Check ($s.gaps + $s.starvations + $s.overruns + $s.convert_faults + $s.tail_pads + $s.suspected_starvations -eq 0) "$who no gap, starvation, overrun, converter fault or quiet pad"
                Check ($t.windows -ge 18 -and [math]::Abs($t.left_min_db) -le 0.1 -and [math]::Abs($t.left_max_db) -le 0.1 -and [math]::Abs($t.right_min_db) -le 0.1 -and [math]::Abs($t.right_max_db) -le 0.1) "$who L 997 / R 1499 Hz at -20 dBFS within 0.1 dB in $($t.windows) one-second windows"
                Check ($t.worst_other_tone_dbc -lt -80 -and $t.windows_with_dropout -eq 0) "$who no swap or leakage (worst other tone $([math]::Round($t.worst_other_tone_dbc,1)) dBc), no hole"
            }
        }
        'm5-quiet' {
            $p = Start-Tool sb-publish pub ((Common) + '--rate', '44100', '--block', '512', '--signal', 'stereo-id', '--seconds', '9', '--stall-at-ms', '3000', '--stall-ms', '1500')
            $null = Wait-Event $p 'ready' 10
            $r = Start-Tool sb-receive rx ((Common) + '--seconds', '7', '--src')
            $null = Wait-Exit $r 20; $null = Wait-Exit $p 20
            $s = Get-Summary $r
            $codes = @(Get-Events $r | Where-Object event -eq 'status' | ForEach-Object status)
            Assert-CleanReceiver $s
            Check ($codes -contains 'QUIET') "QUIET while the sender produced nothing (sequence: $($codes -join ' > '))"
            Check ($s.tail_pads -eq 1 -and $s.quiet_drains -ge 1 -and $s.starvations -eq 0) "one tail pad, drained, no starvation (pads=$($s.tail_pads) drains=$($s.quiet_drains))"
            Check ($s.attaches -eq 1 -and $s.convert_faults -eq 0 -and $s.audio_frames -gt 4 * 48000) "resumed on the same attachment ($($s.audio_frames) audio frames)"
        }
        'm6-four-routes' {
            # Tones: route L = F, R = F + 502 Hz. All eight frequencies distinct; 5000 Hz = duplicate sender.
            $tone = @{ A = 300; B = 700; C = 1100; D = 1900; E = 2900 }
            $all = @(300, 802, 700, 1202, 1100, 1602, 1900, 2402, 2900, 3402, 5000, 5502)
            function Others([double]$f) { return (($all | Where-Object { $_ -ne $f -and $_ -ne ($f + 502) }) -join ',') }
            $pubs = @{}
            foreach ($k in 'A', 'B', 'C', 'D', 'E') {
                $pubs[$k] = Start-Tool sb-publish "pub$k" ((Common $k) + '--tone-hz', "$($tone[$k])", '--seconds', '17')
            }
            foreach ($k in $pubs.Keys) { $null = Wait-Event $pubs[$k] 'ready' 10 }
            $rx = @{}
            foreach ($k in 'A', 'B', 'C', 'D') {
                $rx[$k] = Start-Tool sb-receive "rx$k" ((Common $k) + '--seconds', '13', '--src', '--tone-hz', "$($tone[$k])", '--other-hz', (Others $tone[$k]))
            }
            # The hop receiver: E, then B (held by rxB: BUSY, no takeover), then back to E.
            $hop = Start-Tool sb-receive rxHop ((Common 'E') + '--seconds', '13', '--src', '--tone-hz', "$($tone.E)", '--other-hz', (Others $tone.E), '--route-script', '4000:B,7000:E')
            Start-Sleep -Seconds 2
            $dup = Start-Tool sb-publish pubDup ((Common 'A') + '--tone-hz', '5000', '--seconds', '3')
            $null = Wait-Event $dup 'writer_busy' 5
            Start-Sleep -Milliseconds 2500
            Stop-Tool $pubs.D
            Start-Sleep -Milliseconds 2000
            $pubs.D2 = Start-Tool sb-publish pubD2 ((Common 'D') + '--tone-hz', "$($tone.D)", '--seconds', '9')
            foreach ($t in @($rx.Values) + $hop) { $null = Wait-Exit $t 30 }
            $dupCode = Wait-Exit $dup 10
            foreach ($k in 'A', 'B', 'C', 'E', 'D2') { $null = Wait-Exit $pubs[$k] 30 }
            $dupSum = Get-Summary $dup
            Check ($dupCode -eq 3 -and -not $dupSum.ready) "duplicate sender on A stayed busy (exit $dupCode) - no takeover"
            foreach ($k in 'A', 'B', 'C') {
                $s = Get-Summary $rx[$k]
                $ts = @(Get-Events $rx[$k] | Where-Object event -eq 'tone_summary')[0]
                Check ($s.faults -eq 0 -and $s.attaches -eq 1 -and $s.gaps -eq 0 -and $s.starvations -eq 0) "rx$k one attachment, no gap/starvation/fault (attaches=$($s.attaches) gaps=$($s.gaps))"
                Check ($ts.windows -ge 8 -and [math]::Abs($ts.left_min_db) -lt 0.1 -and [math]::Abs($ts.left_max_db) -lt 0.1 -and [math]::Abs($ts.right_min_db) -lt 0.1) "rx$k own tones at -20 dBFS +-0.1 dB over $($ts.windows) windows"
                Check ($ts.worst_foreign_dbc -lt -90 -and $ts.windows_with_dropout -eq 0) ("rx$k no cross-talk: worst foreign tone {0:N1} dBc, dropouts {1}" -f $ts.worst_foreign_dbc, $ts.windows_with_dropout)
            }
            # D: publisher removed then restarted. STALE/WAIT then LIVE; never another route's tone.
            $sd = Get-Summary $rx.D
            $dCodes = @(Get-Events $rx.D | Where-Object event -eq 'status' | ForEach-Object status)
            $dTone = @(Get-Events $rx.D | Where-Object event -eq 'tone')
            $dBad = @($dTone | Where-Object { $_.dominant_hz -ne $tone.D -and $_.dominant_db -gt -60 })
            Check (($dCodes -contains 'STALE' -or $dCodes -contains 'WAIT') -and $dCodes[-1] -eq 'LIVE' -and $sd.attaches -eq 2) "rxD saw the publisher leave and reattached to the restarted one ($($dCodes -join ' > '))"
            Check ($dBad.Count -eq 0 -and $sd.faults -eq 0) "rxD never played another route's tone ($($dBad.Count) windows)"
            # Hop: BUSY on B, never B's audio, back to LIVE on E.
            $sh = Get-Summary $hop
            $hSt = @(Get-Events $hop | Where-Object event -eq 'status')
            $hTone = @(Get-Events $hop | Where-Object event -eq 'tone')
            $hBad = @($hTone | Where-Object { $_.dominant_hz -ne $tone.E -and $_.dominant_db -gt -60 })
            Check (@($hSt | Where-Object { $_.route -eq 2 -and $_.status -eq 'BUSY' }).Count -ge 1) 'hop receiver reported BUSY on B (owner held it)'
            Check ($hSt[-1].route -eq 5 -and $hSt[-1].status -eq 'LIVE' -and $hBad.Count -eq 0) "hop receiver back LIVE on E and never played B ($($hBad.Count) foreign windows)"
            Check ($sh.lease_busy -ge 1 -and $sh.faults -eq 0) "hop counted the busy lease ($($sh.lease_busy))"
            $sb = Get-Summary $rx.B
            Check ($sb.attaches -eq 1) 'rxB kept its single attachment while the hop tried B'
            # Throttled transition log lines exist and are bounded.
            $logs = @(Get-Events $hop | Where-Object event -eq 'log')
            Check ($logs.Count -ge 3 -and $logs.Count -le 12) "hop transition log lines: $($logs.Count) (transition-based, throttled)"
        }
        'm6-route-storm' {
            $pa = Start-Tool sb-publish pubA ((Common 'A') + '--signal', 'counter', '--seconds', '12')
            $pb = Start-Tool sb-publish pubB ((Common 'B') + '--signal', 'counter', '--seconds', '12')
            $null = Wait-Event $pa 'ready' 10; $null = Wait-Event $pb 'ready' 10
            $items = [System.Collections.Generic.List[string]]::new()
            $t = 1000; $i = 0; $rnd = [System.Random]::new(6)
            while ($t -lt 7000) { $items.Add("${t}:$(if ($i % 2) { 'A' } else { 'B' })"); $t += $rnd.Next(40, 90); $i++ }
            $items.Add("${t}:Off"); $items.Add("$($t + 500):A")
            $r = Start-Tool sb-receive rx ((Common 'A') + '--seconds', '9', '--route-script', ($items -join ','))
            $null = Wait-Exit $r 30; $null = Wait-Exit $pa 20; $null = Wait-Exit $pb 20
            $s = Get-Summary $r
            Assert-CleanReceiver $s
            Check ($s.grid_jumps -eq 0) "grid kept through $($items.Count) route changes"
            Check ($s.attaches -ge 40) "storm attached $($s.attaches) times (each change retires the old view first)"
            $last = @(Get-Events $r | Where-Object event -eq 'status')[-1]
            Check ($last.route -eq 1 -and $last.status -eq 'LIVE') 'LIVE on A after the storm'
        }
        { $_ -in 'm6-freeze-receiver', 'm6-freeze-both' } {
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '16')
            $null = Wait-Event $p 'ready' 10
            $r = Start-Tool sb-receive rx ((Common) + '--seconds', '12')
            Start-Sleep -Seconds 3
            $f = Start-Tool sb-testhelper freeze @('suspend-pid', '--pid', "$($r.P.Id)", '--ms', '5000')
            if ($Scenario -eq 'm6-freeze-both') { $f2 = Start-Tool sb-testhelper freezeP @('suspend-pid', '--pid', "$($p.P.Id)", '--ms', '5000') }
            $fc = Wait-Exit $f 15
            $null = Wait-Exit $r 30; $null = Wait-Exit $p 30
            $s = Get-Summary $r
            $spans = @(Get-Events $r | Where-Object event -eq 'span')
            Assert-CleanReceiver $s
            Check ($fc -eq 0) "receiver threads suspended 5 s and resumed (exit $fc)"
            Check ($spans.Count -ge 2 -and $s.timing_discontinuities -ge 1) "the stall re-anchored timing and started a new span (spans=$($spans.Count) resets=$($s.timing_discontinuities))"
            $jump = if ($spans.Count -ge 2) { [int64]$spans[1].first_value - [int64]$spans[1].last_value_before } else { 0 }
            if ($Scenario -eq 'm6-freeze-receiver') {
                # The publisher kept running for 5 s: the first value after wake is ~5 s ahead (only fresh audio).
                Check ($jump -ge 4.8 * 48000 -and $jump -le 5.6 * 48000) ("after wake the receiver resumed {0:N2} s ahead, i.e. no queued audio older than the ring's live window" -f ($jump / 48000))
            } else {
                Check ($jump -gt 0) "resume only moves forward (jump $jump frames)"
            }
            Check ($s.status_after_stop -eq 'INACTIVE' -and $s.final_status -eq 'LIVE') "LIVE again after wake ($($s.final_status))"
        }
        'm6-rate-change' {
            $p1 = Start-Tool sb-publish pub48 ((Common) + '--rate', '48000', '--signal', 'stereo-id', '--seconds', '30')
            $null = Wait-Event $p1 'ready' 10
            $r = Start-Tool sb-receive rx ((Common) + '--seconds', '12', '--src')
            Start-Sleep -Seconds 4
            Stop-Tool $p1
            Start-Sleep -Milliseconds 800
            $p2 = Start-Tool sb-publish pub44 ((Common) + '--rate', '44100', '--block', '512', '--signal', 'stereo-id', '--seconds', '9')
            Start-Sleep -Seconds 3
            Stop-Tool $p2
            Start-Sleep -Milliseconds 800
            $p3 = Start-Tool sb-publish pub96 ((Common) + '--rate', '96000', '--signal', 'stereo-id', '--seconds', '9')
            $null = Wait-Exit $r 30; $null = Wait-Exit $p3 20
            $s = Get-Summary $r
            $live = @(Get-Events $r | Where-Object { $_.event -eq 'status' -and $_.status -eq 'LIVE' })
            Check ($s.faults -eq 0 -and $s.convert_faults -eq 0 -and $s.nonmonotonic -eq 0 -and $s.bad_size -eq 0) 'no faults across three sender rates'
            Check ($s.attaches -eq 3 -and $s.input_rate -eq 96000) "reattached per rate change, now $($s.input_rate) Hz (attaches=$($s.attaches))"
            Check ($live.Count -ge 3) "LIVE after every change ($($live.Count) LIVE transitions)"
            Check ($s.status_after_stop -eq 'INACTIVE') 'clean stop'
        }
        'm6-inject' {
            # Injected mapping errors. Expected per docs/03: invalid run word = fault + detach + timed retry;
            # immutable header fields are validated at attach (a wrong major version blocks reattachment);
            # an impossible cursor distance faults the writer (generation ends, a new one is accepted).
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '30')
            $null = Wait-Event $p 'ready' 10
            $r = Start-Tool sb-receive rx ((Common) + '--seconds', '19')
            $codes = @{}
            function Inject([string]$f, [int]$hold, [string]$label) {
                $h = Start-Tool sb-testhelper $label @('corrupt', '--route', 'A', '--field', $f, '--hold-ms', "$hold")
                return $h
            }
            Start-Sleep -Milliseconds 2500; $codes['run-mode'] = Wait-Exit (Inject 'run-mode' 400 'inj-run-mode') 10
            Start-Sleep -Milliseconds 2000; $codes['run-zero'] = Wait-Exit (Inject 'run-zero' 400 'inj-run-zero') 10
            Start-Sleep -Milliseconds 2000
            $v = Inject 'version' 3000 'inj-version'
            Start-Sleep -Milliseconds 500; $codes['run-zero-2'] = Wait-Exit (Inject 'run-zero' 300 'inj-run-zero2') 10
            $codes['version'] = Wait-Exit $v 10
            Start-Sleep -Milliseconds 1500; $codes['write-ahead'] = Wait-Exit (Inject 'write-ahead' 0 'inj-write-ahead') 10
            Start-Sleep -Milliseconds 1000; $codes['read-back'] = Wait-Exit (Inject 'read-back' 300 'inj-read-back') 10
            $pc = Wait-Exit $p 10
            Start-Sleep -Milliseconds 500
            $p2 = Start-Tool sb-publish pub2 ((Common) + '--signal', 'counter', '--seconds', '8')
            $null = Wait-Exit $r 40; $null = Wait-Exit $p2 30
            $s = Get-Summary $r; $ps = Get-Summary $p
            $st = @(Get-Events $r | Where-Object event -eq 'status')
            foreach ($f in $codes.Keys) { Check ($codes[$f] -eq 0) "injected $f" }
            Check ($s.mismatches -eq 0 -and $s.lr_swaps -eq 0 -and $s.nonmonotonic -eq 0 -and $s.bad_size -eq 0) "no repeated, reordered or misshaped audio after any injection (mismatches=$($s.mismatches))"
            Check ($s.faults -ge 3) "each invalid run word counted as a fault and detached (faults=$($s.faults) detaches=$($s.detaches))"
            $longest = 0
            for ($k = 0; $k -lt $st.Count - 1; $k++) { if ($st[$k].status -eq 'VERSION') { $longest = [math]::Max($longest, $st[$k + 1].t_ms - $st[$k].t_ms) } }
            Check ($longest -ge 1800) "reattachment refused while the major version was wrong (VERSION held $longest ms)"
            Check ($ps.faults -ge 1 -and $pc -eq 6 -and $ps.exit -eq 'graceful') "impossible read cursor faulted the writer generation (writer faults=$($ps.faults), exit $pc = fault, mapping closed gracefully)"
            $seq = ($st | ForEach-Object status) -join ' > '
            Check ($st[-1].status -eq 'LIVE' -and $s.final_status -eq 'LIVE' -and $s.status_after_stop -eq 'INACTIVE') "recovered to LIVE on the next generation, clean stop ($seq)"
        }
        'm6-idle-cpu' {
            # F: publisher dies after 2 s (STALE/WAIT reconnect polling); G: never had a publisher.
            # Each receiver samples its own process cycle count every second (cycle-accurate).
            $pf = Start-Tool sb-publish pubF ((Common 'F') + '--signal', 'counter', '--seconds', '30')
            $null = Wait-Event $pf 'ready' 10
            $rf = Start-Tool sb-receive rxF ((Common 'F') + '--seconds', '62', '--cpu-every-ms', '1000')
            $rg = Start-Tool sb-receive rxG ((Common 'G') + '--seconds', '62', '--cpu-every-ms', '1000')
            Start-Sleep -Seconds 2
            Stop-Tool $pf
            $null = Wait-Exit $rf 90; $null = Wait-Exit $rg 90
            function Rate($t, [int]$from, [int]$to) {
                $c = @(Get-Events $t | Where-Object event -eq 'cpu')
                $a = $c | Where-Object { $_.t_ms -ge $from } | Select-Object -First 1
                $b = $c | Where-Object { $_.t_ms -ge $to } | Select-Object -First 1
                return ([double]$b.cycles - [double]$a.cycles) / (($b.t_ms - $a.t_ms) / 1000.0) / 1e6  # Mcycles/s
            }
            foreach ($pair in @(@($rf, 'reconnect-waiting'), @($rg, 'never-connected'))) {
                $t = $pair[0]; $name = $pair[1]
                $early = Rate $t 5000 15000; $late = Rate $t 50000 60000
                Write-Host ("  {0}: {1:N2} Mcycles/s at 5-15 s, {2:N2} Mcycles/s at 50-60 s" -f $name, $early, $late)
                Check ($late -le $early * 1.25 + 0.5) ("$name CPU does not grow with waiting time: {0:N2} -> {1:N2} Mcycles/s" -f $early, $late)
                Check ($late -lt 60) ("$name idle cost {0:N2} Mcycles/s (< 2% of a 3 GHz core)" -f $late)
                $s = Get-Summary $t
                Check ($s.faults -eq 0 -and $s.status_after_stop -eq 'INACTIVE' -and $s.stop_us -lt 2000000) "$name clean stop after 62 s ($($s.stop_us) us)"
            }
            $sf = Get-Summary $rf
            Write-Host "  rxF reconnect attempts: attaches=$($sf.attaches) detaches=$($sf.detaches)"
        }
        { $_ -like 't07-kill-writer-*' } {
            $point = if ($Scenario -like '*before*') { 'before-commit' } else { 'after-commit' }
            $c = Start-Tool sb-consume cons ((Common) + '--signal', 'counter', '--seconds', '10')
            $p1 = Start-Tool sb-publish pub1 ((Common) + '--signal', 'counter', '--seconds', '30', '--die-after-records', '700', '--die-point', $point)
            $null = Wait-Event $c 'first_record' 10
            $code1 = Wait-Exit $p1 10
            $p2 = Start-Tool sb-publish pub2 ((Common) + '--signal', 'counter', '--seconds', '5')
            $r2 = Wait-Event $p2 'ready' 10
            $null = Wait-Exit $p2 15; $null = Wait-Exit $c 20
            $cs = Get-Summary $c
            $det = @(Get-Events $c | Where-Object event -eq 'detached')
            Assert-CleanConsumer $cs
            Check ($code1 -eq ($(if ($point -eq 'before-commit') { 97 } else { 98 }))) "writer terminated at $point (exit $code1)"
            Check ($det.Count -ge 1 -and $det[0].reason -eq 'heartbeat') "reader detached on heartbeat expiry (got '$($det[0].reason)')"
            Check ($cs.attaches -eq 2 -and @($cs.generations).Count -eq 2) 'reattached to a fresh generation'
            Check ($cs.gaps -eq 0) 'no gap or replay within either attachment'
            $firstGen = @(Get-Events $c | Where-Object event -eq 'detached')[0].records
            $expectRecords = if ($point -eq 'before-commit') { 699 } else { 700 }
            Check ($firstGen -le $expectRecords) "first generation delivered $firstGen <= $expectRecords committed records (uncommitted slot never read)"
            Check ($cs.max_reattach_ms -lt 2000 + 750) "resumed $([math]::Round($cs.max_reattach_ms)) ms after detach (writer restart included)"
            Write-Host "  note  replacement writer waited $($r2.stale_name_polls) x 100 ms for the old name"
        }
        't07-kill-reader-before-release' {
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '12')
            $null = Wait-Event $p 'ready' 10
            $hold = Start-Tool sb-testhelper hold @('hold-lease-name', '--route', 'A', '--role', 'reader', '--seconds', '30')
            $null = Wait-Event $hold 'ready' 5
            $c1 = Start-Tool sb-consume cons1 ((Common) + '--signal', 'counter', '--seconds', '10', '--die-after-records', '400', '--die-point', 'before-release')
            $code1 = Wait-Exit $c1 15
            Start-Sleep -Milliseconds 1500  # longer than the ring (683 ms): the writer must count loss
            $c2 = Start-Tool sb-consume cons2 ((Common) + '--signal', 'counter', '--seconds', '3')
            $first = Wait-Event $c2 'first_record' 5
            $null = Wait-Exit $c2 10
            $mid = & (Join-Path $BinDir 'sb-inspect.exe') --json --route A --test-tag $tag | ConvertFrom-Json
            $null = Wait-Exit $p 20
            $s2 = Get-Summary $c2; $ps = Get-Summary $p
            Assert-CleanConsumer $s2 'cons2'
            Check ($code1 -eq 95) "reader terminated before R store (exit $code1)"
            Check (@(Get-Events $c2 | Where-Object event -eq 'lease_abandoned').Count -eq 1) 'replacement reader acquired the abandoned lease'
            Check ($first.ms -lt 2000) "replacement attached and received audio in $([math]::Round($first.ms)) ms"
            Check ($ps.full_drops -gt 0) "writer counted loss while unread (full_drops=$($ps.full_drops))"
            Check ($s2.gaps -eq 0 -and $s2.stale_records -eq 0) 'replacement skipped to live: no stale replay'
        }
        't07-suspend-reader' {
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '7')
            $null = Wait-Event $p 'ready' 10
            $c = Start-Tool sb-consume cons ((Common) + '--signal', 'counter', '--seconds', '12', '--exit-on-closing', '--stall-at-ms', '2000', '--stall-ms', '500')
            $null = Wait-Exit $c 15; $null = Wait-Exit $p 15
            $cs = Get-Summary $c; $ps = Get-Summary $p
            Assert-CleanConsumer $cs
            Check ($ps.full_drops -eq 0) 'ring (683 ms) absorbed the 500 ms stall: no overflow'
            Check ($cs.stale_records -gt 0) "records older than 100 ms were skipped, not replayed ($($cs.stale_records))"
            Check ($cs.gaps -eq 1) "exactly one forward gap after the stall (got $($cs.gaps), $($cs.gap_frames) frames)"
            Check ($cs.attaches -eq 1) 'no detach (writer heartbeat stayed fresh)'
        }
        't07-writer-hang' {
            $c = Start-Tool sb-consume cons ((Common) + '--signal', 'counter', '--seconds', '8')
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '7', '--stall-at-ms', '2000', '--stall-ms', '1500', '--stall-heartbeat')
            $null = Wait-Exit $p 15; $null = Wait-Exit $c 15
            $cs = Get-Summary $c
            Assert-CleanConsumer $cs
            Check ($cs.detach_heartbeat -eq 1) "reader released the view after heartbeat expiry ($($cs.detach_heartbeat))"
            Check ($cs.attaches -eq 2) "reattached to the same generation once alive (attaches=$($cs.attaches))"
            Check (@($cs.generations).Count -eq 1) 'same generation'
            Check ($cs.max_reattach_ms -lt 2000) "resumed $([math]::Round($cs.max_reattach_ms)) ms after detach"
            Check ($cs.open_stale -ge 1 -and $cs.open_stale -le 10) "stale view refused while hung, polled at 250 ms ($($cs.open_stale) polls)"
        }
        't07-existing-mapping' {
            $h = Start-Tool sb-testhelper squat @('squat-mapping', '--route', 'A', '--seconds', '3')
            $null = Wait-Event $h 'ready' 5
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '7')
            $null = Wait-Event $p 'waiting_previous_reader' 5
            $r = Wait-Event $p 'ready' 10
            $c = Start-Tool sb-consume cons ((Common) + '--signal', 'counter', '--seconds', '2')
            $null = Wait-Exit $c 10; $null = Wait-Exit $p 15; $null = Wait-Exit $h 5
            $cs = Get-Summary $c
            Assert-CleanConsumer $cs
            Check ($r.stale_name_polls -ge 20) "writer retried the stale name $($r.stale_name_polls) times at 100 ms"
            Check ($r.ms_to_ready -ge 2500 -and $r.ms_to_ready -lt 4500) "ready only after the old object went away ($([math]::Round($r.ms_to_ready)) ms)"
            Check ($cs.frames_verified -gt 48000) 'fresh generation delivers verified audio'
        }
        't07-denied-access' {
            $h = Start-Tool sb-testhelper denymap @('squat-mapping', '--route', 'A', '--seconds', '3', '--deny')
            $null = Wait-Event $h 'ready' 5
            $c = Start-Tool sb-consume cons ((Common) + '--signal', 'counter', '--seconds', '9')
            $p = Start-Tool sb-publish pub ((Common) + '--signal', 'counter', '--seconds', '8')
            $ce = Wait-Event $p 'create_error' 5
            $oe = Wait-Event $c 'open_rejected' 5
            $null = Wait-Exit $h 6
            $first = Wait-Event $c 'first_record' 6
            # Lease objects denied as well.
            $hl = Start-Tool sb-testhelper denylease @('deny-lease', '--route', 'B', '--role', 'writer', '--seconds', '2')
            $null = Wait-Event $hl 'ready' 5
            $pb = Start-Tool sb-publish pubB ((Common 'B') + '--signal', 'counter', '--seconds', '1')
            $le = Wait-Event $pb 'lease_error' 5
            $null = Wait-Exit $pb 10; $null = Wait-Exit $hl 5; $null = Wait-Exit $p 15; $null = Wait-Exit $c 15
            $cs = Get-Summary $c
            Assert-CleanConsumer $cs
            Check ($ce.status -eq 'access_denied') "writer reported access_denied, not absence (got $($ce.status))"
            Check ($oe.status -eq 'access_denied') "reader reported access_denied, not absence (got $($oe.status))"
            Check ($le.status -eq 'access_denied') "denied lease reported as access_denied (got $($le.status))"
            Check ($cs.frames_verified -gt 48000) "recovered once the object was released (first record at $([math]::Round($first.ms)) ms)"
        }
    }
} catch {
    $script:failures.Add("exception: $($_.Exception.Message)")
    Write-Host "  ERROR $($_.Exception.Message)"
} finally {
    foreach ($t in $script:tools) { Stop-Tool $t }  # only processes this script started
}
Write-Host ("scenario {0}: {1} in {2:N1} s  (logs {3})" -f $Scenario, $(if ($script:failures.Count) { 'FAIL' } else { 'PASS' }), $sw.Elapsed.TotalSeconds, $dir)
if ($script:failures.Count) { exit 1 }
exit 0
