# 11 · Research and evidence register

[Start](../README.md) / [Decisions](01-product.md) / [Verification](09-verification.md)

**Reviewed 19 December 2026.** These links identify the upstream basis of the engineering decisions. API references describe contracts. Implementation links on master describe a reviewed snapshot and may change. At M0 preserve exact source revisions and replace moving implementation links in the build record with commit permalinks. The PR descriptions explain the beta's intent. Host tests determine compatibility.

## OBS Studio

| ID | Finding and consequence | Primary references |
|---|---|---|
| O1 | The release page marked 33.0.3 stable and 33.1.0-beta1 prerelease at review. Record exact test ZIPs. | [Versions](https://github.com/obsproject/obs-studio/releases) · [Stable assets](https://github.com/obsproject/obs-studio/releases/tag/33.0.3) · [Beta assets](https://github.com/obsproject/obs-studio/releases/tag/33.1.0-beta1) |
| O2 | The beta adds VST3 effects and ASIO device support. Neither API is the source registration mechanism. | [VST3 PR](https://github.com/obsproject/obs-studio/pull/12752) · [ASIO PR](https://github.com/obsproject/obs-studio/pull/12733) |
| O3 | Register a native input and submit audio via obs_source_output_audio. Check lifecycle semantics in the pinned headers. | [Plugin guide](https://docs.obsproject.com/plugins) · [Source API](https://docs.obsproject.com/reference-sources) · [Core API](https://docs.obsproject.com/reference-core) |
| O4 | libobs filters, buffers and can resample audio. Validate packet type, frame counts and input lifetime. | [Backend design](https://docs.obsproject.com/backend-design) · [obs.h](https://github.com/obsproject/obs-studio/blob/master/libobs/obs.h) · [obs-source.c](https://github.com/obsproject/obs-studio/blob/master/libobs/obs-source.c) |
| O5 | The implementation can smooth small timestamp changes and discard old samples. Avoid compensating drift with random timestamp edits. Compare a shipping audio input. | [Input buffering](https://github.com/obsproject/obs-studio/blob/master/libobs/obs-source.c) · [Mixer](https://github.com/obsproject/obs-studio/blob/master/libobs/obs-audio.c) · [WASAPI input](https://github.com/obsproject/obs-studio/blob/master/plugins/win-wasapi/win-wasapi.cpp) |
| O6 | Use the OBS clock domain. Inspected Windows os_gettime_ns converts QPC ticks to nanoseconds. | [Windows platform clock](https://github.com/obsproject/obs-studio/blob/master/libobs/util/platform-windows.c) |
| O7 | The official template identifies its generator, dependency versions, preset and libobs target. The host checks API version. | [Template](https://github.com/obsproject/obs-plugintemplate) · [Build specification](https://github.com/obsproject/obs-plugintemplate/blob/master/buildspec.json) · [CMake](https://github.com/obsproject/obs-plugintemplate/blob/master/CMakeLists.txt) · [Presets](https://github.com/obsproject/obs-plugintemplate/blob/master/CMakePresets.json) · [Module loader](https://github.com/obsproject/obs-studio/blob/master/libobs/obs-module.c) |
| O8 | Use isolated ZIP configurations first. Respect DLL layout and verify the actual library path. | [Portable mode](https://obsproject.com/kb/portable-mode) · [Windows plug-ins](https://obsproject.com/kb/plugins-guide) · [Safe mode](https://obsproject.com/kb/launch-parameters) · [Render delay](https://obsproject.com/kb/render-delay-filter) |
| O9 | OBS distribution guidance requires GPL-compatible plug-ins and adequate source access. Inspect the exact included code licenses. | [OBS resource policy](https://obsproject.com/forum/threads/forum-resource-and-ip-policy.178569/) · [Template license](https://github.com/obsproject/obs-plugintemplate) |

## Steinberg and Cubase

| ID | Finding and consequence | Primary references |
|---|---|---|
| V1 | Setup, activation and processing are distinct. setProcessing may execute on an audio thread. | [Call sequence](https://steinbergmedia.github.io/vst3_dev_portal/pages/Technical%2BDocumentation/Workflow%2BDiagrams/Audio%2BProcessor%2BCall%2BSequence.html) · [IAudioProcessor](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/classSteinberg_1_1Vst_1_1IAudioProcessor.html) · [IComponent](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/classSteinberg_1_1Vst_1_1IComponent.html) |
| V2 | Block sizes, sample type, optional timing and silence flags have specific contracts. An inactive bus may lack backing buffers. | [ProcessData](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/structSteinberg_1_1Vst_1_1ProcessData.html) · [AudioBusBuffers](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/structSteinberg_1_1Vst_1_1AudioBusBuffers.html) · [ProcessContext](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/structSteinberg_1_1Vst_1_1ProcessContext.html) |
| V3 | Prefetch can change between calls. Signal the support policy and still inspect each invocation. | [IPrefetchableSupport](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/classSteinberg_1_1Vst_1_1IPrefetchableSupport.html) · [ProcessModes](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/namespaceSteinberg_1_1Vst.html) |
| V4 | Cubase can move work ahead of playback and supports per-effect ASIO-Guard configuration. Establish the actual effect of that choice in T10. | [ASIO-Guard](https://www.steinberg.help/r/cubase-pro/16.0/en/cubase_nuendo/topics/optimizing/optimizing_asio_guard_c.html) · [Audio driver](https://www.steinberg.help/r/cubase-pro/16.0/en/cubase_nuendo/topics/setting_up/setting_up_audio_driver_selecting_t.html) |
| V5 | Silence may suspend processing. A post-fader insert captures changes at the output fader. | [Plug-in options](https://www.steinberg.help/r/cubase-pro/16.0/en/cubase_nuendo/topics/settings_dialog/settings_dialog_plug_ins_advanced_tab_r.html) · [Insert position](https://www.steinberg.help/r/cubase-pro/16.0/en/cubase_nuendo/topics/audio_effects/audio_effects_insert_effects_c.html) |
| V6 | Handle flushes without audio and parameter changes through queues. No message dispatch from the audio callback. | [Communication](https://steinbergmedia.github.io/vst3_dev_portal/pages/FAQ/Communication.html) · [IParamValueQueue](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/classSteinberg_1_1Vst_1_1IParamValueQueue.html) |
| V7 | State can be accessed during processing. Controller component state mirrors processor state. | [Persistence](https://steinbergmedia.github.io/vst3_dev_portal/pages/FAQ/Persistence.html) · [Processing FAQ](https://steinbergmedia.github.io/vst3_dev_portal/pages/FAQ/Processing.html?highlight=kInf) |
| V8 | Use upstream SDK and sample CMake conventions. Check revision, options, binary package and validator before scanning. | [SDK](https://github.com/steinbergmedia/vst3sdk) · [CMake version](https://github.com/steinbergmedia/vst3sdk/blob/master/CMakeLists.txt) · [Plug-in project](https://steinbergmedia.github.io/vst3_dev_portal/pages/Tutorials/Creating%2Ba%2Bplug-in%2Bfrom%2Bscratch.html) · [CMake options](https://steinbergmedia.github.io/vst3_dev_portal/pages/Tutorials/Using%2Bcmake%2Bfor%2Bbuilding%2Bplug-ins.html) · [Locations](https://steinbergmedia.github.io/vst3_dev_portal/pages/Technical%2BDocumentation/Locations%2BFormat/Plugin%2BLocations.html) · [Validator](https://steinbergmedia.github.io/vst3_dev_portal/pages/What%2Bis%2Bthe%2BVST%2B3%2BSDK/Validator.html) |
| V9 | SDK 3.8 introduced MIT licensing. Retain notices and check mark usage for the selected revision. | [VST3 licensing](https://steinbergmedia.github.io/vst3_dev_portal/pages/VST%2B3%2BLicensing/VST3%2BLicense) · [SDK readme](https://github.com/steinbergmedia/vst3sdk/blob/master/README.md) |

## Microsoft Windows

| ID | Finding and consequence | Primary references |
|---|---|---|
| W1 | File mappings allow shared pages. Existing objects retain their original size and can survive until all views and handles close. | [Sharing memory](https://learn.microsoft.com/en-us/windows/win32/memory/sharing-files-and-memory) · [CreateFileMappingW](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-createfilemappingw) |
| W2 | Scope names to the session and use an explicit security descriptor. The local naming prefix is separate from access control. | [Namespaces](https://learn.microsoft.com/windows/win32/termserv/kernel-object-namespaces) · [Mapping rights](https://learn.microsoft.com/en-us/windows/win32/memory/file-mapping-security-and-access-rights) · [Token groups](https://learn.microsoft.com/en-us/windows/desktop/api/winnt/ns-winnt-token_groups) |
| W3 | Win32 interlocked operations work across processes in shared memory. Enforce alignment and ordering on every mutable word. | [Interlocked access](https://learn.microsoft.com/en-us/windows/win32/sync/interlocked-variable-access) · [CompareExchange64](https://learn.microsoft.com/en-us/windows/win32/api/winnt/nf-winnt-interlockedcompareexchange64) |
| W4 | Lease ownership is per thread. Handle abandoned mutexes as acquired with consistency checks. | [CreateMutexW](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-createmutexw) · [WaitForSingleObject](https://learn.microsoft.com/windows/win32/api/synchapi/nf-synchapi-waitforsingleobject) |
| W5 | QPC measures local intervals across processes. Avoid wall-clock adjustments and integer overflow. | [Timestamp guidance](https://learn.microsoft.com/en-us/windows/win32/sysinfo/acquiring-high-resolution-time-stamps) |
| W6 | Use cancellable waits. High-resolution capability is available on the target OS. Negative relative timer due times are in 100 ns units. | [CreateWaitableTimerExW](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-createwaitabletimerexw) · [SetWaitableTimer](https://learn.microsoft.com/en-us/windows/desktop/api/synchapi/nf-synchapi-setwaitabletimer) |
| W7 | WaitOnAddress wakeups are process-local. Do not base shared mapping wakeups on that primitive. | [WaitOnAddress](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-waitonaddress) |

## Audio conversion and evidence

| ID | Finding and consequence | Primary references |
|---|---|---|
| R1 | The full API maintains state, uses output/input ratios and reports independent consumed and generated frame counts. | [Full API](https://github.com/libsndfile/libsamplerate/blob/master/docs/api_full.md) |
| R2 | Check version, BSD license and static build inputs. The packaged trial used a system library on Linux. | [Releases](https://github.com/libsndfile/libsamplerate/releases) · [Project and license](https://github.com/libsndfile/libsamplerate) · [CMake](https://github.com/libsndfile/libsamplerate/blob/master/CMakeLists.txt) |
| R3 | Inspect the recorded audio stream before extraction. Track numbers and zero-based stream indices are different concepts. | [ffprobe](https://www.ffmpeg.org/ffprobe.html) · [ffmpeg](https://www.ffmpeg.org/ffmpeg.html) |

## Published OBS ZIP checksums for the test matrix

From the release notes in O1, Windows x64 only. Verify against current upstream notes before use. Checksums are specific to each ZIP, not the EXE installer.

| Archive | SHA-256 |
|---|---|
| OBS-Studio-33.0.3-Windows-x64.zip | `18a68c325adbda6f6082d5281021a8d1e35a6432842800618e8690b71925c107` |
| OBS-Studio-33.1.0-beta1-Windows-x64.zip | `f06470ee69742eac4f88a5f47f11c2a285d8bc143da7169bd213cc311f5984ea` |

Use `Get-FileHash -Algorithm SHA256 -LiteralPath $ArchivePath` on the downloaded archive. The ZIPs themselves are not bundled.

## Claims that still need measurement

- Does Cubase 16 honor the non-prefetchable declaration for the selected insert and keep supplying live guitar while stopped? Does it expose the route list in the generic editor? T09–T10 answer these.
- Do linked build headers and the two intended runtimes agree on registration, module loading, packet lifetime, source teardown and active/preview transitions? T08 and T12 answer these.
- Does the proposed 40 ms fill work on the MOTU at the tested sample rates under normal encoding load? T13–T21 answer this. The offline model checks the sign and scale of the loop only.
- Do independent senders stay acceptably aligned for the intended use? Independent playout does not guarantee coherent stem summing. Treat sample-locked groups as a new feature.
- Does actual latency improve over an existing routing method? No head-to-head benchmark has been performed. The design is justified by native source behavior, local routing and isolation of the callback.

The protocol, route count, class IDs, recovery policy, controller parameters and pass thresholds are original proposed project decisions. No upstream project is claimed to endorse them.
