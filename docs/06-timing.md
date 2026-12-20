# 06 · Time, drift and signal integrity

[OBS adapter](05-obs.md) / [Executable model](../verification/clock_model.py) / [Bench tests](09-verification.md)

## Separate three quantities

1. **DAW identity.** No lookahead or buffering in the signal returned to Cubase. The insert reports zero samples of delay. Its CPU still consumes part of the audio deadline.
2. **Capture delay.** Audio reaches the OBS worker after a callback, private queue, mapping, converter, prefill and scheduler. The 40 ms target describes one queue before an output tick. It is neither a measured end-to-end figure nor a fixed sync offset.
3. **A/V offset.** Camera exposure, drivers, encoding, effects, OBS buffering and the Cubase insert position all contribute. Measure the signed difference on a recording. Constant offset and clock drift require different fixes.

At 48 kHz, two 32-bit samples per frame are 384,000 bytes/sec. With an actual input clock 100 ppm faster, 4.8 extra frames arrive each second. A fixed 1,920-frame margin would be exhausted in 400 seconds at that mismatch if it were all available as headroom. At minus 100 ppm the failure is starvation. A larger ring only postpones it.

## Fixed reference configuration

| Symbol | Value | Interpretation |
|---|---:|---|
| F | 48,000 | Output frames per second |
| Q | 480 | Output frames per submission |
| T | 10,000,000 ns | Exact 10 ms output interval |
| B | 1,920 | Target queued **output** frames just before consumption |
| Hard ceiling | 4,800 | Over 100 ms of ready output triggers recovery |
| FIFO storage | 8,192 | Stereo output frames, preallocated, enforce ceiling before append |
| Controller smoothing | 0.005 | EWMA coefficient each regular tick |
| Proportional gain | 2 | ppm per frame of filtered error |
| Range and slew | ±500 ppm, ±2 ppm/tick | Initial bench values, require listening and spectral checks |
| Heartbeat interval / expiry | 100 / 750 ms | Worker health, independent of callback activity |

These are project design values. The host can call the VST with a different block size on every invocation. OBS's own internal mix quantum can differ from Q. Never rely on integer divisibility.

## Output clock

Use `os_gettime_ns()` in the OBS adapter and the documented integer nanosecond timestamp of the **first** frame. Windows libobs uses QPC in the inspected implementation [O6]. QPC at sender entry is a freshness and diagnostic observation. It is not guaranteed to describe the instant the sound reaches the speakers. Never timestamp audio with project sample position, UTC or wall-clock time. Seeking, transport stops and cycle boundaries must not reverse OBS time.

1. At activation capture t0 = current OBS monotonic time, bounded below by the last submitted timestamp + T if this is a rapid reactivation. First submission is due at t0 + T with timestamp t0. While active emit real audio or exact zeros. Do not hold back the timestamp grid during priming.
2. At tick k, starting at 0, due = t0 + (k+1)×T, first-frame stamp = t0 + k×T. Wake using an interruptible high-resolution waitable timer, stop and config events. Convert remaining nanoseconds to a negative relative due time in 100 ns units with ceiling division. Recheck time after every wake. Avoid global timer changes, spinning or repeated relative Sleep loops [W6].
3. If late by less than T keep the grid. For 1–2 whole missed deadlines permit up to three submissions total in the turn, oldest first. Read available input once, freeze control updates during recovery and never replay a block. If capacity runs short, use silence and re-prime. Once the bound is exceeded, discard backlog, reset converter and controller, move R to current W and re-anchor at now. Count this as an explicit timing discontinuity. Inspect OBS logs for smoothing, extra buffering or discarded audio. libobs can smooth timestamp differences, so a new epoch alone does not force it to flush [O4–O6].
4. Deactivation stops submissions. On return use fresh data. In a continuous active scene, route changes clear content and keep the grid. For a pause/resume or anomalous time jump, revalidate mapping age and use the same discontinuity path. Retain monotonic timestamps on the output.
5. Track lateness as actual time immediately before submission minus due. Report actual p50/p95/p99/max. Include conversion and filter-call duration separately. Wake-up jitter is measurable and is excluded from the mathematical clock model except for simulated input visibility.

## Receiver algorithm

A stereo instance of libsamplerate 0.2.2 is the reference converter for M5 [R1–R2]. Use `SRC_SINC_MEDIUM_QUALITY`. Create once per worker format. Convert interleaved stereo together to keep both channels synchronized. Maintain one continuous state across all records. At nominal 48 kHz the controller still needs fractional correction. For the short M4 trial only, a 48-to-48 raw copy can isolate transport bugs.

At a regular deadline take a snapshot of W and copy at most that many unread records, checking each against [03](03-protocol.md). Exclude stale material. Bound the accepted input batch to 100 ms of input frames. Treat a larger live backlog as overrun. Combine contiguous data into up to 4096-frame input chunks. Provide separate 8192-frame output scratch. Apply the same ratio until the next regular tick. Never conflate frames, channel samples, bytes and record counts.

For each chunk call `src_process` with `end_of_input=0`. Advance by `input_frames_used` and append exactly `output_frames_gen` to the private output FIFO. If partial, preserve the unconsumed input and continue within a bounded loop. Allow initial input consumption with no output. If no input or output progress occurs, terminate the loop, diagnose and recover. Bound total calls per tick, for example 16, then discard and flag a fault. Do not use `src_simple` per callback. Check return code, bounds and finite output. Ratios change smoothly using `src_ratio`. The hard-step API `src_set_ratio` is unnecessary in the normal loop.

```text
initialize u = 0 ppm, e = 0 frames, mode = Priming
ratio_for_this_tick = (48000 / input_hz) * (1 - u / 1_000_000)
drain and convert fresh input using this ratio
q = ready stereo frames after conversion, before output
if q > 4800: drop stale history, reset, output silence
else if Priming and q < 1920: output silence, leave e and u frozen
else if q < 480: apply tail / starvation policy below
else:
    mode = Streaming
    if regular tick with continuous input:
        e = e + 0.005 * ((q - 1920) - e)
        target = clamp(2 * e, -500, 500)
        u = u + clamp(target - u, -2, 2)
    pop exactly 480 frames and deinterleave into local L and R arrays
```

The update affects the **next** conversion. Use double precision for ratios and error. A queue running high requires fewer output frames per incoming frame. The negative sign is critical. Include quiet blocks supplied by the host in normal operation. A regular tick with no newly visible block can be normal at 512/44100. Keep updating while the source is continuous. Reset on hard discontinuities. Clamp excursions are diagnostics. Above the correction range do not silently retune the audio to catch up.

### Quiet sources, losses and short events

| Condition | Required action |
|---|---|
| Actual all-zero audio frames | Process normally, including during stopped transport. Keep the established phase. |
| No arriving records for the quiet time (max(25 ms, 2 × the span's longest single-tick input burst + T); decision [R1](01-product.md#decision-log--revisions)), heartbeat alive, **or** no new input this tick and a streaming FIFO below Q | Treat as possible suspended processing. Freeze correction and begin draining existing audio. An early drain during established playback also increments the suspected-starvation counter. Do not categorize every fault as a quiet passage. Avoid a permanent wait for B when a short isolated note arrives. |
| End of a quiet span | On the first tick meeting the quiet condition above, feed a single bounded zero pad of ceil(0.005 × input_hz) input frames through the converter to reveal delayed tail samples, then drain remaining output even below B. The [tail probe](../verification/tail-results.json) verified this for 12 nominal converter cases. Recheck with drift and on the target build. Zero-pad the final output block. Reset after the FIFO drains. |
| New input during tail drain | Preserve already converted tail, insert no further pad, reset conversion history at the break and append fresh converted audio in order. Re-prime if occupancy falls short. Count and measure this boundary. |
| Insufficient audio despite new records during established continuous operation | Output any valid remaining partial span with a short fade to zero, pad to Q, increment starvation and reset. Do not fill the next callback from a stale span. |
| Suppression, route change, invalid mapping, stale heartbeat, explicit stop | Discard immediately including queued tail. Feed silence. Never flush old material into the next route. |
| Gap, overrun or corrupted input | End old span. Resume only with checked, recent data. Count the specific reason. Remain silent while re-priming. |

At an abrupt dropout, a 48-frame fade to zero is allowed on remaining receiver audio and an equal fade-in after fault recovery. Never synthesize old audio after route changes. Preserve normal musical attacks during initial startup and ordinary zero passages. Probe short transients after host suspension using [09](09-verification.md). A sender that genuinely stops delivering blocks gives no exact end marker. Apply the table before the Priming/Streaming decision, including when the converter has accepted an input but emitted zero output. Do not insert padding until actual input has arrived. The 25 ms policy was a hypothesis to test, particularly with ASIO-Guard. M5 process trials falsified a fixed 25 ms for 512-frame senders at 44.1 kHz. The quiet time now scales with the sender's delivery burst (R1). A catch-up submission is a tick of its own: it drains newly visible input before it renders. Recheck with Cubase ASIO-Guard block patterns. If necessary leave suspension disabled for this test profile and document the limitation.

## What the experiment establishes

The included [results](../verification/src-results.json) cover 60 deterministic input-cadence scenarios using the actual converter on Linux. The controller stayed within its bounds in those scenarios. A negative control with feedback off runs dry. These are accelerated frame-count experiments with simulated arrivals, no Windows scheduler, no IPC and no measured fidelity or video sync. See [verification guide](../verification/README.md). Reproduce those results in a C++ fake-clock harness, then test with the real driver. Do not reduce B until repeated tests show adequate margin at the largest qualified block.
