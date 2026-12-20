# M7 operator runbook · the gates that need Cubase, a camera or a person

[Verification](../docs/09-verification.md) / [Trial template](trial-template.md) / [Progress](progress.md)

These steps cover the M7 checks that automation cannot run: everything in a real Cubase session, the A/V sync measurement and the `%ProgramData%` install. The harness-level versions (SDK test host in place of Cubase, isolated portable OBS) are already automated and recorded in [progress](progress.md), Session 14 (M7). Record each run in a copy of [trial-template](trial-template.md), with PASS / FAIL / BLOCKED / NOT RUN per test ID. Keep recordings and traces outside Git.

## 0 · Setup (once)

- **Binaries.** Use the staged release folder `out\release\patient-zero-0.1.0-win-x64\` and install it as [INSTALL.md](../docs/release/INSTALL.md) says. Delete any old `streambridge-send.vst3` from the system VST3 folder first. It shares class IDs with Patient Zero.
- **Tools.** Build the test tools once: `cmake --preset ipc-win-x64`, then `cmake --build --preset ipc-win-x64`. The tools are `out\ipc\tools\ipc\RelWithDebInfo\sb-inspect.exe` and `sb-consume.exe`. They are test-only and are not part of the release.
- **Sender trace.** Make an empty folder, for example `D:\pz-trace`. Start Cubase from a PowerShell window with the variable set, so that only this Cubase session writes the trace:

  ```powershell
  $env:SB_SEND_REPORT_DIR = 'D:\pz-trace'; & 'C:\Program Files\Steinberg\Cubase 16\Cubase16.exe'
  ```

  Each deactivation of the plug-in appends one JSON line to `patient-zero-<pid>.jsonl`. It records calls per mode, block sizes and drop counters. It never contains audio.
- **Record per run.** Cubase build (Help → About), project rate, ASIO driver and buffer, ASIO-Guard on/off, processing precision (32/64-bit), insert position, OBS version and encoder.
- **Test project.** Use a scratch project, never a real one.

## 1 · Cubase scan and install (T09, T22 install leg)

1. With Cubase closed, install the pair. Start Cubase. In **Studio → VST Plug-in Manager**, check that **Patient Zero** (vendor Otitis Media) is listed once and not blocklisted.
2. Start OBS (installed, not portable). In the current log, check for `[patient-zero-obs] loaded` with the path under `%ProgramData%\obs-studio\plugins\patient-zero-obs\bin\64bit\`. This is the only check of the `%ProgramData%` layout. **Pass:** that line is present and no second copy is loaded.
3. On OBS 33.1 or later, OBS's own VST3 scanner also loads Patient Zero at startup. Check that its log says `[VST3 Scanner] Completed scan` and that OBS starts normally.

## 2 · Sender behaviour in Cubase (T09, T10)

On a stereo test track, insert Patient Zero post-fader and set **Output vector** to **A**. Run `sb-consume --route A --seconds 600 --json --signal none` while **OBS is closed**, so that the tool is the reader.

| Step | Expected |
|---|---|
| Default on a new insert | Output vector **Off**, Status **Off** |
| Play; move the fader | `sb-consume` frames advance; level follows the fader |
| Bypass on, then off | Sending stops while bypassed and resumes afterwards; monitoring unchanged |
| Duplicate the track | The copy shows **Vector in use**; the original keeps sending |
| Stop the transport, monitor a live input | Still captured (Real-time calls rise in the trace) |
| Seek and cycle; ASIO-Guard on and off | No kPrefetch or kOffline frames in the capture (trace `prefetch_calls` / `offline_calls` may be > 0; nothing is emitted for them) |
| Export audio (offline) | Nothing is sent; the export is identical with Patient Zero bypassed and active (null test below) |
| Save, close, reopen the project | Output vector A restored |
| Silence for 2 min, then play | Sending resumes on the first block (no permanent silence) |
| Open the Specimen editor (R4) | Opens at 720×420 and shows the current vector; clicking **B**, then **A**, changes Output vector in the generic list too; the status line follows Status (SENDING in red while OBS hears it) |
| Drag the editor narrower than 600 px; close and reopen it | Snaps to the 480×300 compact layout and reopens at that size; on a 150 % display it is sharp, not blurred |
| Keep the editor open during playback for 5 min | No audio drop-outs beyond the control (the editor never touches the audio path) |

**Null test.** Render the same section twice as 32-bit float with dither, normalisation and fades off, once with Patient Zero bypassed and once active. In Cubase, place both renders on two tracks, invert the polarity of one and render the sum. **Pass:** the sum is digital silence (peak −∞ dBFS). After the session, keep the `D:\pz-trace\patient-zero-*.jsonl` lines.

## 3 · Recording drill in Cubase (T11)

1. Generate the drill file: `python -I verification\audio_check.py generate D:\pz-drill\input.wav`. Import it into the test project at 48 kHz on a stereo track routed to Stereo Out. Put Patient Zero last on Stereo Out, on output vector A.
2. In OBS, use a Patient Zero source on vector A at 0 dB, monitoring off, on recording track 1 only. Disable Desktop Audio and Mic/Aux. Recording format: MKV, or WAV for audio only.
3. Wait about 20 s after OBS shows LIVE. Start the OBS recording, play the clip, then stop the recording 2 s after the clip ends.
4. Extract track 1 to WAV if you recorded MKV: `ffmpeg -i rec.mkv -map 0:a:0 -c:a pcm_s16le t11.wav`. Then run `python -I verification\audio_check.py check t11.wav`.
5. Close and reopen the project and the OBS scene collection, and repeat. While Cubase is playing, close OBS and listen for any glitch in Cubase.

**Pass:** both checker runs exit 0, the routing survives the reopen, and Cubase's monitoring is undisturbed when OBS closes.

## 4 · Callback cost in Cubase (T19)

Use the reference guitar chain at 48 kHz with ASIO buffers of 64, 128, 256 and 512. For each buffer, play the same 5-minute passage four times:

| Run | Patient Zero | OBS |
|---|---|---|
| control | not inserted | closed |
| enabled | inserted on vector A | running, LIVE |
| receiver stopped | inserted on vector A | closed |
| receiver overloaded | inserted on vector A | process suspended for 30 s mid-run (Resource Monitor → right-click obs64.exe → Suspend Process, then Resume) |

For each run, record from **Studio → Audio Performance**: the real-time peak, the ASIO-Guard peak and the overload (drop-out) counter. Then reset the meter. **Pass:** the enabled, stopped and overloaded runs show no more drop-outs than the control, and their peak is within the control's run-to-run spread. Cubase reports no percentiles. The p99.9 figure comes from the harness run (`tools/scripts/Invoke-T19Cost.ps1`, in progress Session 14). If the control itself drops out, fix that first.

## 5 · Soak with a real interface clock (T20, primary configuration)

Run the harness soak first: `tools/scripts/Invoke-T20Soak.ps1`. Then do the real-host soak. Play a long Cubase passage on loop for at least 2 hours, with Patient Zero on vector A and OBS recording (x264, normal scene) at the same time. Check the OBS source's properties every 30 min and write down: correction ppm, buffered ms, pre-pop range, lateness p99/max, and gaps, starvations, overruns and reconnects.

**Pass:** zero gaps, starvations and overruns after the first minute; buffered stays near the target; the correction settles to a steady value. On an interface with its own crystal, a non-zero steady value (tens of ppm) is expected. It is the first evidence that drift correction works against an independent clock, which Session 11 could not show. Search the OBS log for `adding .* milliseconds of audio buffering` and copy any matches.

## 6 · A/V sync (T21)

1. Set up a camera (or capture card) and Patient Zero in the same OBS scene. Make a synchronised event that the camera sees and the mix hears: for example, a clapperboard or two sticks struck in frame, picked up by a microphone that goes through Cubase. Keyboard clicks and the DAW playhead are not reliable references.
2. Record 3 events at the start, 3 in the middle and 3 at the end of a recording of at least 30 min. Note the video frame rate.
3. In an editor that can step frames, measure for each event: Δ = audio onset − picture onset, in ms. The uncertainty is ± half a frame period (±16.7 ms at 30 fps, ±8.3 ms at 60 fps).
4. Calibrate once: if Δ is negative (audio early), set the Patient Zero source's **Sync Offset** in OBS Advanced Audio Properties to about |Δ| ms. If Δ is positive, delay the video instead. Repeat the recording.

**Pass:** after calibration, the mean residual Δ is within one video frame, and the change from start to end is no more than one frame. Record the camera and processing chain, because Δ includes them.

## 7 · After the session

Put the Cubase and OBS log excerpts (sanitised), the trace lines and the checker output in the trial record. Mark each of T09, T10, T11, T19, T20 (primary), T21 and the T22 `%ProgramData%` leg PASS / FAIL / BLOCKED / NOT RUN. To roll back, follow [INSTALL.md](../docs/release/INSTALL.md).
