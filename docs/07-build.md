# 07 · Windows build, dependency control and delivery

[Work plan](08-delivery.md) / [Upstream links](11-evidence.md) / [Operator guide](10-operations.md)

## Build boundaries

Use native Windows x64 with Visual Studio 2022 Build Tools or IDE, Desktop development with C++, MSVC v143, Windows 11 SDK, Git, PowerShell, CMake 3.30.5 or a compatible 3.x release, and Python 3.10+ for reference checks. Use C++20. Record exact versions and compiler flags. CLion is fine with an MSVC toolchain. Ninja can build the portable core. Keep the official Visual Studio generator for initial plug-in builds. WSL can exercise the portable model and DSP logic. It cannot qualify the Win32 adapters or DAW.

**Planned tree.** Keep the existing documents, verification files and records. Create the rest as each milestone requires.

```text
CMakeLists.txt                   core, standalone tools, tests (default no SDK)
CMakePresets.json                planned core-win-x64 preset, optional
cmake/                           dependency lock and compiler helpers
core/                            sb-core, no host ABI or Win32 headers
platform/win/                    sb-win, IPC handles, leases, security, timers
dsp/                             sb-playout, converter adapter
adapters/vst3/                   independent Steinberg CMake entry point
adapters/obs/                    independent obs-plugintemplate entry point
tools/                           sb-publish, sb-consume, sb-inspect
tests/                           unit, process, host harness, acceptance scripts
third_party/                     versioned dependency checkouts
out/                             ignored binaries, logs, local trials and stages
```

Keep top-level projects separate. The OBS template uses its own project metadata, presets and dependency bootstrap. Each entry point can reuse the core via `add_subdirectory` with an explicit private binary path. Link core privately as a static library. No duplicate OBS and VST SDK symbols in the same module. Avoid changing global cache settings for unrelated projects. Use separate CMake build trees, one runtime family within each tree and release-compatible CRTs for distribution. Run `dumpbin /dependents` on both binaries and inspect the actual load logs.

## M0 · Inventory before locking

Use **x64 Native Tools** or a Developer PowerShell. Run these from the new project root. The first commands inspect the workstation. The checkout snippets are implementation steps for an empty dependency directory. Check existing folders first.

```powershell
Get-Command git, cmake, cl, dumpbin, python
git --version
cmake --version
cl 2>&1 | Select-Object -First 3
python --version
git ls-remote --tags https://github.com/steinbergmedia/vst3sdk.git '*3.8*'
git ls-remote --tags https://github.com/libsndfile/libsamplerate.git 'refs/tags/0.2.2*'
git ls-remote https://github.com/obsproject/obs-plugintemplate.git HEAD
```

| Dependency | Initial selection | Pinning rule |
|---|---|---|
| Steinberg VST3 SDK | 3.8.1 reported by upstream CMake when researched | Resolve the actual matching tag/commit and submodules. Verify root CMake VERSION and license. If unavailable, record a separately verified 3.8.x revision and rerun validation. |
| OBS plug-in template | Official Windows-x64 template, Qt and frontend disabled | Record immutable source revision and retain template notices. Use a snapshot with verified dependency hashes. |
| libobs build inputs | First try the template's verified buildspec intact. Inspected snapshot names 31.1.1 and dependencies dated 2025-07-11. | Record actual versions and hashes at checkout. Baseline runtime is 33.0.3. Confirm the required functions exist in the build headers. Never assume template HEAD matches runtime. |
| libsamplerate | 0.2.2 from libsndfile | Pin source revision. Build static for OBS only, or document and package the exact runtime DLL. Record how it was linked. |
| OBS host binaries | Windows x64 ZIP 33.0.3, then 33.1.0-beta1 | Use isolated copies. Check release digests where available. Record SHA-256 and About version, never silently substitute the latest release. |

Source examples use real upstream URLs. Choose the SDK ref from the verified remote tag listing. Do not invent tag spellings. Use an explicit submodule pin or the team's equivalent lockfile.

```powershell
# Developer sets SB_VST_REF to the reviewed ref and SB_OBS_TEMPLATE_REF to the reviewed SHA.
if (-not $env:SB_VST_REF -or -not $env:SB_OBS_TEMPLATE_REF) { throw 'Resolve dependency refs first' }
git clone https://github.com/steinbergmedia/vst3sdk.git third_party/vst3sdk
git -C third_party/vst3sdk checkout --detach $env:SB_VST_REF
git -C third_party/vst3sdk submodule update --init --recursive
git -C third_party/vst3sdk rev-parse HEAD
git -C third_party/vst3sdk submodule status --recursive
git clone --branch 0.2.2 https://github.com/libsndfile/libsamplerate.git third_party/libsamplerate
git -C third_party/libsamplerate rev-parse HEAD
git clone https://github.com/obsproject/obs-plugintemplate.git third_party/obs-template
git -C third_party/obs-template checkout --detach $env:SB_OBS_TEMPLATE_REF
git -C third_party/obs-template rev-parse HEAD
Get-Content third_party/obs-template/buildspec.json
```

Have the implementation agent resolve the environment variables from upstream and set them for the current shell. Verify each native exit code before continuing. For scripted provisioning use a helper checking `$LASTEXITCODE` after each command. Store upstream URLs, license file locations, full SHAs, nested submodule state, buildspec file hash, selected libobs API, shipped dependency list and host digests in `cmake/dependencies.lock.json`. Subsequent clean builds must obey it. Never skip artifact verification to force a configure through.

## Build commands to make true

The following commands become runnable when the respective M0–M4 targets exist. The documentation archive does not include those build files.

```powershell
cmake -S . -B out/core -G "Visual Studio 17 2022" -A x64
cmake --build out/core --config RelWithDebInfo
ctest --test-dir out/core -C RelWithDebInfo --output-on-failure --no-tests=error

cmake -S adapters/vst3 -B out/send -G "Visual Studio 17 2022" -A x64 -DSMTG_CREATE_PLUGIN_LINK=OFF -DSMTG_RUN_VST_VALIDATOR=ON
cmake --build out/send --config Release
Get-ChildItem out/send -Recurse -Filter '*.vst3'
Get-ChildItem out/send -Recurse -Filter 'validator.exe'

Push-Location adapters/obs
try {
    cmake --list-presets
    cmake --preset windows-x64 -DENABLE_QT=OFF -DENABLE_FRONTEND_API=OFF
    cmake --build --preset windows-x64
    cmake --install build_x64 --config RelWithDebInfo --prefix "$PWD/../../out/stage-obs"
} finally {
    Pop-Location
}
```

### VST3 entry point

Use Steinberg's current CMake tutorial [V8]. Add the reviewed SDK source tree via `add_subdirectory`, call `smtg_enable_vst3_sdk()` and `smtg_add_vst3plugin`, link `sdk` and the local core and Windows adapter. Use `smtg_target_configure_version_file` and the example's Windows resource conventions. Keep module metadata and SDK validator enabled. Keep required hosting tools available even if reducing other SDK examples. VSTGUI support was disabled until [R4](01-product.md#decision-log--revisions); it is now enabled for the Specimen editor only (target `vstgui_support`, from the pinned `vstgui4` submodule). Its headers are marked `/external:W0`, so our code keeps `/W4 /WX`. Do not let configure create system links. Resolve actual validator and bundle paths from build output, invoke the validator with the bundle path and save stdout, errors and exit status. Check that both class IDs, bus layout and category match [04](04-vst3.md).

### OBS entry point

Import a reviewed clean export of the template into `adapters/obs`, including its hidden build helpers and license, excluding nested Git metadata and unrelated publishing workflows. Update the template's product fields in `buildspec.json`, keep its generated headers and locale data consistent, and replace its sample source registration. The target must link `OBS::libobs`. Enable C++20 and C for libsamplerate. Use its source-built CMake target verified in that checkout. Disable optional examples and avoid accidental global changes to the OBS MODULE build. Keep the produced DLL stem `patient-zero-obs` ([R3](01-product.md#decision-log--revisions)).

Check that the template's preset and install paths still match the lock. **Measured 2026-12-19 (M0):** template commit `3e7d7ac3` pins its `windows-x64` preset to Windows SDK `10.0.22621`. On a workstation without that SDK, inherit the preset in an untracked `CMakeUserPresets.json` with the installed SDK (the M0 probe used `x64,version=10.0.26100.0`) instead of editing the template's own presets. CMake 4.0.3 configured the core, the VST3 SDK 3.8.1 samples and the template without error. If the older libobs API is insufficient, use the stable source tag's dependency spec and review updated API headers, bootstrap logic and associated hashes together. Verify the archive the template actually downloads, which can differ from a GitHub release source tarball. Document the new lock. Never build exclusively against a newer beta API and assume the loader in the stable host will accept it [O7]. Use the same binary on both hosts when possible. Keep distinct build identifiers if that fails.

## Staging and packaging

1. Stage a complete VST3 bundle including its inner x86_64-win binary and generated metadata. Keep the filename stable. Use the SDK validator and test host before user installation. For a deliberate user-scope install with Cubase closed, copy the **whole** bundle to `%LOCALAPPDATA%\Programs\Common\VST3\`. Check for duplicate global copies in `%ProgramFiles%\Common Files\VST3\`. Do not overwrite unrelated versions.
2. For each OBS ZIP, extract to its own writable user folder and create an empty `portable_mode.txt` at its root. Stage only the plug-in DLL and required dependencies under that test root's `obs-plugins\64bit\` and its data under `data\obs-plugins\patient-zero-obs\`. Verify the DLL path in the startup log. Do not copy libobs itself from the SDK. Portable configuration may still see machine-wide plug-ins. Verify no second copy is loaded. **Measured 2026-12-19 on 33.0.3 portable (M0 probe):** first-party modules now live under `core/<module>/`, but a third-party module loads only from the legacy `obs-plugins\64bit\<module>.dll` with data in `data\obs-plugins\<module>\` (log: `binary=../../obs-plugins/64bit/...`). Staging under `plugins\<module>\bin\64bit\` at the root or under `config\obs-studio\plugins\` was not scanned. In portable mode the frontend skips `%ProgramData%\obs-studio\plugins` (a machine-wide plug-in present on the test machine did not load). 33.1.0-beta1 (measured the same day) uses the same layout and loads the same 31.1.1-built probe from `obs-plugins\\64bit`. The beta also starts `obs-vst3-scanner.exe` at launch, which scans every installed VST3 bundle (42 on the test machine, about 11 s). Its cache write failed in a fresh portable profile ("Scan failed"), and the main window ignored a close request until the scan completed. Test scripts must wait for `[VST3 Scanner] Completed scan` before closing a beta host.
3. For a normal Windows installation follow OBS's ProgramData convention [O8]. Intended tree below. Test before publishing an installer. Preserve the user's prior version and document uninstall. No administrator rights should be needed to run the plug-ins.

```text
%ProgramData%\obs-studio\plugins\patient-zero-obs\
    bin\64bit\patient-zero-obs.dll
    data\locale\en-US.ini
```

4. Release a matched pair with protocol/build versions, checksums, install/uninstall notes, known issues, target-host list, corresponding source and scripts, dependency notices and a reproducible build record. Keep symbols for local crash analysis. Use signed builds if distributing publicly. Do not put private symbol paths, recordings or credentials in the deliverable.

## Distribution assumptions

Plan to distribute the OBS adapter under GPL-2.0-or-later **only if** the exact included template and dependencies permit that grant. Retain original file notices, check any GPL-2.0-only material and choose compatible terms for the combined adapter. OBS's plug-in distribution guidance calls for GPL-compliant source availability [O9]. Publish matching buildable source, build scripts, applicable notices and license text with binaries. **Decided by the owner (2026-12-19):** independently authored shared code, the sender and the tools are MIT (top-level `LICENSE`); the OBS adapter stays GPL-2.0-or-later (`adapters/obs/LICENSE`). The owner does not use the VST trademark or logo. Keep libobs headers/code in the OBS adapter. Preserve the SDK MIT notice and the libsamplerate BSD-2-Clause notices. Since R4 the VST3 bundle also contains VSTGUI (BSD-3-Clause, `third_party/vst3sdk/vstgui4/LICENSE`); ship its notice with the sender. The editor uses only Windows' own fonts. Bundling the design's Inter and IBM Plex Mono (SIL OFL 1.1) would mean adding their files and OFL notices under the bundle's `Resources/Fonts`. Check branding and license terms at the actual pinned revisions before distribution. No license grant on the user's behalf is made by this plan.
