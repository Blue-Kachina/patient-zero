# 09 · Acceptance tests

[Work plan](08-delivery.md) / [Reference tools](../verification/README.md) / [Trial record](../records/trial-template.md)

**Test discipline.** Test with synthetic signals before any live mic or instrument. Measure release-like builds outside the debugger. Preserve logs and numeric results per run. The thresholds below are engineering targets for a first release. Revise with dated evidence if they conflict with measured host behavior. A failure must not be silently relabeled a pass.

## Core and transport

| ID | Exercise | Pass condition |
|---|---|---|
| T01 | Decode the 12 supplied snapshot cases. Encode wrap fixture independently. Check both state codecs. | Exact manifest results, matching bytes including slot 255→0 and correct stereo order. No unchecked allocation based on input. |
| T02 | Generate malformed states, sizes, object extents, rates, unknown versions, future times and flags. Use 100,000 deterministic bounded mutations under memory instrumentation. | No invalid access, runaway allocation, hangs or acceptance of structurally invalid input. Valid mutations may parse. Reject shorter views before reading. |
| T03 | In-place, out-of-place, silent channels, N = 0/1/63/64/127/128/255/256/511/512/513/1024/8192, inactive buses, float and double. Include signed zeros and non-finite data in an isolated harness. | Exact host bits where input is valid. Silence for missing input. No NaN/Inf forwarded to the converter. Capture failure leaves output unchanged. |
| T04 | Two-thread queue with randomized batch sizes and deliberately paused reader. Instrument allocation around warmed-up processing and setProcessing. | No torn records, race or allocation. On full, W unchanged, loss count exact. Illegal capture sizes cause no partial publication. Next frame index exposes the gap. |
| T05 | Two real Windows processes, pseudo-random sample counter, 2,000 full ring wraps in accelerated mode, plus 10 min at real time. | No unexplained repeat, skip, reorder or L/R exchange. Use paced/no-drop accelerated test separately from overload. Use an exact 24-bit repeating sample counter with opposite right-channel sign. |
| T06 | Start reader first, sender first, second writer, second reader, duplicate track, inspector running, same-account restart and a different logon session. | No takeover, unbounded wait, cross-session audio or inspector-driven consumption. Original stream unaffected. Conflict observable. |
| T07 | Kill a test writer before W commit, kill a reader before R commit, suspend a reader for 500 ms, force existing mapping and denied access. | No torn audio or stale replay. Counters expose loss. Fresh attachment resumes within 2 s once resources are available. No forced reclamation. |

Use deterministic injections before and after each cursor store. Test aborted initialization before ready, lease abandonment and generation rollover with a reduced test ceiling. Inspect handle counts during 100 repeated start/stop cycles. Run portable concurrency tests under a race detector where supported and separately stress Win32 interlocked code. A process-local race detector cannot establish cross-process correctness.

## Host integration

| ID | Exercise | Pass condition |
|---|---|---|
| T08 | Synthetic publisher into an isolated OBS scene at 48 kHz. Toggle mute, filters and track selection. | Native mixer channel, expected decoded tones, filters effective, no duplicate desktop signal. Stable idle silence without another input. |
| T09 | Run validator, cold scan, reload project and preset, restore while processing, update at zero frames, jitter bypass and duplicate sender. | No new unexplained validator failures. Settings reflect real state. Default Off, bypass stops sending, no additional latency reported. |
| T10 | Record a mode trace on master playback, monitored guitar with transport stopped, seek/cycle, ASIO-Guard on/off, silence suspension and offline export. | Real-time monitored audio captured. No kOffline/kPrefetch frames emitted. Export identity retained. Record any real-time export indistinguishable from playback. No permanently silent return after idle. |
| T11 | Run the recording drill below twice on each candidate build, once after reopening the project. | Both recordings pass the supplied checker. Reopening preserves bus and source. Removing OBS cannot interrupt Cubase. |
| T12 | During output remove source, change settings, open properties, switch scenes with Add Existing, Studio Mode preview and transitions. Repeat 100 cycles, then close each host first. | No crash, deadlock, leak trend, stale playback or double consumption. Destruction completes within 2 s in a responsive host. Capture stacks on timeout. |

### First recording drill

1. From the repo root run the generator. Use a fresh filename. Start a 48 kHz stereo Cubase test project, unity gain, no inserts except Send and no normalization, limiter, fades, time-stretch or automatic gain changes. Confirm stereo routing and pan. Place the clip a few seconds into the project.
2. Use the master post-fader insert. Pick A and verify A in OBS. Use one active scene, all other audio disabled, 0 dB on the new source, no filters, monitoring off, and exactly one selected recording track. Prefer lossless recording. AAC at 192 kbps stereo is suitable for the channel sanity check. Use MKV.
3. Start recording, allow both sides to connect, play the entire clip once, wait two seconds, then stop. Keep the resulting test recording under 60 s. Check the track index before extracting. The commands assume one stereo audio stream at 48 kHz. If the probe reports another format, diagnose it before using a converter that would mask the problem.

```powershell
New-Item -ItemType Directory -Force out/trial-01 | Out-Null
python verification/audio_check.py generate out/trial-01/input.wav
# After recording into out/trial-01/capture.mkv
ffprobe -v error -select_streams a -show_entries stream=index,codec_name,sample_rate,channels -of json out/trial-01/capture.mkv
ffmpeg -n -v error -i out/trial-01/capture.mkv -map 0:a:0 -c:a pcm_s16le out/trial-01/decoded.wav
python verification/audio_check.py check out/trial-01/decoded.wav
```

**Interpretation.** The checker expects 12 bursts, one per second, with left 997 Hz and right 1499 Hz near −20 dBFS peak. It tolerates arbitrary initial silence, ±1 dB gain, up to 3 ms maximum departure from relative spacing and ≤−40 dBc leakage of the other tone. It cannot detect every gap or dropout, phase inversion or absolute latency. Use T03, T05 and T13–T21 for those.

### DAW null test

Render the same deterministic audio twice in Cubase at the project sample rate using 32-bit float with dithering, normalization, effects, analog-mode randomness and fades disabled. Render once with Send bypassed and once active, with identical bounds. Compare the PCM frames directly and inspect the sample-wise difference. Do not compare WAV headers. Repeat in a real-time playback harness where capture is active, because an offline export skips transmission. The in-memory pass-through harness must be bit-exact for float and double. Investigate any DAW difference with a direct no-insert control. Do not confuse this test with comparing the resampled OBS recording against a dry file.

## Timing and recovery

| ID | Exercise | Pass condition |
|---|---|---|
| T13 | Fake-clock model, all 60 combinations, and a fixed-rate negative control. Repeat with actual SRC. | No normal underflow or over-100 ms backlog. Last 30 s mean correction within 20 ppm of injected drift after 120 s. Negative control starves. |
| T14 | Run +1000/−1000 ppm, long scheduling pauses, clock steps, 1% marked record loss and abrupt route replacement. | Bounded queue, bounded correction and visible recovery. No runaway playback, old-route samples in new output, NaN or repeated history. Intentional faults should increment matching metrics. |
| T15 | 44.1/48/96 kHz stereo. Test impulses, inverse polarity, mono-compatible tones, 50 Hz–15 kHz stepped sweep, 997 Hz steady tone, near-full-scale and silence. | No channel swap, clipping introduced by integer conversion, or independent-channel drift. At fixed nominal ratio target gain error ≤0.1 dB over 50 Hz–15 kHz and opposite-channel leakage below −80 dB in the float receiver harness. Leave headroom for SRC overshoot. Test modulation under correction separately. |
| T16 | After 5 seconds of suspended callbacks send a 1 ms pulse at −20 dBFS, an isolated 20 ms burst, a final impulse then no new input, then restart. Repeat with continuous zero blocks. | No missing transient after existing attachment, no tail stuck in Priming or stale replay, correct quiet state. Document any host-imposed limitation on activation. |
| T17 | Four simultaneous independent sources on A–D with distinct tones. Reassign A→B→A while busy, remove a publisher, restart it and duplicate a route. | No cross-talk, no unannounced takeover. OBS and sender identify busy owners. Existing references across scenes share one reader. Phase coherence between separate buses is outside scope. |
| T18 | Freeze receiver 5 seconds, restart, change sample rate, reset audio engine, sleep/resume and hot-remove a disposable test device only in a lab. | No monitor glitch attributable to backpressure. Queue and processor resets visible, no old queued audio after wake. Survive unavailable driver and invalid host settings. |

### Long-run and release gates

- **T19 · Callback cost.** Measure at 48 kHz with buffers 64/128/256/512 and the reference guitar chain. Compare the same workload with Send absent, enabled, receiver stopped and receiver overloaded. Use preallocated timing counters, subtract timing-probe overhead, collect ≥100,000 calls where feasible. Initial target p99.9 incremental cost ≤5% of block period (about 133 µs at 128/48k), zero allocations and no additional audio dropouts. Record max and driver errors as well. If a control already drops out, repair the baseline before comparing.
- **T20 · Soak.** At least two hours on the primary configuration with OBS encoding and normal graphics load. Record once per second queue extrema, ppm, CPU, handle and memory trend, wake lateness, worker output cost and counters. After initial priming require zero unexpected gaps, starvation, overruns or hard resets in continuous audio. Check OBS logs for added audio buffering and warnings. Run 15-minute trials for every other claimed rate/block pair. Report unsupported combinations explicitly.
- **T21 · A/V.** Film or capture a repeatable synchronized flash/click at the beginning, middle and end. Track audio-onset time minus video-onset time in the same recording. Record video frame rate, quantization uncertainty and the static offset separately. After one calibration target residual offset within one video frame and start-to-end change ≤one frame over the soak. Use multiple markers per interval. For sub-frame claims use a common reference of known precision. Keyboard clicks or DAW playhead motion alone are unreliable references.
- **T22 · Upgrade.** On a fresh test profile install the staged pair, save settings, restart in reverse order, try old and mismatched protocol fixtures, roll back, remove binaries and verify the normal profile is untouched. Verify the stable and beta hosts independently. Rebuild from pinned dependencies, compare product IDs and record runtime dependencies and notices.

Record a row per test using the [trial template](../records/trial-template.md). Report PASS, FAIL, BLOCKED or NOT RUN, with observed evidence. A release supports only the matrix actually tested.
