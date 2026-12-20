# 15 · R9 master plan: global recording settings and the dock list

Status: **accepted 2026-12-20 (R9 in [01](01-product.md#decision-log--revisions), milestone M10 in [08](08-delivery.md)); built in Session 27.** A1–A7 and B1–B6 are built and the unit, build and setup checks pass. A7 was skipped: Phase B followed straight after. A8 and the B2–B5 window proofs are pending under the owner's no-focus constraint, and so is the owner trial.

This plan joins two pieces of work into one milestone:

- **Phase A, global recording settings.** "Start and stop OBS recording with the Cubase transport" and "New file each time Cubase plays" move from each source to the `patient-zero-follow` companion.
- **Phase B, the dock list.** The Ledger dock from [14](14-obs-dock-list.md), with the two switches in a popover under a gear.

Phase A comes first, because the dock in B reads and writes what A builds. [14](14-obs-dock-list.md) stays the detailed plan for B; this chapter details A and sets the order for both.

## Draft R9 decision row

> **R9 · Recording settings are OBS-wide; the dock lists every source (amends R6, R7, R8).** OBS records one file at a time, so follow and split belong to OBS, not to each source. The companion stores them in OBS's user config, section `PatientZero`, keys `FollowTransport` and `FollowSplit` (bool, default false), and serves them through two global procs. The source drops its two checkboxes, and the companion stops reading the per-source keys `follow_transport` and `follow_split`. These keys are not migrated (owner, 2026-12-20): both settings start off after the update, and the old keys stay harmless in saved scene collections. They are never reused. The companion follows one controlling source among the Patient Zero sources in Program (rule in Step A2). The dock shows every source as an expanding row, with the two switches in a popover ([14](14-obs-dock-list.md)). No protocol, sender, audio-path or source-ID change. Rollback: reinstall the previous release (the old per-source keys are still in old scene collections). Alternatives: per-profile settings (the follow choice would change with the OBS profile); keeping per-source settings with a "set all" button (the conflict case remains).

## Interfaces that change

| Interface | Today | After R9 |
|---|---|---|
| Source settings `follow_transport`, `follow_split` | Read by the source; shown in Properties | Not read and not shown. Left in old saved data. The names are reserved |
| Source proc `patient_zero_transport` | `out int state, out int count, out int age_ms, out bool follow, out bool split` | `out int state, out int count, out int age_ms`. An older companion then reads follow as false and does nothing (fails safe) |
| Companion settings | None | User config `[PatientZero] FollowTransport`, `FollowSplit` |
| Companion procs | `patient_zero_follow_present`, `patient_zero_follow_state` | Adds `patient_zero_follow_settings_get(out bool follow, out bool split, out int version)` and `patient_zero_follow_settings_set(in bool follow, in bool split)`. The state proc adds `out string controller` (UUID of the controlling source, empty if none) |
| Installer `-Follow` | Installs the companion | Installs the companion and the dock, because the dock is the only place to turn follow on |

`version` starts at 1. The dock disables its switches and says "Update Patient Zero Follow" when the settings proc is missing.

## Phase A · Global recording settings

| # | Step | Proof |
|---|---|---|
| A0 | Owner accepts R9. Add the decision row and milestone M10. | Decision log and [08](08-delivery.md) updated |
| A1 | **Core: controller choice.** Add `sb::follow::choose_controller` in the core (MIT, no OBS types). Input: the Patient Zero sources in Program, in Program order, each with a UUID, a transport snapshot and a known flag, plus the current controller's UUID. Output: the controller (or none), the snapshot to use, and a conflict flag. | `test_transport_follow` or a new `test_follow_controller`, below |
| A2 | **The rule.** (1) Keep the current controller while it is in Program and its transport is known. (2) Otherwise take the first candidate with a known transport. (3) If none is known, take the first candidate, whose snapshot is unknown. (4) No candidates: control stays with the companion and the snapshot is unknown, as today when no follower is on air, so an owned take stops after `unknown_timeout`. (5) Two known candidates that disagree (one playing, one stopped) for more than 1 s set conflict, which fails closed as today. Under 1 s the controller's state is used: Cubase plug-in instances can see a transport edge a buffer apart. The conflict log text becomes "Patient Zero sources in Program disagree about the transport; doing nothing". | Cases: one source; two agreeing sources; controller leaves Program; controller goes unknown (silence suspend, export restart) and another takes over; disagreement for 0.5 s (no conflict) and 1.5 s (conflict); none in Program |
| A3 | **Core: count rebase.** The transport count is per sender. When the controller changes, `TransportFollow` must take the new source's count as its baseline. Otherwise `count >= last_count + 2` can start a false short take. Add `FollowInput::controller_epoch` (bumped on every change of controller), and rebase on a new epoch without acting on the count. | Case: switch controller while stopped to a source whose count is 40 higher: no start. Case: a real short tap after the switch still starts a take. All 29 existing cases unchanged |
| A4 | **Companion.** Read the two values from `obs_frontend_get_user_config()` (present in the pinned libobs 31.1.1) at load. Hold them in atomics, which the tick reads. The set proc writes the atomics, then `config_set_bool` and `config_save_safe` under the companion's mutex, and logs `follow settings: follow=on split=off` on a change. `gather()` builds the candidate list from the Patient Zero sources that are `obs_source_active`, calls `choose_controller` and fills `FollowInput` (snapshot, `split_on_replay` from the global value, epoch, conflict). When follow is off, control is none and nothing is started or stopped; a take the companion owns is left to the user, as today when the last follower is turned off. | OBS build at /W4 /WX. An isolated trial step (below) |
| A5 | **Source.** Remove the two checkboxes, the companion-missing hint, the two atomics and the `follow` and `split` proc outputs. Remove the unused locale strings. `patient-zero-obs.dll` imports stay obs.dll only. | Build; import check in staging |
| A6 | **Installer.** `-Follow` also installs `patient-zero-panel`. `Install-WithFollow.cmd` and `Install-Full.cmd` therefore install the same set; keep both names, so the owner's instructions still work. | `Test-SetupPatientZero.ps1` case 14 updated, both shells |
| A7 | **M9 dock, bridging version.** Until Phase B lands, the current dock's follow and split switches call the new set proc instead of `obs_source_update`, and read the get proc. The conflict text becomes "SOURCES DISAGREE · NONE ACTS". This keeps every commit usable. If B follows straight after, skip A7 and go to B. | `test_panel_model` updated; OBS build |
| A8 | **Trials, scripts only.** `Invoke-M8SplitTrial.ps1` writes `[PatientZero]` into the isolated host's user config (in a portable OBS 31+ that is `config/obs-studio/user.ini`; confirm the file name in the pinned hosts) instead of the source settings. Add a step with two sources in Program, both following one `sb-publish`, to check that exactly one recording starts and that a scene switch mid-take keeps it. | Runs only when the owner says the screen is free (owner constraint, Session 26) |

## Phase B · Dock list

As [14 · Work order](14-obs-dock-list.md#work-order-and-tests), steps 1–6. The only additions from this plan:

- **B-row mark (optional, owner's choice).** The state proc's `controller` UUID lets the row that controls the recording show a small "FOLLOWED" mark next to its status. This is cheap, and it answers "which Cubase is OBS listening to?". Leave it out if the owner wants the rows plain.
- **Trial.** The Phase A two-source step is repeated through the popover: turn follow on in the popover, then play.

## Docs and records

- [01](01-product.md): the R9 row. [08](08-delivery.md): M10 and its status lines.
- [05](05-obs.md): the proc signature and the two retired setting keys.
- [12](12-transport-follow.md): the controller rule, the count rebase, and "settings are OBS-wide".
- [13](13-obs-panel.md): point to [14](14-obs-dock-list.md) for the list layout.
- [10](10-operations.md), `docs/release/INSTALL.md`, `RELEASE-NOTES.md`: follow and split live behind the gear in the Patient Zero dock and apply to every source. `-Follow` installs the dock. **After updating, turn follow on again once.**
- [progress](../records/progress.md): a session entry per phase. Owner trial in `records/` (M10-O1).

## Order and checks

1. A0, then A1–A3 (core, unit tests, `ctest`): no OBS needed.
2. A4–A6 (companion, source, installer): OBS build, setup tests in both shells. No windows.
3. A7, or straight into B1 (model split) and B2–B5 (dock widgets): OBS build, unit tests. No windows.
4. Stage a release and run the setup tests (B6). Install only when asked.
5. Window trials (A8, B2–B5 proofs): only when the owner says the screen is free.
6. Owner trial (B7, plus the Phase A cases: two sources in Program, a scene switch mid-take, an export with split on, and follow switched off mid-take).

**Exit.** Unit tests and `ctest` green. The OBS build is clean at /W4 /WX. Setup tests pass in both shells. The isolated trials pass, or are left pending with the owner constraint named. The owner trial is recorded. `patient-zero-obs.dll` still imports only obs.dll among OBS DLLs.

## Effort and risks

Phase A is small: about one session, most of it in the core rule and its tests. Phase B is medium-small: one or two sessions, as [14](14-obs-dock-list.md#effort) says.

Risks:

- **The 1 s disagreement window.** It is a guess. A Cubase instance suspended on silence reads unknown, not stopped, so it should not trip it, but this is untested. The owner trial checks it with two tracks, one of them silent.
- **Upgrade surprise.** Follow is off after updating. The release notes and the dock's footer ("NOT FOLLOWING") cover this.
- **No dock, no switch.** A user who installs the companion by hand without the dock cannot turn follow on. Documented in INSTALL.md.

## Not in scope

Per-profile or per-scene settings, a Tools-menu toggle, stop-hold as a setting (a separate offer), and any change to the protocol, the VST3 sender or the audio path.
