# 10 · Operator guide for the planned plug-ins

[Build and staging](07-build.md) / [Recording drill](09-verification.md) / [Trial sheet](../records/trial-template.md)

Use after the binaries are built. Product labels follow [R3](01-product.md#decision-log--revisions): Patient Zero by Otitis Media, with routes shown as **output vectors**. Cubase settings below follow its version 16 Windows documentation. Check the exact host build in About.

## First connection

1. Start with the portable OBS profile and a copy of the Cubase project. Keep the MOTU selected in **Edit → Settings → Audio**. Retain the working ASIO buffer. For the first trial use a 48 kHz project and stereo 48 kHz OBS. OBS may also run at 44.1 kHz stereo ([R5](01-product.md#decision-log--revisions)); the Cubase project can be 44.1, 48 or 96 kHz either way. Use an existing test project or a new one to avoid modifying the sample rate of an actual song.
2. In the Cubase MixConsole, add **Patient Zero** in a post-fader insert slot on **Stereo Out** after the processing you want to capture. Open the plug-in and click **A** in the output vector grid (or set **Output vector** to **A** in the host's generic controls), and make sure **Bypass** is off. The status line at the bottom left reads **SENDING** in red once OBS can hear the track. The default selection is Off. An insert hears what reaches that position. Monitor-only Control Room processing and direct hardware monitoring may be outside that path.
3. In OBS, in the active scene choose **Sources → + → Patient Zero → Create New**. Name it `Cubase Master` and set its output vector to **A**. Keep the source at 0 dB, assign the desired recording/stream track and set monitoring to **Monitor Off**. Listen through the MOTU. Mute any other capture path carrying the same mix.
4. Wait for a connection and play a known test signal. Check stereo meters. Move the Cubase master fader down and confirm the OBS signal follows. Return it to unity. Make and review the short recording in [09](09-verification.md).
5. Reuse the source via **Add Existing** in another scene. Save the Cubase project and OBS collection. Restart either application and verify automatic recovery. Check the selected output vector before every performance.

## Picking the signal

| Goal | Cubase insert location | OBS use |
|---|---|---|
| Full music mix | Last post-fader master insert, A | Send A to program. |
| Just the processed guitar | Stereo guitar group after GENOME and downstream effects, B | Capture B on a separate recording track. |
| Independent stream mix | Dedicated stereo group receiving the desired sends, C | Capture C. Ensure DAW routing doesn't sum C into the main mix twice. |
| Dry stereo test | Test track with no extra effects or dynamics, D | Metering or separate diagnostic recording. |

Route mono instruments through an appropriate stereo group for v1. A master plus its individual stems in the same OBS mix can double the signal and cause phase artifacts. Separate recording tracks keep the option to remix later. If timing between stems is critical, record the multitrack session in Cubase.

## Sync check

Make a test recording with a visible and audible event. Define Δ = audio onset − picture onset. A negative Δ means audio is early. Delay that audio source in OBS Advanced Audio Properties by about |Δ| ms and retest. A positive Δ means picture is early. Delay the video path with an appropriate OBS video delay filter if needed. Record the before/after values and any remaining drift. The measured result includes camera and DAW processing. Do not simply enter the receiver's 40 ms target as a sync offset.

## Recording with the Cubase transport (M8, optional)

Install the separate `patient-zero-follow` module next to `patient-zero-obs` (same matched release; since R9 the installer adds the Patient Zero dock with it), restart OBS, open **View → Docks → Patient Zero**, click the gear and turn on **Start and stop OBS recording with the Cubase transport**. The setting is OBS-wide: it applies to every Patient Zero source and is stored in OBS's user config. The switches are greyed out, with a hint, while the companion is missing. With several sources in Program the companion follows one of them (the row marked FOLLOWED); if two disagree about the transport for more than 1 s, nothing acts and the dock says SOURCES DISAGREE ([12](12-transport-follow.md)). Updating from a build before R9: the old per-source tick is not carried over; turn the switch on once. Cubase Play or Record starts an OBS recording with OBS's own output settings; Stop ends it after 1.5 s. A recording you start or stop yourself is never stopped or restarted against you (a restart waits until Cubase has stopped once). If the transport becomes unknown (plug-in suspended, project closed) a take started by the companion is kept for up to 60 s, then stopped. The companion never streams.

**Real-time export looks like playback and starts a recording.** Offline export does not. Turn the switch off before a real-time export you do not want recorded. OBS needs a moment to start its encoder; use Cubase pre-roll if the first beat is missing from the file. Each start and stop appears in the OBS log as a `[patient-zero-follow] follow: ...` line.

**One file per Cubase play, or per export range (optional).** Also turn on **New file each time Cubase plays** in the Patient Zero dock's gear popover (it applies to every source). The popover’s help line turns amber while both switches are on and steps 1–2 below are not done. The user-facing steps are also in the release's `INSTALL.md`. Then, during a take the companion started, every time Cubase plays again (a quick Stop then Play, or the next range of a multi-range real-time export) OBS starts a new file without stopping. OBS must be set up for it:
1. Settings → Output, Output Mode **Advanced**.
2. Recording tab: tick **Automatic File Splitting** and choose **Only split manually**.
3. Recording tab, encoder: set **Keyframe Interval** to **1 s**. OBS can only cut at a keyframe. With automatic keyframes the cut can land seconds into the next range.

If splitting is off in OBS, the log says `OBS did not split the file` once and the take carries on as one file. A new file starts up to 1 s after Cubase plays again (0.83 s measured), so a range's first moments can end up at the end of the previous file. **Turn on Cubase pre-roll (Transport → Pre-roll), about 1.5 s or more.** The cut then lands in the pre-roll and the music starts whole in its own file. This comes from the start-side delays measured in trials M8-I1 and M8-O3; it is not yet confirmed against the audio. No new file is started within 2 s of the previous one. The first file of every take also misses roughly the first 0.5–1.5 s after OBS starts, while the encoder starts up, so start playback a bar early. If Cubase suspends the plug-in during a silent passage, that can also start a new file mid-song.

## Symptom → diagnostic → correction

| Symptom | First check | Next action |
|---|---|---|
| Effect absent in Cubase | Inspect whole bundle, plug-in blocklist and validator result. | Confirm Windows x64, correct user location, no stale duplicate, restart and rescan. |
| No source entry in OBS | Inspect current startup log for module name and loaded path. | Check DLL name, dependency search, architecture and libobs build API. Avoid Safe Mode when testing third-party modules. |
| Waiting for sender | Compare A–H, plug-in activation, device rate, user session and `sb-inspect` output. | Select a supported rate, matching bus and same non-elevated logon. Confirm the project is active. |
| Busy or wrong performance | Look for duplicated tracks/projects or an independently created OBS input. | Pick another output vector or reuse the existing OBS source. Re-arm a conflicted sender via Off. |
| Live playing works but playback is silent | Read callback-mode counters. | In Cubase 16 use **Edit → Settings → Plug-ins → Effects → Plug-in Information** and test deactivating ASIO-Guard for this effect. Confirm with a repeat recording before retaining the change. |
| First note missing after quiet passage | Compare delivered zero frames with absent callbacks. | In a test profile check **Edit → Settings → Plug-ins → Advanced** and compare the suspend-on-silence option on and off. Record a T16 result. |
| OBS meter moves but recording is silent | Inspect recording track selection and source assignment. | Check the selected audio stream in the player or extract it with FFmpeg. |
| Doubling or comb filtering | Mute the bridge momentarily and listen to the recording. | Remove duplicate desktop capture, extra hardware path or master-plus-stem mix. |
| Clicks at regular intervals | Review q, correction rails, scheduler lateness and loss counts. | Distinguish drift from a CPU stall. Compare the synthetic publisher and real DAW. Run T13/T14. |
| Stable offset versus increasing drift | Compare three marker groups. | Calibrate a constant offset once. Investigate the clock controller if the offset grows. |
| Reconnecting after crash | Inspect heartbeat age and mapping/lease handles. | Allow the old view to retire. Close stale test tools or a paused debugger if it still owns resources. |
| Failure confined to beta | Repeat in portable stable with the same pair. | Retain both logs and use the passing build for production. |

## Retirement and rollback

Stop streaming and recording. Save the test settings and logs. Select Off, remove the insert from the test project and remove the source from the test collection if desired. Close both hosts. Remove only this product's plug-in bundle, matching module DLL, data and private dependencies, or restore the previous matched pair. Do not delete shared runtimes or existing Cubase/OBS configuration. The mapping is pagefile-backed and disappears after the last view and handle close. There is no driver, service or network rule to uninstall.

A useful issue report contains versions, selected bus and sample rates, buffer size, insert position, callback-mode counts, OBS status, relative times, a sanitized log excerpt, reproduction steps and the first failed verification gate. Use synthetic audio for shared examples.
