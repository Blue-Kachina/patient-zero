# SPDX-License-Identifier: MIT
<#
.SYNOPSIS
  T19 callback cost (docs/09), harness level: the real Patient Zero VST3 in the SDK test host,
  48 kHz, blocks 64/128/256/512, four conditions:
    off          output vector Off (pure pass-through; the capture branch idle)
    no-receiver  vector A, nothing reads it (sender connects, then waits)
    consuming    vector A, an independent sb-consume drains it
    overloaded   vector A, sb-consume holds the view and never reads (queue full, drops)
  Reports per run: plug-in process() cost p50/p99/p99.9/max from a preallocated per-tick
  histogram, the measured timing-probe overhead, calls over 1 ms, host late blocks and the
  bit-exact monitor check. Target (docs/09): p99.9 incremental cost <= 5 % of the block period.
  There is no "absent" control run: the histogram times only the plug-in's own process() call,
  so the measured cost IS the increment over an absent insert in this harness.
  Cubase with the reference guitar chain, driver dropouts and ASIO-Guard stay operator steps
  (records/m7-operator-runbook.md).
#>
param(
    [int[]]$Blocks = @(64, 128, 256, 512),
    [string[]]$Conditions = @('off', 'no-receiver', 'consuming', 'overloaded'),
    [int]$Calls = 100000,
    [int]$MaxSeconds = 540,
    [string]$SendDir = 'out\send',
    [string]$BinDir = 'out\ipc\tools\ipc\RelWithDebInfo'
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Set-Location $repo
$vstHost = (Resolve-Path (Join-Path $SendDir 'bin\Release\sb-vst3-host.exe')).Path
$bundle = (Resolve-Path (Join-Path $SendDir 'VST3\Release\patient-zero.vst3')).Path
$consume = (Resolve-Path (Join-Path $BinDir 'sb-consume.exe')).Path
$inspect = (Resolve-Path (Join-Path $BinDir 'sb-inspect.exe')).Path
$x = & $inspect --route A --json 2>$null | Select-Object -Last 1 | ConvertFrom-Json
if ($x.state -ne 'absent' -or $x.writer_lease_object -or $x.reader_lease_object) { throw 'route A is in use' }
$ev = Join-Path $repo ("out\m7\t19-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $ev | Out-Null
$rows = [System.Collections.Generic.List[object]]::new()
$fail = 0
foreach ($b in $Blocks) {
    $seconds = [math]::Min($MaxSeconds, [math]::Ceiling($Calls * $b / 48000.0)) + 3
    foreach ($c in $Conditions) {
        $tag = "b$b-$c"
        Write-Host "== $tag ($seconds s)"
        $cons = $null
        if ($c -in 'consuming', 'overloaded') {
            $ca = @('--route', 'A', '--seconds', "$($seconds + 10)", '--json', '--signal', 'none')
            if ($c -eq 'overloaded') { $ca += @('--stall-at-ms', '0', '--stall-ms', "$(($seconds + 20) * 1000)") }
            $cons = Start-Process -FilePath $consume -ArgumentList $ca -PassThru -NoNewWindow -RedirectStandardOutput (Join-Path $ev "consume-$tag.jsonl") -RedirectStandardError (Join-Path $ev "consume-$tag.err.txt")
            $null = $cons.Handle
            Start-Sleep -Seconds 1
        }
        $ha = @('--plugin', $bundle, '--json', '--signal', 'stereo-id', '--rate', '48000', '--block', "$b", '--seconds', "$seconds")
        if ($c -ne 'off') { $ha += @('--route', 'A') }
        $out = Join-Path $ev "host-$tag.jsonl"
        $h = Start-Process -FilePath $vstHost -ArgumentList $ha -PassThru -NoNewWindow -Wait -RedirectStandardOutput $out -RedirectStandardError (Join-Path $ev "host-$tag.err.txt")
        if ($cons) { if (-not $cons.WaitForExit(30000)) { Stop-Process -Id $cons.Id -Force } }
        $lines = @(Get-Content $out | Where-Object { $_ -like '{*}' } | ForEach-Object { $_ | ConvertFrom-Json })
        $i = $lines | Where-Object event -eq 'instance' | Select-Object -First 1
        $s = $lines | Where-Object event -eq 'summary' | Select-Object -Last 1
        $period = $b / 48000.0 * 1e6
        $ok = $h.ExitCode -eq 0 -and $i -and $s -and $s.null_mismatch -eq 0 -and $s.process_errors -eq 0
        $row = [pscustomobject]@{
            block = $b; condition = $c; calls = $i.calls; p50_us = $i.cost_p50_us; p99_us = $i.cost_p99_us; p999_us = $i.cost_p999_us
            max_us = [math]::Round($i.process_max_us, 1); probe_us = $i.probe_overhead_us; over_1ms = $i.process_over_1ms; busy_max_us = [math]::Round([double]$i.busy_max_us, 1)
            late_blocks = $s.late_blocks; period_us = [math]::Round($period, 1)
            p999_pct_of_period = if ($i) { [math]::Round(100.0 * ([double]$i.cost_p999_us - [double]$i.probe_overhead_us) / $period, 2) } else { $null }
            bit_exact = $ok
        }
        if (-not $ok) { $fail++ }
        $rows.Add($row)
        $row | Format-List | Out-String | Write-Host
    }
}
$rows | Export-Csv (Join-Path $ev 't19.csv') -NoTypeInformation
$rows | Format-Table block, condition, calls, p50_us, p99_us, p999_us, max_us, probe_us, p999_pct_of_period, over_1ms, late_blocks, bit_exact -AutoSize | Out-String | Write-Host
$over = @($rows | Where-Object { $_.p999_pct_of_period -gt 5 })
Write-Host "runs over the 5 % p99.9 target: $($over.Count)"
Write-Host "evidence: $ev"
if ($fail -or $over.Count) { Write-Host 'T19 HARNESS FAIL'; exit 1 }
Write-Host 'T19 HARNESS PASS'; exit 0
