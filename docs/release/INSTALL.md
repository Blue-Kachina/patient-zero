# Patient Zero 0.1.0 · install, upgrade, rollback, uninstall

Patient Zero is a matched pair: a VST3 effect for Cubase and an audio source for OBS Studio. Use both binaries from the same release. Nothing else is installed: no driver, no service, no network rule and no administrator component. Both plug-ins run as your normal Windows user. The setup script only copies files and keeps a backup and an install record in `%LOCALAPPDATA%\PatientZero\`.

## Install with the script (recommended)

Unzip the release, close Cubase and OBS, and double-click **`Install.cmd`**. It runs `Setup-PatientZero.ps1` with Windows PowerShell and:

1. Checks every file it installs against `SHA256SUMS.txt`, and stops if one is damaged.
2. Stops if Cubase, Nuendo or OBS is still running.
3. Looks for other copies that must not sit next to this one: `patient-zero.vst3` or the old `streambridge-send.vst3` in your VST3 folders (they share class IDs), and `patient-zero-obs` or `streambridge-obs` in OBS's plug-in folders. It lists them and moves them aside only if you answer **y**.
4. Moves an installed earlier version to a backup in `%LOCALAPPDATA%\PatientZero\backup\` (outside every plug-in folder, so Cubase and OBS never load it).
5. Copies the VST3 bundle to `%LOCALAPPDATA%\Programs\Common\VST3\` and the OBS module to `%ProgramData%\obs-studio\plugins\`, then checks the copied bytes. If anything fails, it puts the previous files back.

Windows asks for administrator permission (UAC) when a folder needs it, usually `%ProgramData%\obs-studio\plugins`. That is the only step that runs elevated. The plug-ins themselves never need administrator rights.

- **Undo the last install** (go back to the version it replaced): double-click **`Restore.cmd`**.
- **Uninstall**: double-click **`Uninstall.cmd`**. It removes only the Patient Zero bundle and module. Backups stay in `%LOCALAPPDATA%\PatientZero\backup\` until you delete that folder.
- **Portable OBS** (a folder containing `portable_mode.txt`): from PowerShell in the release folder run `.\Install.cmd -PortableObs "D:\path\to\obs"`. Add `-SkipVst3` or `-SkipObs` to install one half only, and `-DryRun` to see what would change.

Then continue with step 4 of the manual steps below (OBS audio format), and steps 5 and 6. For recording with the Cubase transport, see [Optional: OBS recording follows the Cubase transport](#optional-obs-recording-follows-the-cubase-transport).

## Install by hand

Check the files against `SHA256SUMS.txt` before installing:

```powershell
Get-FileHash .\vst3\patient-zero.vst3\Contents\x86_64-win\patient-zero.vst3, .\obs\patient-zero-obs\bin\64bit\patient-zero-obs.dll
```

1. **Close Cubase and OBS.**
2. **Cubase (VST3).** Copy the whole folder `vst3\patient-zero.vst3` (not just the inner file) to `%LOCALAPPDATA%\Programs\Common\VST3\`. Check that `%ProgramFiles%\Common Files\VST3\` holds no other copy of `patient-zero.vst3` or `streambridge-send.vst3`. Two bundles with the same class IDs must never be installed together.
3. **OBS.** Copy the folder `obs\patient-zero-obs` to `%ProgramData%\obs-studio\plugins\`. The result is:

   ```text
   %ProgramData%\obs-studio\plugins\patient-zero-obs\bin\64bit\patient-zero-obs.dll
   %ProgramData%\obs-studio\plugins\patient-zero-obs\data\locale\en-US.ini
   ```

   For a **portable** OBS (a folder containing `portable_mode.txt`), copy `patient-zero-obs.dll` to `<OBS folder>\obs-plugins\64bit\` and `en-US.ini` to `<OBS folder>\data\obs-plugins\patient-zero-obs\locale\`. Portable OBS does not scan `%ProgramData%`.
4. **Check OBS's audio format.** In OBS open **Settings → Audio**: **Sample Rate** must be 44.1 kHz or 48 kHz and **Channels** Stereo (OBS applies a change only after a restart). At any other setting the source stays silent and its properties say "Set OBS to 44.1 or 48 kHz stereo". The Cubase project can run at 44.1, 48 or 96 kHz.
   Optional OBS modules sit next to it in `obs\`: `patient-zero-follow` (OBS recording follows the Cubase transport) and `patient-zero-panel` (a Patient Zero dock under **View → Docks**). Copy each folder the same way, or run `Install-WithFollow.cmd` / `Install-Full.cmd` (both modules) instead of copying by hand.
5. Start Cubase and let it scan. Start OBS and check its log (**Help → Log Files → View Current Log**) for `[patient-zero-obs] loaded` and the path it loaded from.
6. Follow the operator guide (`docs/10-operations.md` in the source archive): Patient Zero on a post-fader insert, output vector **A**, then **Sources → + → Patient Zero** in OBS with output vector **A**.

## Optional: OBS recording follows the Cubase transport

Needs the `patient-zero-follow` module and the Patient Zero dock (`Install-WithFollow.cmd` or `Install-Full.cmd`; both install the two). Restart OBS after installing.

**Start and stop with Cubase.** Open the **Patient Zero** dock (**View → Docks → Patient Zero**), click the **gear** at its top right, and turn on **Start and stop OBS recording with the Cubase transport**. The setting applies to every Patient Zero source and stays on across OBS restarts. A red dot on the gear shows it is on.

**Updating from an earlier build:** the setting used to be a tick box in each source's properties. That tick is not carried over, so turn the switch on once in the dock after updating.
- Cubase Play or Record starts an OBS recording, using OBS's own recording settings. Stop ends it 1.5 s later.
- OBS follows the Patient Zero sources that are in the scene showing in Program. With several, it follows one of them (the dock marks its row **FOLLOWED**); they all hear the same Cubase. If two disagree for more than a second (for example, two different DAWs), nothing happens and the dock says **SOURCES DISAGREE**.
- A recording you start or stop yourself is never stopped or restarted against you.
- **A real-time export in Cubase counts as playback** and starts a recording. Offline export does not. Turn the switch off before a real-time export you don't want recorded.
- OBS needs about 0.5–1.5 s to get its encoder going, so the first moment after Play is not in the file. Turn on Cubase **Transport → Pre-roll** (about 1.5 s or more), or start playback a bar early.

**One file each time Cubase plays (for example, one file per range of a multi-range real-time export).** In the same popover, also turn on **New file each time Cubase plays**. OBS then starts a new file whenever Cubase plays again during a take, without stopping the recording. OBS must be set up for this; otherwise the take stays in one file:

1. **Settings → Output**, set **Output Mode** to **Advanced**.
2. **Recording** tab:
   - **Type**: **Standard**. Custom Output (FFmpeg) cannot split.
   - Tick **Automatic File Splitting** and choose **Only split manually**.
3. **Keyframe Interval: 1 s.** OBS can only start a new file at a video keyframe. With the default (0 = auto) a new file can begin several seconds after Cubase plays. Set it under the encoder settings on the Recording tab. If the Recording tab's **Video Encoder** is **(Use stream encoder)**, set it on the **Streaming** tab instead.
4. In Cubase, turn on **Pre-roll** (about 1.5 s or more). A new file starts up to about 1 s after Cubase plays again, so the pre-roll keeps the music from being cut.

Under the switches the popover says what OBS needs; the line turns amber while both switches are on and steps 1–2 are not done. If you miss it, the OBS log (**Help → Log Files → View Current Log**) says `OBS did not split the file` once. Files are named by OBS's own file-name format, not by Cubase markers. No new file is started within 2 s of the previous one.

## Upgrade from a pre-0.1.0 test build (StreamBridge)

Earlier test builds were called StreamBridge (`streambridge-send.vst3`, `streambridge-obs.dll`). They use different Windows object names, so an old sender and a new receiver never see each other.

1. Close both applications. Copy your OBS scene collection somewhere safe (**Scene Collection → Export**).
2. Delete `streambridge-send.vst3` from every VST3 folder and the `streambridge-obs` module from OBS (its DLL and its `data` folder). Then install as above.
3. **Cubase projects keep their setting.** The class IDs and the saved state did not change, so the insert opens as Patient Zero with the same output vector.
4. **OBS scene collections do not.** The old source type `streambridge_audio_v1` no longer exists, so OBS shows it as missing. Delete it and add a **Patient Zero** source with the same output vector.

## Roll back

If you installed with the script, double-click `Restore.cmd`. By hand: close both applications. Delete `patient-zero.vst3` and the `patient-zero-obs` module (DLL and data). Reinstall the previous pair and restore the scene collection you exported. A project saved with 0.1.0 opens in the previous sender with the same output vector, because the state format is unchanged.

## Uninstall

If you installed with the script, double-click `Uninstall.cmd`. By hand: close both applications. Delete `%LOCALAPPDATA%\Programs\Common\VST3\patient-zero.vst3` and `%ProgramData%\obs-studio\plugins\patient-zero-obs`. Remove any Patient Zero sources from your scene collections first if you want to avoid "missing source" entries. The shared memory used between the plug-ins disappears when both applications close. Nothing else needs to be removed, and your Cubase and OBS settings are not touched.
