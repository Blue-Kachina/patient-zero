# 13 · OBS panel (built, isolated trial passed)

[Decision R7](01-product.md#decision-log--revisions) / [OBS source](05-obs.md) / [Transport follow](12-transport-follow.md) / [Build](07-build.md)

**Superseded in layout by [14](14-obs-dock-list.md) (R9, Session 27):** the dock now lists every source as an expanding row and holds the recording settings in a gear popover. This chapter still describes the platform choices, the module, the threading and the unload order, which R9 kept.

**Status: built 2026-12-20 (Session 23). Steps 0–6 done; the isolated trial `tools/scripts/Invoke-M9PanelTrial.ps1` passed 18/18 on portable OBS 33.0.3 and 33.1.0-beta1 (both run Qt 6.11.1; the panel is built against Qt 6.8.3). Step 7, the owner's trial on the real OBS, is pending.** See [As built](#as-built) for where the build differs from this plan. It plans the Specimen-style OBS panel drawn on the design canvas ("OBS side · receiver" row: source panel, native properties, 12 receiver states) and adds the transport-follow controls that were built after the mock-up (M8).

## What OBS allows

| Surface | Can we style it? | Notes |
|---|---|---|
| Source **Properties** dialog | No | OBS builds it from `obs_properties_t` with its own Qt widgets and theme. A plug-in chooses the fields, their labels and their text. It cannot paint the dialog or replace it. This is what users see today. |
| **Dock** (View › Docks) | Yes | `obs_frontend_add_dock_by_id(id, title, QWidget*)` (OBS ≥ 30, present in the pinned 31.1.1) takes any Qt widget. We paint it. It can be floated, docked or closed, and OBS saves its layout by `id`. |
| Window opened from a Properties button | Possible | A button callback runs on the UI thread and could open a Qt dialog. Not chosen: a dialog stacked on a dialog, and it is still reached through the native sheet. |
| Browser dock | — | Needs a local web server or obs-websocket. Excluded (no network listeners, CLAUDE.md). |

So the custom UI is a **dock**. The native properties stay as they are, as the fallback and for users who do not install the panel.

## Decision (R7)

- A third, **optional** DLL **`patient-zero-panel`**. It links libobs, `obs-frontend-api` and Qt6 Widgets/Core from OBS's own runtime. It does not ship any Qt DLLs.
- **`patient-zero-obs` does not change** and still links neither Qt nor the frontend API ([05](05-obs.md#module-contract)). The release staging import check stays as it is. `patient-zero-follow` does not change except for one read-only proc (step 5). Not chosen: folding the panel into the follow companion. That would make the follow logic depend on Qt and put a widget crash in the same DLL as recording control.
- The panel uses only public interfaces that already exist: the source procs `patient_zero_status` and `patient_zero_transport`, the global proc `patient_zero_follow_present`, the persisted settings `route` and `follow_transport`, which are written through `obs_source_update` (the same path the Properties dialog uses), and the frontend recording API (read-only).
- New persisted interface: dock ID **`patient_zero_panel`** (OBS stores the dock layout under it). Module stem `patient-zero-panel`.
- Licence: GPL-2.0-or-later, like the other OBS modules. Fonts: Inter and IBM Plex Mono (SIL OFL 1.1) bundled under `data/obs-plugins/patient-zero-panel/fonts/` with their OFL notices, registered with `QFontDatabase::addApplicationFont`. If they fail to load, the panel falls back to Segoe UI and Consolas.

## What the panel shows

The canvas board "OBS · source panel" (dark Specimen) plus a transport-follow strip:

| Area | Content | Source of truth |
|---|---|---|
| Header | PATIENT ZERO · OBS AUDIO SOURCE. A source picker appears only when there are two or more Patient Zero sources (the Program scene's sources first). | `source_create`/`source_destroy` signals, weak refs (as in the companion) |
| Big letter | Vector A–H or "–". Red while Hearing, grey with strikethrough for In use | `route` setting + status |
| Message | The 12 receiver states of "OBS receiver states" | `patient_zero_status` → `sb::PanelModel` |
| 3×3 grid | Off, A–H. A click writes `route` | `obs_source_update` |
| Status line | Status dot and label. Stats while Hearing (rate, buffered ms, ppm, gaps) | `patient_zero_status` |
| **Follow strip (new)** | Toggle "Start and stop OBS recording with the Cubase transport", disabled with the "install the companion" hint if absent. Transport: PLAYING / STOPPED / UNKNOWN. Recording: OFF / REC (Patient Zero) / REC (manual) / HOLDING | `follow_transport`, `patient_zero_transport`, `obs_frontend_recording_active`, companion state proc |

Light or dark Specimen is picked from the luminance of OBS's palette, so the panel suits both OBS themes. Buttons are real `QPushButton`s with accessible names, keyboard focus and a visible focus ring. Stylesheets are set on the panel's own widgets only, never on `qApp`.

## Threads and safety

- Everything runs on the OBS UI thread: a `QTimer` at 250 ms calls the procs (atomic snapshots, safe from any thread) and repaints only when the model changes. Nothing touches the audio thread or the receiver worker.
- No raw source pointers are kept: weak references are upgraded for each tick and released afterwards. A source that disappears empties the panel.
- On `OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN` stop the timer. On `OBS_FRONTEND_EVENT_EXIT` call `obs_frontend_remove_dock`, which deletes the dock and the panel. Nothing outlives the module. (As built: removal happens on EXIT, not in `obs_module_unload`. In OBS 31.1.1 `OBSBasic::closeEvent` saves the dock layout, fires SCRIPTING_SHUTDOWN, clears scene data, fires EXIT and only then drops the frontend API. Module unload runs later, in `obs_shutdown`, when the API is gone.)
- If the panel is not installed or fails to load, audio capture and transport follow behave exactly as today.

## Qt compatibility

The plug-in template already supports `ENABLE_QT` and the buildspec pins obs-deps Qt6 `2025-07-11`, which matches libobs 31.1.1. Qt 6 keeps backward binary compatibility, so a plug-in built against that Qt should run on the newer Qt in OBS 33.x. **To be verified** by loading it in the portable 33.0.3 and 33.1.0-beta1 hosts. Check the module's import table: Qt6Core, Qt6Gui, Qt6Widgets, obs, obs-frontend-api, and nothing else that is new.

## Work order and tests

| # | Step | Proof |
|---|---|---|
| 0 | Owner accepts R7. Canvas: add the follow strip and its states to "OBS · source panel" and "OBS receiver states" | Board reviewed |
| 1 | `sb::PanelModel` in `core/`: pure mapping from (status code, route, stats, transport, follow, recording) to label, tone, message, big letter, stats line. No OS, no Qt | `test_panel_model`: one case per canvas state (12 receiver + follow states); unknown codes map to a safe "Unavailable" |
| 2 | CMake target `patient-zero-panel` (`ENABLE_QT` for this target only, AUTOMOC) and an empty dock that loads and unloads | Builds; import check; `patient-zero-obs.dll` imports unchanged |
| 3 | Widget: painted header and letter, grid, status line, source picker | Portable OBS trial: dock appears, survives restart (layout under `patient_zero_panel`), clicking B sets `route=2` in the isolated scene JSON |
| 4 | Follow strip: toggle writes `follow_transport`, disabled without the companion; transport and REC readouts | Portable trial with and without the companion; `sb-publish --transport` drives PLAYING/STOPPED |
| 5 | Companion: read-only global proc `patient_zero_follow_state(out bool owned, out bool pending, out int reason)` (atomics only) | Companion unit test; panel shows REC (Patient Zero) vs REC (manual) |
| 6 | Release: `New-ReleaseStage.ps1` stages the panel, fonts and notices; `Setup-PatientZero.ps1 -Panel`; uninstall removes it | `Test-SetupPatientZero.ps1` new case, both shells |
| 7 | Owner trial on the real OBS: theme, HiDPI (125/150 %), docking/floating, two sources, close OBS with the panel open | Trial record in `records/` |

**Exit.** Steps 1–6 green. The owner's trial is recorded. The audio module's imports and the M3a/M8 trials are unchanged.

## As built

- **Files.** `core/include/sb/panel_model.hpp`, `core/src/panel_model.cpp` (MIT, no Qt or libobs), `tests/unit/test_panel_model.cpp` (20 cases), `adapters/obs/src/patient-zero-panel.cpp` (one file; no `Q_OBJECT`, so AUTOMOC stays off), the `patient-zero-panel` target in `adapters/obs/CMakeLists.txt` (the template's `ENABLE_QT` stays off for the audio module).
- **Source tracking.** The panel keeps the selected source's UUID, not a weak reference. Each 250 ms tick runs `obs_enum_sources` and `obs_get_source_by_uuid`, and releases the source again. It polls only while the dock is visible.
- **Companion proc** `patient_zero_follow_state(out bool recording, owned, start_pending, stop_pending, blocked, conflict, holding_unknown, out int stop_hold_left_ms)`: the follow tick publishes one atomic word. `TransportFollow` gained the read-only `in_unknown_hold()` and `stop_hold_left_ns()`.
- **States beyond the canvas.** REC · STARTING (start requested), REC · STOPPING (stop requested, OBS has not confirmed yet), NO SOURCE, UPDATE NEEDED (VERSION) and UNAVAILABLE (an unknown code). The stop-hold readout counts down ("REC · STOPS IN 1.3 S").
- **Trial fixes.** Two races found by the trial are covered by unit tests. During the ~0.6 s between the stop request and OBS's stop, the panel showed the take as running again; it now shows STOPPING. OBS reports a new recording one companion tick before the companion marks it owned, so for one poll the panel said "YOURS"; a running recording with a pending start now counts as Patient Zero's.
- **Narrow dock.** Below 520 px the letter sits above the grid, and the readouts and stats stack.
- **Not yet as planned.** Fonts are not bundled: the panel asks for Inter and IBM Plex Mono and falls back to Segoe UI and Cascadia Mono/Consolas. The status dot does not pulse (no animation timer). The light palette is chosen from OBS's window colour but was only seen with the default dark theme. HiDPI scaling is untested.
- **Trial hook.** With `SB_PANEL_TRIAL` set, the panel shows its dock at load, clicks C at 5 s and follow at 8 s, logs every view change and, if the value is an existing folder, saves a PNG per view. The trial script alone sets it.
- **R8 split switch (Session 26).** A second switch, "New file each time Cubase plays", sits under the follow switch, indented to its label. It writes `follow_split` through `obs_source_update`. It is hidden when the source's `patient_zero_transport` proc has no `split` output (a source from before R8), and greyed out while follow is off. While it is on, the panel reads the OBS profile through `obs_frontend_get_profile_config`. Unless `Output/Mode` is `Advanced`, `AdvOut/RecType` is `Standard`, `AdvOut/RecSplitFile` is true and `AdvOut/RecSplitFileType` is `Manual`, it shows an amber line: "OBS WON'T SPLIT · SETTINGS › OUTPUT › RECORDING: ADVANCED, SPLIT ONLY MANUALLY". The mapping is in `sb::panel` (`test_panel_model`, 5 cases). The trial view log line appends `split=…`; the M9 trial's patterns still match because the field is added at the end. The keyframe interval is not checked, because it lives in encoder settings, not the profile.
- **Packaging.** `New-ReleaseStage.ps1` stages `obs\patient-zero-panel`, records its imports and the Qt headers version in `BUILD-RECORD.json`, and fails if `patient-zero-obs.dll` imports Qt or `obs-frontend-api`. `Setup-PatientZero.ps1 -Panel` and `Install-Full.cmd` (follow + panel) install it; setup test case 15 covers it.

## Effort

Medium, about the size of the M8 companion: two or three sessions. Most of it is the widget and the trial steps. There is no protocol, sender or audio-path change. The main risks are the Qt runtime match on OBS 33.x (step 2 checks this early), HiDPI painting, and the dock-unload ordering at OBS exit (the same open question as [12 · Open questions](12-transport-follow.md#open-questions) item 4).

## Not in scope

Meters or waveform visualizers, changing OBS's own Properties dialog, a browser-based UI, controlling streaming, settings for `stop_hold` (still fixed, [12](12-transport-follow.md#core-state-machine-sbtransportfollow)).
