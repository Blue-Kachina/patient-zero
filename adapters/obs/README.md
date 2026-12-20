# Patient Zero for OBS (`patient-zero-obs`)

Native libobs audio input that plays one Patient Zero output vector (route A–H) into the OBS mixer.
Contract: [docs/05](../../docs/05-obs.md). Licence: **GPL-2.0-or-later** (see [LICENSE](LICENSE));
the MIT core in `../../core` and `../../platform/win` is linked in under that licence boundary
([docs/07](../../docs/07-build.md)).

Imported from a clean export of `obsproject/obs-plugintemplate` @ `3e7d7ac3` (pin in
[cmake/dependencies.lock.json](../../cmake/dependencies.lock.json)); `.git` and `.github` were not
copied. Changes from the template: `buildspec.json` product fields, C++20 plus the repository core
in `CMakeLists.txt`, `src/` and `data/locale/en-US.ini`.

| Persisted interface | Value |
|---|---|
| DLL / module / data folder | `patient-zero-obs` |
| Source ID | `patient_zero_audio_v1` |
| Setting | `route` (int, 0 = Off, 1–8 = A–H) |

## Build (Windows x64)

`.deps/` (obs-studio 31.1.1, obs-deps 2025-07-11) and an untracked `CMakeUserPresets.json` with a
`windows-x64-local` preset (Windows SDK 10.0.26100.0) are needed; both are ignored by Git.

```powershell
cmake --preset windows-x64-local
cmake --build --preset windows-x64-local
```

Output: `build_x64/RelWithDebInfo/patient-zero-obs.dll`. Do not copy it into a production OBS:
[tools/scripts/Invoke-ObsM3aTrial.ps1](../../tools/scripts/Invoke-ObsM3aTrial.ps1) stages it into an
isolated portable OBS for testing.
