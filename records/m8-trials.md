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

## M8-O2 · Real-time export of two cycle-marker ranges

Owner, 12:51:53. Cubase real-time export of two cycle-marker ranges in one export: range 10 is 3.463 s and range 11 is 6.926 s (44.1 kHz mono WAVs). OBS 33.1.0-beta1 session log `2026-12-20 12-30-15.txt`. The video's audio is AAC and no decoder was available, so the ranges are placed from log timing only (± one 33 ms tick).

| Time | Event |
| --- | --- |
| 12:51:53.651 | Vector A `LIVE -> WAIT` (reconnects 5): Cubase restarted the plug-in's processing as the export began |
| 12:51:53.918 | `start requested (Cubase playing)`. Route re-attached (reconnects 6) |
| 12:51:53.981 | `Recording Start` (63 ms) |
| 12:51:59.685 | `holding - transport unknown`: range 10 ended. 5.77 s of playing for a 3.46 s range |
| 12:52:00.751 | `holding - transport unknown` again, then playing again: range 11 began. Gap ≈ 1.07 s; reconnects went from 6 to 8 across it without a logged WAIT |
| 12:52:10.218 | `holding - transport unknown`, vector A `LIVE -> WAIT` (reconnects 8 → 9): range 11 ended. 9.47 s of playing for a 6.93 s range |
| 12:52:11.985 | `stop requested (Cubase stopped for the hold time)` |
| 12:52:12.584 | `Recording Stop`. One file, about 18.6 s |

Findings:
- **One recording for the whole export queue**, as the owner observed. Between ranges Cubase does not just stop the transport. It restarts the plug-in's processing, so the route detaches and the transport reads **unknown**, not stopped. The owned take is held through unknown (up to `unknown_timeout`, 60 s), so it continued. The gap was only ≈ 1.1 s anyway, under the 1.5 s stop hold.
- Each range played for ≈ 2.3–2.5 s longer than its WAV. Cubase's real-time export adds pre-roll or post-roll; which end it falls on can't be told without decoding the audio.
- **The first file starts late.** The video holds 541 frames at 30 fps (18.03 s) for 18.60 s between `Recording Start` and `Recording Stop`. About 0.6 s, most likely at the start, never reached the file. NVENC keyframes in it are at 0, 1.3, 2.0 and 8.3 s (automatic interval). Read from MKV block timestamps only; the audio was not decoded.
- Audio stayed bit-for-bit LIVE apart from the reconnects: 0 gaps, 0 starvations. Each reconnect re-primed within about 70 ms.
- Earlier in the same session, OBS logged short separate takes at 12:51:18, 12:51:23 and 12:51:42, about 2–5 s each. They were separate because Cubase stopped for longer than the hold between them.

| Test | Expected | Actual | Result |
|---|---|---|---|
| Real-time export starts and stops a recording | One take covering the export | One take from export start to 1.5 s after the queue finished | **PASS** |
| One file per cycle-marker range | Not a design goal yet | One file | Not supported in this build. Added as R8 (`follow_split`), see M8-I1 |

## M8-I1 · Split on replay (R8), isolated portable OBS

Claude, 13:04–13:07. `tools/scripts/Invoke-M8SplitTrial.ps1`, working tree on `c45cb8e` plus the R8 change. Portable OBS copies under `out/m8/host-*`: Advanced output, MKV, x264 CBR 2500 veryfast with 1 s keyframes, manual file splitting on (off with `-NoObsSplit`). One Patient Zero source on route C with `follow_transport` and `follow_split` on. `sb-publish` stereo-id at 48 kHz with the transport `stop@1s, play@10s, stop@16s, play@17s, none@23s, play@24s, stop@30s`. The second gap is a 1 s unknown, like the gap between export ranges. Evidence in `out/m8/split-*` (not in Git).

| Run | Result | Files (s, from MKV Duration) | Split request → OBS "Changing output file" |
|---|---|---|---|
| 33.1.0-beta1, splitting on | **PASS** 13/13 | 6.058 / 7.018 / 8.566 | 374 ms, 371 ms |
| 33.0.3, splitting on | **PASS** 13/13 | 6.058 / 7.018 / 8.566 | 341 ms, 338 ms |
| 33.1.0-beta1, `-NoObsSplit` | **PASS** 11/11 (after correcting the script, below) | one file, 21.566 | refused; `OBS did not split the file` logged once |

- Each run had one Recording Start and one Recording Stop; the stop came after the 1.5 s hold. The companion unloaded and OBS closed gracefully, with no crash report.
- Both splits were requested 7.0 s apart, at the replay edges. The cut lands on the next 1 s keyframe, about 0.37 s later. Those first 0.37 s of each new range end up at the end of the previous file.
- **File 1 holds 180 frames (6.0 s) for 7.33 s between `Recording Start` and the first cut.** About 1.3 s at the start of the take never reached the file (x264 start, first recording of the OBS session). Files 2 and 3 match the wall clock, so a split loses nothing.
- The first `-NoObsSplit` run failed one check, "one split requested: 2". The script expected one request, but the designed behaviour (unit test `refused_split_is_reported_once`) asks again at every replay and logs the refusal once. The script's expectation was corrected to "split asked at each replay = 2" and the run repeated: PASS. Module behaviour was not changed.
- Not covered: Cubase itself (owner trial), NVENC, and a split during a real multi-range export.

## M8-O3 · Multi-range real-time export with split on replay (owner)

Owner, 13:15:59. Installed release `ce0bb90` (R8) with the follow companion and panel. OBS 33.1.0-beta1 in Advanced output: MKV, NVENC with `keyint: 30` (1 s at 30 fps), manual file splitting, **New file each time Cubase plays** ticked. Cubase real-time export of cycle-marker ranges 10 (3.463 s) and 11 (6.926 s), both 44.1 kHz 24-bit mono WAVs, with Cubase **pre-roll on**: 16 bars at 225.25 BPM in 1/4, so one bar is 0.266 s and the pre-roll is **4.26 s** as set. Figures come from the OBS log and the MKV block timestamps; the audio was not decoded.

| Time | Event |
| --- | --- |
| 13:15:59.814 | `start requested (Cubase playing)` |
| 13:15:59.888 | `Recording Start`, file 1 |
| 13:16:05.713 | `holding - transport unknown`: range 10 ended (5.90 s of playing) |
| 13:16:06.780 | `holding - transport unknown` again. No split between the two lines, so the transport was not playing there |
| 13:16:07.047 | `new file requested (Cubase played again)`: range 11 began |
| 13:16:07.881 | OBS `Changing output file`, file 2 — **834 ms** after the request (next keyframe) |
| 13:16:16.280 | `holding - transport unknown`: range 11 ended (9.23 s of playing) |
| 13:16:18.047 / 18.651 | stop requested after the hold / `Recording Stop` |

| File | Video frames (30 fps) | Wall time it covers | Note |
|---|---|---|---|
| `13-15-59.mkv` | 220 (7.33 s) | 7.99 s (Start to cut) | About 0.66 s at the start is not in the file (encoder start, as in M8-O2) |
| `13-16-07.mkv` | 325 (10.83 s) | 10.77 s (cut to Stop) | Nothing lost |

- **Extra playing time does not match the pre-roll as set.** Each range played about 2.3–2.4 s longer than its WAV (2.44 s and 2.31 s, from the log edges ±33 ms), not the 4.26 s of pre-roll set. The real-time export may apply less pre-roll than set, or part of the extra time is a tail after the range. **Unresolved without decoding the audio.** If at least about 0.9 s of the extra is before the music, both losses fall in silence: 0.66 s at the start of file 1 and the 0.83 s cut lag. The owner reports the result looks right, but whether each range starts whole has not been checked against the audio.
- Exactly one split; no sliver file from the two unknown gaps between the ranges. Audio stayed bit-for-bit LIVE with 0 gaps and 0 starvations through 4 reconnects. The companion logged `unloaded` when OBS closed (13:18:08).

| Test | Expected | Actual | Result |
|---|---|---|---|
| One file per export range (R8) | 2 files | 2 files | **PASS** (owner: "That pretty much nailed it") |
| Range starts not cut | Cut lag and start latency inside the pre-roll | 0.66 s and 0.83 s; how much of the 2.4 s extra comes before the music is unknown | **NOT VERIFIED** (owner: looks right) |
| Companion unload at OBS exit | `unloaded`, no crash | `unloaded` | **PASS** |
