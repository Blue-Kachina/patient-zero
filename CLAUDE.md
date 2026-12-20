# StreamBridge implementation instructions

This repository starts as a specification plus independent reference tests. Build a Windows x64 VST3 audio effect for Cubase and a native libobs audio input in separate binaries. Neither plug-in owns the ASIO device. Read [README](README.md), [work plan](docs/08-delivery.md), [progress](records/progress.md) and the technical chapters referenced by the current milestone. Start at the earliest unverified dependency. The user may request a different scope.

## Rules for the implementation

- Preserve the musician's monitor path under all faults. Zero reported sender latency. For valid buffers preserve the original bits, including double precision. A failed capture is preferable to a delayed callback.
- Keep `process` and `setProcessing` bounded. No waits, locks, thread management, logs, sockets, mapped-memory operations, heap traffic, host notifications or file operations. Use only preallocated local storage, bounded arithmetic, documented parameter queue access, a measured QPC sample and lock-free atomics. The worker owns IPC. Do not boost the Cubase callback thread.
- Follow [03](docs/03-protocol.md) for byte layout and ownership, [06](docs/06-timing.md) for time, [04](docs/04-vst3.md) and [05](docs/05-obs.md) for host contracts. These override illustrative examples. Record any required changes in the decision log before changing interop. Never silently alter a fixture to make a failing test green.
- Audio stays in the interactive logon session. No network, telemetry, sample dumps, privileged services, global timer changes or driver installation. Never enable VST2 or change the user's interface. No writes to real profiles, projects or plug-in folders in automated tests. Stage into an isolated directory.
- The core must build and test without Cubase, OBS, Steinberg headers or a sound card. Adapters depend on the core. Preserve the MIT/BSD/GPL licensing boundaries in [07](docs/07-build.md).
- Stable route IDs, VST class IDs, parameter IDs, state bytes and the OBS source ID are persisted interfaces. Maintain versioned decoders. No raw C++ objects, pointers, STL containers, OS handles or packed atomics in the mapping.
- Add regression tests with each implementation step. For concurrency errors supply a small reproducer and test the fix under contention. Never disable validation to claim success.

## Work cycle

1. Inspect the checkout and build tools. Respect existing changes. Record exact dependency revisions, host versions and target architecture. Distinguish **planned** commands from commands that actually ran.
2. State a narrow goal and its proof. Build the smallest useful change. Run the reference tools plus the relevant CTest and host gates. If Windows or proprietary software is unavailable, continue portable work and leave the specific gate pending.
3. Record changed files, exact commands, outcomes, failures, environment and next step in [progress](records/progress.md). Use [trial-template](records/trial-template.md) for a host or stress run. Keep recordings outside Git. Never commit private recordings or machine-specific paths.
4. In your handoff distinguish implementation status from qualification. A build passing the validator does not establish live compatibility. Do not expand into GUI design, visualizers, extra transports or drivers until the capture path passes.

Default location for source code is alongside these documents. Keep this file short enough to load on every session. Update linked chapters when a measured result supersedes an assumption.
