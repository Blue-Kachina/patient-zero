# 02 · Architecture, ownership and recovery

[Start](../README.md) / [Byte contract](03-protocol.md) / [Timing](06-timing.md)

## Thread and dependency boundaries

```text
VST controller ── host parameter queues ──► processor
                                              │
                  passthrough + local queue ◄─┘   real-time owner
                                │
                           sender worker           IPC writer
                     ═══════════╪═══════════       one named mapping
                           source worker           IPC reader + conversion + output
                                │
                    obs_source_output_audio        host takes input

OBS update / activation ──► desired settings        snapshot at next worker turn
OBS properties / inspector ◄── diagnostic snapshots  never consume samples
```

| Resource | Sole mutation owner | Cross-thread rule |
|---|---|---|
| Original host buffers | VST process invocation | Borrow during callback only. Never enqueue a host pointer. |
| Persisted configuration | Atomic versioned settings word | UI state restore publishes a new revision. Process automation uses one bounded compare/exchange. |
| Private sample queue write / read | Audio callback / sender worker | In-process SPSC release/acquire. Allocated before processing. |
| Sender mapping, writer lease, IPC write cursor | Sender worker | Mapping lifetime ends on that worker. Audio callback has no pointer to it. |
| OBS selection and active flag | Host callbacks publish atomic state | A change counter detects rapid changes even if the final route is unchanged. |
| Reader lease, IPC read cursor, SRC, output FIFO, timestamp grid | Source worker | One instance owns one worker. Only it calls the source audio output API. |
| Local diagnostic counters | Respective owners | Naturally aligned lock-free scalars or immutable snapshots. No samples in logs. |
| Timers, thread stop event, worker join | Adapter lifetime owner | Signal outside real-time, interrupt waits, join before freeing. |

Use a small deterministic core. Keep Win32 operations behind mapping, lease, clock and wait adapters. The sender and receiver share a protocol definition and algorithms, compiled separately into both modules. No singleton crossing DLL boundaries. Keep exceptions inside C++ boundaries and translate failures to stable status codes.

## Producer handoff

1. Allocate the private queue during setup. Use 256 fixed records of up to 512 stereo frames, the same logical record fields as the wire, plus a local generation token. Pre-touch pages. Keep the two queue cursors in separate cache lines. Require lock-free 64-bit atomics on the target.
2. The callback takes one coherent route/bypass snapshot and computes a publication token. The token changes on route, bypass, real-time eligibility or processing reset. Pack a revision and status into a single lock-free 64-bit value. Every queued record carries that token, and every block carries its cumulative first-frame index. Publish the desired token with release semantics even if the queue is full. It is independent of the private queue cursors.
3. For a callback of N frames, require space for all ceil(N/512) pieces before copying. Refuse the whole publication if insufficient or if N exceeds the configured capture bound. Increment frame and loss counters even when dropping. Release the private write cursor once per complete callback. Identity processing always completes.
4. The worker wakes on a local high-resolution one-shot timer at approximately 1 ms intervals while publishing. It checks stop, activation, desired route and token before draining. It waits longer when unconfigured or in conflict. If inactive or out of date, consume and discard private records. Never reset cursors concurrently. Never carry a record from A into B.
5. Drain at most one queue snapshot per turn. Recheck the desired token before publishing each record. Reject records more than 100 ms old by callback QPC, count stale frames and mark a gap. The next accepted first-frame index will reveal any missing span. Advance the private read cursor even on shared-memory overflow.
6. A route change closes the old mapping and acquires the new route. A bypass or mode change for the same route can keep the mapping and update its run/status word. Never use two live writer mappings from one instance. If a worker cannot publish, keep disposing of private data so recovery starts fresh.

For a token change, a copy already committed to libobs may still play. The guarantee is to invalidate pending local work at the next observation boundary. The UI must not promise an instantaneous privacy mute. OBS and the encoder can already hold buffered audio.

## Endpoint states

| Sender state | Entry and transition |
|---|---|
| Off | Route 0, no worker-owned route. A new instance starts here. |
| Claiming | Selected route, active processor, valid setup. Take a per-route writer lease, then create a **fresh** mapping. |
| Waiting / publishing / suppressed | Keep the heartbeat alive, including while Cubase suspends processing. Reflect actual process mode. No pending audio is a valid state. |
| Conflict | Another writer owns the route. Discard and latch until the user changes route or selects Off then this route. Do not silently adopt a channel when its first publisher closes. |
| Retiring | Mark closing, unmap and close, release the lease on its owning thread. Complete on stop even with OBS absent. |

| Receiver state | Entry and transition |
|---|---|
| Disabled | Inactive or unassigned. Release all route resources. |
| Waiting | Active route selected. Retry opening every 250 ms while outputting scheduled silence. |
| Busy | Another source is consuming the route. Show “In use — choose Add Existing”. Retry on an explicit selection change or reactivation. |
| Priming | Fresh connection or run. Collect fresh audio. Output silence on the same clock. |
| Streaming | Use the schedule and correction in [06](06-timing.md). |
| Quiet / interrupted | Distinguish normal lack of callbacks from a timed-out writer. A valid heartbeat keeps the session connected. |
| Incompatible / fault | Drop the view, report a reason, retry at 1 s. Never interpret unknown bytes. |

Keep separate notions of selected route, connected mapping and live signal. Distinguish a healthy silence block from the absence of callbacks. A route can be valid while its Cubase track is idle.

## Failure handling

| Event | Sender action | Receiver action |
|---|---|---|
| OBS exits or hangs | Keep publishing until capacity, then drop new records. Never wait. | Next attachment skips the entire backlog. |
| Cubase closes cleanly | Mark closing even if stream is silent. | Clear queued samples and converter history, deliver zeros, retry. |
| Cubase is killed | OS releases worker ownership. Old view may remain alive in OBS. | Heartbeat timeout retires that view. A replacement uses fresh bytes. |
| Producer is paused by debugger | Cannot refresh heartbeat. | Treat as stale. Reject old records on reconnect and resume from live data. |
| Processor stops or changes rate | Invalidate run. On new setup recreate the mapping even if the route is the same. | Recheck format, reset conversion, re-prime. |
| OBS scene hidden, then shown | Unaffected. | Release ownership when inactive. On activation attach at current head and re-prime. |
| Late reader / full buffer | Count loss only. | Skip stale spans. Never race a writer by changing its cursor. |
| Plugin update callback during output | No shared host state. | New desired settings apply on worker boundary. Reject output if selection changed before submission. |
| Windows suspend/resume | Drop old private records. | Detect discontinuity, skip old data, re-anchor playout. |

**Recovery objective.** With uninterrupted audio, responsive scheduling and no competing owner, restore capture within 2 seconds of the endpoint becoming available. A paused process can prolong object lifetime indefinitely. Report the obstruction and remain silent. No forced handle closing, thread termination or hanging UI.

## Diagnostic contract

Develop `sb-inspect` before building a GUI. Print a one-line snapshot per route and offer `--json` for tests. A read-only *logical* observer never takes the reader lease, advances a cursor or reads a sample slot. Use short-lived views for the interlocked header reads in [03](03-protocol.md). Include bus, generation, PID, rate, status, epoch, heartbeat age, pending **records**, RT drops, IPC drops and stale drops. If inspection races a connection, label the snapshot transient.

OBS properties expose selected route, connection result, last error, current format, pre-pop depth in frames/ms, correction ppm, peak lateness, gap count, dropped frames, starvations and reconnect count. Refresh on reopening or explicit refresh. Error logs are transition-based and throttled to one repeat per reason per 10 seconds. Preserve detailed metrics in a local user-initiated test report. Never log samples, account SIDs or project names.
