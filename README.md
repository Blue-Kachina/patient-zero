# Patient Zero · Otitis Media

**Implementation brief · revision 1.0 · 19 December 2026 · Windows 11 x64**

Capture the mix heard at a specific insert in Cubase as an independent OBS source. The musician continues monitoring through the MOTU 896HD. OBS can disappear mid-performance without interrupting the guitar.

This is a project starting point. The documents specify two plug-ins and the tests that establish whether they work. Only the offline reference tools have been run. The C++ implementation, Windows builds and host qualification are outstanding. The product is **Patient Zero** by Otitis Media ([R3](docs/01-product.md#decision-log--revisions)). Its eight routes A–H are called **output vectors** in everything a user sees; the specification keeps "route" as the technical term.

## Start here

1. Extract the contents into a new project directory. Open the directory containing [CLAUDE.md](CLAUDE.md) in Claude Code on Windows.
2. Give it the instruction below. The folder already contains the architecture, test cases and a progress log. No previous conversation is required.
3. Keep each step reviewable. The first host milestone is a recorded file whose channels, levels and timing are machine checked.

> Read CLAUDE.md, then implement M0 and M1 from docs/08-delivery.md. Run the available checks, update records/progress.md with evidence and report the next unblocked step. Preserve the verification fixtures. Do not install into my production DAW or OBS directories.

## What the musician will do

Insert **Patient Zero** after the final processor on Stereo Out. Set its **Output vector** to **A**. In OBS, add a **Patient Zero** source, set its output vector to **A**, and record. The insert is transparent, so monitoring stays in Cubase. No extra application, virtual sound card, dummy media loop, VST2 host or OBS audio filter is involved.

```text
Cubase audio engine ──► Send insert ───────────────────► MOTU ASIO ──► headphones
                             │ bounded copy
                        private FIFO
                             │ sender worker
                Windows shared memory, route A
                             │ source worker
                 rate conversion + 48 kHz playout
                             │
                 native OBS source ──► mixer ──► recording / stream
```

## Decisions at a glance

| Decision | Consequence |
|---|---|
| Native libobs source | Works through the regular input API. Test on stable 33.0.3 first and 33.1.0-beta1 separately. |
| Sender-only VST3, C++20 and the Steinberg SDK | Cubase keeps its own ASIO driver. A receiver VST and JUCE are unnecessary. |
| Eight fixed local routes A–H | Fast selection, no service or discovery server. One writer and one consuming source per route. Reuse the existing source across scenes. |
| Preallocated local queue ahead of shared memory | The Cubase callback never follows a pointer owned by OBS or waits for it. |
| Stereo 48 kHz first | Then qualify 44.1 and 96 kHz senders. OBS runs stereo 48 kHz in v1. |
| 40 ms receiver fill target | A tunable starting point for reliable capture. Does not describe measured A/V delay or change the DAW's reported latency. |
| User chooses the bus | Anyone publishing on the selected local route can be heard on that source. Route letters persist across projects. Review routing before going live. |

## Reading map

| File | Question it answers |
|---|---|
| [01 · Product and decisions](docs/01-product.md) | What is the smallest useful release and why this architecture? |
| [02 · Architecture and ownership](docs/02-architecture.md) | Which thread owns every operation? How do restarts and collisions work? |
| [03 · IPC contract](docs/03-protocol.md) | What exact bytes and synchronization rules cross the process boundary? |
| [04 · Cubase sender](docs/04-vst3.md) | What does each host callback do, including bypass, export and save/restore? |
| [05 · OBS source](docs/05-obs.md) | How do we register, schedule, configure and retire a native source? |
| [06 · Timing and signal integrity](docs/06-timing.md) | How do we handle different clocks, silence, underruns, fast callbacks and video sync? |
| [07 · Windows engineering](docs/07-build.md) | How do we build, stage, test and package the two binaries? |
| [08 · Work plan](docs/08-delivery.md) | What should Claude implement next and how can it prove completion? |
| [09 · Verification](docs/09-verification.md) | Which failures must be reproduced? What constitutes a pass? |
| [10 · Operator guide](docs/10-operations.md) | How do we wire the rig, calibrate, troubleshoot and roll back? |
| [11 · Research register](docs/11-evidence.md) | Which claims have upstream support? Which decisions need bench evidence? |
| [12 · Transport follow (M8, built, play/stop qualified by owner)](docs/12-transport-follow.md) | How could OBS start and stop a recording with the Cubase transport? |
| [13 · OBS panel (M9, built, isolated trial passed)](docs/13-obs-panel.md) | Can the OBS side get the Specimen UI, and what would it take? |
| [Verification tools](verification/README.md) | How do we rerun the byte, clock and stereo checks? |
| [Progress record](records/progress.md) · [Trial template](records/trial-template.md) | What has actually been demonstrated? |

**Release rule.** A green simulation or a moving OBS meter alone does not qualify a release. Retain a verified recording, sender null test, fault-recovery evidence and long-session run for each supported configuration.
