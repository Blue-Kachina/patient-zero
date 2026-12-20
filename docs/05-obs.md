# 05 · Native OBS input

[Timing](06-timing.md) / [Setup](07-build.md) / [References O1–O9](11-evidence.md)

## Module contract

Create a native C++ module using the official OBS plug-in template, with a thin C ABI boundary. Keep the default libobs dependency. Disable Qt and the frontend API. (The optional `patient-zero-follow` companion of [12](12-transport-follow.md#obs-companion-module-patient-zero-follow-optional) and the optional `patient-zero-panel` dock of [13](13-obs-panel.md) are separate DLLs; only they link the frontend API, and only the panel links Qt.) No VST3 subsystem or ASIO subsystem is required inside this module. The receiver can run on a computer where OBS has no active hardware input.

| Item | Stable value |
|---|---|
| Module stem, directory and DLL base name | `patient-zero-obs` |
| Source type ID | `patient_zero_audio_v1` |
| Display name | Patient Zero ([R3](01-product.md#decision-log--revisions)); the route property is labelled "Output vector" |
| Type | `OBS_SOURCE_TYPE_INPUT` |
| Flags | `OBS_SOURCE_AUDIO \| OBS_SOURCE_DO_NOT_DUPLICATE` |
| Output | Stereo planar float32, 48,000 frames/s, left plane 0, right plane 1 |
| Persisted setting | `route` integer, 0 unassigned, 1–8 A–H, default 0 |
| Retired settings (R9) | `follow_transport` (M8) and `follow_split` (R8) are no longer read or shown. They may remain in old scene collections. The names are reserved and never reused. Follow and split are OBS-wide settings of the companion since R9 ([15](15-r9-master-plan.md)); the properties show one line pointing to the dock when the companion is loaded |
| Procs | `patient_zero_status(...)` diagnostics; `patient_zero_transport(out int state, out int count, out int age_ms)` (M8, outputs `follow` and `split` dropped by R9; state 0 unknown, 1 stopped, 2 playing; atomics only, any thread) |
| Optional property | Read-only status snapshot and a refresh button |
| Optional dock (M9) | `patient-zero-panel`, dock ID `patient_zero_panel` (persisted by OBS). Lists every Patient Zero source (R9, [14](14-obs-dock-list.md)). Reads the procs above and the companion's `patient_zero_follow_state` and `patient_zero_follow_settings_get`; writes `route` through `obs_source_update` and the two recording settings through `patient_zero_follow_settings_set` ([13](13-obs-panel.md)) |

Use `OBS_DECLARE_MODULE()` and `OBS_MODULE_USE_DEFAULT_LOCALE("patient-zero-obs", "en-US")`. In `obs_module_load` construct a zero-initialized `obs_source_info`, assign named fields and call `obs_register_source`. Keep identifiers and callback addresses alive for module lifetime. Use a source's private state for all per-source data. No process-wide audio singleton. No `audio_render`, video methods, filter callback, render thread hook or custom output object is needed [O3–O5].

### Callbacks

| Hook | Do | Avoid |
|---|---|---|
| `get_name` and `get_defaults` | Localize the name and default route to 0. | Probing IPC or opening an audio device. |
| `create` | Validate settings, retain the borrowed `obs_source_t*` for this object's lifetime, prepare private buffers, initialize inactive, start a cancellable worker. | Keeping a strong self-reference or using host settings after the callback. |
| `get_properties` | Return a combo with integer values and an immutable diagnostics snapshot. Tolerate null instance pointers. | Opening a live consuming connection or touching worker-owned memory directly. |
| `update` | Copy a validated value into an atomic desired word. Treat invalid values as Off. Wake the worker. | Mapping, blocking or joining. |
| `activate` / `deactivate` | Set a desired active bit with revision and wake the worker. Keep engine lifecycle separate from mute. | Assuming `show` in Studio preview is the same as active in Program. |
| `video_tick` | Write the operator log: pop the worker's queued, throttled status-transition lines and pass them to `obs_log` as plain text. Measured in M6: logging from the receiver worker blocked behind the log writer and added a timing discontinuity to the 300 ms host-stall case in 6 of 6 runs. | Formatting, logging or any file I/O on the receiver worker. |
| `destroy` | Mark stopping, signal worker, join without holding any application lock, then free all resources. | Deleting the object from a worker callback, detaching a worker or making calls after destruction. |

Use local exception guards on all host callbacks. Return null from create if essential allocation fails. Keep the input valid when the sender is missing. The mode, route and diagnostics must survive opening and closing properties. Render status as plain text using typed settings. Never use text from the peer as a format string.

**Threading.** For a new source assume inactive until activated. Verify the initial event sequence on both hosts. Use a packed atomic settings word or a short mutex used only to copy config outside the OBS API. Do not wait for an IPC worker under that mutex. When activation races an update, neither revision may erase the other's field. Keep no raw properties widget pointer. Capture UI diagnostics by copying atomic counters. Reopening properties is sufficient for v1. A refresh handler reads a fresh snapshot and updates only that properties sheet.

## Worker loop

```text
wait on stop, settings event, or next timer
if stop: retire connection, delete SRC and return
if selection revision changed:
    detach old mapping, drop private buffers and reset converter
    if inactive: release lease, disarm timer, sleep until control event
    if active and assigned: claim selected route and start / resume clock
if audio subsystem unavailable or OBS mix unsupported:
    suspend output, detach, show reason, periodically recheck
if no mapping and reconnect due: try a bounded open and validation
on each due deadline:
    maintain heartbeat and run state
    drain one bounded snapshot, convert, choose audio or silence
    if selection is still current and stop is clear: submit the block
    advance schedule as defined in 06
```

On a route change while active keep the output time grid running, fill with silence until the new route is primed. Active and unassigned can send timed zeros. Inactive means no output. Observe the host's audio configuration via `obs_get_audio_info` on setup, activation and periodically off the audio callback. Verify the returned Boolean, `samples_per_sec` and `speakers`. v1 accepts a mix of 44100 or 48000 and `SPEAKERS_STEREO` ([R5](01-product.md#decision-log--revisions)). The source always submits 48 kHz stereo; at a 44.1 kHz mix libobs converts it with the source's own persistent resampler and keeps the packet timestamps (`process_audio` / `reset_resampler` in libobs 31.1.1). On mismatch display the observed values, release ownership and suppress output until supported. Do not reset the host audio subsystem.

## Submission boundary

The following is interface pseudocode. Set every field from local validated data, with arrays owned by the source worker.

```cpp
obs_source_audio packet{};
packet.data[0] = reinterpret_cast<const uint8_t*>(left.data());
packet.data[1] = reinterpret_cast<const uint8_t*>(right.data());
packet.frames = 480;
packet.samples_per_sec = 48000;
packet.format = AUDIO_FORMAT_FLOAT_PLANAR;
packet.speakers = SPEAKERS_STEREO;
packet.timestamp = first_frame_ns;
obs_source_output_audio(source, &packet);
```

Check the exact declaration against the chosen libobs headers. If a header uses mutable byte pointers, use writable local arrays and the matching pointer type. Do not reinterpret interleaved bytes as two planes. Keep arrays valid and unmodified through return. Verify synchronous copying on the pinned version against the libobs source and with an alternating-pattern buffer-reuse test. No shared pointer escapes the receiver. No lock is held during output. Filters can execute on this path, so measure call duration with filters enabled. Do not schedule an unbounded sequence of catch-up calls after a stall.

## Shutdown and scene behavior

- Permit one in-flight submission to finish. Check the stop flag immediately before calling libobs. Returning from destroy is the lifetime barrier. No delayed tasks may retain a raw source pointer. A timeout is a diagnostic failure, never permission to free live state.
- To test for a lock cycle, force source removal during repeated submissions and while an audio filter is active. Capture stacks on a timeout. Audit pinned libobs teardown if a worker can block under a host lock. Do not fix a deadlock by leaking a thread.
- Use **Add Existing** for other scenes. The do-not-duplicate flag helps source duplication but does not prevent a second independently created input selecting the same letter. The reader mutex enforces that case.
- OBS mute, track assignment, monitoring, filters and sync offset remain under OBS control. A muted but active source may continue consuming packets. A hidden source should release the route when deactivated. Test Studio Mode, transition overlap, duplicate references, scene collection changes and removal during playback.
- Repeated settings updates with no effective change must not re-prime. Changes cancel older retry deadlines. On deactivate/reactivate clear old audio and start from the live cursor. Keep a last-submitted time so a quick reactivation never repeats a timestamp.

### Minimum visible status messages

| Code | Suggested operator message |
|---|---|
| OFF | Select output vector A–H to capture a sender. |
| WAIT | Waiting for a sender on vector A. |
| BUSY | Vector A is in use. Add the existing source or select another output vector. |
| PRIME | Connected to vector A. Filling receiver buffer. |
| LIVE | Vector A · 48 kHz stereo · 39 ms buffered · 0 gaps (example values). |
| QUIET | Connected. Waiting for real-time audio. |
| MODE | Cubase reports prefetch, offline or bypass. Show the actual mode. |
| FORMAT | Set OBS to 44.1 or 48 kHz stereo. |
| VERSION | Sender and receiver formats differ. Install the matching pair. |
| ACCESS | Check Windows logon and elevation. |
| STALE | Publisher stopped responding. Reconnecting. |

The OBS reader can only see the successful publisher on a route. A second sender that lost arbitration needs its own indication. Provide a sender-side read-only controller status or explicit local diagnostic line including a non-sensitive instance token. Never claim that seeing route A in OBS proves the intended duplicated track won.
