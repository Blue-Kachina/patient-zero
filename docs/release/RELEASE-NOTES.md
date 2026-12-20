# Patient Zero 0.1.0 — release notes

Patient Zero by Otitis Media sends a Cubase insert's audio to OBS Studio on the same Windows PC.
It is two separate plug-ins:

- **Patient Zero** (VST3 audio effect, `patient-zero.vst3`, MIT): passes audio through unchanged with
  zero reported latency and publishes a copy on an output vector (A–D).
- **Patient Zero OBS** (`patient-zero-obs.dll`, GPL-2.0): adds the **Patient Zero** audio source
  (source ID `patient_zero_audio_v1`) that plays one vector into OBS.

Neither plug-in opens the audio interface. Audio stays on this PC and in this logon session. There is
no network access and no telemetry.

## Status of this build

Unsigned qualification build. The OBS side and the sender's audio path are qualified with a test
harness that loads the real VST3 into the Steinberg SDK host. Cubase-specific gates are still open
(see **Not yet qualified**). Treat this as a release candidate until those are signed off.

## Tested

| Item | Result |
| --- | --- |
| Windows 11 x64 (build 26300) | Tested |
| OBS Studio 33.0.3 (x64), portable test profile | Tested: 2-hour soak with x264 encoding, upgrade, rollback, uninstall |
| OBS mix at 44.1 kHz (33.0.3 and 33.1.0-beta1) | Trials with 44.1, 48 and 96 kHz senders: levels within 0.001 dB, no gaps; recorded markers pass the checker |
| OBS Studio 33.1.0-beta1 | Harness-level tests only (upgrade, rollback, uninstall). Not supported |
| 48 kHz, block 128 | 2-hour soak: no gaps, starvations, overruns or re-anchors in a clean run (see known issues) |
| 44.1 kHz/128, 96 kHz/128, 48 kHz/64, 48 kHz/256, 48 kHz/512 | 15-minute trials: no faults |
| Sender cost (SDK host, 48 kHz, 64–512) | See the T19 record; Cubase measurement pending |

**OBS can run at 44.1 kHz or 48 kHz stereo** (**Settings → Audio**). The source plays out at 48 kHz and, at a 44.1 kHz OBS, OBS converts it. Other OBS settings show "Set OBS to 44.1 or 48 kHz stereo". The Cubase project can use 44.1, 48 or 96 kHz; other Cubase rates show **RATE**.

## Not yet qualified

- **Cubase:** the measured null test and callback timing (T09/T10), the recorded drill (T11), callback
  cost inside Cubase (T19), and the Specimen editor in Cubase (open, resize, HiDPI, keyboard).
- **Audio-to-video sync (T21):** not measured.
- **System-wide install** of the OBS module under `%ProgramData%\obs-studio\plugins`: the layout follows
  the OBS documentation but was only tested in portable mode.
- **Independent clocks:** the soak used one PC clock for both sides; drift against a real audio
  interface clock over hours is not yet measured.

## Known issues and limits

- At a 44.1 kHz OBS the recording passes through two rate converters (the source's, then OBS's). 48 kHz OBS avoids the second one.
- The binaries are unsigned. Windows SmartScreen or antivirus tools may warn.
- Install, rollback and uninstall are done by `Install.cmd`, `Restore.cmd` and `Uninstall.cmd` (a PowerShell script, not an installer). They are tested in isolated folders on Windows PowerShell 5.1 and PowerShell 7. The administrator (UAC) relaunch for `%ProgramData%` is not yet tested on a real install.
- Both plug-ins need the Microsoft Visual C++ 2015–2022 x64 runtime. Cubase and OBS install it.
- In one of two 2-hour soaks, the receiver re-anchored its timing five times, in four separate one-second samples. Each time OBS's own audio
  thread also missed ticks, which points to a system-wide stall of about 50 ms. A re-anchor is a short
  timing jump, not a gap. One 5 ms quiet pad also occurred once when the test sender was late.
- Upgrading from StreamBridge keeps Cubase project settings. In OBS the old source shows as missing.
  Add a **Patient Zero** source and choose the same vector (see INSTALL.md).
- Never install StreamBridge and Patient Zero side by side: they share VST3 class IDs.

## Checksums

`SHA256SUMS.txt` lists every file in the package. The package's own SHA-256 is published next to it.
