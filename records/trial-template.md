# Trial record · copy for each run

[Acceptance criteria](../docs/09-verification.md) / [Progress](progress.md)

## Provenance

- Trial ID, date, operator, commit, build ID and protocol
- Windows edition/build, hardware, driver version, power plan
- MSVC, Windows SDK, CMake, dependency lock and release hashes
- Cubase build, insert position, project rate, ASIO buffer, processing precision
- ASIO-Guard and silence settings, input monitoring, relevant upstream processing
- OBS build, portable profile, module path, sample format, FPS, encoder, active filters
- Route letters, launch order, source references, scene transitions
- Duration, signal and exact reproduction steps

## Observations

| Metric | Control | Test | Units / evidence |
|---|---|---|---|
| Callback p50, p99, p99.9, max | | | µs |
| Real-time, prefetch, offline calls | | | counts |
| DAW latency reported and null residual | | | samples / peak |
| Driver dropouts, RT and IPC losses | | | counts / frames |
| Queue pre-pop min, mean, max | | | frames |
| Drift correction range and mean | | | ppm |
| Wake lateness and submission p99/max | | | ms |
| Starvation, resets, gap and stale counters | | | counts |
| Attach, reconnect and destroy time | | | ms |
| Video offset, start / middle / end | | | signed ms ± uncertainty |
| CPU, private memory and handle growth | | | %, MiB, count |
| Decoded channel checker and OBS warnings | | | sanitized log paths |

## Disposition

| Test IDs | Expected | Actual | PASS / FAIL / BLOCKED / NOT RUN |
|---|---|---|---|
| | | | |

Include anomalies, minimal reproduction, rollback performed and next action. Distinguish deliberate faults from unexpected events. Keep logs and synthetic recordings out of version control unless intentionally selected and reviewed. No personal media is needed.
