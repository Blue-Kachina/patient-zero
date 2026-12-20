# Implementation progress

[Start](../README.md) / [Milestones](../docs/08-delivery.md) / [Trial form](trial-template.md)

**Next action** · M7 operator gates in Cubase, using [the operator runbook](m7-operator-runbook.md): T09/T10 null test and callback timing, the Specimen editor in Cubase, T11 recorded drill, T19 Audio Performance meter, T20 on the primary configuration with a real interface clock, T21 A/V calibration, and the `%ProgramData%` install check. Harness-level M7 is done (Session 14, [trial records](m7-trials.md)); the staged, unsigned 0.1.0 package is in `out/release/`. Open engineering items: one unexplained failure of `ipc_m3a-publisher-restart` and `ipc_m5-rates` (not reproduced in 7 later runs), and run 1 of the 2-hour soak (5 re-anchors during machine-wide stalls). First commands: `ctest --test-dir out/ipc -C RelWithDebInfo -LE long`, `ctest --test-dir out/send -C Release`, `pwsh tools/scripts/Invoke-T20Soak.ps1`.

| Gate | Status | Required proof |
|---|---|---|
| Reference kit | CHECKED (re-run on Windows 2026-12-19) | [Offline evidence and limitations](../verification/README.md) |
| M0 | PASS | Toolchain, pins, SDK probes, second build, source registered and unloaded cleanly in isolated portable OBS 33.0.3 and 33.1.0-beta1 |
| M1 | PASS (portable unit level) | Core C++ unit tests and binary parity. T01–T04 green at unit level; cross-process parts of T04 belong to M2/T05 |
| M2 | PASS (same-logon) · cross-logon T06 case NOT RUN | Two independent Windows processes exchanged verified samples: T05 accelerated (2,004 wraps) and 10 min real time; T06 and T07 matrices green. Different-logon-session case needs a second interactive account |
| M3a | PASS (isolated portable OBS 33.0.3 and 33.1.0-beta1, synthetic publisher) · GUI-only parts of T12 NOT RUN | Native source and known publisher. T08 automated in-host: exact counter at the source, mute/tracks/filter effective, idle silence, recorded track 1 passes `audio_check.py`. T12 lifecycle via libobs API: 100 remove-during-output cycles, worst removal 906 µs. Studio Mode and transitions driven from the frontend UI were not exercised |
| M3b | PASS (SDK harness) · Cubase manual smoke PASS (Session 11, by ear) · measured T09/T10 in Cubase NOT RUN | Steinberg validator 47/0, `-l` 47/0, `-e` 537/0. SDK test host + independent `sb-consume`: bit-exact null test in every scenario, exact counter on the reader, post-fader −20 → −26.02 dBFS, prefetch/offline/stopped never published, bypass, duplicate, cross-thread restore, flush, reactivate. 21 contract checks. Callback trace written by the worker. Cubase not exercised |
| M4 | PASS (harness: real VST3 in SDK host → real source in portable OBS 33.0.3 and 33.1.0-beta1) · Cubase → portable OBS live path PASS by ear (Session 11) · T11 recorded drill in Cubase NOT RUN | T11 drill twice per host (second after "reopen" of both sides): all 4 recordings pass `audio_check.py` (12/12 bursts, 0 ms spacing error, −20.0 dBFS, other tone ≤ −108 dBc). OBS closed during playback each take: monitor path bit-exact, no `process` call over 1 ms (max 199 µs) |
| M5 | PASS (fake clock, real processes on one QPC, portable OBS 33.0.3 and 33.1.0-beta1) · real independent clocks: one ~6 min Cubase run settled to 0.0 ppm with zero faults (Session 11), too close to prove correction against a truly independent clock; longer run OPEN | libsamplerate 0.2.2 SINC_MEDIUM, one persistent stereo state per source. T13: 60/60 cases with linear and with libsamplerate, worst last-30-s mean within 6.5 ppm of injected; negative control starves. T14 pauses/steps/±1000 ppm/1% loss/route swap. T15 44.1/48/96: gain error 0.0000 dB 50 Hz–15 kHz, no leakage, modulation residual −115 dB. T16 short events after suspension and with zero blocks. Process trials 150 s at 44.1/48/96 kHz: correction within 1.9 ppm of injected, levels within 0.002 dB, other tone −106 dBc. OBS: tones at all three sender rates, filter −5.999 dB, T08 and T11 recordings pass `audio_check.py`. Quiet-time rule revised (decision R1) |
| M6 | PASS (engine level: real processes on one machine; portable OBS 33.0.3 and 33.1.0-beta1; SDK host) · Cubase status and duplicate "Route in use" seen by the user (Session 11) · real system sleep, device hot-remove and audio-engine reset NOT RUN | T17 four simultaneous routes: own tones within 0.1 dB, every other route's tone ≤ −93.6 dBc. The duplicate sender is refused, a receiver hopping onto a held route sees BUSY without takeover, and a publisher removed and restarted is reattached. T18 receiver frozen 5 s resumes 5.06 s ahead (no old queued audio); both frozen, rate changes 48→44.1→96 kHz. Injected mapping errors are all visible and never replayed, and recover. A 97-change route storm passes under ASan. Idle CPU is flat (≈4 Mcycles/s from 5 s to 60 s of waiting). 48-frame fades on the converted path. Read-only sender Status parameter (R2) and an OBS diagnostics block |
| M7 | Harness level PASS · Cubase gates PASS as reported by the owner, 20 Dec 2026 (T09–T11, T19 in Cubase, T20 primary config, T21, editor in Cubase, `%ProgramData%` install). Figures and traces not yet in the record (Session 18) | T20: 2-hour soak at 48k/128 with x264 encoding, run 2 clean (run 1: 5 re-anchors during machine-wide stalls); 15-minute trials at 44.1k/128, 96k/128, 48k/64, 48k/256, 48k/512 clean. T19 (SDK host): worst p99.9 0.56 % of the block period, busy max 35 µs. T22 on 33.0.3 and 33.1.0-beta1: upgrade, both start orders, header fixtures, rollback, uninstall. Staged unsigned ZIP with notices, lockfile, build record and checksums. [Records](m7-trials.md) |

### Reference baseline · 19 December 2026

The documentation and reference tools were authored before implementation. The Linux reference environment had no running Cubase, MOTU device or Windows OBS host. Results in the verification kit leave all host gates open. In particular, the expected 40 ms prefill is a design parameter. No plugin latency measurement exists.

### Session 1 · 19 December 2026 · M0 + M1

**Commit.** None. The project directory is not a Git repository; nothing was committed. FUIDs in [04](../docs/04-vst3.md) are therefore not yet "frozen with the first commit" — no VST code exists yet.

**Intended outcome.** M0: inventory, pinned dependencies, stock SDK probes, CTest/CI/local commands, clean second resolve. M1: portable core with byte contract, state codec, private SPSC queue, pass-through, fake clock, fixture harness and T01–T04 evidence.

#### Environment (observed, not assumed)

| Item | Value |
|---|---|
| OS | Windows 11 Home 10.0.26300, x64 |
| Compiler | MSVC 14.38.33130 toolset, `cl` 19.38.33145.0, selected by the VS 2022 generator (Build Tools 17.14.37012.4). 14.44.35207 is also installed but was not selected. VS Community 2026 (18.12) present, unused |
| Windows SDK | 10.0.28000.0 (core, VST3 samples, default selection); 10.0.26100.0 (OBS template, see deviation 2) |
| CMake | 4.0.3 (docs/07 asks for 3.30.5 or compatible 3.x — deviation 1) |
| Other | Git 2.49.0.windows.1, Python 3.13.15, Ninja present (unused) |
| Hosts (read-only version query, not touched) | Cubase 16 16.0.5.174; OBS Studio 33.1.0 production install. No portable OBS ZIPs downloaded |

Exact pins: [cmake/dependencies.lock.json](../cmake/dependencies.lock.json). VST3 SDK `v3.8.1_build_84` @ `3cdf9ca5…` (CMake project version 3.8.1, MIT) with all seven submodule SHAs; libsamplerate `0.2.2` @ `c96f5e3d…` (BSD-2-Clause, not yet built); obs-plugintemplate @ `3e7d7ac3…` (no upstream tags; buildspec obs-studio 31.1.1, obs-deps 2025-07-11, three Windows hashes recorded).

#### Commands run and outcomes

| Command (from repo root) | Exit | Result |
|---|---|---|
| `python verification/protocol_vectors.py` | 0 | `PASS: 12 snapshot cases, 5 stereo frames, slot 255 -> 0, state A.` (run before and after the C++ tests; `wrap.bin` SHA-256 still `927529b5…`) |
| `python verification/clock_model.py --full` | 0 | 60/60 cases, 0 faults, pre-pop 1,419–2,466 frames, max last-30 s error 3.33 ppm; negative control min 448 frames, 1 fault (expected). Matches the Linux baseline exactly |
| `python verification/audio_check.py generate out/checks/m0-test.wav` then `check` | 0 | passed, 12 markers, 0 ms relative error, −20.0 dBFS, worst other tone −108.65 dBc |
| `python verification/tail_probe.py` | — | NOT RUN: requires `--native` libsamplerate DLL (none built; M5) |
| `git ls-remote` for the three dependencies; `git clone` into `third_party/` | 0 | Refs resolved as above |
| `cmake -S third_party/vst3sdk -B out/m0/vst3sdk … -DSMTG_CREATE_PLUGIN_LINK=OFF -DSMTG_RUN_VST_VALIDATOR=ON -DSMTG_ENABLE_VSTGUI_SUPPORT=OFF -DSMTG_PLUGIN_TARGET_USER_PROGRAM_FILES_COMMON=OFF` | 0 | Configured |
| `cmake --build out/m0/vst3sdk --config Release --target again` | 1 | Target does not exist with VSTGUI disabled (first attempt; harmless) |
| `cmake --build out/m0/vst3sdk --config Release --target adelay prefetchable` | 0 | Validator selftest 51/0; **adelay 57 passed / 0 failed**; **prefetchable 47 passed / 0 failed**. Bundles only under `out/m0/vst3sdk/VST3/Release/`, no plug-in links created |
| OBS template: clean `git archive` export to `out/m0/obs-template-stock`, `cmake --preset windows-x64-local`, `cmake --build --preset windows-x64-local` | 0 | `plugintemplate-for-obs.dll` built against libobs 31.1.1 headers; all three downloads SHA-256-verified by the template; `obs_source_output_audio` and `os_gettime_ns` present in headers; `dumpbin /dependents` → `obs.dll`, VCRUNTIME140, UCRT, KERNEL32 only |
| `pwsh tools/scripts/Test-Dependencies.ps1` | 0 | 18/18 checks (commits, submodules, licenses, buildspec/presets hashes) |
| Same with a tampered lock (negative control) | 1 | Detected the wrong template commit |
| `pwsh tools/scripts/Test-Dependencies.ps1 -Root out/m0/clean-deps -Fetch` | 0 | **Clean second resolve**: fresh clones reproduced every pinned SHA |
| `cmake -S . -B out/core-clean2 …`, build, `ctest` | 0 | **Clean second core build**: 10/10 |
| `cmake --preset core-win-x64`, `cmake --build --preset core-win-x64`, `ctest --preset core-win-x64` | 0 | 10/10 |
| `ctest --preset core-win-x64 -j 8 --repeat until-fail:10` | 0 | 10/10 on every repeat, under parallel load |
| `cmake --preset core-win-x64-asan`, build, `ctest --preset core-win-x64-asan` | 0 | 9/9 with `/fsanitize=address` (`dumpbin` confirms `clang_rt.asan_dynamic-x86_64.dll`); `test_hotpath_alloc` is excluded there because it replaces `operator new` |

#### M1 evidence by gate

| Test | Status | Evidence |
|---|---|---|
| T01 | PASS | `test_protocol_fixtures`: all 12 manifest cases reproduce the expected result **and** the manifest SHA-256 of each mutated image; an independent C++ encoding of the snapshot equals `wrap.bin` byte-for-byte; slot 255 → 0 wrap, five stereo frames L/R exact, all fixed metadata; ring reader consumes both records and stops; state `53425354010010000100000000000000` encodes and decodes |
| T02 | PASS (unit) | `test_protocol_fuzz`: 100,000 deterministic bounded mutations (1–4 edits of 1/2/4/8 bytes, 2 % truncated views), decoder acceptance equals an independent oracle in every case (45,422 accepted / 54,578 rejected / 0 disagreements), also under ASan. Targeted cases: unknown minor/major, sizes, channels, encoding, rates, pid, clock frequency, lifecycle, unknown run mode, R > W, W overflow, flags, frames 0/513/0xFFFFFFFF, reversed index, `first_frame` overflow; shorter/longer views rejected as `extent`. `test_state`: every single-byte mutation of the 16 state bytes and 100,000 random buffers; invalid input never accepted and prior settings kept. "Future times" are covered at unit level by `classify_stamp`; live heartbeat handling is M2 |
| T03 | PASS (in-memory harness) | `test_passthrough`: float and double, in-place and separate, N = 0/1/63/64/127/128/255/256/511/512/513/1024/8192, raw random bit patterns incl. NaN payloads, ±0, subnormals and ±Inf: host bits identical (`memcmp`), no overrun, input untouched. Missing/inactive input zeroes stale output and flags silence; inactive or malformed outputs are not touched. Capture copy: non-finite and double values beyond float range become +0 and are counted; −0 kept; flagged-silent channels captured as explicit zeros; capture never changes host buffers. DAW null test remains M3b |
| T04 | PASS (in-process) | `test_spsc_queue`: capacities 1–257 with thousands of wraps; full queue refuses the **whole** callback (W unchanged), exact `dropped_full` frames, next first-frame index exposes the gap, token change restarts the index. Contention: 400,000 callbacks of 1–8192 frames against a consumer with random batches and 20 ms pauses; per-slot ownership state machine reports 0 violations, 0 torn records, `consumed + dropped == produced`. Paced no-drop variant: 200,000 callbacks, exact. `test_wire_ring`: 600,000 records (> 2,000 ring wraps), full-ring drop with W and slot bytes unchanged and `ipc_drops` exact, attach-at-head skip, malformed lengths/cursors fault; two-thread overload (`received + ipc_drops == produced`) and paced variant (640,000 records, 2,500 wraps, 0 drops, exact counter with opposite right sign). `test_hotpath_alloc`: positive control sees an allocation; 200,000 warmed callbacks (float/double, 0–8192 frames) plus `setProcessing`-style token invalidation and state codec: **0 allocations, 0 frees** on the callback thread; wire publish/consume also 0 |

**Unavailable for T04.** No ThreadSanitizer for MSVC on Windows; concurrency evidence is stress plus instrumentation, not a race detector. Cross-process interlocked behaviour is unproven until M2/T05.

#### Failure found and fixed this session

`two_thread_contention_slot_ownership_and_exact_loss` failed 2/25 in a loop (`CHECK(room)` and 16 ownership "violations"). Cause: the **test instrumentation**, not the queue. The test sampled free space before `capture()`; the consumer released slots in between, so `capture()` legitimately published into slots the instrumentation had not marked. Loss accounting was exact in every failing run. Fix: the producer claims late-found slots after `capture()`, and the consumer waits briefly for the mark, still counting any other state as a violation; the opposite direction (pre-check succeeds, capture drops) remains an assertion. Verified 60/60 runs, 3 of which exercised the formerly failing interleaving, then 10 parallel repeats of the whole suite.

#### Deviations and interpretations (no interop change, no fixture change)

1. CMake 4.0.3 instead of 3.30.5. The core and SDK probes configure cleanly. libsamplerate 0.2.2 declares `cmake_minimum_required(VERSION 3.1..3.18)`; recheck under CMake 4 at M5.
2. The template preset hard-codes Windows SDK `10.0.22621`, which is not installed. The private probe build uses a `CMakeUserPresets.json` (`windows-x64-local`, SDK 10.0.26100.0) in the export only; the pinned checkout is untouched. Recorded in [07](../docs/07-build.md).
3. State decoder rejects nonzero reserved bytes 10–15 (spec: "six zero bytes"). Snapshot inspector rejects an unknown run mode as `state` (docs/03: unknown mode rejects the view; the Python fixture checker only tests a nonzero run) and reports `first_frame + N` overflow as `record`. None of these changes any of the 12 manifest outcomes.
4. The core contains a policy-based implementation of the docs/03 publication algorithm (`sb::wire::WireWriter/WireReader`), tested with an in-process `std::atomic_ref` policy. M2 must supply the `InterlockedExchange64` / `InterlockedCompareExchange64` policy; the in-process policy is not a substitute for the Win32 test.

#### Files added

`CMakeLists.txt`, `CMakePresets.json`, `.gitignore`, `.github/workflows/windows-core.yml` (not yet run on a CI runner), `cmake/SbCompilerOptions.cmake`, `cmake/dependencies.lock.json`, `core/` (`bytes.hpp`, `protocol.hpp/.cpp`, `state.hpp/.cpp`, `spsc_queue.hpp`, `passthrough.hpp`, `clock.hpp`, `wire_ring.hpp`), `tests/` (dependency-free harness, SHA-256, JSON reader; ten suites), `tools/scripts/Test-Dependencies.ps1`, `tools/scripts/Invoke-M0Probes.ps1`. Docs: note in [07](../docs/07-build.md). Fixtures unchanged. Build output, logs and dependency checkouts are under ignored `out/` and `third_party/`.

#### Still open from M0 (exact blocker)

- **Portable OBS source registration**: closed for 33.0.3 (session 2) and 33.1.0-beta1 (session 3).
- **CI job** written but never executed on a runner (no Git remote).
- The template targets libobs 31.1.1 headers while the baseline runtime is 33.0.3: loads and registers on 33.0.3 (session 2) and 33.1.0-beta1 (session 3).

#### Next reproducible commands

```powershell
pwsh tools/scripts/Test-Dependencies.ps1
cmake --preset core-win-x64
cmake --build --preset core-win-x64
ctest --preset core-win-x64
pwsh tools/scripts/Invoke-M0Probes.ps1
```

### Session 2 · 19 December 2026 · M0 portable OBS registration probe

**Commit.** None (not a Git repository). **Authorization.** The user approved downloading the 33.0.3 ZIP and launching it for this probe.

**Outcome.** PASS on stable 33.0.3. A module built against the pinned template (libobs API 31.1.1 headers) loads in the 33.0.3 runtime. It registers a native audio input, libobs lists it with `OBS_SOURCE_AUDIO`, it can be created and released privately, and it unloads on a graceful close. The probe's input ID `streambridge_m0_probe_input` is deliberately not a product ID and is never shipped.

| Step | Exit | Evidence |
|---|---|---|
| Download `OBS-Studio-33.0.3-Windows-x64.zip` from the GitHub release | 0 | 235,774,237 bytes, SHA-256 `18a68c32…c107` = published value in [11](../docs/11-evidence.md) |
| Extract to `out/hosts/obs-33.0.3`, create `portable_mode.txt` | 0 | `obs64.exe` ProductVersion 33.0.3; log `Portable mode: true`, `OBS 33.0.3 (64-bit, windows)` |
| Build [probe-main.c](../tools/probes/obs-register/probe-main.c) from a template copy (`out/m0/obs-probe`) | 0 | `streambridge-m0-probe.dll`, no warnings |
| Launch 1: probe staged in `plugins\streambridge-m0-probe\bin\64bit\` (root) | — | **Not loaded**, no log line, `plugin_manager/modules.json` empty |
| Launch 2: staged in `config\obs-studio\plugins\streambridge-m0-probe\bin\64bit\` | — | **Not loaded** |
| Launch 3: staged in legacy `obs-plugins\64bit\` + `data\obs-plugins\streambridge-m0-probe\` (the docs/07 layout) | 0 | `SBPROBE load: built against libobs API 31.1.1, runtime 33.0.3`; `binary=../../obs-plugins/64bit/streambridge-m0-probe.dll`; `listed=1 type_flags=0x2 created=1 audio=1 RESULT=PASS`; `SBPROBE unloaded` after graceful close |
| `pwsh tools/scripts/Invoke-ObsPortableProbe.ps1` (scripted rerun: hash check, build, stage, launch, close) | 0 | Same four lines, `PROBE PASS` |

**Observations.**
- The 33.0.3 ZIP ships first-party modules under `core/<module>/`, not `obs-plugins/64bit`. In the 31.1.1 frontend source, `AddExtraModulePaths` returns early in portable mode, so ProgramData plug-ins are skipped. That matches what we saw: the machine-wide `obs-backgroundremoval` in `%ProgramData%\obs-studio\plugins` did not load in the portable profile (and was not touched). Doc 07 staging note updated.
- `Failed to load 'en-US' text for module: 'streambridge-m0-probe.dll'`: the template's `en-US.ini` is 0 bytes. This is harmless (the same warning appears for built-in DeckLink modules). The product adapter must ship real locale strings.
- Every launch used `--portable --multi --disable-updater --disable-shutdown-check --disable-missing-files-check`. Each closed via `CloseMainWindow` without being forced. The user's own OBS 33.1.0 (production install) was running throughout and was not touched. Only processes started for the probe were closed.
- Only the module load, registration and private create/destroy were tested. Audio output, mixer channel and lifecycle under output belong to M3a/T08/T12.

**Files.** Added [tools/probes/obs-register/probe-main.c](../tools/probes/obs-register/probe-main.c) (GPL-2.0-or-later; links libobs) and [tools/scripts/Invoke-ObsPortableProbe.ps1](../tools/scripts/Invoke-ObsPortableProbe.ps1). Updated [cmake/dependencies.lock.json](../cmake/dependencies.lock.json) (33.0.3 archive status), [07](../docs/07-build.md) (measured portable module layout). Host binaries, configs and logs remain under ignored `out/hosts/`.

**Still open.** None for 33.0.3. Beta: see session 3.

### Session 3 · 19 December 2026 · M0 probe on 33.1.0-beta1

**Commit.** None. **Authorization.** The user approved running the beta probe.

**Outcome.** PASS. The same 31.1.1-built probe loads, registers, is instantiated, and unloads on graceful close in isolated portable OBS 33.1.0-beta1. The stricter scripted check (registration plus `SBPROBE unloaded` plus no forced stop) was then rerun and passed on both hosts.

| Step | Exit | Evidence |
|---|---|---|
| `pwsh tools/scripts/Invoke-ObsPortableProbe.ps1 -Archive OBS-Studio-33.1.0-beta1-Windows-x64.zip` (first run) | 0 at the time | Archive SHA-256 `f06470ee…84ea` = published value; log `OBS 33.1.0-beta1`, `Portable mode: true`; `SBPROBE … runtime 33.1.0-beta1`, `binary=../../obs-plugins/64bit/…`, `listed=1 type_flags=0x2 created=1 audio=1 RESULT=PASS`. **But** the window ignored the close request for 15 s and the script force-stopped it, so there was no unload line. Not counted as a pass |
| Manual rerun, close sent after `[VST3 Scanner] Completed scan` | — | Graceful close, `Shutting down`, `SBPROBE unloaded` |
| Script fixed (wait for the VST3 scan on hosts with `core/obs-vst3`; close wait 30 s; PASS now requires the unload line and no forced stop), rerun on both hosts | 0 / 0 | 33.0.3: PASS, unloaded at +2.9 s. 33.1.0-beta1: PASS, unloaded after the scan. No leftover portable OBS or `obs-vst3-scanner.exe` processes |

**Observations.**
- The beta has the same module layout as 33.0.3 (`core/<module>/` for first-party modules, legacy `obs-plugins/64bit` for ours). It adds `win-asio`, `asio-output-ui` and `obs-vst3`. Its ASIO module enumerated 8 drivers from the registry, including "MOTU Audio ASIO". It only listed them; no device was opened by the probe.
- `obs-vst3-scanner.exe` scans every installed VST3 bundle at startup (42 found, about 11 s). In a fresh portable profile it then failed to write `plugin_config/obs-vst3/vst3list.json.tmp` ("Scan failed"). This is OBS behaviour, unrelated to the probe. Consequence for M3b: once installed, StreamBridge Send will be loaded by this scanner, so its scan-time inertness must hold in OBS too. Noted in [04](../docs/04-vst3.md) and [07](../docs/07-build.md).
- `Number of memory leaks: 1` appears on both hosts, including the 33.0.3 run where the probe never loaded, so it is a host baseline, not the probe.
- **Production OBS shutdown (resolved).** The user's own OBS 33.1.0 (PID 3992) logged a normal shutdown at 15:32:06. The user confirmed they closed it themselves; it is not related to the probe. The probe scripts only close the PID they launch.

**Files.** [Invoke-ObsPortableProbe.ps1](../tools/scripts/Invoke-ObsPortableProbe.ps1) (scan wait, stricter pass), [cmake/dependencies.lock.json](../cmake/dependencies.lock.json) (beta archive status), [04](../docs/04-vst3.md) and [07](../docs/07-build.md) notes.

### Session 4 · 19 December 2026 · M2 Windows process pair

**Commit.** None (no Git repository). **Scope.** The user asked to continue with M2 after confirming they had closed their production OBS themselves (session 3 note corrected).

**Outcome.** Implementation complete for M2. T05 and T07 pass. T06 passes for every same-logon case. The different-logon-session case was not run: it needs a second interactive account, and credentials are the user's to enter. Unit, in-process Win32, ASan and two-process tests are all green on the final binaries (see the last table for the final full-suite run).

#### What was built

| Area | Files | Notes |
|---|---|---|
| Pure reader policy (core, no OS calls) | `core/include/sb/receiver_policy.hpp`, `core/src/receiver_policy.cpp` | `RecordFilter` handles the attach cutoff, 100 ms stale skip, forward gap versus reversed-index fault, the run transition race and suppressed modes. Also heartbeat liveness (750 ms, 20 ms future skew) and a deadline retry clock. Fake-clock tests |
| Test signals (core) | `core/include/sb/signals.hpp` | Exact 24-bit counter with opposite right sign. stereo-id is 997 / 1499 Hz at 0.1 peak, computed identically in both processes |
| Ring hook points | `core/include/sb/wire_ring.hpp` | Template `Hooks` around every W/R store. The default `NoRingHooks` compiles away. The tools use it to terminate exactly at a cursor boundary |
| Win32 adapters | `platform/win/` (`sb-win`) | Logon SID (fails closed unless `S-1-5-5-*`), route names, protected DACL `D:P(A;;GA;;;<sid>)` with SID text validated before SDDL, `Lease` (single `WaitForSingleObject(h,0)`, abandoned flag, same-thread release), `UniqueHandle`/`MappedView`, `InterlockedWords` policy, QPC, interruptible high-resolution `Waiter`, `WriterEndpoint` (stale-name → never maps, ready stored last, retire publishes closing first), `ReaderEndpoint` (exact extent + `VirtualQuery`, ready+fresh+compatible, private metadata copy, lifecycle recheck, holds no view on failure), `observe_route` (inspector: R/W/R sampling with bounded retries) |
| Tools | `tools/ipc/` | `sb-publish`, `sb-consume`, `sb-inspect` (the planned CLI contract) plus test-only options and `sb-testhelper` (squat, deny and hold-name fixtures; refuses to run without `--test-tag`) |
| Tests | `tests/unit/test_receiver_policy.cpp` (13 cases), `tests/win/test_win_ipc.cpp` (10 cases), `tests/integration/Invoke-IpcScenario.ps1` (19 scenarios) | Integration is opt-in: preset `ipc-win-x64`, label `integration`, `RUN_SERIAL` |
| Build | `CMakeLists.txt`, `tests/CMakeLists.txt`, `CMakePresets.json` | `platform/win` and `tools/ipc` are added only on WIN32; the core still builds without them |

#### Commands run and outcomes

| Command | Exit | Evidence |
|---|---|---|
| `cmake --build out/core --config RelWithDebInfo` (/W4 /WX) | 0 after fixes | Compile errors fixed along the way: missing `wire_ring.hpp`/`clock.hpp` includes, and `sddl.h` included before `windows.h` |
| Manual smoke test (sb-consume, then sb-publish, then sb-inspect; test tag) | 0 / 0 | 179,584 counter frames verified across two processes, `gaps=0`; inspector showed `ready pid=… W=742 R=741` |
| `ctest --test-dir out/ipc -C RelWithDebInfo -LE integration` | 0 | 12/12 (M1 suites + `test_receiver_policy` + `test_win_ipc`) |
| `ctest --preset core-win-x64-asan` | 0 | 11/11 (hot-path allocation test excluded under ASan as before) |
| `Invoke-IpcScenario.ps1 -Scenario t05-realtime` (first 10-min run, background) | 0 | 600.0 s at 48 kHz/128: 28,790,912 frames verified after attach, 878.9 wraps, `full_drops=0 gaps=0 stale=0 mismatched=0`. This used the consumer built before the stale-heartbeat fix below; the steady-state path is unchanged, and the final suite repeats the run |
| Same driver with the ASan-built tools: kill-writer-before-commit, kill-reader-before-release, writer-hang, second-writer, denied-access | 0 ×5 | No ASan reports (stderr files empty) |
| `ctest --preset ipc-win-x64` (all 19 scenarios on final binaries, `RUN_SERIAL`) | 0 | **19/19 passed** in about 13 min. The real-time case on the final consumer: 600.0 s, 28,791,296 frames verified, 878.8 wraps, `full_drops=0 gaps=0 stale=0 mismatched=0`. Log: `out/m2/ctest-ipc-final.log` (ignored) |

#### Two-process evidence (final binaries, isolated `Local\StreamBridgeTest.<tag>` namespace)

| Gate | Scenario | Key result |
|---|---|---|
| T05 | accelerated wraps | 2,004 full wraps, 512,768 records. 262,536,704 frames verified = published − first accepted index (exactly once each). Paced/no-drop: `full_drops=0`, `gaps=0`. About 178k records/s |
| T05 | real time, 10 min | Two passing runs (pre-fix and final binaries), each about 28.79 M frames, no gap, drop, stale or mismatch |
| T05 | stereo-id (CLI contract: 30 s writer, 20 s reader) | 958,976 frames bit-exact |
| T05 | overload (reader stalls 1.5 s) | Loss is only ever a forward gap, and it is exactly accounted: gap frames = reported drop delta + stale frames (e.g. 74,112 = 41,344 + 32,768). Drops before attach are a baseline (docs/03) |
| T06 | reader first, sender first | Both clean. Sender-first attach-to-audio about 25 ms |
| T06 | second writer / duplicate track | `writer_busy`, never ready (exit 3). The consumer only ever saw the first writer's pid, with no gap |
| T06 | second reader | Reported "in use" (`reader_busy`) and consumed nothing. The original reader had no gap |
| T06 | inspector running | Inspector ran continuously during transfer with no effect on the stream. 21 inspections with no reader left R unchanged |
| T06 | same-account restart | Fresh generation, reattach 291 ms after detach |
| T06 | routes A + B concurrently | Each consumer verified its own signal from its own writer pid |
| T06 | repeated attach/detach | 15 readers killed at random points. The abandoned lease was acquired and revalidated 14/14 times, and the final reader was clean |
| T06 | different logon session | **NOT RUN.** Partial evidence only (unit): an object whose DACL names another logon SID returns `access_denied` (not "absent") to this token, for both reader and writer |
| T07 | kill writer before W commit / after W commit | The filled but uncommitted slot was never read. The reader detached on heartbeat expiry; the replacement writer waited 7–8 × 100 ms for the old name and then published a fresh generation. Audio resumed 52–275 ms after detach |
| T07 | kill reader before R commit | Exit 95 at the boundary. The replacement took the abandoned lease, attached at head and had audio in 85 ms. No stale replay. The writer counted the loss (`full_drops>0`) |
| T07 | reader suspended 500 ms | No overflow (the ring holds 683 ms). 160 records older than 100 ms were skipped, not replayed. Exactly one forward gap. No detach |
| T07 | writer hang (heartbeat stops 1.5 s) | One heartbeat detach. The stale view was refused at 250 ms polls (3). The reader reattached to the same generation about 1 s after detach |
| T07 | Audio name already exists | Writer retried every 100 ms (30 polls), reported `waiting_previous_reader` after 2 s, and became ready only after the old object went away (3,049 ms). It never mapped it |
| T07 | denied access (mapping and lease) | Writer, reader and lease all reported `access_denied`, distinct from absence. Recovery once released |

#### Failures found and fixed this session

1. **Reader attach/detach storm on a hung writer (product defect, fixed).** A dead or hung writer's view stays `ready`. After a heartbeat detach the reader reopened at once, attached, saw the expired heartbeat and detached again: 973 cycles in 1.5 s, each a map and unmap. docs/03 requires "ready, fresh, compatible". Fix: `ReaderEndpoint::open_view` now returns `Status::stale` (holding no view) for an expired or future heartbeat, and the reader backs off 250 ms after a heartbeat detach. Regression: `reader_rejects_ready_mapping_with_expired_heartbeat_and_holds_no_view`. The scenario now asserts a single detach and ≤10 stale polls.
2. **Test expectations corrected (no product change; my assertions were wrong, not fixtures).**
   - Overload and suspend: the writer kept dropping after the reader exited. The reader now outlives the writer (`--exit-on-closing`), and the check uses the documented baseline rule.
   - Abandoned lease: if the killed owner held the only handle, Windows destroys the named mutex and the next reader creates a fresh one. Abandonment is only observable while another handle keeps the name alive, so `sb-testhelper hold-lease-name` provides that handle.
   - Three vacuous checks (always true) were removed before the first run.

#### Interpretations (no interop change, no fixture change)

1. **Test namespace.** Tools accept `--test-tag T` and then use `Local\StreamBridgeTest.T.v1.<sid>.<bus>.*`. Without it they use the exact product names from docs/03. All automated tests use tags; nothing touched product names.
2. **Constants docs/03 leaves open:** future-stamp skew 20 ms; waiting retry 250 ms and fault retry 1 s; writer heartbeat every 20 ms (spec: at least every 100 ms).
3. **"Suspend a reader for 500 ms"** is a scripted stall inside the reader that holds its view and lease. It is not an OS-level thread suspension.
4. **The inspector** opens the lease mutex names with `SYNCHRONIZE` only to report whether they exist. It never waits on them. This can briefly keep a name alive, which only makes a later acquisition report `abandoned` (full revalidation path).
5. **Test-signal values** are computed identically in both processes. stereo-id is therefore verified bit-exactly before SRC. The tone checker in `verification/` is for recordings (M4).

#### Not run / still open

- T06 different logon session: needs a second interactive Windows account. Suggested later: sign in as a second standard user (fast user switching), run `sb-publish --route A --test-tag x` there and `sb-consume --route A --test-tag x` here. Expect `not_found` (separate `Local\` namespace) and no audio.
- CI still never executed (no remote). Integration tests are deliberately not in the default CI job.
- Elevation mismatch (elevated writer, non-elevated reader) was not tested; all runs were the same non-elevated token.

#### Next reproducible commands

```powershell
cmake --preset ipc-win-x64
cmake --build --preset ipc-win-x64
ctest --test-dir out/ipc -C RelWithDebInfo -LE integration
ctest --preset ipc-win-x64
pwsh tests/integration/Invoke-IpcScenario.ps1 -Scenario list
```

### Session 5 · 19 December 2026 · M3a native OBS receiver

**Commit.** None (not a Git repository).

**Intended outcome.** M3a ([08](../docs/08-delivery.md)): a native libobs audio input `streambridge_audio_v1` that reads one route through the M2 reader and submits exact 10 ms blocks on a 48 kHz grid ([05](../docs/05-obs.md), [06](../docs/06-timing.md)); fed by `sb-publish` in an isolated portable OBS. Exit: T08 and the OBS lifecycle part of T12.

#### Files

| Area | Files |
|---|---|
| Core (portable, MIT) | `core/include/sb/playout.hpp`, `core/src/playout.cpp` (stereo FIFO, prime/stream/drain playout, output grid); `core/include/sb/signals.hpp` gained `bursts` (the `audio_check.py` pattern) |
| Windows (MIT) | `platform/win/include/sb/win/receiver.hpp`, `platform/win/src/receiver.cpp` (`ReceiverEngine`: worker-owned lease/view, atomic control word, status codes, lateness histogram) |
| Tools | `tools/ipc/sb_receive.cpp` (engine against a verifying sink); `tools/probes/obs-m3a-driver/driver-main.c` (test-only host driver, GPL); `tools/scripts/Invoke-ObsM3aTrial.ps1` |
| OBS adapter (GPL-2.0-or-later) | `adapters/obs/` from a clean export of the pinned template; `src/plugin-main.cpp`, `src/streambridge-source.{hpp,cpp}`, `data/locale/en-US.ini`, `buildspec.json`, `CMakeLists.txt`, `README.md` |
| Tests | `tests/unit/test_playout.cpp` (9 cases); `test_receiver_policy.cpp` +1 (bursts envelope); 8 `m3a-*` scenarios in `tests/integration/Invoke-IpcScenario.ps1`, registered in CTest with label `M3a` (existing scenarios relabelled `M2`) |

No interop change: the mapping, names, IDs and decoders are untouched, so no decision-log entry was needed.

#### Design as built

- One `ReceiverEngine` per source; host callbacks (`update`, `activate`, `deactivate`) only store a 4-bit route, an active bit and a revision into one atomic word. The worker owns the lease, the view and every `obs_source_output_audio` call. `destroy` signals and joins; libobs 31.1.1 calls `info.destroy` from `obs_source_destroy_defer` without holding the source's audio or filter mutex (read in `.deps/obs-studio-31.1.1/libobs/obs-source.c`).
- `obs_source_output_audio` copies the planes synchronously (`process_audio` → `copy_audio_data`), so the worker submits from its own preallocated arrays.
- Grid: anchor t0 = max(now, last stamp + 10 ms); block k is stamped t0 + k·10 ms and due at t0 + (k+1)·10 ms. Up to 3 late blocks are caught up; more is a timing discontinuity (skip to live, re-anchor). Prime to 1,920 frames, hard ceiling 4,800, drain to silence after 25 ms without input.
- Inactive (source hidden/not in any active scene) releases the reader lease and the view, so another reader can take the route.
- Host format is rechecked once a second; anything but 48 kHz stereo gives `FORMAT` and no attachment. A writer rate other than 48 kHz gives `RATE` (SRC is M5).
- Status text and counters are visible in the property sheet (read-only text + Refresh) and through the source proc `streambridge_status` (used by the driver).

#### Commands run and outcomes

| Command | Exit | Result |
|---|---|---|
| `cmake --build out/ipc --config RelWithDebInfo` | 0 | /W4 /WX clean |
| `ctest --test-dir out/ipc -C RelWithDebInfo -LE long` | 0 | **39/39** (13 unit incl. Win32, 18 M2 scenarios, 8 M3a scenarios). Log `out/m3a/ctest-all-but-long.log` |
| `cmake --preset core-win-x64-asan`, build, `ctest --preset core-win-x64-asan` | 0 | 12/12 |
| 8 `m3a-*` scenarios with the ASan-built tools (`-BinDir out/core-asan/tools/ipc/RelWithDebInfo`, 14.38 toolset bin on PATH) | 0 ×8 | All PASS; 41 stderr files, all empty, 0 ASan reports |
| `cmake --preset windows-x64-local && cmake --build --preset windows-x64-local` in `adapters/obs` | 0 | `streambridge-obs.dll` at /W4 /WX; imports only `obs.dll`, ADVAPI32, KERNEL32 and the VC/UCRT runtime |
| `pwsh tools/scripts/Invoke-ObsM3aTrial.ps1` (host `out/hosts/obs-33.0.3`) | 1, then 0 | First run: one driver check failed (see Fixes). Rerun: **PASS**. Evidence `out/m3a/trial-obs-33.0.3-20261219-164638/` |
| `pwsh tools/scripts/Invoke-ObsM3aTrial.ps1 -HostRoot out/hosts/obs-33.1.0-beta1` | 0 | **PASS**. Evidence `out/m3a/trial-obs-33.1.0-beta1-20261219-165230/` |

M3a two-process scenarios (engine + `sb-receive` verifying sink, test namespace): basic (late p50 300 µs, p95 600, p99 900, max 1,512 µs; submit max 67 µs; every block 480 frames on an exact grid; counter continuous), deactivate (lease free while inactive: a probe reader attached and verified 38,144 frames; rapid reactivation monotonic), route change A→B, publisher kill/restart (STALE, no stale replay), 44.1 kHz host (FORMAT, no attach), busy route (BUSY, no takeover), host stalls of 25 ms (caught up) and 300 ms (re-anchored), quiet publisher (drain, QUIET, resume).

#### Host trial (T08 + T12 lifecycle), isolated portable OBS

The trial copies the extracted portable host to `out/m3a/host-<version>`, writes a scene collection with one `StreamBridge A` source in the program scene and **no global audio devices**, stages `streambridge-obs` and the test-only driver, and starts `sb-publish` when the driver asks for it. Staging, configuration, logs and the recording were written only under `out/` (the adapter build tree `adapters/obs/build_x64` and `.deps` are Git-ignored); production OBS, `%APPDATA%\obs-studio` and `%ProgramData%` were not touched. The receiver uses production route names (it has no test namespace); the script refuses to run if route A exists in the logon session.

| Check | 33.0.3 | 33.1.0-beta1 |
|---|---|---|
| Source ID, flags `AUDIO\|DO_NOT_DUPLICATE` (0x82), host 48 kHz stereo, active in program | ok | ok |
| Idle, no publisher: status WAIT, mix track 1 exact zero | 67,584 frames, 0 non-zero | 68,608, 0 |
| Counter at the source capture callback, 3 s | 137,280 frames, 0 mismatches, 1 span, timestamps monotonic | 136,320, 0, 1 |
| Mute: callbacks flagged muted, track 1 silent, source still LIVE | 96/96, 0 non-zero | ok |
| Track selection 1 → only track 1; 2 → only track 2 | ok | ok |
| Gain filter −6 dB: exact counter recovered after ÷10^(−6/20); removed → exact again | 45,600 frames, worst float residual 0.0785 counts | 45,120, 0.0789 |
| Live stats | gaps 0, starvations 0, late p99 800 µs, max 2,815 µs, submit max 339 µs | 0, 0, 600 µs, 2,206 µs, 119 µs |
| Publisher closes first → WAIT | ok | ok |
| Track-1 recording (raw `ffmpeg_output`, WAV PCM16) → `audio_check.py check` | passed: 12 markers, 0 ms relative error, −20.0 dBFS, other tone −116.24 dBc | passed, −116.47 dBc |
| 100 private sources created on route A, activated, removed during output (variants: duplicate reference/"Add Existing", gain filter, property sheet + route change while active, hide-then-remove) | 100/100 LIVE, worst time to LIVE 93 ms, worst removal 906 µs | 100/100, 93 ms, 474 µs |
| Worker join inside `destroy` (101 destroys from the module log) | worst 613 µs | worst 420 µs |
| Resources cycles 10 → 100 | private +100 KiB, handles −12, threads −3 | ok |
| Scene source Off → A again → LIVE; graceful close; both modules unloaded; no crash file | ok | ok |

#### Fixes and interpretations

- **Driver threshold (test bug, not product).** The first 33.0.3 run failed one check: the gain-filter test required an absolute residual below 0.01 count, but float32 rounding of a 24-bit counter × 0.501 is up to ~0.08 count. That threshold also could not detect a missing filter. Replaced by a discriminating check: divide by the gain, round, and require the exact counter sequence (needs residual < 0.5; an unfiltered signal steps by ~2 per frame). No fixture was changed.
- **ASan tools outside CTest.** ASan-built tools first failed to start (0xC0000135, then 0xC0000139 with the 14.52 runtime on PATH). The ASan tree was configured with the 14.38 toolset (as CTest's `ENVIRONMENT_MODIFICATION` shows); with the 14.38 bin directory on PATH all scenarios ran. Mismatched DLL copies made during diagnosis were deleted.
- Placeholder null write in the first draft of the driver's mix callback was removed before the first build.

#### Not run / open

- T12 steps that need the OBS frontend UI: Studio Mode, frontend transitions, opening Properties by hand. The equivalent libobs calls were exercised (private scenes on output channel 8, `obs_source_properties`, duplicate scene references); a manual GUI pass remains open.
- Optional 48-frame fades at discontinuities are not implemented (M6 fault matrix).
- `t05-realtime` (10 min) was not rerun this session; it passed at the end of session 4 and no M2 code changed.
- T06 different-logon case still NOT RUN. CI never executed on a hosted runner.

**Next.** M3b (done in Session 6 at harness level).

### Session 6 · 19 December 2026 · M3b VST3 sender (SDK harness)

Intended outcome: docs/08 M3b exit T09–T10 at harness level. Cubase was not used, so Cubase qualification stays open, as 08 allows.

#### Files

- Core (no SDK): `core/include/sb/sender.hpp`, `core/src/sender.cpp`. These hold the bounded callback logic: parameter queue scan with a 64-point cap, config word CAS against the pre-queue snapshot, publication token, mode gating, pass-through first, and capture. Tests: `tests/unit/test_sender.cpp` (16 cases) and a new case in `tests/unit/test_hotpath_alloc.cpp` (0 allocations in 100k `process` calls).
- Windows worker: `platform/win/{include/sb/win,src}/sender_worker.*`. It owns the lease, generation, run word, heartbeat, drain, stale drop, route change, latched conflict and the optional JSON trace. Tests: `tests/win/test_sender_worker.cpp` (7 cases).
- VST3 adapter: `adapters/vst3/` (CMakeLists, `source/{ids.hpp,version.h,factory.cpp,processor.*,controller.*}`, `resource/info.rc`). Published FUIDs, ParamIDs 100/101 and the 16-byte `SBST` state follow docs/04.
- Test host: `tools/vst3host/sb_vst3_host.cpp` (`sb-vst3-host`; SDK hosting classes; loads the bundle by path). It runs a real-time paced loop with timeline actions, a null test on every block and the contract checks.
- Integration: `tests/integration/Invoke-SendScenario.ps1` (9 scenarios, registered in the `out/send` CTest with label M3b). `tools/ipc/sb_consume.cpp` gained `--counter-offset` (absolute host-frame counter, constant offset per run) and `--levels` (per-second peak dBFS).

#### Commands run and outcomes

| Command | Exit | Result |
|---|---|---|
| `cmake -S adapters/vst3 -B out/send -G "Visual Studio 17 2022" -A x64` | 0 | SDK 3.8.1 in-tree; plug-in links and the user Common Files target forced OFF |
| `cmake --build out/send --config RelWithDebInfo` | 1 | The SDK defines only Debug/Release; Release is used |
| `cmake --build out/send --config Release` (first attempts) | 1 | Fixed: non-constexpr FUID in the factory (now `DECLARE_UID`); SDK header C4458 under /WX (`/wd4458` on the plug-in target only); host missing SDK hosting sources (validator's list added) |
| `cmake --build out/send --config Release` | 0 | Post-build validator: **47 passed, 0 failed** |
| `validator.exe <bundle>` / `-l` / `-e` | 0/0/0 | **47/0, 47/0, 537/0**. Output saved in `out/m3b/validator/` (not in Git) |
| `ctest --test-dir out/send -C Release` | 0 | **11/11**: 2 validator runs + 9 send scenarios (71.7 s) |
| `ctest --test-dir out/ipc -C RelWithDebInfo -LE long` | 0 | **41/41** |
| `cmake --build --preset core-win-x64-asan && ctest --preset core-win-x64-asan` | 8 → 0 | First run: ASan heap-use-after-free in **test code** (below); after the fix 14/14 |

Bundle layout: `out/send/VST3/Release/streambridge-send.vst3/Contents/{x86_64-win/streambridge-send.vst3, Resources/moduleinfo.json}`. The validator reports processor cid `B1D65FF0074444FAA72CEF6EF031DF59` with subcategory `Fx`, controller `632FEA21368D4BBCB4C68B2AC3BD78B0`, 1 audio in → 1 out and no event buses. Afterwards both real VST3 folders hold 0 `streambridge` entries.

#### Harness evidence (host process + independent `sb-consume`, product names, route A/B checked absent first)

Every scenario also checked three things: the host's output was bit-identical to its input on every sample, output silence flags equalled the input flags, and `process` returned `kResultOk`.

| Scenario | Key result |
|---|---|
| m3b-basic (32-bit, 128) | 21 contract checks (params, latency 0, kNoTail, kIsNeverPrefetchable, 32/64, mono/5.1 rejected, buses, state round trip, bad version/truncation rejected, **inactive instance with route A creates no mapping or lease**). Reader: 284,928 of 288,000 frames exact (attach skips earlier data), one writer = host PID, 0 gaps, 1 run |
| m3b-double-variable | `kSample64`, blocks 1…2048 cycling; reader exact, 0 gaps |
| m3b-modes | kPrefetch 1 s, kOffline 1 s, `setProcessing(false)` 1 s: reader frames ≤ real-time frames and ≥ them − 1 s attach; ≥ 3 runs; 0 gaps within runs |
| m3b-bypass | ~2 s bypass not sent; bypass on/off in one block and the A→C→A ramp in one block each invalidate the run; final state route A |
| m3b-level | stereo-id source, gain 0.5 applied *before* the insert: reader peak −20.00 → **−26.02 dBFS** on both channels |
| m3b-duplicate | second instance on A activated 500 ms later: one run, exact counter, no takeover |
| m3b-restore | `setState(B)` from another thread while processing: A closed, B carried exact audio, `getState` = B |
| m3b-reactivate | `setActive(false/true)`: retire + new generation, reader followed |
| m3b-flush | route chosen by a zero-frame, bus-less flush: publishing starts after it |

The worker trace (`SB_SEND_REPORT_DIR`, one JSON line per deactivate) records calls per mode, min/max block, suppressed blocks, queue overflows, restore races, runs, generations and drop counters. Sample from a harness run: `realtime_calls 1068, offline_calls 215, min_block 1, max_block 256, runs 3`.

#### Fixes and interpretations

- **ASan, test bug.** `SB_CHECK_EQ(r.drain()[0].first_frame, 0u)` bound a reference into a temporary vector. The result is now stored first. Product code was not involved.
- **Worker, product bug (unit test).** A route prepared before the first callback stayed in CLAIMING. `claim()` now reports connected-waiting.
- **Duplicate activation order.** If both instances activate in the same instant, either worker may win the lease. The contract is one publisher with no takeover, not "first created wins". The scenario staggers activation by 500 ms (the duplicate-track case). Unit test `test_sender_worker` covers the latch and the Off→route re-claim.
- **Configurations.** The SDK limits `CMAKE_CONFIGURATION_TYPES` to Debug/Release, so the send tree uses Release. The core and IPC trees keep RelWithDebInfo.
- No interop, fixture or decision-log change.

#### Not run / open

- **Cubase qualification (T09/T10 in a real host) NOT RUN.** This is a manual step that only the user can perform. Do not copy into a real VST3 folder. Add `out\send\VST3\Release` as an extra VST3 path in Cubase's Plug-in Manager on a test project, start Cubase with `SB_SEND_REPORT_DIR` pointing at an existing scratch folder, insert StreamBridge Send post-fader on a stereo track, choose route A and run `sb-consume --route A --levels --json`. Then exercise fader, bypass, offline export, stop/start, duplicate track and project reopen. Keep the trace JSON and fill in [trial-template](trial-template.md).
- The OBS T12 GUI parts, 48-frame fades (M6), T06 cross-logon and CI are all still open from earlier sessions.
- The VST3 adapter is not built under ASan. Its callback logic is the ASan-covered core.

**Next.** Cubase qualification by the user; then M4 (connect both plug-ins, first recorded slice).

### Session 7 · 19 December 2026 · M4 first recorded vertical slice (harness level)

The user chose to skip the manual Cubase pass ("if this is something that's going to take a long time, then let's just move on"). The M3b and M4 Cubase legs are therefore **deferred, not run**. The sender side of M4 is the real `streambridge-send.vst3` loaded by the SDK test host. The receiver side is the real `streambridge-obs.dll` in isolated portable OBS.

#### Files

- `tools/vst3host/sb_vst3_host.cpp` gained four things:
  - `--input-wav`: a 48 kHz stereo PCM16/float32 clip played once at unity gain, with silence before and after.
  - `--start-file` / `--stop-file` triggers.
  - `--save-state` / `--load-state`: the plug-in's `getState` bytes are written to a file and fed back through `setState`, which stands in for reopening the project.
  - Per-call `process` timing: maximum, and count of calls over 1 ms. The host also counts late blocks (its own pacing).
- `tools/probes/obs-m3a-driver/driver-main.c` has an M4 mode (`SB_DRV_MODE=m4`). It waits for LIVE, records mix track 1 to a 16-bit WAV, asks for the clip, records 14.5 s, and checks for no gap, starvation or reattach during the take. The M3a mode is unchanged and is selected by default.
- `tools/scripts/Invoke-M4Trial.ps1` runs the drill twice on one isolated host copy:
  - **take 1:** fresh state, route A.
  - **take 2:** a new host process restores take 1's saved state bytes, and a new OBS loads the collection OBS itself saved on exit.
  - In each take OBS is closed gracefully while the sender keeps playing. The script then runs `audio_check.py` on each recording.

#### Commands run and outcomes

| Command | Exit | Result |
|---|---|---|
| `cmake --build out/send --config Release --target sb-vst3-host` | 0 | Clean under /W4 /WX |
| Smoke: host + `sb-consume --levels`, clip triggered at 2 s | 0 | Reader −20.00 dBFS for 12 s, null test 0 mismatches, `process` max 88 µs; state file `SBST…01…` reloads as route A |
| `pwsh tools/scripts/Invoke-M4Trial.ps1 -HostRoot out\hosts\obs-33.0.3` (first) | 1 | Script bug only: `-match` on an array passed to a `[bool]` parameter. Take 1 had already passed in OBS |
| same, after the fix | 0 | **PASS**, both takes |
| `pwsh tools/scripts/Invoke-M4Trial.ps1 -HostRoot out\hosts\obs-33.1.0-beta1` | 0 | **PASS**, both takes |
| `ctest --test-dir out/send -C Release` | 0 | 11/11 after the host changes |

#### Evidence (outside Git: `out/m4/trial-obs-33.0.3-20261219-181738`, `out/m4/trial-obs-33.1.0-beta1-20261219-181824`)

| Host | Take | audio_check | Receiver during take | Sender over the whole run (incl. OBS close) |
|---|---|---|---|---|
| 33.0.3 | 1 | pass, 12 bursts, 0 ms spacing error, −20.0/−20.0 dBFS, −108.39 dBc | LIVE, gaps/starvations/reattach +0, late p99 800 µs | 919,552 frames bit-exact, `process` max 198.8 µs, 0 over 1 ms |
| 33.0.3 | 2 (reopen) | pass, same, −108.66 dBc | +0 / +0 / +0, late p99 800 µs | 927,744 frames bit-exact, max 99.8 µs, 0 over 1 ms |
| 33.1.0-beta1 | 1 | pass, −108.39 dBc | +0 / +0 / +0, late p99 700 µs | 1,042,432 frames bit-exact, max 29.6 µs, 0 over 1 ms |
| 33.1.0-beta1 | 2 (reopen) | pass, −108.63 dBc | +0 / +0 / +0, late p99 600 µs | 913,408 frames bit-exact, max 115.5 µs, 0 over 1 ms |

Reopen checks:
- After take 1, the collection OBS saved still holds exactly one `streambridge_audio_v1` source named "StreamBridge A" on route 1.
- In take 2 the plug-in's route came only from the saved state bytes (`state_loaded` = route A).

Every OBS close was graceful, both modules unloaded, and no crash report was written.

#### Interpretations

- **Not the full Cubase drill.** The sender host is the SDK test host, not Cubase. The drill's Cubase-specific steps did not happen: master post-fader insert, project reopen in Cubase, and no normalization or limiter. "Reopen" is modelled by `getState`/`setState` bytes through a new host process. "Removing OBS cannot interrupt Cubase" is shown at the callback level only: bit-exact output and per-call time while the receiver closed.
- **Host "late blocks" (10–18 per run).** These count the test host's own `Sleep`-based pacing overshooting one block. They are not plug-in time and do not affect the result.
- The recording is 16-bit PCM WAV written by OBS's `ffmpeg_output`. That is lossless, so no ffmpeg/ffprobe decode step was needed. ffmpeg is not installed and was not downloaded.
- No interop, fixture or decision-log change.

#### Not run / open

- **Cubase legs of M3b (T09/T10) and M4 (T11 in Cubase): DEFERRED by the user.** The steps written for M3b still apply: add a custom VST3 path or copy into the user VST3 folder by hand, set `SB_SEND_REPORT_DIR`, run `sb-consume`, then run the drill from docs/09 with OBS recording.
- Same open items as before: OBS T12 GUI parts, fades (M6), T06 cross-logon, CI.
- The M3a trial was re-run after the driver gained its M4 mode: `Invoke-ObsM3aTrial.ps1 -HostRoot out\\hosts\\obs-33.0.3` gave **M3a HOST TRIAL PASS** (`out/m3a/trial-obs-33.0.3-20261219-182107`).

**Next.** M5 clock and fidelity.

### Session 8 · 19 December 2026 · M5 clock and fidelity

Intended outcome: the converted receiver path from docs/06 (persistent libsamplerate state, drift controller, quiet/tail rules) with the T13–T16 checks, 44.1/96 kHz senders enabled, and the OBS adapter on the converted path. Not a Git checkout; nothing committed.

#### Files

- New: `core/include/sb/drift.hpp`, `core/src/drift.cpp` (constants, `Converter` interface, reference `LinearConverter`, `DriftController` exactly as the docs/06 pseudocode); `converter/` (`sb-libsamplerate` static C target from the pinned 0.2.2 sources, SINC_MEDIUM only; `sb-src` with `SrcConverter`); `tests/support/clock_sim.hpp` (fake-clock simulator: jitter, block-quantized visibility, ppm, loss, pauses, steps, route swap); `tests/unit/test_drift.cpp`, `test_src_fidelity.cpp`, `test_src_faults.cpp`, `test_clock_harness.cpp`.
- Changed: `core/include/sb/playout.hpp`, `core/src/playout.cpp` (converted path: bounded chunked conversion, ceiling before append, non-finite check, controller on regular streaming ticks only, quiet pad/drain/rejoin, cadence-based quiet time); `platform/win/.../receiver.*` (optional converter, per-tick staging and a single push, per-rate drain bound, catch-up submissions re-drain, M5 counters, status text with rate and ppm); `adapters/obs` (one `SrcConverter` per source, created in `create`, destroyed after the worker joins; status proc gains rate/ppm/depth/pads; links `sb-src`); `core/include/sb/sender.hpp` (capture at 44100/48000/96000); `tests/unit/test_sender.cpp`, `tests/win/test_sender_worker.cpp` (88.2 kHz now the transparent case; new 44.1/96 capture test); `tools/ipc/sb_receive.cpp` (`--src`: product converter, records output, flat-top tone analysis, live correction stats; stall via high-resolution timer); `tools/ipc/sb_publish.cpp` (`--lead-ms` zeros before the signal); `tools/ipc/CMakeLists.txt`; `tests/integration/Invoke-IpcScenario.ps1` (`m5-rates`, `m5-quiet`; host-stall catch-up bound ≤ 2); `tools/probes/obs-m3a-driver/driver-main.c` (tone analysis replaces the exact counter, three sender rates, M5 counters logged, M4 settle time); `tools/scripts/Invoke-ObsM3aTrial.ps1` (tone dispatch, bursts lead-in, only this launch's OBS log); `cmake/dependencies.lock.json` (libsamplerate linkage); `docs/01-product.md` (decision R1); `docs/06-timing.md` (quiet rule).

#### Commands run and outcomes

| Command | Exit | Result |
|---|---|---|
| `cmake --build out/ipc --config RelWithDebInfo` | 0 | Clean at /W4 /WX |
| `ctest --test-dir out/ipc -C RelWithDebInfo` (with `SB_M5_OUT=out/m5/t13`) | 0 | 46/46 including the 10 min `t05-realtime` and T13 (both engines) |
| `ctest ... -L M5 -E test_` after adding the scenarios | 0 | `ipc_m5-rates`, `ipc_m5-quiet` 2/2 |
| `cmake --build --preset core-win-x64-asan`, `ctest --preset core-win-x64-asan -E clock_harness` | 0 | 17/17 (T13 is excluded under ASan for time; it ran in the RelWithDebInfo tree) |
| `Invoke-IpcScenario.ps1` `m5-rates`, `m5-quiet`, `m3a-host-stall` with ASan tools (14.38 bin on PATH) | 0 ×3 | PASS, 11 stderr files all empty |
| `cmake --build out/send --config Release`, `ctest --test-dir out/send -C Release` | 0 | 11/11 (validator + 9 send scenarios + unit) |
| `cmake --build --preset windows-x64-local` in `adapters/obs` | 0 | `streambridge-obs.dll` with libsamplerate statically linked |
| `Invoke-ObsM3aTrial.ps1` (33.0.3) | 0 | M3a HOST TRIAL PASS (`out/m3a/trial-obs-33.0.3-20261219-193221`) |
| `Invoke-ObsM3aTrial.ps1 -HostRoot out\hosts\obs-33.1.0-beta1` ×4 | 1, 0, 0, 0 | First run failed `audio_check` (see below); next three PASS (`...-195159` and two later) |
| `Invoke-M4Trial.ps1` (33.0.3) | 0 | M4 TRIAL PASS, both takes (`out/m4/trial-obs-33.0.3-20261219-195750`) |
| `sb-publish --ppm` → `sb-receive --src`, 150 s, three pairs at once | 0 | see evidence (`out/m5/proc`) |

#### Evidence

- **T13 fake clock** (`out/m5/t13`): 60 cases each = rates 44.1/48/96 × blocks 64/128/256/512 × ±250, ±100, 0 ppm. Reference linear: 60/60, depth 1424..2479, worst |mean − injected| 4.57 ppm (180 s). libsamplerate-0.2.2 SINC_MEDIUM: 60/60, depth 1424..2435, worst 6.46 ppm (120 s). Negative control (−250 ppm, feedback off, 360 s) starves with both engines.
- **T14**: +1000 ppm clamps at +500 and overruns (counted); −1000 ppm clamps at −500 and starves (counted). 20 ms pauses catch up (8 frozen catch-up renders), a 200 ms pause rebases once and re-converges. Forward and backward clock steps pass, as does 1% loss (219 gaps). Route replacement leaves 0.0000 old-route signal.
- **T15**: sweep 50 Hz–15 kHz at 44.1/48/96 kHz, worst gain error 0.0000 dB, no opposite-channel signal. Identity, polarity and mono kept. Impulse, full-scale and silence pass. Modulation under active correction (251 ppm): residual against a fitted tone −115 dB.
- **T16**: after a 5 s suspension the pulse and burst energy are within 0.00 dB at all three rates, with 3 pads/3 drains/0 starvations. The zero-block sequences need no pad at all. The rejoin case (new input during the tail drain) keeps the tail: 2 pads, 1 rejoin.
- **Real processes** (one QPC, so drift is injected by the publisher), 150 s:

  | Sender | Injected | Last-30 s mean | Level | Other tone | Breaks |
  |---|---|---|---|---|---|
  | 44.1 kHz / 512 | +150 ppm | +151.8 ppm | ≤ 0.0015 dB | −106 dBc | 0 |
  | 48 kHz / 128 | −120 ppm | −121.1 ppm | ≤ 0.002 dB | −106 dBc | 0 |
  | 96 kHz / 256 | +250 ppm | +250.0 ppm | ≤ 0.002 dB | −106 dBc | 0 |

  Pre-pop depth stayed within 783–3052 frames.
- **OBS (both hosts)**: L 997 / R 1499 Hz within 0.001 dB at 44.1, 48 and 96 kHz senders, other tone ≈ −106 dBc, no exact-zero holes, timestamps monotonic. The −6 dB gain filter measured −5.999 dB and was restored to +0.001 dB. Mute, track selection and idle silence pass as in M3a. 100 lifecycle cycles: worst removal 710 µs. T08 recording: 1 ms spacing error, −107 dBc.
- **M4 through the converter**: both takes pass `audio_check.py` (1 ms, −101.7/−103.4 dBc). The monitor path stayed bit-exact before, during and after OBS closed. `process` max 225 µs.

#### Findings and fixes

- **Fixed 25 ms quiet rule falsified (decision R1).** At 44.1 kHz / 512 frames, 2–3 mid-stream pads per 150 s (2.9 ms holes and a controller reset each). Cause: about one tick in seven has no new 11.6 ms block, so an 18 ms system-wide stall crosses 25 ms. Change: quiet time = max(25 ms, 2 × the longest single-tick input burst of the span + 10 ms). Reproducer `quiet_threshold_follows_sender_cadence_512_at_44100` fails with 6 pads under the old rule and passes now. Re-trial: 0 pads.
- **Catch-up submissions now re-drain.** docs/06 judges new input per tick, and a catch-up submission is a tick. Instrumentation showed none of the early drains began on a catch-up tick, so this is consistency, not the cause.
- **Cold-start correction transient.** Priming overshoots B by up to one tick of input (≤ 10 ms). The specified controller sheds it at up to 500 ppm over roughly the first 10–20 s (logged: +330 → +90 ppm over 20 s). A 12-burst clip started right after connection drifted 5 ms, beyond `audio_check.py`'s 3 ms. The checker and the controller are unchanged. The harness now follows T11's "allow both sides to connect": a 20 s lead-in of real zeros for T08 and a 20 s settle before the clip in M4. **For the Cubase T11 drill: wait about 20 s after OBS shows LIVE before playing the clip.**
- **OBS driver content checks are no longer bit-exact.** Since M5 the product always converts, so exact-counter recovery in OBS is impossible ("no blanket claim of bit transparency on the converted path"). They were replaced by tone level/isolation/continuity checks with tighter numeric limits (±0.5 dB, < −60 dBc, no ≥ 1 ms hole, filter ±0.05 dB). Bit-exact transport is still proven without OBS by the eight `ipc_m3a-*` scenarios (raw path), which are unchanged.
- **Test tooling fixes.**
  - The `sb-receive` host stall used a `Sleep(1)` loop that overshot by up to 15.6 ms and made `m3a-host-stall` flaky; it now uses a high-resolution timer. That scenario's catch-up bound became ≤ 2 blocks (docs/06 allows up to three submissions per turn).
  - The M3a trial script read a previous run's OBS log; it now takes only this launch's log. This one stale-log run had OBS (started by the script) stopped forcibly. It is not counted.
  - Tone analysis uses a flat-top window: Hann read −3.27 dB for a tone 500 ppm (0.75 bin) off.
- **Open observation.** One of four 33.1.0-beta1 trials had a single 22 ms forward step between bursts 10 and 11, plus one −70 dBc window, in the T08 recording. OBS logged no buffering change in that window, and that run predates the per-2-s receiver counters now logged. Three later runs on the beta were clean with all counters at 0. The cause is not established (receiver vs. OBS output path).
- `ipc_m3a-deactivate` failed once while 75 s converter trials were loading the machine. Every summary value in its logs was within bounds, and it passed in the next 7+ runs. The cause is not established.

#### Not run / open

- **Real independent clocks.** Every process trial here shares one QPC, with drift injected by the publisher. The Cubase/ASIO-vs-OBS leg (and M3b/M4 Cubase legs) is DEFERRED by the user.
- 48-frame fades at abrupt dropouts (docs/06 assigns them to M6). Quiet-rule behaviour with Cubase ASIO-Guard block patterns (R1 "revisit").
- T13 under ASan (excluded for run time). OBS T12 GUI parts, T06 cross-logon, CI.

**Next.** M6 fault matrix and multi-route checks.

### Session 9 · 19 December 2026 · M6 fault matrix and multi-route

Intended outcome: docs/08 M6. That covers A–H with route-change snapshots, explicit conflict visibility, conditional retries, application restart, inactive/active behaviour, injected mapping errors, a live callback never touching a retired view, duplicate routes, four unrelated streams, and statuses in host-native controls. Exit: T05–T12 again plus T17–T18, every recovery path terminates cleanly, all loss is visible, idle CPU does not grow with reconnection time. Not a Git checkout; nothing committed.

#### Files

- New: `tests/win/test_receiver_log.cpp` (worker never writes the log; queue is throttled and ordered).
- Changed:
  - `core/include/sb/playout.hpp`, `core/src/playout.cpp`: 48-frame linear fade-out of the remaining audio on an abrupt fault (gap, overrun, stale, timing) and on a starvation, then a fade-in on recovery. Converted path only. Route change, suppression and stop cut immediately and keep the next attack. The raw transport path is never faded. New `fade_outs`/`fade_ins` counters.
  - `core/include/sb/sender.hpp`: `SenderShared::tx_status`.
  - `platform/win/.../sender_worker.*`: publishes its status to `tx_status`. `instance_token`. One `sender_transition` line on entry to CONFLICT/FAULT in the optional user-initiated report. The report gains `instance` and `status`.
  - `adapters/vst3/source/{ids.hpp,controller.cpp,processor.*}`: read-only Status `ParamID 102` (decision R2). The instance token is computed in the constructor. `process()` forwards a changed status through `outputParameterChanges`.
  - `platform/win/.../receiver.*`: last error, fade counters, throttled transition log in a 16-slot lock-free queue with `ReceiverEngine::pop_log_line`, and `describe_details()` (docs/02 diagnostics text).
  - `adapters/obs/src/streambridge-source.cpp`: a "details" text-info block in the properties and in Refresh. `video_tick` writes the queued transition lines to the OBS log.
  - `tools/vst3host/sb_vst3_host.cpp`: contract expects 3 parameters, with a Status check. It supplies `outputParameterChanges`, forwards Status to the controller like a host, emits `status_param`, and has a `--no-output-params` A/B switch.
  - `tools/ipc/sb_publish.cpp`: `--tone-hz`.
  - `tools/ipc/sb_receive.cpp`: `--tone-hz`, `--other-hz` cross-talk analysis with a dominant tone per window, `--route-script`, `--cpu-every-ms` (`QueryProcessCycleTime`), and `--trace-submits`. Status events carry `t_ms`. It also emits span start values and the queued log lines.
  - `tools/ipc/sb_testhelper.cpp`: `suspend-pid`, and `corrupt` with run-mode, run-zero, version, write-ahead and read-back (held). Test namespace only.
  - `tests/integration/Invoke-IpcScenario.ps1`: 7 `m6-*` scenarios.
  - `tests/integration/Invoke-SendScenario.ps1`: Status checks in `m3b-basic` and `m3b-duplicate`.
  - `tests/CMakeLists.txt`.
  - `tests/unit/test_drift.cpp`: 4 fade tests.
  - `tests/win/test_sender_worker.cpp`: conflict → `tx_status`, one transition line with the token.
  - `tools/probes/obs-m3a-driver/driver-main.c`: checks the properties diagnostics block.
  - `docs/01-product.md` (R2), `docs/04-vst3.md` (Status parameter), `docs/05-obs.md` (`video_tick` logging rule).

#### Commands run and outcomes

| Command | Exit | Result |
|---|---|---|
| `cmake --build out/ipc --config RelWithDebInfo` | 0 | Clean at /W4 /WX |
| `ctest --test-dir out/ipc -C RelWithDebInfo` (first full run) | 8 | 54/55: `ipc_m3a-host-stall` failed. A defect introduced here (see findings) |
| `Invoke-IpcScenario.ps1 -Scenario m3a-host-stall` ×6 / with the fix ×5 | — | 0/6 → 5/5 PASS; the M5-era binaries passed 3/3 on the same machine |
| `ctest --test-dir out/ipc -C RelWithDebInfo` (second full run) | 8 | 55/56: `ipc_m6-inject` race in the test fixture (see findings); fixed, then 4/4 standalone and in CTest |
| `ctest --test-dir out/ipc -C RelWithDebInfo` (final full run) | 0 | 56/56, including the 10 min `t05-realtime`, all 7 `m6-*` scenarios and `test_receiver_log` (1086 s) |
| `cmake --build --preset core-win-x64-asan`, `ctest --preset core-win-x64-asan -E clock_harness` | 0 | 18/18 |
| `Invoke-IpcScenario.ps1` with ASan tools (`out/core-asan/tools/ipc/RelWithDebInfo`): `m6-route-storm`, `m6-four-routes`, `m6-inject`, `m6-freeze-receiver`, `m6-freeze-both`, `m6-rate-change`, `m3a-host-stall`, `m3a-route-change` | 0 ×8 | PASS; 41 stderr files, all empty |
| `cmake --build out/send --config Release`, `ctest --test-dir out/send -C Release` | 0 | 11/11; validator 47/0, `-e` 537/0 with the 3-parameter controller |
| `Invoke-ObsM3aTrial.ps1` (33.0.3) | 0 | M3a HOST TRIAL PASS (`out/m3a/trial-obs-33.0.3-20261219-213028`) |
| `Invoke-ObsM3aTrial.ps1 -HostRoot out\hosts\obs-33.1.0-beta1` | 0 | PASS (`out/m3a/trial-obs-33.1.0-beta1-20261219-213227`) |
| `Invoke-M4Trial.ps1` (33.0.3) | 0 | M4 TRIAL PASS, both takes (`out/m4/trial-obs-33.0.3-20261219-213415`) |
| `sb-vst3-host` A/B, 15 s ×3 with and without `outputParameterChanges` | 0 | `process` max 34–161 µs with vs 102–119 µs without: no measurable cost |

#### Evidence

- **T17 `m6-four-routes`**: publishers A–D (+E) with tones L = F, R = F + 502 Hz (300/700/1100/1900/2900 Hz).
  - Receivers A–C: one attachment, no gap or starvation, own tones within ±0.1 dB over 10 windows, worst other-route tone −93.6 to −94.0 dBc, no dropouts.
  - Duplicate sender on A (5000 Hz): never became ready (exit 3); A's receiver never heard 5000 Hz.
  - Hop receiver E → B → E: BUSY on B (12 busy polls), 0 windows of B's tone, back LIVE on E. B's own receiver kept its single attachment.
  - D's publisher killed, then restarted: QUIET > STALE > WAIT > PRIME > LIVE, 2 attachments, never another route's tone.
- **Retired views (`m6-route-storm`)**: 97 route changes A/B every 40–90 ms. Counter continuous within every span, grid unbroken, LIVE afterwards. Same under ASan with empty stderr.
- **T18**:
  - Receiver threads suspended for 5 s: one timing re-anchor, and the next span starts 5.06 s ahead of the last value played. No queued audio older than the live window is played.
  - Publisher and receiver frozen together (sleep/resume approximation): forward-only resume.
  - Sender restarts at 48 → 44.1 → 96 kHz: 3 attachments, LIVE after each, 0 faults, 0 converter faults.
- **Injected mapping errors (`m6-inject`)**:
  - Unknown run mode and run id 0: fault counted, VERSION shown, retry after 1 s, LIVE.
  - Major version 99 while a reattach is due: reattachment refused for 3.03 s until restored.
  - W pushed 5000 ahead: detected as a fault when the reader samples it; usually rewritten by the writer first.
  - R pulled 300 back: the writer faults ("impossible cursor distance", docs/03), closes gracefully, and the next generation is accepted.
  - No repeated, reordered or misshaped sample in any case.
- **Idle CPU (`m6-idle-cpu`)**: process cycle counts for a receiver whose publisher died, and for one that never had one. 4.11 → 4.00 and 4.24 → 4.05 Mcycles/s between 5–15 s and 50–60 s of waiting, under 0.2% of a core. Clean stop after 62 s.
- **Status in host-native controls**:
  - VST3: Status reached the harness host and ended at "Sending". The losing duplicate showed "Route in use" while the winner showed "Sending". The worker test confirms one CONFLICT line with the instance token.
  - OBS: the property sheet shows "Route A - WAIT - last error none" plus depth/ppm/lateness/gaps/drops/stale/starvations/overruns/reconnects/busy/timing resets/fades. Transition lines arrive in the OBS log as `[<source name>] route A: WAIT -> PRIME (gaps 0, starvations 0, reconnects 1)`.
- **Fades** (unit): a gap during playback emits ≤ 48 faded frames, then silence, then a 48-frame fade-in. Route change/suppression/stop cut immediately and keep the next attack. A starvation fades its partial block. The raw path is bit-exact.
- **T05–T12 re-run**: full ipc suite (T05 incl. 10 min real time, T06, T07, M3a), send suite and validator, OBS M3a trials on both hosts (T08/T12), M4 drill (T11). The monitor path was bit-exact in both takes; `process` max was 705/606 µs with OBS running (≤ 225 µs in M5), and none over 1 ms. The A/B above shows the Status output is not the cause.

#### Findings and fixes

- **Defect introduced and fixed: logging on the receiver worker.** The first M6 build formatted transition lines and wrote them through the sink from the worker (`fflush(stdout)` in the tool, `obs_log` in OBS). The 300 ms host-stall case then had an extra timing discontinuity, a 300 ms late submission, a gap and once a counter mismatch: 6 of 6 runs. M5-era binaries passed 3/3, and disabling the sink line passed 4/4. A submission trace (`--trace-submits`) localized it before the first submission. Fix: the worker only fills a slot in a 16-entry lock-free queue (throttle unchanged, overflow counted). The tool's main loop and OBS `video_tick` format and write. Regression: `m3a-host-stall` 5/5 and `test_receiver_log`. Rule added to docs/05.
- **Test fixture race.** A single store of a corrupted R can be overwritten by the live reader's next release before the writer looks, so the writer sometimes never faulted and the scenario waited for nothing. That outcome is also valid. The fixture now holds the bad cursor for 300 ms, which makes the writer-fault path deterministic.
- **Corrected expectation.** A run word with mode 9 is a protocol fault (VERSION, detach), not MODE. MODE is for the five valid suppression modes, as already tested in M3a/M3b.
- **Measurement.** `TotalProcessorTime` has 15.6 ms resolution and reported 0 vs 3.9 ms/s for identical idle loops, so it was replaced by `QueryProcessCycleTime`.
- **ASan tool path.** The ASan preset puts tools in `out/core-asan/tools/ipc/RelWithDebInfo`. `Debug` there is an older M5-era build.

#### Not run / open

- **Cubase:** the Status parameter display, the duplicate-track indication in the real host, and audio-engine reset/sample-rate change from Cubase are pending (Cubase legs DEFERRED by the user).
- **Real system sleep/resume and device hot-remove** (T18 "lab only"): approximated by process suspension; not run on hardware. OBS frozen as a whole process: not run (the receiver engine was frozen in `sb-receive`).
- **Busy-owner identity on the receiver side.** OBS shows "B is in use. Add the existing source or select another route." It cannot name the holding source, since the lease does not carry one. The sender side carries the instance token.
- T06 cross-logon, OBS T12 GUI parts, T13 under ASan, CI.

**Next.** M7 soak, A/V calibration, installation, notices and rollback.

### Session 10 · 19 December 2026 · Review fixes (robustness, no interop change)

**Commit.** None (working tree only). **Intended outcome.** Fix the defects found by a code review that break a rule or the spec. No wire, ID or state change, so no decision-log entry.

#### Changes

| Defect | Fix | Regression |
|---|---|---|
| Monitor path depended on capture state. With no `SenderCallback` (setupProcessing threw, or a host processed before setup), `process` returned `kNotInitialized` and left the host's output buffer stale | `process_typed` does identity pass-through when the callback is missing (bounded, same `sb::pass_through`). `setupProcessing` validates rate and block size before the base class stores the setup | `sb-vst3-host --checks`: "process without setupProcessing passes audio through bit-exact" and "setupProcessing rejects a non-finite rate". `m3b-basic` now requires ≥ 24 checks (was 22). Old code returned before touching the output, so the first check fails by construction (revert run not repeated) |
| docs/03 "Run transition race" says to clear old conversion history on a run change. The receiver only restarted record continuity, so an eligible→eligible change (for example a same-value restore, which docs/04 says bumps the revision) spliced new-run input onto old converter history | `Playout::run_splice()` resets converter history only, keeping queued output, mode and controller, so there is no jump and no discarded attack. The receiver converts the old run's staged input first, then splices. Counted as `PlayoutStats::run_splices` / `RxSnapshot::run_splices` | `test_drift`: `run_splice_clears_converter_history_and_keeps_queued_audio`, `run_splice_on_the_raw_path_only_counts` |
| `ReceiverEngine` could not restart: `stop()` set `stopping` and `start()` never cleared it, so the worker exited at once while `start()` returned true | `start()` clears `stopping` after creating the events | `test_receiver_log`: `receiver_engine_can_be_stopped_and_started_again`. **Verified as a reproducer**: with the fix removed it fails at the post-restart submission check |
| Timer failures. The high-resolution timer flag is rejected before Windows 10 1803: the sender `Waiter` became invalid (capture silently off) and the receiver failed to start. If `SetWaitableTimer` failed, `Waiter::wait_ns` returned at once (busy spin) and the receiver waited a fixed 1 s | `create_wait_timer()` falls back to a regular waitable timer. Both waits fall back to a rounded-up millisecond timeout | `test_receiver_log`: `wait_timer_is_created`. The fallback branches are not exercised on this OS |

Not changed, by spec: conflict latching (docs/02 "Conflict": latch until the user changes route) and the revision bump on a same-value restore (docs/04, asserted by `test_sender`). A suspected processor/controller route divergence after a restore race was withdrawn: the restore also reaches the controller through `setComponentState` on the same thread.

#### Commands run (repo root) and outcomes

| Command | Exit | Result |
|---|---|---|
| `cmake --build --preset core-win-x64`, `ctest --preset core-win-x64` | 0 | 20/20 |
| `cmake --build --preset core-win-x64-asan`, `ctest --preset core-win-x64-asan -E clock_harness` | 0 | 18/18 |
| `cmake --build --preset ipc-win-x64`, `ctest --test-dir out/ipc -C RelWithDebInfo -LE long` | 0 | 55/55 |
| `cmake --build out/send --config Release`, `ctest --test-dir out/send -C Release` | 0 | 11/11 (validator, extensive validator, 9 M3b scenarios); `m3b-basic` contract checks 24 passed |

Logs: `out/review-fix/` (not in Git). Not re-run: OBS portable trials, M4 drill, long-labelled ipc tests (T05 10 min), Cubase.

**Next.** M7 as before. Re-run `pwsh tools/scripts/Invoke-ObsM3aTrial.ps1` and `pwsh tools/scripts/Invoke-M4Trial.ps1` before qualification, since the receiver changed.

### Session 11 · 19 December 2026 · First manual Cubase pass (user-operated)

**Commit.** None (record only; no code changed). **Intended outcome.** The first basic hands-on check of the real sender in Cubase 16 feeding the real source in isolated portable OBS 33.0.3. This is a manual smoke pass, not the T09–T11 drills.

#### Provenance

- **Operator.** The user. Every step in Cubase was done by hand, and the verdicts are by ear and eye. Claude did not drive Cubase.
- **Sender.** `streambridge-send.vst3` built at 22:35, from commit `d295228` plus the uncommitted Session 10 review fixes. The user copied it by hand into the system VST3 folder; that copy is byte-identical to `out/send/VST3/Release` (SHA-256 prefix `7abcd685d61b001d`). No automated step wrote to a real plug-in folder.
- **Cubase.** Cubase 16 16.0.5.174. Scratch project at 44.1 kHz. Insert position, ASIO device and buffer, and ASIO-Guard setting were not recorded.
- **Receiver.** `streambridge-obs.dll` built at 21:30, from the M6 sources at commit `d295228`. It does **not** contain the Session 10 receiver changes (`run_splice`, restartable engine, timer fallback). SHA-256 prefix `f694d1e34ed4f48b`, in `out/m3a/host-obs-33.0.3` (portable), scene collection `SBM3a`, source "StreamBridge A".
- **Sender trace.** No `SB_SEND_REPORT_DIR` trace was supplied, so no callback timing in Cubase was captured.

#### Observations

| Item | Result | Evidence |
|---|---|---|
| Connect and stream | LIVE at 44.1 kHz → 48 kHz with no transitions for about 5.5 min of continuous playback (22:51:53–22:57:34) | OBS log and the diagnostics block (two screenshots shown in chat; not kept) |
| Diagnostics after about 1 min | correction +296 ppm, buffered 32 ms, pre-pop 42.3–57.2 ms, lateness p99 2.5 ms / max 7.4 ms, gaps 0, IPC drops 0, stale 0, starvations 0, overruns 0, reconnects 0, fades 0/0 | Screenshot 1 |
| Diagnostics after a few minutes | correction −0.0 ppm, buffered 30 ms, pre-pop 40.0–57.2 ms, lateness p99 2.1 ms / max 7.4 ms, all fault counters 0 | Screenshot 2 |
| OBS buffering | "adding 42 milliseconds of audio buffering" when the source was created. This is libobs's own buffering; it affects only the stream, not Cubase monitoring | OBS log |
| Checklist (reported by the user as behaving correctly): monitoring unchanged, fader follows on the master, bypass silences OBS only, stop/start, close OBS during playback without a glitch in Cubase, duplicate track shows "Route in use", save/close/reopen restores route A, offline export sends nothing | PASS (operator judgement) | User report. In the OBS log for 22:58–23:04, MODE transitions (sender not eligible: stopped, bypassed or offline) and 6 reconnects (sender removed and re-added). Gaps 0 and starvations 0 in every logged transition. OBS was closed at 22:57:34 and on restart went straight to PRIME and was LIVE 33 ms later (22:58:05) |

**Anomaly to watch (not a failure).** A P-only controller settling to |u| < 0.05 ppm implies that the interface clock and QPC agreed almost exactly during this run. Independent crystals usually differ by tens of ppm. Possible causes: the driver is locked to the system clock, or this is chance. Either way it is not yet evidence that drift correction against a real independent clock works. The +296 ppm reading matches the cold-start overshoot noted in Session 8.

**Log note.** Transition lines are throttled to one per new state per 10 s, so successive lines do not always chain (for example "PRIME -> QUIET" followed by "PRIME -> LIVE").

#### Not covered

- T09/T10 measured checks in Cubase: null test, callback timing, prefetch/offline counters.
- T11 recorded drill and `audio_check.py` with Cubase as the sender.
- A longer live-clock run: the M5 independent-clock leg on a driver known to run on its own clock.
- Sample-rate change and audio-engine reset from Cubase, ASIO-Guard variants, and the OBS 33.1.0 production scanner meeting the installed bundle.
- The Session 10 receiver changes in OBS (the receiver dll predates them).

**Next.** M7 as before. The sender in the system VST3 folder is a hand-installed test copy; to roll back, delete `streambridge-send.vst3` from that folder.

### Session 12 · 19 December 2026 · Rename to Patient Zero by Otitis Media (R3)

**Commit.** None (working tree only). **Intended outcome.** Apply the owner's product name and the user-facing term "output vector" for a route, before any persisted name freezes. Decision [R3](../docs/01-product.md#decision-log--revisions) was recorded first.

#### Changes

- **VST3:** class name "Patient Zero", vendor "Otitis Media", bundle `patient-zero.vst3`, C++ namespace `patientzero`. ParamID 100 is titled "Output vector". Status entries "Waiting for old vector" and "Vector in use". Report file `patient-zero-<pid>.jsonl`. **Unchanged:** both FUIDs, ParamIDs 100–102 and the `SBST` state.
- **OBS:** module `patient-zero-obs` (sources renamed to `src/patient-zero-source.*`), source ID `patient_zero_audio_v1`, display name "Patient Zero", procedure `patient_zero_status`, property "Output vector". **Unchanged:** the `route` setting key.
- **Kernel object names:** `Local\PatientZero.v1.*`, with test namespace `Local\PatientZeroTest.*`. **Unchanged:** SBIPC 1.0 layout and magic values.
- **Receiver text:** status, diagnostics and log lines say "vector A". Example: `vector A: LIVE -> PRIME`.
- **Build, tools and docs:** CMake project `PatientZero`; test driver and M0 probe names; trial scripts; README, CLAUDE.md, LICENSE (copyright Otitis Media), docs/03, 04, 05, 07 and 10 and the OBS README. No `verification/` fixture refers to the old name, so none changed.
- **Regression:** a new `sb-vst3-host` contract check that ParamID 100 is titled "Output vector". `test_receiver_log` now expects the `vector ` prefix. `send_m3b-duplicate` expects "Vector in use". `test_win_ipc` checks the new object names.
- **Removed from `out/` and `adapters/obs/build_x64`:** old-name build outputs, and the test-driver tree (rebuilt by the trial under its new name).

#### Commands run (repo root) and outcomes

| Command | Exit | Result |
|---|---|---|
| `cmake --build --preset core-win-x64`, `ctest --preset core-win-x64` | 0 | 20/20 |
| `cmake --build --preset core-win-x64-asan`, `ctest --preset core-win-x64-asan -E clock_harness` | 0 | 18/18 |
| `cmake --build --preset ipc-win-x64`, `ctest --test-dir out/ipc -C RelWithDebInfo -LE long` | 0 | 55/55 (483 s) |
| `cmake --build out/send --config Release`, `ctest --test-dir out/send -C Release` | 0 | 11/11. Validator 47/0, reporting vendor Otitis Media and name Patient Zero. "Output vector" contract check passes |
| `cmake --preset windows-x64-local`, `cmake --build --preset windows-x64-local` (adapters/obs) | 0 | `patient-zero-obs.dll` |
| `pwsh tools/scripts/Invoke-ObsM3aTrial.ps1` | 0 | PASS on 33.0.3. Log shows `[patient-zero-obs] loaded (… source id patient_zero_audio_v1 …)` |
| `pwsh tools/scripts/Invoke-ObsM3aTrial.ps1 -HostRoot out/hosts/obs-33.1.0-beta1` | 0 | PASS |
| `pwsh tools/scripts/Invoke-M4Trial.ps1` (run 1) | 1 | FAIL: take 2's recording failed `audio_check.py` (bursts 9–12 arrived 14 ms early). The receiver logged one `timing_disc=1` at that moment: the worker woke more than 3 deadlines (≥ 30 ms) late, and docs/06 then discards the backlog and re-anchors. Take 1 passed; bit-exact monitor path and process max 224 µs in both takes |
| same (run 2) | 1 | FAIL: one SDK-host `process` call took 1092 µs in take 2 (limit 1 ms). Both recordings passed; `timing_disc=0` |
| same (run 3) | 0 | PASS: both takes, process max 768 µs, `timing_disc=0` |
| `pwsh tools/scripts/Invoke-M4Trial.ps1 -HostRoot out/hosts/obs-33.1.0-beta1` | 0 | PASS: both takes, process max 267 µs |

**Assessment of the two M4 failures.** Both are single scheduling stalls: about 30 ms in the OBS receiver thread, and 1.09 ms in the test host's own callback thread. During the runs, Cubase and OBS were closed and the CPU averaged about 10 % with background applications active. The rename changes only strings and names. The wait, catch-up and discontinuity code is the same as in the M6 trials, which passed. Not proven: whether the Session 10 receiver changes make the ≥ 30 ms stall more likely. One discontinuity in eight takes does not settle that. The checker and the thresholds are unchanged. **For the M7 soak:** count timing discontinuities per hour under ordinary desktop load. A 30 ms stall costs a 10–30 ms jump in the stream, and none in Cubase.

Logs: `out/rename/`, `out/m3a/trial-*-20261219-2333*`, `out/m4/trial-*-20261219-23*` (not in Git).

**For the user's manual setup.**
- **Cubase:** the system VST3 folder still holds the old `streambridge-send.vst3`. Delete it, then copy `out\send\VST3\Release\patient-zero.vst3` in its place; never keep both, because they share class IDs. The scratch Cubase project keeps its output vector, because the FUIDs are unchanged.
- **OBS:** the isolated OBS copy `out/m3a/host-obs-33.0.3` was refreshed by the trial and now holds Patient Zero, with a "Patient Zero A" source in `SBM3a`.
- **Compatibility:** old and new builds cannot see each other.

**Next.** M7 as before.

### Session 13 · 20 December 2026 · Specimen VST3 editor (R4)

**Commit.** The Specimen editor commit, on top of `d24b446` (R3 rename), branch `m7-qualification`. **Intended outcome.** Implement the owner's chosen "Specimen" design as the sender's editor. This was asked for before M7 qualification, so decision [R4](../docs/01-product.md#decision-log--revisions) was recorded first; it revises D7 for the sender only.

#### Changes

- **New:** `adapters/vst3/source/editor_model.{hpp,cpp}`. Plain C++ with no Steinberg headers: the status table in ParamID 102 order (label, message, colour, pulse, tag), palettes, two layouts (720×420 and 480×300), hit-testing and arrow-key navigation.
- **New:** `adapters/vst3/source/editor.{hpp,cpp}`. A VSTGUI 4.15.1 editor (`vstgui4` 5db27225) built in code, with one custom-drawn view:
  - It polls ParamIDs 100–102 on a 33 ms UI timer and edits 100 and 101 with begin/perform/endEdit.
  - It is resizable and snaps to the two sizes. It supports `IPlugViewContentScaleSupport` through frame zoom.
  - Palette: light or dark from the Windows app theme (a read-only `AppsUseLightTheme` read). The status dot pulses unless Windows animation effects are off.
  - Arrow keys move the selection when the editor has focus. Fonts are Segoe UI and Consolas.
- **Changed:** `Controller::createView` returns the editor; the controller remembers the last editor size in memory (not saved). `SMTG_ENABLE_VSTGUI_SUPPORT` is ON; the plug-in links `vstgui_support`; VSTGUI headers are `/external:W0`.
- **Unchanged:** `process`, `setProcessing`, the worker, IPC, the `SBST` state, both FUIDs and ParamIDs 100–102.
- **Tests:**
  - New `test_editor_model` (10 cases, CTest label `unit;R4`).
  - Nine new `sb-vst3-host --checks` contract checks: unknown view type rejected; editor created at 720×420; HWND and resizable; size snapping; content scale 1.5 → 1080×630; attach to an off-screen non-activating tool window, draw, resize to compact, detach; a reopened editor keeps its size.
  - New optional `--editor-snapshot DIR`, which writes `editor-large.bmp` and `editor-compact.bmp` with `PrintWindow(PW_RENDERFULLCONTENT)`.
- **Docs:** 01 (R4, D7 note), 04 (editor rule), 07 (VSTGUI enabled; BSD-3-Clause notice; fonts), 10 (operator step).

#### Commands run (repo root) and outcomes

| Command | Exit | Result |
|---|---|---|
| `cmake -S adapters/vst3 -B out/send -G "Visual Studio 17 2022" -A x64` | 0 | VSTGUI enabled |
| `cmake --build out/send --config Release --parallel` (first try) | 1 | C4100 and similar /W4 warnings in VSTGUI headers became errors under /WX; fixed by marking them external |
| same, after the fix | 0 | Post-build validator: 47 passed, 0 failed |
| `ctest --test-dir out/send -C Release -R test_editor_model` | 0 | 10/10 cases |
| `out/send/bin/Release/sb-vst3-host.exe --plugin out/send/VST3/Release/patient-zero.vst3 --route A --seconds 1 --checks --editor-snapshot out/editor/snap` | 0 | 34 checks passed, 0 failed; process max 2 µs. Snapshots match the design boards (light palette; Segoe UI and Consolas) |
| `ctest --test-dir out/send -C Release --output-on-failure` | 0 | 12/12: validator, extensive validator, `test_editor_model` and the nine M3b scenarios (`send_m3b-basic` runs the new editor checks too) |

Not re-run: the core and ipc presets (no change outside `adapters/vst3` and `tools/vst3host`), the OBS trials and the M4 drill.

Logs and snapshots: `out/editor/` (not in Git).

#### Not covered

- The editor in Cubase 16: opening, resizing, HiDPI scaling, the status display while live, keyboard focus and the host's own key handling. A manual check is needed.
- The dark palette (the test machine's Windows theme was light), and the pulse animation as seen on screen.
- Screen readers: VSTGUI exposes no UI Automation for a custom view. The host's generic parameter list stays the accessible path.
- The design's Inter and IBM Plex Mono fonts. Bundling them needs the font files and OFL notices.
- Capture-path qualification (M7) is still open, and R4 does not change it.

**Next.** Install `out/send/VST3/Release/patient-zero.vst3` by hand (replacing the earlier copy, with Cubase closed) and check the editor in Cubase. Then M7 as before.

### Session 14 · 20 December 2026 · M7 qualify and package (harness level)

**Commits.** `d24b446` (R3 rename, committed this session from rename-only hunks), then `dc164c2` (R4 editor, by the design agent), then `58327e1` (M7 tooling), then this session's records commit. All are on local branch `m7-qualification`. No remote is configured, so nothing was pushed. **Intended outcome.** Run every M7 gate that does not need Cubase, stage the release, and prepare the Cubase gates for the operator. Owner's choices: Cubase gates prepared and marked PENDING; a 2-hour-plus soak; a stable-only staged ZIP (OBS 33.0.3, unsigned, no installer); the 33.1.0 beta listed as harness-tested only.

#### Changes

- `tools/probes/obs-m3a-driver/driver-main.c`: soak mode (`SB_DRV_MODE=soak`). It adds a private colour canvas, x264/AAC/MKV encoding, and a per-second CSV trace with counters, queue, ppm, lateness, CPU, memory, handles, threads, and lagged and dropped frames. It also adds a time-critical 1 ms waitable-timer **stall probe** (diagnostic only; no global timer change) and an attribution line that links re-anchors to machine stalls.
- `tools/vst3host/sb_vst3_host.cpp`: a per-call cost histogram (p50/p99/p99.9), QPC probe overhead, and **thread-cycle busy time** (`QueryThreadCycleTime`). The new busy time separates pre-emption of the harness thread from work done inside `process()`.
- `tools/ipc/sb_publish.cpp`: test-only `--poke OFF:WIDTH:VAL` header mutation after creation (T22 fixtures).
- New scripts in `tools/scripts/`: `Invoke-T20Soak.ps1`, `Invoke-T19Cost.ps1`, `Invoke-T22Upgrade.ps1` and `New-ReleaseStage.ps1` (an isolated clean worktree build, a staged ZIP, the source ZIP, a local-only symbols ZIP, notices, `BUILD-RECORD.json` and checksums).
- New docs: `docs/release/INSTALL.md` and `docs/release/RELEASE-NOTES.md` (populated from measured data), plus `records/m7-operator-runbook.md` and `records/m7-trials.md`.
- Product source is unchanged by M7. No interop, ID, state or fixture change.

#### Commands run (worktree on `m7-qualification`) and outcomes

| Command | Exit | Result |
|---|---|---|
| `ctest --preset core-win-x64` (at `d24b446`) | 0 | 20/20 |
| `cmake -S adapters/vst3 -B out/send …`; `cmake --build out/send --config Release --parallel`; `ctest --test-dir out/send -C Release` (at `dc164c2` + tooling) | 0 | Validator 47/0; 12/12 |
| `pwsh tools/scripts/Invoke-ObsM3aTrial.ps1` (33.0.3, first run after the Session 10 receiver changes) | 0 | PASS |
| `pwsh tools/scripts/Invoke-T20Soak.ps1` (2 h, 48k/128, run 1, `d24b446` sender) | 1 | **FAIL**: 5 re-anchors during OBS audio-thread stalls, 1 suspected starvation with a 5 ms pad, 256 wall-clock `process()` calls over 1 ms |
| `pwsh tools/scripts/New-ReleaseStage.ps1 -Revision 58327e1` | 0 | Clean build; validator 47/0 and 2/2 validator tests; dependency checks passed; ZIPs and checksums in `out/release/` |
| `pwsh tools/scripts/Invoke-T22Upgrade.ps1 …` (33.0.3), first and second attempts | 1, 1 | Script oracle errors for fixture cases 5–6 (see trial record); fixed |
| same, third attempt (33.0.3), then 33.1.0-beta1 | 0, 0 | **PASS** on both hosts |
| `Invoke-T20Soak.ps1` (2 h, run 2, editor build, stall probe) | 1 | Receiver **PASS** (no faults, no re-anchors, worst machine stall 15.3 ms). Failed only the old wall-clock 1 ms `process()` gate (202 calls) |
| `Invoke-T20Soak.ps1 -Seconds 900 -Rate R -Block B` for 44.1k/128, 96k/128, 48k/64, 48k/256, 48k/512 | 0 ×5 | **PASS**. Every wall-clock call over 1 ms was busy for ≤ 19 µs (pre-empted); busy max 31 µs |
| `pwsh tools/scripts/Invoke-T19Cost.ps1` | 0 | **PASS** (harness). Worst p99.9 0.56 % of the block period; bit-exact in all 16 runs |
| `Invoke-ObsM3aTrial.ps1` and `Invoke-M4Trial.ps1` on 33.0.3 and 33.1.0-beta1 | 0 ×4 | PASS |
| `ctest --test-dir out/ipc -C RelWithDebInfo -LE long` | 8 | 53/55: `ipc_m3a-publisher-restart` and `ipc_m5-rates` failed. The run started right after the beta M4 trial; the failure output was lost when re-runs overwrote it |
| same, re-run; then those two with `--repeat until-fail:5` | 0, 0 | 55/55; 5/5 each. Not reproduced |

Gate change (stated, not silent): the T20 script's sender check now gates on **busy** time (thread cycles) under 1 ms and reports wall-clock pre-emptions next to it. The old wall-clock check was my own addition, carried over from M4; docs/09 T20 does not define it. On a normal-priority harness thread it measures Windows scheduling, not the plug-in.

Evidence: `out/m7/` and `out/release/` (not in Git; MKV recordings are about 5.3 GB per 2 h, synthetic).

#### Not covered / PENDING

- Every Cubase gate in the runbook. A real interface clock for T20. T21. The `%ProgramData%` install. The editor in Cubase.
- T22 fixture cases 5–6 never reached a live receiver; they are covered by core fixture tests only.
- Run 1's re-anchors are attributed to machine-wide stalls by correlation only.
- The intermittent ipc failure above.

**Next.** Operator: follow `records/m7-operator-runbook.md` with the staged package. Engineering: if a re-anchor appears again with the stall probe quiet, reproduce it with `Invoke-T20Soak.ps1` and add a fault-injection test. Re-run the ipc suite several times after an OBS trial to try to reproduce the intermittent failure.

### Session 15 · 20 December 2026 · OBS at 44.1 kHz (R5); IDE check; first push

**Intended outcome.** Confirm the checkout after the owner opened it in an IDE. Push to the new remote. Let the OBS source work when OBS runs at 44.1 kHz, the owner's usual setting; until now it showed FORMAT and stayed silent.

#### Changes

- **Decision [R5](../docs/01-product.md#decision-log--revisions)**, recorded before the change. The receiver keeps its 48 kHz grid (D5) and keeps submitting 48 kHz stereo. The FORMAT gate now accepts a 44 100 or 48 000 Hz stereo OBS mix, and libobs resamples per source.
- `core/include/sb/playout.hpp`: `rx::host_mix_supported(hz, channels)`. `platform/win/src/receiver.cpp`: the gate uses it. The FORMAT text reads "Set OBS to 44.1 or 48 kHz stereo"; the diagnostics show "OBS mix … kHz".
- Tests: `test_playout` `host_mix_rate_gate`. The ipc scenario `m3a-format` now covers both cases: 32 kHz stays FORMAT with no attach, and 44.1 kHz goes LIVE with an exact counter.
- Tooling:
  - `driver-main.c`: tone analysis, silence and continuity checks use the OBS mix rate (`SB_DRV_MIX_HZ` sets the expected rate).
  - `Invoke-ObsM3aTrial.ps1` and `Invoke-M4Trial.ps1`: `-MixRate 44100|48000`, written to the isolated profile's `basic.ini`.
  - Recordings made at 44.1 kHz are converted to 48 kHz with the pinned obs-deps `ffmpeg.exe` before `audio_check.py` (the oracle is unchanged and reads 48 kHz only).
  - The M4 sender check now gates on busy time (thread cycles), as T20 does since Session 14.
- `tests/win/test_receiver_log.cpp`: waits for each route flip to be seen instead of a fixed 3 ms sleep. With the IDE open the system timer ran at 1 ms, so the test failed every time (flips outran the 10 ms tick); it passed before only because sleeps lasted 15.6 ms. This is a test fix, not a product change.
- Docs: 01 (R5), 05 (format rule and status text), 10, release INSTALL and RELEASE-NOTES. `.gitignore`: `.idea` (added by the IDE).

#### Commands run (repo root) and outcomes

| Command | Exit | Result |
|---|---|---|
| `git status` after the IDE opened the project | 0 | Only `.gitignore` changed (`.idea`); `cmake-build-debug/` and `.idea/` are ignored |
| `pwsh tools/scripts/Test-Dependencies.ps1` | 0 | All checks passed |
| `ctest --preset core-win-x64` | 8 | 19/20: `test_receiver_log` (timer resolution, see above); consistent across 10 repeats |
| same after the test fix and R5 | 0 | 20/20, including `host_mix_rate_gate`; the log test passed 5/5 on repeat |
| `git push -u origin main`, `git push -u origin m7-qualification` | 0 | First push; a scan of tracked files found no machine paths or personal data |
| `Invoke-IpcScenario.ps1 -Scenario m3a-format` | 0 | PASS: 32 kHz FORMAT and no attach; 44.1 kHz LIVE with the counter exact and every block 480 frames |
| `ctest --test-dir out/ipc -C RelWithDebInfo -LE long` | 0 | 55/55 |
| `Invoke-ObsM3aTrial.ps1 -MixRate 44100` (33.0.3, 33.1.0-beta1) | 0, 0 | PASS. Mix is 44 100 Hz. Senders at 48, 44.1 and 96 kHz: levels within 0.001 dB, other tone −106 dBc, no zero runs. The OBS recording (44.1 kHz WAV) passes `audio_check.py` after conversion (12/12, max spacing error 1 ms) |
| `Invoke-M4Trial.ps1 -MixRate 44100` (33.0.3), first run | 1 | Only the old wall-clock gate: one `process()` call at 4.5 ms (pre-emption) |
| same after the busy-time gate and an `out/send` rebuild | 0 | PASS. Busy max 27 µs; recordings pass |
| `Invoke-M4Trial.ps1 -MixRate 44100` (33.1.0-beta1), first run | 1 | Take 1 failed `audio_check.py`: markers ran 5 ms short over 11 s (the controller was at +500 ppm). A LIVE→PRIME→LIVE re-prime (gaps 0) came 5 s after the beta's launch-time VST3 scan (43 plug-ins, 10.4 s) and overlapped the driver's settle window; `submit_max` was 38.9 ms. Take 2 passed |
| same, two more runs at 44.1 kHz and one at 48 kHz (beta) | 0 ×3 | PASS. All six takes pass `audio_check.py` with max spacing error 0–1 ms; no re-prime |
| `Invoke-ObsM3aTrial.ps1`, `Invoke-M4Trial.ps1` at 48 kHz (33.0.3) | 0, 0 | PASS (no regression) |

Evidence: `out/m3a/trial-*-mix44100-*`, `out/m4/trial-*-mix44100-*` (not in Git).

#### Not covered

- A 44.1 kHz OBS in a long soak (T20 ran with a 48 kHz mix) and with Cubase. The owner's own Cubase → OBS session ran before R5 with OBS switched to 48 kHz.
- Quality of the second conversion in libobs (FFmpeg swresample) was not measured beyond tone levels, leakage and marker timing.
- The beta re-prime during its VST3 scan: seen once in 8 takes and attributed to launch load, not reproduced. The scan reads the user's real VST3 folders (read-only) and fails to write its cache in the isolated profile.

**Owner check (after the commit).** The owner installed the R5 `patient-zero-obs.dll` into `%ProgramData%\obs-studio\plugins\patient-zero-obs` (the VST3 from the 0.1.0 stage was already installed; its code is unchanged) and set OBS to 44.1 kHz. Cubase 16 at 44.1 kHz → OBS properties: LIVE, "Sender 44.1 kHz, OBS mix 44.1 kHz", depth 1920..2349 frames, correction +0.0 ppm, lateness p99 0.8 ms / max 1.6 ms, gaps, IPC drops, stale, starvations, overruns, reconnects and timing resets all 0. This is a short by-eye check, not a measured T09–T11 run. It also shows OBS loading the module from the documented `%ProgramData%` layout (until now tested only in portable mode).

**Next.** Owner: the measured Cubase gates in the runbook, at 44.1 kHz too if that is the working setting. Engineering: a 15-minute `Invoke-T20Soak.ps1` with a 44.1 kHz mix once the soak script gains `-MixRate`.

### Session 16 · 20 December 2026 · Transport-follow design (R6, proposed)

**Intended outcome.** Owner question: can OBS start and stop recording with the Cubase transport, for music videos that combine a visualizer window with Patient Zero audio? This session wrote a design only. No code, build or test changed.

#### Changes

- New [12 · Transport follow](../docs/12-transport-follow.md): protocol 1.1 transport words (header 88/96), the sender reads `kPlaying` in `process` with two atomic stores, the receiver snapshot and the `patient_zero_transport` proc, the `follow_transport` source setting (default off), the optional `patient-zero-follow` companion module using `obs-frontend-api`, the core `sb::TransportFollow` state machine, tests and open questions.
- [01](../docs/01-product.md#decision-log--revisions): row **R6, PROPOSED**. It amends "Future changes" on automatic recording, so it needs the owner's acceptance before any interop change.
- [08](../docs/08-delivery.md): stub milestone **M8 · Transport follow (proposed)**, after M7. README reading map links chapter 12.

#### Commands run

None beyond reading the repository. Nothing was built or tested.

**Owner decision (same day).** R6 accepted as written. The 01 "Future changes" rule now carries the R6 amendment. Chapter 12 and M8 are marked accepted, not built.

**Next.** M8 waits for M7 qualification unless the owner overrides. First M8 step: `sb::TransportFollow` with `test_transport_follow` (portable, no hosts).

### Session 17 · 20 December 2026 · Install, rollback and uninstall script (M7 packaging)

**Intended outcome.** Owner choice: an install script instead of a GUI installer. One script that installs both halves in the documented places, refuses unsafe states, keeps the previous version and can undo itself, packaged with the release.

#### Changes

- New `tools/release/Setup-PatientZero.ps1` (Windows PowerShell 5.1 compatible) with `-Action Install|Restore|Uninstall`, plus `Install.cmd`, `Restore.cmd` and `Uninstall.cmd` wrappers (`.gitattributes`: `*.cmd` keeps CRLF). Install verifies the files against `SHA256SUMS.txt`, refuses while Cubase, Nuendo, OBS or the OBS VST3 scanner runs, and finds other copies (`patient-zero.vst3`, `streambridge-send.vst3`, `patient-zero-obs`, `streambridge-obs`, either DLL) in the VST3 and OBS folders. It moves those aside only on approval. It backs up the installed version to `%LOCALAPPDATA%\PatientZero\backup\<time>-install` (outside every scanned folder), copies through a `.pz-partial` sibling and a rename, checks the copied hashes, rolls back on failure and writes `%LOCALAPPDATA%\PatientZero\installed.json`. It deletes only paths whose leaf is one of the product names. A folder that needs administrator rights causes one UAC relaunch of the same script with the already resolved per-user paths. It supports `-PortableObs`, `-SkipVst3`, `-SkipObs`, `-DryRun` and `-NoElevate`.
- New `tests/release/Test-SetupPatientZero.ps1`: 13 isolated cases (dry run, fresh install, upgrade with backup, restore, old copies blocked, old copies moved and restored, damaged package, running host via a renamed `cmd.exe` as `obs64.exe`, unwritable target with `-NoElevate`, tampered backup record, uninstall leaves unrelated plug-ins, repeat uninstall, portable layout). Every path is under `out\test-setup-*`.
- `tools/scripts/New-ReleaseStage.ps1` stages the script and wrappers at the package root, so `SHA256SUMS.txt` covers them. `docs/release/INSTALL.md` leads with the script and keeps the manual steps. `RELEASE-NOTES.md` lists it under known issues and limits.

#### Commands run

- `pwsh tests/release/Test-SetupPatientZero.ps1 -Shell powershell.exe` and `-Shell pwsh`: **PASS** (13 cases each).
- The same with `-Package out\m7\wt\out\release\patient-zero-0.1.0-win-x64` (the real staged pre-R5 package, layout and checksums only): **PASS**.

#### Found and fixed during the tests

- The first upgrade run failed: renaming the freshly copied OBS module folder returned "access denied", most likely because an antivirus scan held the new DLL open. The rollback hit the same lock. Rename, delete and file copy now retry for up to about 10 s, and a `.pz-partial` folder is always removed on failure.
- With `-SkipObs` the old-copy search still read the real `%ProgramData%` OBS plug-in folder. It was read only and nothing changed. The search now covers only the halves being installed, and the test passes isolated scan folders for both.

#### Not covered

- The UAC relaunch and the interactive y/N prompt have not been run. The first real install by the owner covers both.
- The staged ZIP in `out/m7/wt/out/release` predates R5 and this script. A new stage from the current commit is needed before distribution.

**Next.** Re-stage from this commit with `pwsh tools/scripts/New-ReleaseStage.ps1`, run the setup tests against it with `-Package`, then the owner installs with `Install.cmd`. That run replaces the hand-copied files.

### Session 18 · 20 December 2026 · Owner reports the M7 Cubase gates passed

**Intended outcome.** Record the operator gates from the [M7 runbook](m7-operator-runbook.md).

**Owner report.** "All my M7 tests passed": T09, T10, T11, T19 (Cubase), T20 (primary configuration, real interface clock), T21 and the editor in Cubase, run on the owner's machine with Cubase and OBS at 44.1 kHz (Sessions 15 and 18). The `%ProgramData%` OBS install was already confirmed in Session 15.

**What the record holds.** The owner's PASS for each gate, nothing more. No trial-template copy, sender trace (`patient-zero-<pid>.jsonl`), `audio_check.py` output, Audio Performance readings, T20 half-hourly readings (correction ppm, buffered ms, faults) or T21 Δ values have been handed over. None are in the repository or in the runbook's example trace folder. So M7 is closed on the owner's observation: the delivery plan's "observed green", but not yet with measured data. The release notes say the same.

**Still open (not M7 exit criteria).**
- The figures above, especially T21's calibrated Sync Offset and T20's steady correction against the interface clock. Both belong in the release notes.
- The release ZIP must be restaged from the current commit (it predates R5 and the setup script).
- The OBS 33.1.0 beta stays harness-tested only. The intermittent ipc failure and the beta re-prime during its VST3 scan remain unexplained.

**Next.** Restage the release, then M8 (R6 transport follow), starting with `sb::TransportFollow` and its tests.

### Session 19 · 20 December 2026 · Release restaged from c4d1487; first real install with the script

**Stage.** `pwsh tools/scripts/New-ReleaseStage.ps1` (clean worktree of `c4d1487`): exit 0. Validator 2/2 passed. The package holds 20 checksummed files, including `Setup-PatientZero.ps1` and the three `.cmd` wrappers (CRLF kept). The OBS DLL contains the R5 FORMAT text. ZIP sha256 `0a2e9270…`, source ZIP `a51a5a28…`. The sender sources are unchanged since the earlier stage, but the VST3 binary hash differs (`70E402CE…` against `315B1454…`): the builds are not byte-reproducible.

**Checks.** `tests/release/Test-SetupPatientZero.ps1 -Package out\release\patient-zero-0.1.0-win-x64`: PASS (13 cases).

**Install on the owner's PC** (owner request, Cubase and OBS closed): first `Setup-PatientZero.ps1 -DryRun -NonInteractive`, then the same without `-DryRun`, both from the staged folder with Windows PowerShell 5.1. Exit 0. No other copies were found. The previous hand-copied pair (VST3 `315B1454…`, OBS DLL `F58744B7…`) was moved to `%LOCALAPPDATA%\PatientZero\backup\<time>-install`. The installed hashes match the package (VST3 `70E402CE…`, OBS `2A4FDF42…`). `installed.json` records 0.1.0 at `c4d1487`. No UAC prompt appeared: on this machine the existing `%ProgramData%\obs-studio\plugins\patient-zero-obs` folder is writable by the owner's account. The elevated relaunch therefore remains untested.

**Next.** The owner opens Cubase (rescan) and OBS and confirms LIVE. `Restore.cmd` in the staged folder returns to the previous pair.

### Session 20 · 20 December 2026 · M8 transport follow built (R6), host trials pending

**Base.** `1c09c9d` on `m7-qualification`. The owner reported M7 complete and asked for M8. Target: Windows x64, VS 2022, libobs 31.1.1 headers, VST3 SDK as pinned.

**Intended outcome.** Build [12 · Transport follow](../docs/12-transport-follow.md) in its stated order, with regression tests at each step, up to and including the companion DLL.

**Changes.**
- Core: `sb/transport_follow.hpp/.cpp`. `TransportReader` turns header words 88/96 into {unknown, stopped, playing} plus count and age. It covers 250 ms staleness, malformed bits, count regression and the 20 ms future skew. `TransportFollow` is the state machine. Protocol 1.1 (`protocol.hpp/.cpp`): `kMinor` 1, readers accept 0..1, `HeaderMetadata::minor` (last field), transport offsets and helpers, `snapshot_transport`. Sender (`sender.hpp`): `TransportIn` and the `SenderShared::transport_state/transport_qpc` atomics. Only realtime calls with a route selected write them, and they share the call's single QPC sample with capture.
- Win32: `WriterEndpoint::set_transport`. The sender worker copies the atomics each wake, rebasing the count per generation. `ReceiverEngine` publishes the transport snapshot per tick (`RxSnapshot::transport*`, `transport_text`, "Transport:" in the details).
- VST3: `processContextRequirements.needTransportState()`, plus `kPlaying` from `ProcessData::processContext` (null means unknown).
- OBS source: `follow_transport` setting (default false), `patient_zero_transport` proc, and a transport line in the status. The checkbox is greyed out with a hint unless the global proc `patient_zero_follow_present` answers. The module still imports only `obs.dll` and the system/VC runtimes (dumpbin).
- New `patient-zero-follow.dll` (adapters/obs, separate target, `SB_BUILD_FOLLOW`). It is the only binary that imports `obs-frontend-api.dll`. It uses weak source refs, a tick callback, frontend events, and UI-queued start/stop. With two active followers it does nothing (fail closed).
- Tools: `--transport "play@2s,stop@6s,none@7s"` in `sb-publish` and `sb-vst3-host`. `sb-receive` prints transport lines with the observation QPC. The host gained the contract check "IProcessContextRequirements -> kNeedTransportState".
- Tests:
  - New `test_transport_follow` (21 cases).
  - Sender transport cases in `test_sender` and `test_sender_worker` (per-generation count).
  - Transport toggles in `test_hotpath_alloc`.
  - IPC scenario `m8-transport`.
- Fixtures: 7 cases **appended** at 1.1 to `cases.json` as `patches` (playing, stopped, unknown, two malformed, 1.0 with words ignored, minor 2 → format). `wrap.bin` and cases 0–11 are byte-identical. The test now asserts the case-0 hash. `protocol_vectors.py` gained `transport()`.
- Expectations changed under R6 (not silently): `test_protocol_fuzz` now treats minor 1 as accepted and minor 2 as format, in both the oracle and the targeted list. `cpp_encoding_matches_frozen_wrap_bin` encodes with `minor = 0` explicitly.
- Docs: 03 (1.1 header rows, compatibility), 04, 05, 08 (M8 status), 10 (operator section, real-time export warning), 12 (implemented, not qualified; as-built rules for unconfirmed requests, scene switch, short tap), README.

**Commands run.**

| Command | Exit | Result |
|---|---|---|
| `python verification/protocol_vectors.py --write`, then without `--write` | 0 | 19 cases (12 at 1.0, 7 at 1.1) |
| `cmake --preset core-win-x64`, `cmake --build out/core --config RelWithDebInfo`, `ctest --test-dir out/core -C RelWithDebInfo` | 0 | 21/21. Hot-path audit with transport toggling: 0 allocations |
| `cmake --build out/send --config Release`, `ctest --test-dir out/send -C Release` | 0 | 12/12 including validator (first build failed: C4584, `AudioEffect` already implements `IProcessContextRequirements`; fixed by using its field) |
| `sb-vst3-host --plugin out/send/VST3/Release/patient-zero.vst3 --route H --seconds 7 --transport "play@1s,stop@3s,play@4s,stop@4.5s,none@5.5s"` with `sb-receive --route H --src` (route H checked absent first) | 0 | Every edge observed in order. Audio LIVE throughout. `checks_failed` 0 |
| `cmake --preset windows-x64-local`, `cmake --build --preset windows-x64-local` (adapters/obs) | 0 | `patient-zero-obs.dll` and `patient-zero-follow.dll` at /W4 /WX |
| Pre-M8 `out/ipc` `sb-receive` against the new `sb-publish` (test namespace) | 0 | **VERSION**, as designed. New reader against the old writer: LIVE, transport unknown |
| `cmake --preset ipc-win-x64`, build, `ctest --test-dir out/ipc -C RelWithDebInfo -LE long` | 0 | 57/57 incl. `ipc_m8-transport`: edges observed 5–35 ms after the publisher edge (bound 100 ms), one audio span, 0 malformed |

**Not run.** ASan tree; `t05-realtime` soak; the isolated OBS trial (companion + source + `sb-publish --transport`: recording count and durations, OBS start latency, manual recording untouched, two followers, unload ordering of queued UI tasks — 12 open question 4); the owner's Cubase trial (play/stop, record, cycle, locate, pre-roll, real-time/offline export, silence suspend, project close). The release stage and `Setup-PatientZero.ps1` do not yet package the companion.

**Next.** Isolated OBS trial with the companion in the portable host (extend `Invoke-ObsM3aTrial.ps1` or a new `Invoke-M8Trial.ps1`), then stage the companion in the release scripts, then the owner's Cubase trial.

### Session 20b · 20 December 2026 · M8 release staged and installed with the companion

**Changes.** `Setup-PatientZero.ps1 -Follow` (and `Install-WithFollow.cmd`) installs `patient-zero-follow` to `%ProgramData%\obs-studio\plugins\patient-zero-follow`, or to `obs-plugins\64bit` for a portable OBS. Without `-Follow`, an installed companion is neither replaced nor reported as another copy. Uninstall removes it. `New-ReleaseStage.ps1` stages it, records its imports in `BUILD-RECORD.json` and adds its PDB to the symbols ZIP. Setup test case 14 covers this.

**Commands run.**

| Command | Exit | Result |
|---|---|---|
| `tests/release/Test-SetupPatientZero.ps1 -Shell powershell.exe` and `-Shell pwsh` (synthetic packages) | 0 | PASS, 14 cases |
| `git commit` | 0 | `408a9b1` |
| `tools/scripts/New-ReleaseStage.ps1` | 0 | Clean build of `408a9b1`. Validator 2/2. The companion imports `obs.dll` and `obs-frontend-api.dll`; `patient-zero-obs.dll` does not import the frontend API |
| `Test-SetupPatientZero.ps1 -Package out\release\patient-zero-0.1.0-win-x64`, both shells | 0 | PASS |
| `Setup-PatientZero.ps1 -Action Install -Follow -DryRun`, then without `-DryRun` (owner's request, Cubase and OBS closed) | 0 | 7 files verified. VST3 bundle, OBS module and companion installed; installed hashes match the package. The previous pair (`1c09c9d`) is in the `%LOCALAPPDATA%\PatientZero\backup` install backup. No elevation was needed |

**Not run.** The OBS trial and the Cubase trial (Session 20). The companion has never been loaded by a real OBS yet.

**Next.** Owner: open OBS, check the log for `[patient-zero-follow]`, tick the follow box on one Patient Zero source, then play and stop in Cubase.

### Session 21 · 20 December 2026 · Owner smoke trial of M8 (play/stop PASS)

The owner tested the installed `408a9b1` release live and reported it works ("It's gamechanging!"). The branch was pushed first (`1c09c9d..3b8e521`). Record: [m8-trials](m8-trials.md), trial M8-O1, taken from the OBS 33.1.0-beta1 session log; the recording is not referenced.

- Companion loaded in a real OBS. One play/stop gave exactly one take. `Recording Start` came 107 ms after `follow: start requested`. Stop was requested at the 1.5 s hold and finished 0.6 s later. Vector A stayed LIVE with 0 gaps. No module warnings.
- Docs: 12 (status and title), 08 (Session 21 status), README row.
- Not run: the rest of the Cubase and OBS cases in 12 · Tests, and a measured edge-to-first-sample latency. OBS was still open, so unloading at exit is not observed.

**Next.** On the next session, the owner tries record, cycle, a manual recording and a real-time export, and closes OBS once with the box ticked. Claude reads the log for those.

### Session 21b · 20 December 2026 · CI fixed: pinned libsamplerate fetch

**Cause.** Every `windows-core` run had failed at the first configure since `sb-src` was added: `third_party/` is gitignored, so a CI checkout has no libsamplerate source (`converter/CMakeLists.txt` FATAL_ERROR). It built locally only because the workstation has the pinned clone.

**Changes.** `.github/workflows/windows-core.yml` gains a step before configure: it reads `dependencies.libsamplerate` from `cmake/dependencies.lock.json`, shallow-clones tag `0.2.2` with `core.autocrlf=true` (the locked `license_sha256` is of the CRLF `COPYING`), and fails unless the commit and the `COPYING` SHA-256 match the lock. No pins are copied into the workflow.

**Commands run.**

| Command | Exit | Result |
|---|---|---|
| Local check of the lock's commit and `COPYING` hash against `third_party/libsamplerate` | 0 | Both match |
| `git commit`, `git push` | 0 | `1d9f59f` |
| GitHub Actions `windows-core` run 50651036086 (windows-2022) | 0 | PASS in 7m40s. Fetch verified `c96f5e3`. RelWithDebInfo CTest 21/21, ASan CTest 20/20, fixtures unchanged |

**Not run.** `main` still has the failing run; it gets the fix only when this branch merges. The runner warns that `actions/checkout@v4` and `actions/setup-python@v5` target the deprecated Node.js 20.

**Next.** Unchanged from Session 21.

### Session 22 · 20 December 2026 · R7 OBS panel planned and accepted; canvas updated

**Changes.** New [13 · OBS panel](../docs/13-obs-panel.md): OBS cannot restyle a source's Properties dialog, so the Specimen UI becomes a Qt dock in a third optional DLL `patient-zero-panel`; `patient-zero-obs` is unchanged. R7 added to the decision log and accepted by the owner the same day; M9 added to 08; README row. Design canvas (step 0): the "OBS · panel dock (R7)" board gains the transport-follow strip (switch, Cubase transport, OBS recording readout, with a `follow` state prop); the native-properties board gains the follow checkbox and the "Transport:" status line; new board "OBS transport follow states" (9 states).

**Commands run.** None beyond `git diff --check` (docs only). No build or test was needed.

**Next.** M9 step 1: `sb::PanelModel` in `core/` with `test_panel_model` covering the 12 receiver states and the 9 follow states.

### Session 23 · 20 December 2026 · M9 OBS panel built; isolated trial PASS on 33.0.3 and 33.1.0-beta1

**Goal.** Build docs/13 steps 1–6: core view model, companion state proc, `patient-zero-panel` dock DLL, release staging and setup. Proof: unit tests, an import check, an isolated portable-OBS trial on both pinned hosts, and setup tests in both shells.

**Environment.** Windows 11 x64 (10.0.26300), VS 2022 (MSVC, generator "Visual Studio 17 2022"), libobs headers 31.1.1, obs-deps Qt6 2025-07-11 (Qt 6.8.3). Hosts: portable OBS 33.0.3 and 33.1.0-beta1 (runtime Qt 6.11.1). The owner's installed OBS 33.1.0 was not touched.

**Changes.** `core/include/sb/panel_model.hpp`, `core/src/panel_model.cpp`, `tests/unit/test_panel_model.cpp` (new); `sb::follow::TransportFollow` gained `in_unknown_hold()` and `stop_hold_left_ns()` (test `m9_hold_views_for_the_panel`); `adapters/obs/src/patient-zero-follow.cpp` publishes `patient_zero_follow_state`; `adapters/obs/src/patient-zero-panel.cpp` and its CMake target (new); `patient-zero-source.hpp` gained `SB_OBS_FOLLOW_STATE_PROC` and `SB_OBS_PANEL_DOCK_ID`; `tools/scripts/Invoke-M9PanelTrial.ps1` (new); `New-ReleaseStage.ps1` (stages the panel and fails if `patient-zero-obs.dll` imports Qt or `obs-frontend-api`); `Setup-PatientZero.ps1 -Panel`, `tools/release/Install-Full.cmd`, setup test case 15. Docs: 13 (status, as built), 05, 12 (isolated trial results), 08, 01 (R7), README, release INSTALL.md. Design canvas unchanged this session.

**Commands run.**

| Command | Exit | Result |
|---|---|---|
| `cmake --preset core-win-x64`; `cmake --build --preset core-win-x64`; `ctest --preset core-win-x64 -j 8` | 0 | 22/22 tests, including `test_panel_model` (20 cases) and `test_transport_follow` |
| `cmake --preset windows-x64-local`; `cmake --build --preset windows-x64-local` (adapters/obs) | 0 | `patient-zero-obs`, `-follow`, `-panel` built with /W4 /WX |
| `dumpbin /dependents` on the three DLLs | 0 | obs: obs.dll and CRT only; follow: + obs-frontend-api; panel: + obs-frontend-api, Qt6Core, Qt6Gui, Qt6Widgets |
| `tools/scripts/Invoke-M9PanelTrial.ps1 -HostRoot out\hosts\obs-33.0.3` | 0 | PASS 17/17 (before the "never manual" check was added) |
| `tools/scripts/Invoke-M9PanelTrial.ps1 -HostRoot out\hosts\obs-33.1.0-beta1` | 0 | PASS 18/18 (final) |
| `tests/release/Test-SetupPatientZero.ps1 -Shell powershell.exe` and `-Shell pwsh` | 0 | PASS, cases 1–15 |

**Trial findings, fixed and covered by tests.** (1) Between the companion's stop request and OBS's stop (~0.6 s) the panel showed the take as running again; it now shows REC · STOPPING. (2) On 33.1.0-beta1 OBS reported the new recording one companion tick before the companion marked it owned, so the panel showed "YOURS" for one poll; a recording with a pending start now counts as ours. (3) In a 300 px dock the readouts were clipped; they now stack below 520 px. The trial saves panel screenshots (`out/m9/trial-*/panel/view-*.png`, not in Git).

**Also measured for M8.** In the same trials the companion turned one scripted play/stop into exactly one recording. Start came 62–78 ms after the request and stop 0.59–0.60 s after it, across four runs. OBS closed cleanly with following on. These were the isolated M8 cases for recording count and unload at exit; manual recording and two followers are still not run.

**Not run.** The owner's trial (docs/13 step 7). A light OBS theme, HiDPI scaling, two sources (picker), a release stage from a commit (`New-ReleaseStage.ps1`). Fonts are not bundled and the dot does not pulse (docs/13 · As built).

**Next.** Commit, restage the release from that commit, then the owner installs with `Install-Full.cmd` and opens View → Docks → Patient Zero.

### Session 23b · 20 December 2026 · M9 release staged and installed with the companion and the panel

**Commands run.**

| Command | Exit | Result |
|---|---|---|
| `tools/scripts/New-ReleaseStage.ps1` | 0 | Clean build of `d6cb30e`. Validator 2/2. `patient-zero-obs.dll` imports neither Qt nor `obs-frontend-api` (now enforced); the panel imports Qt6Core/Gui/Widgets and `obs-frontend-api`. `Install-Full.cmd` staged |
| `Test-SetupPatientZero.ps1 -Package out\release\patient-zero-0.1.0-win-x64`, both shells | 0 | PASS |
| `Setup-PatientZero.ps1 -Action Install -Follow -Panel -DryRun`, then without `-DryRun` (owner's request; Cubase and OBS closed) | 0 | 8 package files verified. VST3 bundle and the three OBS modules installed; installed hashes match the package. The previous install (`408a9b1`) is in the `%LOCALAPPDATA%\PatientZero\backup` install backup. No elevation was needed |

**Not run.** The panel has not been opened in the owner's OBS yet (docs/13 step 7).

**Next.** Owner: start OBS, open View → Docks → Patient Zero, and check the log for `[patient-zero-panel] loaded`. Try vector changes, the follow switch, play/stop in Cubase, and closing OBS with the dock open. To go back, run `Restore.cmd`.

**Owner result (same day).** The owner tested the installed `d6cb30e` panel in their own OBS and reported "It's working". No log was read and no individual cases were recorded, so docs/13 step 7 (theme, HiDPI, two sources, close with the dock open) stays open until a trial record exists.

### Session 24 · 20 December 2026 · M8-O2 export finding; R8 split on replay built, isolated trial PASS

**Finding (M8-O2).** The owner's real-time export of cycle-marker ranges 10 and 11 made one video. From the OBS log, Cubase restarts the plug-in between ranges: the route reconnects, the transport reads unknown for about 1.1 s, and the owned take is held. Each range plays about 2.4 s longer than its WAV. The MKV block timestamps (no audio decode) show about 0.6 s of the take missing from the file, and NVENC keyframes at 0, 1.3, 2.0 and 8.3 s. M9 (Sessions 22–23b) had landed on the branch in between, so this entry was renumbered to 24.

**Changes (R8, owner: "Build it").**
- Core: `Action::split`, `Reason::split_replay` and `split_refused`, `FollowInput::split_on_replay`, `FollowSettings::min_split_ns` (2 s), `TransportFollow::on_split_result`. A split happens on a play after a stop or unknown during an owned take.
- Source: persisted `follow_split` with a checkbox and hint; the proc gains `out bool split`; locale strings.
- Companion: reads `split` from the controlling source and queues `ui_split` (`obs_frontend_recording_split_file`) on the UI thread; the result returns to the tick as an event.
- Tests: 7 new `test_transport_follow` cases (29 in all), and the new trial script `tools/scripts/Invoke-M8SplitTrial.ps1`.
- Docs: 01 (R8), 05, 10 (OBS setup: Advanced output, manual splitting, 1 s keyframes), 12 (split row, measurements, silence-suspend risk, start latency).

**Commands run.**

| Command | Exit | Result |
|---|---|---|
| `cmake --build out/core --config RelWithDebInfo`, `ctest --test-dir out/core -C RelWithDebInfo` | 0 | 22/22; `test_transport_follow` 29 cases |
| `cmake --build --preset windows-x64-local` (adapters/obs) | 0 | All three modules at /W4 /WX; `patient-zero-obs.dll` still imports only `obs.dll` among OBS DLLs |
| `Invoke-M8SplitTrial.ps1` (33.1.0-beta1), `-HostRoot out\hosts\obs-33.0.3`, `-NoObsSplit` | 0 | PASS ×3. The first `-NoObsSplit` run failed on the script's own expectation, which was corrected (see [m8-trials](m8-trials.md#m8-i1--split-on-replay-r8-isolated-portable-obs)) |

**Not run.** The owner's trial: a multi-range real-time export with splitting on and NVENC at 1 s keyframes. The VST3, IPC and release suites were not rerun, because none of their code changed. Not staged or installed. The M9 panel does not show the new option. Nothing is committed.

**Next.** Owner decides whether to stage and install; then the owner's export trial.

### Session 24b · 20 December 2026 · R8 release staged and installed

| Command | Exit | Result |
|---|---|---|
| `git commit` | 0 | `ce0bb90` (R8) |
| `tools/scripts/New-ReleaseStage.ps1` | 0 | Clean build of `ce0bb90`; validator 2/2; `patient-zero-obs.dll` imports only `obs.dll` among OBS DLLs; the staged locale has `FollowSplit` |
| `Test-SetupPatientZero.ps1 -Package out\release\patient-zero-0.1.0-win-x64`, both shells | 0 | PASS |
| `Setup-PatientZero.ps1 -Action Install -Follow -Panel -DryRun`, then without `-DryRun` (owner's request; Cubase and OBS closed) | 0 | 8 files verified. VST3 bundle, OBS module, companion and panel installed; installed hashes match the package. The previous install (`d6cb30e`) is in the `%LOCALAPPDATA%\PatientZero\backup` install backup |

**Next.** Owner: set OBS to Advanced output, manual file splitting and 1 s keyframes ([10](../docs/10-operations.md)). Tick **New file each time Cubase plays** and repeat the multi-range real-time export. Claude reads the log and the MKV timestamps.

### Session 25 · 20 December 2026 · Owner trial M8-O3: split on replay PASS

The owner repeated the two-range real-time export with R8 (`ce0bb90`) installed and splitting set up in OBS (Advanced output, manual splitting, NVENC `keyint: 30`), and got two video files. The owner confirmed Cubase pre-roll is on. Record: [m8-trials](m8-trials.md#m8-o3--multi-range-real-time-export-with-split-on-replay-owner).
- One split, 834 ms from request to new file. About 0.66 s at the start of the take was missing. The owner then gave the tempo: 225.25 BPM in 1/4, so the 16-bar pre-roll is 4.26 s. That does not match the ≈ 2.4 s of extra playing per range, so whether the losses fell before the music is **not verified** (the record is corrected). No sliver file from the unknown gaps. Audio LIVE throughout. The companion unloaded cleanly at OBS exit.
- Docs: 12 (M8-O3 result; pre-roll ≥ about 1.5 s with splitting), 10 (operator advice).
- Not run: audio decode of the files (no AAC decoder here); silence suspend; the rest of the 12 · Tests Cubase cases. Nothing is committed.

### Session 26 · 20 December 2026 · Dock gets the split switch; user docs for OBS settings

The owner asked for the R8 option in the OBS dock and proper user instructions for the OBS settings, then commit, push and install. Constraint from the owner: no test that takes screen focus, so no OBS trial was run.

**Changes.**
- `sb::panel`: `PanelInput::split_supported`, `split_on` and `obs_split_ready`; `PanelView::split_visible`, `split_enabled`, `split_on`, `split_note` and `split_note_tone`. 5 new `test_panel_model` cases (25 in all).
- Panel: a second switch, "New file each time Cubase plays", writes `follow_split`. It is hidden for a source from before R8 (no `split` output from the proc). The OBS profile check reads `Output/Mode`, `AdvOut/RecType`, `AdvOut/RecSplitFile` and `AdvOut/RecSplitFileType`, and an amber line shows when they are not set for manual splitting. The trial log line gains `split=…`, appended at the end.
- Docs: `docs/release/INSTALL.md` (new section with the OBS steps: Advanced output, Standard recording, split only manually, 1 s keyframes, including the "(Use stream encoder)" case, and Cubase pre-roll); `RELEASE-NOTES.md` (optional modules, qualification status); 10, 12 and 13 (as built).

**Commands run.**

| Command | Exit | Result |
|---|---|---|
| `cmake --build out/core --config RelWithDebInfo`, `ctest --test-dir out/core -C RelWithDebInfo` | 0 | 22/22; `test_panel_model` 25 cases |
| `cmake --build --preset windows-x64-local` (adapters/obs) | 0 | All three modules at /W4 /WX |
| Read the owner's OBS profile `basic.ini` (read-only) | – | `Mode=Advanced`, `RecType=Standard`, `RecSplitFile=true`, `RecSplitFileType=Manual`: the panel's check would read "ready" for the setup that split correctly in M8-O3 |

| `git commit`, `git push` | 0 | `5f84a6f`, `c45cb8e..5f84a6f` |
| `tools/scripts/New-ReleaseStage.ps1` | 0 | Clean build of `5f84a6f`; validator 2/2; the staged `INSTALL.md` has the split steps |
| `Test-SetupPatientZero.ps1 -Package …`, both shells | 0 | PASS |
| `Setup-PatientZero.ps1 -Action Install -Follow -Panel -DryRun`, then without `-DryRun` (Cubase and OBS closed) | 0 | 8 files verified; the installed VST3, OBS module, companion and panel match the package. The previous install (`ce0bb90`) is in the `20261220-133337-install` backup |

**Not run.** `Invoke-M9PanelTrial.ps1` and `Invoke-M8SplitTrial.ps1` open OBS windows (owner's constraint). The new switch's painting and the warning line have not been seen in OBS.

### Session 27 · 20 December 2026 · R9 / M10: OBS-wide recording settings and the dock list

The owner accepted R9 (master plan [15](../docs/15-r9-master-plan.md), dock plan [14](../docs/14-obs-dock-list.md)) and asked for it to be built, with no migration of the old per-source settings. The owner's constraint from Session 26 still applies: no OBS window trials. Working tree only: nothing committed, staged or installed (not asked).

**Changes.**
- Decision log: R9 row ([01](../docs/01-product.md)); milestone M10 ([08](../docs/08-delivery.md)).
- Core `sb::follow`: `ControllerChooser` (keep a known controller; else the first known candidate; else keep the current one or take the first; two known candidates disagreeing for more than 1 s fail closed) and `FollowInput::controller_epoch`, on which `TransportFollow` takes the new sender's transition count as its baseline instead of reading a count jump as a short take. The conflict log text now says the sources disagree. 10 new `test_transport_follow` cases (39 in all).
- Companion: follow and split live in OBS's user config (`[PatientZero] FollowTransport`, `FollowSplit`, default off), read at load and logged on the load line. New global procs `patient_zero_follow_settings_get` and `_set` (the set proc saves the config and logs `follow settings: …`). The state proc adds `out string controller`. The tick reads the Patient Zero sources in Program, sorts them by name and asks the chooser.
- Source: the two checkboxes, their atomics and defaults, and the `follow`/`split` outputs of `patient_zero_transport` are gone. When the companion is loaded, the properties show one line pointing to the dock. The locale replaces the four follow strings with `FollowInDock`. The key names are reserved in `patient-zero-source.hpp`.
- Installer: `-Follow` also installs the dock. Setup case 14 checks it, in the default and the portable layout.
- `sb::panel`: `SourceInput`/`RowView`/`make_row`, `GlobalInput`/`SettingsView`/`make_settings`, `FooterView`/`make_footer` and `ListView`/`make_list` replace `PanelInput`/`PanelView`/`make_view`. `test_panel_model`: 27 cases; the M9 words are unchanged except the conflict line ("SOURCES DISAGREE · NONE ACTS").
- Dock (Ledger): header with a 44 px gear (red dot while following) and a `Qt::Popup` popover (heading, the two switches, a help line), the count line, a scrolling list of `SourceRow`s reconciled by UUID (64 px painted header: letter box, elided name, status, chevron, "· FOLLOWED"; open body: message, nine vector buttons that wrap to two rows below 360 px, stats), and the CUBASE/OBS footer. One open row at a time; the first source in Program opens once. The trial hook keeps M9's `trial view:` fields and adds `help=` and `rows=[…]`.
- Trial scripts (not run): `Invoke-M9PanelTrial.ps1` clears `[PatientZero]` from the copied user.ini, checks `FollowTransport=true` there, that no per-source key is written, and that the row is marked followed. `Invoke-M8SplitTrial.ps1` writes `[PatientZero]` with both on and checks that the companion's load line reads them.
- Docs: 05, 10, 12 (the controller rule and the count rebase), 13 (pointer to 14), 14 and 15 (status, as built), `INSTALL.md` (the gear popover, "turn it on once after updating", the several-sources rule) and `RELEASE-NOTES.md`.

**Commands run.**

| Command | Exit | Result |
|---|---|---|
| `cmake --build out/core --config Release`, `ctest --test-dir out/core -C Release` | 0 | 22/22; `test_transport_follow` 39 cases, `test_panel_model` 27 cases |
| `cmake --build out/core --config Debug`, `ctest --test-dir out/core -C Debug` | 0 | 22/22 |
| `cmake --build --preset windows-x64-local` (adapters/obs) | 0 | All three modules at /W4 /WX, first try |
| `dumpbin /dependents` on the three DLLs | 0 | `patient-zero-obs`: obs.dll and system/CRT only (no Qt, no frontend API). Follow: + obs-frontend-api. Panel: + Qt6Core/Gui/Widgets |
| PowerShell parser on the two trial scripts, `Setup-PatientZero.ps1` and the setup test | 0 | No parse errors. The two `user.ini` regexes were tried on a sample |
| `Test-SetupPatientZero.ps1` (synthetic packages), pwsh and Windows PowerShell | 0 | PASS, including the new case 14 checks |

**Not run.**
- `Invoke-M9PanelTrial.ps1` and `Invoke-M8SplitTrial.ps1` open OBS windows (owner's constraint). Nothing of the new dock has been seen in OBS: the popover's placement, painting, HiDPI and light theme are unverified. The companion's user-config read and write, the chooser in OBS, and the controller UUID are verified only by unit tests and the build.
- `New-ReleaseStage.ps1` needs a committed revision; `Test-SetupPatientZero.ps1 -Package` and the install wait for it.

**Next.** On the owner's word: commit, then run `pwsh tools/scripts/Invoke-M9PanelTrial.ps1` and `pwsh tools/scripts/Invoke-M8SplitTrial.ps1` on both portable hosts while the screen is free, then stage and install. The owner trial adds two sources in Program, a scene switch mid-take, an export with split on, and follow switched off mid-take ([15 · Order and checks](../docs/15-r9-master-plan.md#order-and-checks)).

### Session 27b · 20 December 2026 · R9 release staged and installed

The owner asked to push and install. No OBS window trial was run (owner's constraint).

| Command | Exit | Result |
|---|---|---|
| `git push origin m7-qualification` | 0 | `fd77e73..db94345` |
| `tools/scripts/New-ReleaseStage.ps1` | 0 | Clean build of `db94345`; validator 2/2; the staged `INSTALL.md` has the gear-popover steps |
| `Test-SetupPatientZero.ps1 -Package …`, pwsh and Windows PowerShell | 0 | PASS |
| `Setup-PatientZero.ps1 -Action Install -Follow -Panel -DryRun`, then without `-DryRun` (Cubase and OBS closed) | 0 | 8 files verified. The installed OBS module, locale, companion, panel and the 4 VST3 bundle files match the package. Previous install backed up as `20261220-151254-install` |

**Not run.** `Invoke-M9PanelTrial.ps1` and `Invoke-M8SplitTrial.ps1` (OBS windows). The owner turns follow on once in the dock's gear popover: the old per-source tick is not carried over.

### Add an entry per implementation session

- Date, commit, milestone and intended outcome
- Files changed and decisions amended
- Commands run and exit status, artifacts and links to trials
- Checks passed, failed and unavailable, with the exact blocker
- First issue to address and next reproducible command
