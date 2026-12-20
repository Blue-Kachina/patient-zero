# M7 trial records · 20 December 2026

[Acceptance criteria](../docs/09-verification.md) / [Progress](progress.md) / [Operator runbook](m7-operator-runbook.md)

Harness-level records for T19, T20 and T22. The Cubase gates are in the [operator runbook](m7-operator-runbook.md). The owner reported them all PASS on 20 December 2026 ([progress](progress.md), Session 18); their figures are not recorded here. Evidence folders are under `out/m7/` (not in Git). Recordings are synthetic (colour canvas and test tones) and are not committed.

## Common provenance

| Item | Value |
| --- | --- |
| Operator | Claude (automated, unattended overnight run) |
| Commits | Sender, receiver and capture path: identical from `d24b446` to `58327e1`. The R4 editor (`dc164c2`) changes no capture code. Tooling: `58327e1` plus the busy-time attribution in Session 14 |
| Windows | Windows 11 Home build 26300, x64, Ultimate Performance power plan |
| Hardware | Intel Core i7-14700K (hybrid P/E cores, 28 logical), 32 GB, NVIDIA RTX 4070 Ti SUPER |
| Toolchain | VS 2022 Build Tools (MSVC 19.44), CMake 4.0.3, vst3sdk v3.8.1_build_84, libsamplerate 0.2.2, OBS deps 31.1.1 |
| OBS | 33.0.3 (stable) and 33.1.0-beta1, portable copies in `out/m7/host-*`; module and data from the build |
| Sender | Real `patient-zero.vst3` loaded by `sb-vst3-host` (Steinberg SDK hosting classes), QPC-paced at normal thread priority, `stereo-id` signal, route A |
| OBS load | Base canvas 1920×1080, output 1280×720, 30 fps; full-canvas colour source changed every second; x264 CBR 6000 veryfast, AAC 160, MKV |
| Not covered | Cubase, a real audio interface clock, and a real ASIO callback thread. The harness thread is not an MMCSS or real-time thread |

## T20 · Soak

Command: `pwsh tools/scripts/Invoke-T20Soak.ps1 [-Seconds 900 -Rate R -Block B]`. Receiver criteria apply after priming plus a 20 s settle. They are: LIVE every second; no change in gaps, starvations, overruns, suspected starvations, tail pads, convert faults or attaches; and no timing discontinuities.

| Run | Duration | Result | Faults after priming | Queue (frames) min/avg/max | Correction ppm min/avg/max | OBS CPU avg/max | Private MiB start→end, trend | Frames lagged/dropped | Machine stall probe worst |
|---|---|---|---|---|---|---|---|---|---|
| 1 · 48k/128 · 00:15 | 2 h | **FAIL** | 5 re-anchors (in 4 separate seconds), 1 suspected starvation with one 5 ms pad | 565 / 1449 / 2705 | −37.5 / 9.2 / 500 (clamp after re-anchors) | 0.7 / 1.3 % | 410→554, +1.4 | 0/216040, 0/216003 | (probe not yet added) |
| 2 · 48k/128 · 02:28 | 2 h | **PASS** (receiver) | none | 824 / 1442 / 1594 | −25.0 / 0.25 / 109.7 | 0.7 / 1.3 % | 415→558, +1.2 | 0/216040, 0/216003 | 15.3 ms; 0 s ≥ 20 ms |
| 44.1k/128 | 15 min | PASS | none | 1159 / 1438 / 1575 | −14.3 / 1.3 / 83.0 | 0.7 / 1.2 % | flat | 0 / 0 | 14.9 ms |
| 96k/128 | 15 min | PASS | none | 1147 / 1434 / 1533 | −13.3 / 1.3 / 110.1 | 0.7 / 1.2 % | flat | 0 / 0 | 15.2 ms |
| 48k/64 | 15 min | PASS | none | 1185 / 1440 / 1538 | −15.7 / 1.9 / 131.8 | 0.6 / 1.2 % | flat | 0 / 0 | 13.6 ms |
| 48k/256 | 15 min | PASS | none | 1175 / 1435 / 1603 | −24.1 / 1.3 / 130.4 | 0.7 / 1.3 % | flat | 0 / 0 | 12.9 ms |
| 48k/512 | 15 min | PASS | none | 1158 / 1448 / 1686 | −31.0 / 2.2 / 101.6 | 0.7 / 1.2 % | flat | 0 / 0 | 15.7 ms |

Across all seven runs:

- The monitor path was bit-exact for every frame. Run 2 covered 346,857,472 frames.
- No warning or error lines from `patient-zero-obs`. No crash, and OBS closed gracefully every time.
- Handles changed by −4.6 and threads by −1.5 over 2 h (last 10 min minus first 10 min).
- OBS logged "adding 42 milliseconds of audio buffering" only at source start, during priming and before measurement. It never logged it during a soak.
- Receiver wake lateness peaked at 18.9–23.8 ms, and submit cost peaked at 0.65–3.4 ms.

**Run 1 diagnosis.** In each of the four seconds that held a re-anchor (t = 4028, 6719 (two), 6720, 6758 s), OBS's own audio thread completed 90–95 ticks instead of 100. That indicates a stall of about 50 ms across the machine, not inside the receiver. The receiver took the documented docs/06 rule 3 path: discard backlog, reset, re-anchor, count it. The suspected starvation at t = 2030 s had a normal OBS tick count. It is attributed to the sender harness being late, since the harness thread runs at normal priority. Run 2 added a time-critical 1 ms waitable-timer probe. It saw no stall of 20 ms or more and no re-anchor. This is a correlation, not proof. T20 as written ("zero … hard resets") failed in run 1.

**Sender harness timing.** Runs 1 and 2 reported 256 and 202 `process()` calls over 1 ms of wall time (max 5.9 and 6.5 ms), with p99.9 of 40 µs. From the 15-minute runs onwards the host also records thread CPU cycles (`QueryThreadCycleTime`). Every wall-clock call over 1 ms used at most 19 µs of CPU, so those calls were pre-empted, not busy. The busy maximum for any call was 31 µs. The 15-minute runs gate on busy time and report pre-emptions separately. Whether the Cubase ASIO thread sees comparable pre-emption is a T19 question for Cubase.

Disposition: **T20 harness-level PASS on run 2 and all five 15-minute pairs; run 1 FAIL (environment stall suspected, not proven). Primary-configuration T20 with Cubase and a real interface clock: PASS, owner-reported (no readings recorded).**

## T19 · Callback cost (SDK host)

Command: `pwsh tools/scripts/Invoke-T19Cost.ps1`. The command times the real plug-in's `process()` at 48 kHz in each condition: off (no route), no receiver (route A), consuming (`sb-consume`), and overloaded (`sb-consume` stalled). It collects at least 100,000 calls, except at 512, where a 540 s cap allows 50,907. The QPC probe overhead (median of back-to-back pairs) was below 0.1 µs. Evidence: `out/m7/t19-20261220-054740/t19.csv`.

| Block | Off p50/p99/p99.9 µs | Enabled (no receiver / consuming / overloaded) p99.9 µs | Worst p99.9 % of period | Busy max µs | Wall max µs (pre-emption) | Bit-exact |
|---|---|---|---|---|---|---|
| 64 | 0.3 / 0.9 / 2.6 | 4.7 / 4.4 / 4.1 | 0.35 | 26.8 | 4360.9 | yes |
| 128 | 0.4 / 0.9 / 3.8 | 5.2 / 5.4 / 4.9 | 0.20 | 34.8 | 435.3 | yes |
| 256 | 0.6 / 1.2 / 5.3 | 30.1 / 14.8 / 13.7 | 0.56 | 31.5 | 2538.9 | yes |
| 512 | 0.7 / 1.6 / 37.5 | 44.1 / 46.6 / 44.7 | 0.44 | 32.1 | 724.7 | yes |

Every run is far inside the 5 % target. The harness has no "Send absent" leg, because it times only the plug-in; the "off" column is the enabled plug-in with no route. Zero allocations in `process` is established by code review and the M3b contract checks, not by this run. Cubase's own meter and driver dropouts are not covered.

Disposition: **T19 harness PASS. T19 in Cubase (guitar chain, Audio Performance meter): PASS, owner-reported (no readings recorded).**

## T22 · Upgrade, rollback and uninstall

Command: `pwsh tools/scripts/Invoke-T22Upgrade.ps1 -HostRoot <host> -Stage out/release/patient-zero-0.1.0-win-x64 -PrevSend out/m7/prev-send -PrevObs out/m7/prev-src/adapters/obs -NewSend out/send`. The previous pair is StreamBridge `c6adcb4`, built from source at that commit.

| Step | 33.0.3 | 33.1.0-beta1 |
|---|---|---|
| Previous pair consuming; collection backed up | ok | ok |
| Upgrade: binaries match `SHA256SUMS.txt`; previous binaries removed first | ok | ok |
| Pre-upgrade state bytes open in the new bundle with route A | ok | ok |
| Old collection: source type missing, nothing reads route A (R3) | ok | ok |
| Normal order consuming; sender survives OBS closing | ok | ok |
| Reverse order: OBS waits (WAIT), then consumes; OBS survives the sender closing | ok | ok |
| Header fixtures, cases 2–6 of `cases.json`, served live: never consumed; valid publisher afterwards consumed; OBS survived | ok | ok |
| Rollback: state saved by the new bundle opens in the previous bundle; consuming | ok | ok |
| Uninstall: no product binary, locale, mapping or lease left; normal OBS and VST3 locations unchanged (3,224 entries) | ok | ok |

Fixture oracle correction (my tooling, not the fixture): the first 33.0.3 attempt failed cases 5 and 6. The test publisher rejects its own poked cursor and exits within 86 ms, before the first poll. Case 6 also plants 258 in the read cursor on purpose. The check now requires three things: a "ready" line (the mapping existed), a writer or a publisher fault, and a read cursor that never leaves the planted value. A second attempt that also required "no reader lease" was wrong: an active receiver holds its lease while it waits. Consequence: cases 5 and 6 never reached the live receiver. They are covered by the core fixture tests only. Cases 2–4 reached it, and the receiver reported VERSION.

The release stage was rebuilt from pinned dependencies (`Test-Dependencies.ps1`: all checks passed). Product IDs in `BUILD-RECORD.json` match the persisted FUIDs and source ID. Runtime imports and notices are recorded there.

Disposition: **T22 PASS on both hosts (portable profile). `%ProgramData%` install layout and Cubase rescan: PASS, owner-reported (Sessions 15 and 18).**

## Re-runs on the final build

| Trial | 33.0.3 | 33.1.0-beta1 |
|---|---|---|
| `Invoke-ObsM3aTrial.ps1` | PASS (`out/m3a/trial-obs-33.0.3-20261220-072911`) | PASS (`…-beta1-20261220-073228`) |
| `Invoke-M4Trial.ps1` | PASS (`out/m4/trial-obs-33.0.3-20261220-073101`) | PASS (`…-beta1-20261220-073425`) |

## T21 · A/V

NOT RUN. It needs a camera or a capture of a physical flash and click through Cubase. See the runbook.
