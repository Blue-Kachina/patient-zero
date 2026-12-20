# 12 · Transport follow (implemented, basic play/stop qualified)

[Decision R6](01-product.md#decision-log--revisions) / [IPC](03-protocol.md) / [Sender](04-vst3.md) / [OBS source](05-obs.md)

**Status: implemented 2026-12-20 (Session 20). Owner smoke trial M8-O1 passed for play/stop in Cubase with OBS 33.1.0-beta1 ([m8-trials](../records/m8-trials.md)): recording started 107 ms after the request, and the first ~0.1–0.15 s of playback is not in the file. The other host cases are pending. Isolated OBS trial (Session 23, through the M9 panel trial): with a scripted `sb-publish --transport` on 33.0.3 and 33.1.0-beta1, one play/stop gave exactly one recording (across four runs, start 62–78 ms after the request, stop 0.59–0.60 s after it), and OBS closed cleanly with following switched on (companion unloaded, no crash report).** Core state machine, protocol 1.1, sender, receiver, source proc/setting and the companion DLL are built and covered by the tests below; the isolated OBS trial and the owner's Cubase trial have not run. It describes protocol 1.1 and an optional OBS companion module that start and stop an OBS recording with the Cubase transport. Per CLAUDE.md, no work starts before the M7 capture path is qualified unless the owner says otherwise (as with R4). R6 amends the "automatic recording" rule in [01 · Future changes](01-product.md#future-changes).

## The user's case

The owner runs a visualizer plug-in in Cubase with its own window. OBS captures that window as video and the Patient Zero source as audio. To make a music video they want OBS to **start recording when Cubase starts playing and stop when Cubase stops**, so each take is one file with its picture and sound already aligned by OBS.

## Goals and non-goals

| In | Out |
|---|---|
| Start an OBS recording on Cubase play or record, stop it on Cubase stop. | Streaming, replay buffer, virtual camera. The companion never calls them. |
| Opt-in per OBS source, default off, and only if the companion module is installed. | Scene switching, markers, chapter names, MIDI or timecode sync. |
| Optionally (R8), a new file each time Cubase plays again during a take, with OBS manual file splitting. | File names from Cubase markers (plug-ins do not receive marker names). |
| Never stop a recording the user started by hand. | Trimming the take to the exact downbeat (OBS start latency is measured and documented, not removed). |
| Keep the Cubase callback and monitor path exactly as they are. | Any change to sender latency, samples or the R5 gate on `kPlaying` (publishing still ignores the transport). |
| Core state machine testable without OBS or Cubase. | A pause-instead-of-stop mode (possible later, see [Open questions](#open-questions)). |

## Data path

```text
Cubase process()                    sender worker                 OBS source worker              companion (video tick)          OBS UI thread
  ProcessContext.state ── kPlaying ─▶ copies 2 atomics into ─▶ loads 2 header words per ─▶ calls patient_zero_transport ─▶ obs_frontend_recording_start/stop
  one QPC sample per realtime call    header 88 / 96 on wake       10 ms tick into atomics        proc, runs TransportFollow        via obs_queue_task(OBS_TASK_UI)
```

Every stage copies a small fixed value. Nothing new waits on anything else. Expected time from Cubase play to the start request is one sender worker wake, one 10 ms receiver tick and one video frame (about 30 ms or less in total). OBS's own encoder start (an estimated 100–500 ms, **to be measured**) dominates.

## Sender (VST3)

1. Implement `IProcessContextRequirements` and return `kNeedTransportState`. Hosts that ignore it may still provide the state. The class IDs, parameters and state bytes do not change.
2. In `process`, on every call with `processMode == kRealtime`:
   - `known = processContext != nullptr`, `playing = known && (state & kPlaying)`. Cubase also sets `kPlaying` while recording.
   - Take the block's QPC sample (already taken for eligible input; now taken for every realtime call with a route selected).
   - Store `transport_qpc` (release). If `(known, playing)` changed, increment the local 56-bit transition count and store `transport_word` (release). These are two lock-free 64-bit stores in `SenderShared`. No other work.
3. For `kPrefetch` and `kOffline` calls, leave the words unchanged. The OBS side treats modes other than eligible as **unknown** (below), so an offline export never starts a recording.
4. This touches only host-provided memory the block already reads, plus atomics. There are no new waits, locks, allocations, host notifications or logs ([04 block rules](04-vst3.md#block-rules)). Block rule 5 ("never gate on `kPlaying`") still holds: publication ignores the transport.

The worker copies both atomics into the mapping header on each wake and on each heartbeat (at least every 100 ms), using the interlocked stores of [03](03-protocol.md#publication-algorithm). Records flow even with the transport stopped, so the worker wakes every block in practice.

## Protocol 1.1

These are additions to the [03 header](03-protocol.md#mapping-layout). Everything else, including the record layout, names and magic, is unchanged.

| Offset | Bytes | Field | Writer |
|---|---|---|---|
| 10 | 2 | minor = **1** for a writer that fills the fields below | Init |
| 88 | 8 | **transport word** (atomic): bit 0 *known*, bit 1 *playing*, bits 2–7 zero, bits 8–63 a 56-bit transition count. The count starts at 0 per generation, increments on every change of (known, playing) and never wraps (retire the generation first, as with other counters). | Publisher |
| 96 | 8 | **transport QPC** (atomic): raw QPC of the last realtime `process` call that refreshed the word. 0 means never. | Publisher |
| 104–127 | 24 | reserved | — |

Compatibility:

- **New reader, 1.0 writer.** Accept minor 0 and 1. In 1.0 the bytes are zero, so the transport reads as *unknown*. Audio is unaffected.
- **1.0 reader, new writer.** It rejects minor 1 as it does today and shows **VERSION**. This is the documented behaviour for mismatched pairs. Install the pair together.
- **Malformed values.** Nonzero bits 2–7, *playing* without *known*, a transition count going backwards in one generation, or a QPC in the future beyond the existing skew allowance make the transport *unknown* and add to a diagnostic counter. They do not detach the audio. Transport is advisory, so a bad transport word must never cost audio.
- Not chosen: keeping minor 0. It would break "v1.0 writers keep reserved bytes zero". A new namespace/magic is not needed either, because the change does not break 1.0 readers silently.

New offline vectors are **appended** to `verification/vectors/cases.json` (1.1 header with transport playing, stopped, unknown and malformed). Existing 1.0 cases stay byte-identical and must still decode. `protocol_vectors.py` gains the decoder.

## OBS audio source (`patient-zero-obs`)

- The worker loads the two words on each tick it already runs while attached and LIVE, QUIET or MODE. It derives a snapshot `{state, count, age_ms}`. *state* is **unknown** if not attached, the run mode is not eligible (0), *known* is clear, the value is malformed or `age_ms > 250`. Otherwise it is **playing** or **stopped**. The worker stores the snapshot into source atomics. Stale age covers Cubase suspending a plug-in, a stall or a closed project.
- New proc on the existing handler: `void patient_zero_transport(out int state, out int count, out int age_ms)`. It reads atomics only and is safe from any thread. (R8 added `out bool split` and M8 had `out bool follow`; R9 removed both.)
- **Superseded by R9 ([15](15-r9-master-plan.md)):** follow and split are OBS-wide settings of the companion, stored in OBS's user config (`[PatientZero] FollowTransport`, `FollowSplit`) and set in the dock's gear popover. The two source settings below are no longer read; the history is kept for reference.
- M8 (retired): persisted source setting **`follow_transport`** (bool, default false). Absent in older scene collections reads as false (versioned decode: missing key means off). The property label is "Start and stop OBS recording with the Cubase transport". It is enabled only when the companion is loaded, detected through the global proc `patient_zero_follow_present`. Otherwise a hint says the companion is not installed.
- R8: the M9 dock showed the option as a second switch under the follow switch. Since R9 both switches sit in the dock's gear popover, which warns when OBS is not set up to split ([14](14-obs-dock-list.md)).
- R8 (retired by R9): persisted source setting **`follow_split`** (bool, default false; a missing key reads false). The label is "New file each time Cubase plays (needs manual file splitting in OBS)". It is greyed out without the companion, like `follow_transport`, and has effect only when `follow_transport` is on.
- The module still links neither Qt nor the frontend API ([05](05-obs.md#module-contract)). The source ID, the `route` setting and the status codes are unchanged. The properties status line adds "Transport: playing / stopped / unknown".

## OBS companion module (`patient-zero-follow`, optional)

A separate DLL, installed only by users who want it. It is the "separate opt-in product" that [01](01-product.md#future-changes) asks for. It links libobs and `obs-frontend-api` (C API, no Qt UI of its own).

| Hook | Does |
|---|---|
| `obs_module_load` | Registers global proc `patient_zero_follow_present` (R9: also `patient_zero_follow_settings_get` / `_set`, and reads `[PatientZero]` from the user config). Connects to the global `source_create` / `source_destroy` signals and keeps **weak** references to sources whose ID is `patient_zero_audio_v1`. Adds a frontend event callback and a tick callback. |
| Tick (video thread) | For the tracked sources, calls `patient_zero_transport`, picks the controlling source, feeds `sb::TransportFollow` and, for an action, queues `obs_frontend_recording_start()` or `_stop()` with `obs_queue_task(OBS_TASK_UI, …, false)`. |
| Frontend events (UI thread) | `RECORDING_STARTED`: owned if a start request is pending, otherwise not owned (the user started it). `RECORDING_STOPPED`: clear ownership. `EXIT`: stop acting. Results go into atomics read by the tick. |
| `obs_module_unload` | Remove callbacks, release weak references. No queued task may outlive the module (wait for the UI queue via a final synchronous no-op task from the unload path, if unload is not already on the UI thread; verify against the pinned libobs). |

**Controlling source (R9, replaces the M8 rule below).** With follow on, every Patient Zero source in Program is a candidate; the companion sorts them by name and gives them to `sb::follow::ControllerChooser`. It keeps the current controller while it stays a candidate with a known transport; otherwise it takes the first candidate with a known transport; with none known it keeps the current one (or takes the first). Two candidates with a known transport that disagree (one playing, one stopped) for more than 1 s set conflict: nothing acts and the log says "Patient Zero sources in Program disagree about the transport; doing nothing". With no candidate the transport reads unknown, so an owned take is held and stops after `unknown_timeout`. Each change of controller bumps an epoch, and `TransportFollow` takes the new sender's transition count as its baseline, so a count difference between two senders is never read as a short take. The companion's state proc reports the controller's UUID; the dock marks that row FOLLOWED.

**M8 rule (superseded).** Exactly one source with `follow_transport` on that is also active (in Program) controls recording. If two or more qualify, the companion does nothing and logs once that only one source may follow the transport (fail closed, as with duplicate senders). A source that is not active has released its route, so its transport is unknown. As built: when following sources exist but none is active (a scene switch mid-take), the companion treats the transport as unknown, so an owned take is held and stops after `unknown_timeout`. With no following source at all, ownership is dropped and the running recording is left alone.

**As built, beyond the table.** A start or stop that OBS does not confirm within 10 s clears the pending request: an unconfirmed start blocks restarts until Cubase is seen stopped (no retry storm), an unconfirmed stop may be requested again by the hold logic. Any recording stop that the companion did not request blocks restarts until Cubase is seen stopped. A recording already running when the companion loads is not owned. A play edge seen only through the count needs an increment of at least two while stopped, so a single unknown → stopped change is not a take.

**Log lines** go through `obs_log` from the tick (as the source does from `video_tick`). They are plain text with no project names or paths: "follow: start requested (Cubase playing)", "follow: stop requested (Cubase stopped for 1.5 s)", "follow: holding — transport unknown" and so on.

## Core state machine `sb::TransportFollow`

This is pure logic in `core/`, with no OS calls and no allocation, and is unit-tested without OBS. Input per tick: `now_ns`, the controlling source's snapshot (or none), `recording_active`, `owned`, `start_pending`, `stop_pending`, settings. Output: `none | start | stop`, plus a reason code.

| Situation | Action |
|---|---|
| Playing, not recording, nothing pending | **start**, set start pending. |
| Playing, recording (owned or not) | none. Cancel any running stop hold. |
| Stopped for `stop_hold` (default **1500 ms**) without interruption, recording **owned** | **stop**, set stop pending. |
| Stopped, recording not owned | none. A manual recording is never stopped. |
| Stopped, not recording | none. |
| Unknown | Hold: never start. Keep an owned recording running. If unknown lasts `unknown_timeout` (default **60 s**) while owned, **stop** and log the reason. |
| Start pending and Cubase stops before `RECORDING_STARTED` | Let the start finish, then apply the stop hold from the moment it starts. No overlapping requests. |
| Count advanced while stopped (stop → play → stop within one tick) | Treat as a play edge: start if not recording. A short tap of Play still makes a take. Covered by `min_take` below. |
| User stops an owned recording by hand while Cubase plays | Ownership clears. **Do not** restart until Cubase has been seen stopped once (no fight with the user). |
| Follow turned off (R9: the dock's switch; M8: `follow_transport`) while owned | Leave the recording running; ownership is dropped. |

| Cubase plays again during an owned take, after a stop hold or an unknown hold, with split on (R8; OBS-wide since R9) | **Split**: `obs_frontend_recording_split_file`, which starts a new file without stopping. Not if the current file is younger than `min_split` (2 s), and not for a play seen only through the count. If OBS refuses (manual splitting off), log once; the take continues in one file and later replays ask again. |

Settings, fixed for the first build and moved to properties only if needed: `stop_hold` 1500 ms (covers reverb tails and visualizer fade-out), `unknown_timeout` 60 s, `min_take` 0 (no minimum).

**Measured (M8-O2, [m8-trials](../records/m8-trials.md)):** in a real-time export of several cycle-marker ranges, Cubase restarts the plug-in's processing between ranges. The transport reads unknown for ≈ 1.1 s, not stopped, and each range plays ≈ 2.4 s longer than its exported WAV. The held take therefore covers the whole export queue in one file.

**Measured (R8, isolated trial `tools/scripts/Invoke-M8SplitTrial.ps1`, [m8-trials](../records/m8-trials.md)):**
- OBS cuts at the next keyframe: 0.37 s after the request on both splits with x264 and 1 s keyframes. With the owner's NVENC on automatic keyframes they arrived at 0, 1.3, 2.0 and then 8.3 s, so **set Keyframe Interval to 1 s** when splitting.
- **The first file of a take starts late.** The first 0.6 s (owner's NVENC) to 1.3 s (portable x264, first recording of the session) after `Recording Start` is not in the file. Later files after a split lose nothing.
- **Owner trial M8-O3 PASS:** a two-range real-time export with NVENC at 1 s keyframes and Cubase pre-roll gave two files. The cut came 0.83 s after the replay, and about 0.66 s at the start of the take was missing. Each range played ≈ 2.4 s beyond its WAV, against 4.26 s of pre-roll as set. Whether the losses fall before the music is not yet checked against the audio. The needed pre-roll follows from the start side only: the first-file start loss (0.66–1.3 s measured) and the cut lag (at most one keyframe interval, 1 s). It is unrelated to `stop_hold`. **Use Cubase pre-roll of at least about 1.5 s with splitting.**
- **Risk:** if Cubase suspends a silent plug-in during playback (open question 2), the unknown gap followed by playing reads as a replay, and with split on it starts a new file mid-song.

Cycle wrap, locate while playing and scrubbing keep `kPlaying` set in Cubase, so they cause no edge. **To be verified on Cubase 16**, see the trial below.

## Safety argument

- The Cubase monitor path is unchanged: no new work beyond reading `ProcessContext.state` and two atomic stores. Latency stays 0. Samples are untouched.
- A bad, stale or missing transport word only produces *unknown*, which never starts a recording and never detaches audio.
- The companion can only start or stop a **local** recording, using OBS's configured output settings. It cannot stream. Its opt-in lives in OBS (off by default; per source in M8, OBS-wide since R9) and it has to be installed separately. That is the condition under which R6 relaxes the "never start recording on its own" rule.
- Offline and prefetch export never start a recording. **A real-time export looks like playback and will start one.** This is documented in the operator guide, next to the existing advice to select Off before a private export.

## Tests

| Level | Test | Proves |
|---|---|---|
| Core unit | `test_transport_follow`: each row of the table above, plus start-pending stop, manual-start ownership, manual stop no-refight, unknown timeout, two followers fail closed (at the companion level), malformed word → unknown | State machine |
| Protocol | `protocol_vectors.py` and C++ decoder against the appended 1.1 vectors. A 1.0 vector still decodes with transport unknown. A 1.2 header is rejected | Byte contract, compatibility |
| Sender unit | `test_sender_worker`: playing/stopped/null context/non-realtime sequences produce the expected word and count. The RT audit harness confirms no allocation or locking in `process` with transport changes | Callback stays bounded |
| VST3 contract | `sb-vst3-host`: `IProcessContextRequirements` returns `kNeedTransportState`; null-test and latency checks unchanged; validator green | R1 unchanged |
| IPC scenario | `sb-publish --transport "play@2s,stop@6s,play@8s,stop@9s"` → `sb-receive` prints each transition with QPC latency. Old-reader run shows VERSION | End to end without hosts |
| OBS (isolated portable profile) | Companion plus source plus scripted `sb-publish`: count recordings and durations; measure delay from the transport edge to the first video frame and first audio sample in the file; manual recording not stopped; two followers → no action | Integration, start latency |
| Cubase (owner, trial template) | Play/stop, record, cycle, locate while playing, pre-roll, real-time and offline export, silence suspend on a quiet track, project close while recording | Live host behaviour |

No automated test writes to the real OBS profile or plug-in folders. OBS trials stage into the isolated portable copy as today.

## Open questions

1. **OBS start latency.** Measured on the owner's NVENC: about 0.6 s of the first take after `Recording Start` is not in the file (M8-O2 video: 18.03 s of frames for 18.60 s between Start and Stop). Measure it on the owner's encoder settings. If it regularly loses the first beat, document Cubase pre-roll as the remedy. A larger fix (recording continuously and cutting at the edges) is out of scope.
2. **Cubase silence suspend.** Does Cubase stop calling `process` during playback on a silent track? If it does, the transport turns *unknown*. That holds an owned recording, but a long silence could hit `unknown_timeout`. Measure it, and advise putting the sender on the stereo out.
3. **Pause instead of stop** (one file, many takes) is a possible setting later, using `obs_frontend_recording_pause`.
4. **Unload ordering** of queued UI tasks in the pinned libobs (31.1.1) and on OBS 33.x.

## Delivery

Milestone **M8 · Transport follow**, after M7. Order of work: core state machine and tests → protocol 1.1 vectors and decoders → sender words → receiver snapshot and proc → companion → isolated OBS trial → owner Cubase trial. Each step lands with its regression tests. R6 is the recorded decision for the interop change. If the design changes during implementation, amend R6 (or add a new row) before changing bytes.
