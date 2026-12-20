# Patient Zero 0.1.0 · install, upgrade, rollback, uninstall

Patient Zero is a matched pair: a VST3 effect for Cubase and an audio source for OBS Studio. Use both binaries from the same release. Nothing else is installed: no driver, no service, no network rule and no administrator component. Both plug-ins run as your normal Windows user.

Check the files against `SHA256SUMS.txt` before installing:

```powershell
Get-FileHash .\vst3\patient-zero.vst3\Contents\x86_64-win\patient-zero.vst3, .\obs\patient-zero-obs\bin\64bit\patient-zero-obs.dll
```

## Install

1. **Close Cubase and OBS.**
2. **Cubase (VST3).** Copy the whole folder `vst3\patient-zero.vst3` (not just the inner file) to `%LOCALAPPDATA%\Programs\Common\VST3\`. Check that `%ProgramFiles%\Common Files\VST3\` holds no other copy of `patient-zero.vst3` or `streambridge-send.vst3`. Two bundles with the same class IDs must never be installed together.
3. **OBS.** Copy the folder `obs\patient-zero-obs` to `%ProgramData%\obs-studio\plugins\`. The result is:

   ```text
   %ProgramData%\obs-studio\plugins\patient-zero-obs\bin\64bit\patient-zero-obs.dll
   %ProgramData%\obs-studio\plugins\patient-zero-obs\data\locale\en-US.ini
   ```

   For a **portable** OBS (a folder containing `portable_mode.txt`), copy `patient-zero-obs.dll` to `<OBS folder>\obs-plugins\64bit\` and `en-US.ini` to `<OBS folder>\data\obs-plugins\patient-zero-obs\locale\`. Portable OBS does not scan `%ProgramData%`.
4. **Set OBS to 48 kHz stereo.** In OBS open **Settings → Audio** and set **Sample Rate** to 48 kHz and **Channels** to Stereo, then restart OBS (OBS applies a rate change only after a restart). The Patient Zero source always plays out at 48 kHz. At any other OBS rate it stays silent and its properties show "Set OBS to 48 kHz stereo". Cubase can run at 44.1, 48 or 96 kHz: the source converts to 48 kHz.
5. Start Cubase and let it scan. Start OBS and check its log (**Help → Log Files → View Current Log**) for `[patient-zero-obs] loaded` and the path it loaded from.
6. Follow the operator guide (`docs/10-operations.md` in the source archive): Patient Zero on a post-fader insert, output vector **A**, then **Sources → + → Patient Zero** in OBS with output vector **A**.

## Upgrade from a pre-0.1.0 test build (StreamBridge)

Earlier test builds were called StreamBridge (`streambridge-send.vst3`, `streambridge-obs.dll`). They use different Windows object names, so an old sender and a new receiver never see each other.

1. Close both applications. Copy your OBS scene collection somewhere safe (**Scene Collection → Export**).
2. Delete `streambridge-send.vst3` from every VST3 folder and the `streambridge-obs` module from OBS (its DLL and its `data` folder). Then install as above.
3. **Cubase projects keep their setting.** The class IDs and the saved state did not change, so the insert opens as Patient Zero with the same output vector.
4. **OBS scene collections do not.** The old source type `streambridge_audio_v1` no longer exists, so OBS shows it as missing. Delete it and add a **Patient Zero** source with the same output vector.

## Roll back

Close both applications. Delete `patient-zero.vst3` and the `patient-zero-obs` module (DLL and data). Reinstall the previous pair and restore the scene collection you exported. A project saved with 0.1.0 opens in the previous sender with the same output vector, because the state format is unchanged.

## Uninstall

Close both applications. Delete `%LOCALAPPDATA%\Programs\Common\VST3\patient-zero.vst3` and `%ProgramData%\obs-studio\plugins\patient-zero-obs`. Remove any Patient Zero sources from your scene collections first if you want to avoid "missing source" entries. The shared memory used between the plug-ins disappears when both applications close. Nothing else needs to be removed, and your Cubase and OBS settings are not touched.
