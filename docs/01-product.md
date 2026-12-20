# 01 · Product contract and design decisions

[Start](../README.md) / [Engineering plan](08-delivery.md) / [Research](11-evidence.md)

## The first useful session

A Windows 11 musician runs Cubase Pro 16 with a MOTU 896HD and live guitar processing. A listener in OBS should hear the signal at the chosen Cubase insert, including GENOME, bus effects and master processing upstream of that point. The performer continues listening to Cubase through ASIO. Closing the receiver, switching scenes or pausing a recording must never stall the performance.

This design assumes a single computer, matching user logon and privileges, Windows x64, stereo music, and an OBS mix at 48,000 Hz. Windows 11 on the user's desktop is the reference machine. Neither the reported host versions nor the stock device being present in the earlier conversation establishes installed SDK versions or working driver settings. Inventory them in M0.

## Acceptance contract

| ID | User-visible result | Required evidence |
|---|---|---|
| R1 | Insert or bypass Send without changing level, polarity, samples or reported delay in Cubase. | Float and double identity harness, null test, latency query. |
| R2 | Add one native source to OBS and capture processed stereo without an audio interface selected in OBS. | Correct, isolated left and right signals in a decoded recording. |
| R3 | Either launch order works. Removing, disabling or losing an endpoint gives silence and a useful status. Reopening recovers automatically on the same route. | Crash, reconnect, scene and stale-data tests. |
| R4 | A route can never be mixed or consumed by two owners accidentally. Duplicate senders fail closed. | Contention test with two processes, plus the duplicated-track case. |
| R5 | Live monitored input works with the Cubase transport stopped. Offline/prefetched audio is excluded. | Measured callback-mode trace and export test on the target build. |
| R6 | Long recordings stay aligned without recurring clicks or unbounded buffering. | Clock model, Windows load run, decoded recording and A/V markers. |
| R7 | Routes survive save/restore. Incompatible versions and malformed metadata cannot crash a host. | State round trip, IPC fixture mutations and upgrade/rollback drill. |
| R8 | Streaming works inside the user's session without permanent services, system-wide audio changes or network access. | Installation inventory, session isolation and cleanup tests. |

### Increment boundaries

- **First working pair (M4)** uses 48 kHz stereo, one selected route A, a fixed receive buffer and a short recording. It is a development build. No long-run stability claim.
- **Release candidate (M7)** adds user-selectable routes A–H, independently clocked rate conversion, diagnostics, persistence, reconnection and qualification at 44.1/48/96 kHz input, stereo 48 kHz OBS. Aim to support 64, 128, 256 and 512 frame callbacks at those rates. Process other legal sizes safely. Only list tested combinations as supported.
- **Scope limits.** Each of eight letters can have one active publisher and one consuming source. Reuse an OBS source by reference. Independent routes have independent clocks and buffers. They are unsuitable for phase-coherent stem summing until a grouped transport is implemented. Use the stereo master when the mix must stay phase coherent.

## Decision log · initial

| ID | Decision and basis | Cost or condition to revisit |
|---|---|---|
| D1 | Use the native libobs input API. It can submit timestamped audio without a dummy source. OBS 33.1 adds a VST3 filter host and ASIO support, neither is required for this input. [O1–O4](11-evidence.md) | Two integration targets. Revisit a receiver VST only for other DAWs. |
| D2 | Use a local Windows file mapping and fixed letters. A choice in a host's generic parameter editor is enough to route a signal. | No automatic naming, network or multicast. Revisit a control service only for dynamic routing or multiple readers. |
| D3 | Use a separate publisher worker and a private preallocated queue. | One extra copy plus worker wake-up jitter. This isolates the callback from mapping lifetime and stale clients. |
| D4 | Use one single-producer/single-consumer ring per route. Never overwrite unread samples. | A stalled reader causes drops. Counters and discontinuity handling are mandatory. |
| D5 | Keep OBS on a fixed 48 kHz playout schedule and adjust one stereo sample-rate converter slowly. | More buffering and work in OBS. Conversion changes samples, even at a nominal 1:1 ratio. The Cubase path remains exact. |
| D6 | Report non-prefetchable support, check each process mode and publish only real-time blocks. | Host compliance must be verified. Per-effect ASIO-Guard exclusion is a fallback to test. [V1–V5](11-evidence.md) |
| D7 | Use the Steinberg SDK without a custom editor, libobs without Qt and a small standalone C++ core. | Standard host controls limit display options. Ship diagnostics through an inspector and the OBS properties panel. |

### Alternatives considered

UDP loopback is fast enough for stereo. Its benefits are ReaStream interoperability and a future second computer. A custom local mapping gives us explicit queue depth, versioning, stale-data rejection and a simple local ownership rule. We have no benchmark demonstrating that memory mapping alone reduces end-to-end delay. A named pipe adds another lifecycle without solving a fixed-route v1 problem. A virtual ASIO driver adds device lifecycle and clock responsibilities. It would only earn that complexity if arbitrary ASIO clients became a requirement.

### Future changes

If multiple readers or phase-coherent stems become necessary, define a new transport revision with a shared capture timeline, per-reader cursors and coordinated conversion. Keep legacy v1 route names isolated. Treat live scene control, MIDI, ProjectM, remote streaming, return audio and automatic recording as separate opt-in products. A route carrying a microphone must never trigger a network broadcast or start recording on its own.

Use this record for each revision. Include decision ID, date, reproduced evidence, change, alternatives, compatibility effect, rollback and tests. Keep superseded entries so later sessions can see why a threshold or interface changed.

## Decision log · revisions

| ID | Date | Decision, evidence and change | Compatibility, rollback and tests |
|---|---|---|---|
| R1 | 2026-12-19 | **Quiet time follows the sender cadence (M5).** Supersedes the fixed "no records for 25 ms" hypothesis in [06](06-timing.md#quiet-sources-losses-and-short-events). Evidence: process trials with `sb-publish` → `sb-receive --src` for 150 s at 44.1 kHz / 512 frames had 2–3 mid-stream pads with 2.9 ms holes and a controller reset each time. Trials at 48 kHz / 128 and 96 kHz / 256 had none. Cause: about one 10 ms tick in seven sees no 11.6 ms block, so an 18 ms system-wide stall (the measured worst receiver wake) makes the receiver wake first and see ≥ 25 ms without records. Change: quiet time = max(25 ms, 2 × the longest single-tick input burst of the span + 10 ms). The FIFO-below-Q clause is unchanged. Alternatives: a fixed larger value (too slow for 32–128-frame senders' short events) or disabling the time clause (no early tail reveal). | Receiver-only; no interop, ID or state change. Rollback: return `kQuietNs` from `Playout::quiet_ns`. Tests: `test_drift` `quiet_threshold_follows_sender_cadence_512_at_44100` (fails with 6 pads under the fixed rule) and `quiet_threshold_floor_is_25ms_and_resets_with_the_span`; re-trial 0 pads, +151.8 ppm for +150 injected. Revisit with Cubase ASIO-Guard block patterns. |
| R2 | 2026-12-19 | **Sender status as a read-only host parameter (M6).** docs/05 asks that a sender that lost arbitration has its own indication, and M6 asks for statuses in host-native controls. Without a custom editor, the host-native control is a parameter. Change: new `ParamID 102` "Status", a read-only `kIsList` string list of 9 entries in `TxStatus` order (Inactive, Off, Rate not supported, Connecting, Waiting for old route, Connected, Sending, Route in use, Error, retrying). It is not automatable, not bypass and not persisted. The worker publishes its status in one lock-free word (`SenderShared::tx_status`). `process()` sends a changed value with one point through `outputParameterChanges` (documented parameter-queue access, bounded, only on change). The worker also writes one `sender_transition` line on entry to CONFLICT or FAULT to the optional user-initiated report, carrying a random 64-bit instance token (QPC ⊕ PID, mixed), never a path, project name or user identity. Alternatives: a custom view (excluded before the capture path is qualified), or host log only (not visible in Cubase). | Adds a parameter; IDs 100/101, class IDs and the 16-byte state are unchanged. Hosts that ignore output parameters lose only the indication. Rollback: drop ID 102 (no persisted data refers to it). Tests: `sb-vst3-host` contract check "Status: ParamID 102, read-only list of 9…", `send_m3b-basic` (status ends at Sending), `send_m3b-duplicate` (loser shows "Route in use", winner Sending), `test_sender_worker` `m6_conflict_is_published_to_tx_status_and_logged_once_with_instance_token`. Live Cubase display is pending host qualification. |
| R3 | 2026-12-19 | **Product renamed to Patient Zero by Otitis Media; a route is shown to users as an *output vector*.** Owner decision. Nothing has been released, and the only dependants are a scratch Cubase project and the isolated test OBS copies, so the persisted names that carry the old product name change now, before they freeze. Changed: VST3 class name `Patient Zero`, vendor `Otitis Media`, bundle `patient-zero.vst3`; OBS module stem `patient-zero-obs`, source type ID `patient_zero_audio_v1`, display name `Patient Zero`, procedure `patient_zero_status`; kernel object names `Local\PatientZero.v1.<sid>.<bus>.*` and test namespace `Local\PatientZeroTest.<tag>.*`; optional report file `patient-zero-<pid>.jsonl`. User-facing text says "output vector" (VST3 ParamID 100 title "Output vector", Status entries "Waiting for old vector" and "Vector in use", OBS property, status and log text). Unchanged on purpose: both VST3 class FUIDs, ParamIDs 100–102, the 16-byte `SBST` state, the SBIPC 1.0 header and record layout and their magic values, the OBS `route` setting key and the JSON field names of the tools. "Route" stays the technical term in the specification and code. | Interop break between pre-R3 and R3 builds: they use different kernel object names, so an old sender and a new receiver never see each other (no mixing, no crash). Retained FUIDs mean a Cubase project saved with the old build opens with the new one and keeps its output vector. An OBS scene collection with the old source ID shows a missing source; re-add it. Do not install the old and new VST3 bundles together: they share class IDs. Rollback: revert the commit. Tests: `test_win_ipc` name checks, the M3b contract checks (titles and Status list), `send_m3b-duplicate` ("Vector in use"), and the OBS M3a and M4 trials with the new source ID. |
