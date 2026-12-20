# M8 trial records · 20 December 2026

[Transport follow](../docs/12-transport-follow.md) / [Progress](progress.md) / [Trial template](trial-template.md)

The owner tried the installed release live in Cubase and OBS. The figures below come from the OBS session log (`%APPDATA%\obs-studio\logs\2026-12-20 11-27-44.txt`, not in Git). The recording itself is personal media and is not referenced or committed.

## Provenance

| Item | Value |
| --- | --- |
| Trial ID | M8-O1 (owner smoke trial) |
| Operator | Owner. Log reading and this record: Claude |
| Build | Release `0.1.0` staged from `408a9b1`. Installed with `Setup-PatientZero.ps1 -Action Install -Follow` into the `%ProgramData%` layout ([progress](progress.md), Session 20b) |
| Windows / hardware | As in [M7 trials](m7-trials.md#common-provenance) |
| OBS | 33.1.0-beta1, the owner's installed profile, 44.1 kHz audio. NVENC advanced recording to MKV. Both modules loaded; the companion logged `loaded (built against libobs API 31.1.1, runtime 33.1.0-beta1)` |
| Cubase | Owner's install and project, at 44.1 kHz. Patient Zero on route A; build and buffer not recorded |
| Sources | One `Patient Zero` source (output vector 1), with `follow_transport` on and in Program |

## Observations (OBS log)

| Time | Event |
| --- | --- |
| 11:27:47.083 | Vector A `PRIME -> LIVE` (gaps 0, starvations 0, reconnects 0) |
| 11:28:24.749 | `follow: start requested (Cubase playing)` |
| 11:28:24.856 | `Recording Start` — **107 ms** after the request |
| 11:28:35.916 | `follow: stop requested (Cubase stopped for the hold time)`. Cubase stopped about 11:28:34.4 (1.5 s hold) |
| 11:28:36.521 | `Recording Stop` — 605 ms after the request, file finalised |

Derived figures:
- One play and stop produced exactly one recording. It ran about 11.7 s, for about 9.7 s of Cubase playback.
- The tail after Cubase stopped is about 2.1 s: the 1.5 s hold plus OBS's stop time.
- The recording starts about 0.1–0.15 s after Cubase starts playing. That is the 107 ms OBS start time, plus the transport edge reaching OBS (5–35 ms in `m8-transport`) and up to one video tick. **Audio played in that window is not in the file.** For a music video, start playback a bar before the music (or use pre-roll).
- No warning or error lines from `patient-zero-obs` or `patient-zero-follow`. The source stayed LIVE throughout. The only warning after the stop is OBS's own `2 frames left in the queue on closing` from the encoder.
- OBS was still running when this was recorded, so unloading the companion at OBS exit was not observed.

## Disposition

| Test | Expected | Actual | Result |
|---|---|---|---|
| Companion load in real OBS | Loads; follow checkbox enabled | Loaded on 33.1.0-beta1; owner ticked the box | **PASS** |
| Play → record start | One recording starts | Started 107 ms after the request | **PASS** |
| Stop → record stop after hold | Stops after 1.5 s | Requested at hold expiry, stopped 0.6 s later | **PASS** |
| Audio path during the take | LIVE, no gaps | LIVE, no gaps | **PASS** |
| Owner's verdict | Usable for music videos | "It's gamechanging!" | **PASS** (owner-reported) |
| Record, cycle, locate while playing, pre-roll, real-time and offline export, silence suspend, project close while recording | See [12](../docs/12-transport-follow.md) trial table | Not tried | NOT RUN |
| Manual recording left alone, manual stop blocks restart, two followers (fail closed), unload at OBS exit, scene switch mid-take | See 12 | Not tried | NOT RUN |

**Overall:** the basic play/stop path is qualified on the owner's setup. M8 stays partly qualified until the NOT RUN rows are tried.
