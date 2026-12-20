# Patient Zero 0.1.0 — release notes (DRAFT)

Patient Zero by Otitis Media sends a Cubase insert's audio to OBS Studio on the same Windows PC.
It is two separate plug-ins:

- **Patient Zero** (VST3 audio effect, `patient-zero.vst3`, MIT): passes audio through unchanged with
  zero reported latency and publishes a copy on vector A–D.
- **Patient Zero OBS** (`patient-zero-obs.dll`, GPL-2.0): adds the **Patient Zero** audio source
  (source ID `patient_zero_audio_v1`) that plays one vector into OBS.

Neither plug-in opens the audio interface. Audio stays on this PC and in this logon session.

## Status of this build

This is an unsigned qualification build. It is not a qualified release until the PENDING items below
are signed off. The final notes replace this draft after the M7 measurements.

## Supported

| Item | Status |
| --- | --- |
| Windows 11 x64 | Tested |
| OBS Studio 33.0.3 (x64) | Tested with the harness sender |
| OBS Studio 33.1.0-beta1 | Harness-level testing only; not supported |
| Cubase | PENDING operator sign-off (T09–T11, T19, T21) |
| Sample rates and block sizes | Filled in from the M7 trials |

## Known issues and limits

- The binaries are unsigned. Windows SmartScreen or antivirus tools may warn.
- Upgrading from StreamBridge keeps Cubase project settings. In OBS the old source shows as missing.
  Add a **Patient Zero** source and choose the same vector (see INSTALL.md).
- Never install StreamBridge and Patient Zero side by side: they share VST3 class IDs.
- Audio-to-video synchronisation in a real Cubase and OBS setup (T21) is not yet measured.

## Checksums

`SHA256SUMS.txt` lists every file in the package.
