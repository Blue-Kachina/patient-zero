# 14 · OBS dock: sources list and global recording settings (plan)

Status: **accepted 2026-12-20 (decision R9); built in Session 27.** Steps 1–6 built; the OBS window trials (steps 2–5 proofs) and the owner trial (step 7) are pending under the owner's no-focus constraint. It revises the M9 dock in [13](13-obs-panel.md). Master plan: [15](15-r9-master-plan.md). See [As built](#as-built).

## Why

The M9 dock shows one Patient Zero source at a time and switches between them with a combo box. Two things change that:

1. **Global recording settings.** "Start and stop OBS recording with the Cubase transport" and "New file each time Cubase plays" are becoming global settings instead of per-source ones. OBS records only one file at a time, so the setting belongs to OBS, not to each source. The per-source settings also allowed the "two sources follow · none acts" conflict.
2. **Several sources at once.** A session often has two or more Patient Zero sources. The user needs to see all of them at a glance, not one at a time.

The owner chose the design **"A · Ledger (expanding rows)"** on the canvas *Patient Zero OBS dock redesign* (claude.ai artifact `7LgrtJs1t4eLnztQSa9K8m`, artboard `Main`). It uses the Specimen palette and type that M9 uses.

## What the dock shows (Ledger)

From top to bottom:

| Part | Contents |
|---|---|
| Header | Patient Zero mark and wordmark. On the right, a 44 × 44 gear button (`aria-expanded`). A red 6 px dot on the gear while transport recording is on. |
| Settings popover | Opens under the gear, right-aligned, 312 px wide or the dock width minus 40 px, whichever is smaller. Heading "RECORDING · ALL SOURCES". Two switches: *Start and stop OBS recording with the Cubase transport*; *New file each time Cubase plays* (greyed out while the first is off). Under the second, one line of help: the OBS setup hint, in amber when the OBS profile is not set up for manual splitting. Without the companion, both switches are off and greyed out, and the help line reads "Install Patient Zero Follow to use this." |
| Rule and count line | 1 px ink rule. "SOURCES · N" on the left and "N HEARING" on the right (mono 11 px, mute). |
| List | One row per Patient Zero source, in the same order as today: sources showing in Program first, then by name. It scrolls when it is taller than the dock. |
| Row, closed | 64 px button. A 44 × 44 box holds the vector letter (26 px, 600). The box outline is red while the source hears audio. The letter is mute and struck through when the vector is already in use by another source, and "–" when Off. Beside the box: the source name (14 px, elided), then a status dot and label (mono 11 px, the receiver status tone). A chevron on the right. |
| Row, open | One row open at a time, on a #1C1C1A ground. Under the header and indented to the name: the plain-language message, a single row of nine vector buttons (– A B C D E F G H, 36 px tall, the selected one inverted), and the stats line while live ("48.0 KHZ STEREO · 20 MS BUFFERED · +3 PPM · 0 GAPS"). |
| Footer | Two readouts: CUBASE (PLAYING / STOPPED / UNKNOWN) and OBS (a dot and the recording readout from M9, such as "REC · STARTED BY PATIENT ZERO", "REC · STOPS IN 1.3 S" or "NOT FOLLOWING"). |
| Empty state | No Patient Zero source: the list holds one line, "Add a Patient Zero audio source to a scene to capture a Cubase track." |

**Narrow dock.** The dock's minimum width stays 280 px. Below 360 px the open row drops its indent, and the vector buttons wrap into two rows (– A B C D / E F G H) so that each stays at least 32 px wide.

**Default open row.** The first source showing in Program opens when the dock first shows. Afterwards the open row is the one the user last opened, held by UUID. If that source disappears, no row is open.

## Dependency: the global settings change

The move of the two settings to global scope is Phase A of the [master plan](15-r9-master-plan.md). It is not in this branch yet (checked 2026-12-20 at `fd77e73`: `follow_transport` and `follow_split` are still per-source keys). This plan needs four things from it, and Phase A builds them in this shape. **Step 0 confirms them before any dock work starts.** If the global change chose a different shape, only steps 2 and 4 change.

1. **One owner of the values.** The companion `patient-zero-follow` is the only consumer, so it owns them. It stores them in OBS's user config (one section, `PatientZero`, keys `FollowTransport` and `FollowSplit`). They are not stored in any source's settings.
2. **Read and write procs.** Global procs `patient_zero_follow_settings_get(out bool follow, out bool split, out int version)` and `patient_zero_follow_settings_set(in bool follow, in bool split)`. They run on the UI thread, which is where the panel calls them from.
3. **No migration (owner, 2026-12-20).** Both global values start off. The per-source keys `follow_transport` and `follow_split` are no longer read. They stay in old scene collections, where they are harmless, and the key names are never reused for another meaning. After updating, the user turns follow on once, in the popover.
4. **Which source controls.** With follow global, every Patient Zero source in Program is a candidate. The companion keeps one controlling source, held by UUID while it stays in Program with a known transport; otherwise it takes the first candidate in Program order with a known transport. If two candidates with a known transport disagree (one playing, one stopped) for longer than 1 s, nothing acts (fail closed), as today. The dock's conflict readout changes from "TWO SOURCES FOLLOW · NONE ACTS" to "SOURCES DISAGREE · NONE ACTS". The rule and its tests live in the core. See [15 · Step A2](15-r9-master-plan.md#phase-a--global-recording-settings).

The source's Properties dialog drops its two checkboxes. That belongs to the global change, not to this plan. Because the dock is then the only place to turn follow on, the installer's `-Follow` also installs the dock ([15 · Step A5](15-r9-master-plan.md#phase-a--global-recording-settings)).

## Model changes (`sb::panel`, core, MIT)

`PanelInput` and `PanelView` today mix one source's receiver state with the follow state. Split them, so that the same mapping serves every row:

- `SourceInput` (receiver status, route, rate, buffered, ppm, gaps, host format, transport) → `RowView` (letter, letter tone, red box, struck, status label, tone, pulse, message, stats, selected route, grid enabled). This is today's receiver mapping, moved without changing its words.
- `GlobalInput` (companion present, settings version, follow, split, OBS split ready, recording, owned, pending flags, conflict, hold, controlling transport) → `SettingsView` (two switches: on, enabled, visible; help line and tone; gear dot) and `FooterView` (CUBASE and OBS readouts, tones, pulse).
- `ListView make_list(const std::vector<SourceInput>&, const GlobalInput&)` adds the count line ("SOURCES · 3", "1 HEARING") and the empty state.
- Keep `make_view(const PanelInput&)` as a thin wrapper until the panel no longer calls it, then remove it.

**Tests** (`test_panel_model`; the existing 25 cases keep their expected words):

- Every receiver state maps to the same label, tone and message through `RowView` as it did through `PanelView`.
- The count line with 0, 1 and 3 sources, and the hearing count.
- Follow off: split is shown but disabled, and the footer reads NOT FOLLOWING.
- Companion missing: both switches are disabled and the install hint shows.
- A companion from before the global change (no settings proc): the switches are disabled and the help line reads "Update Patient Zero Follow".
- Split on while the OBS profile is not ready: amber help line.
- Gear dot on exactly when follow is on.
- The struck letter and "IN USE" only on the source that lost the vector.

## Panel changes (`patient-zero-panel.cpp`, Qt, GPL)

- **Header.** Replace the source combo box and the "OBS AUDIO SOURCE" label with a `GearButton` (a `QToolButton` painted like the canvas, plus the dot).
- **Popover.** A `QFrame` with `Qt::Popup`, placed under the gear and kept inside the dock's screen. It reuses the existing `Switch` widget. Escape or a click outside closes it, focus moves to the first switch when it opens, and back to the gear when it closes. Its two switches call `patient_zero_follow_settings_set` and refresh.
- **List.** A `QScrollArea` holding a `QVBoxLayout` of `SourceRow` widgets. `SourceRow` has a header (`QAbstractButton`, painted: letter box, elided name, dot and label, chevron) and a body (message `QLabel`, nine checkable `QPushButton`s, stats `QLabel`).
- **Reconcile, do not rebuild.** Each tick lists the sources (`list_sources` as today), reads each one (`read` as today, minus the global part), and updates the rows in place, keyed by UUID. Rows are added and removed only when the set of sources changes, so the focused button and the scroll position survive a refresh. No source pointer is kept between ticks.
- **Writes.** A vector button writes `route` to its own row's source through `obs_source_update`, the path M9 already uses. Nothing writes `follow_transport` or `follow_split` any more.
- **Footer.** The readouts move out of the old follow strip and keep their M9 words.
- **Remove.** The big-letter body, the 3 × 3 grid, the `kWideAt` two-way layout, the bottom status line and the combo box.
- **Accessibility.** Each row header's accessible name is "Patient Zero, vector A, hearing". Its expanded state is exposed as checked. Vector buttons keep "Output vector A" and "Off". The popover switches stay `QCheckBox`es.
- **Cost.** A tick reads N sources (two procs each) instead of one. N is small, and polling still stops while the dock is hidden.
- **Trial hook.** `SB_PANEL_TRIAL` logs one line per row (`row=<name> big=… status=…`) and one for the settings (`settings follow=… split=…`). It opens the first row at 5 s, clicks C at 6 s, and toggles follow through the popover at 8 s. Update `Invoke-M9PanelTrial.ps1` patterns, or copy it as `Invoke-M10DockTrial.ps1`.

## Work order and tests

| # | Step | Proof |
|---|---|---|
| 0 | Owner accepts this plan (R9). Confirm the global-settings interface (Dependency, items 1–4) against the change being made, and amend this chapter if it differs | Decision log entry; this chapter matches the interface |
| 1 | Split `PanelInput` into `SourceInput` and `GlobalInput`; add `RowView`, `SettingsView`, `FooterView` and `make_list` | `ctest`: `test_panel_model` with the new cases, the old expectations unchanged |
| 2 | Panel reads the global settings through the companion procs; the popover with both switches | OBS build at /W4 /WX; portable trial: toggling follow in the popover changes the companion's stored value and survives an OBS restart |
| 3 | `SourceRow` list with reconcile by UUID, expand and collapse, vector strip writes `route` | Portable trial with three sources: rows in Program order; clicking B on row 2 sets that source's `route=2` in the isolated scene JSON; focus kept across ticks |
| 4 | Footer readouts; remove the old body, grid, status line and combo box | Portable trial with `sb-publish --transport`: PLAYING / STOPPED and REC readouts as in M9 |
| 5 | Narrow layout (wrapped vector strip below 360 px), light palette, empty state | Trial PNGs at 280, 360 and 420 px wide, dark and light |
| 6 | Release: stage and install as in M9 (no new files) | `New-ReleaseStage.ps1`; `Test-SetupPatientZero.ps1` both shells |
| 7 | Owner trial on the real OBS: two or more sources, popover with keyboard and mouse, scene switch mid-take, theme, HiDPI 125/150 %, close OBS with the dock and popover open | Trial record in `records/` |

**Exit.** Steps 1–6 green. The owner's trial is recorded. `patient-zero-obs.dll` imports are unchanged (no Qt, no frontend API). The M8 follow and split trials still pass with the settings set globally.

**Owner constraint.** Steps 2–5 open OBS windows, and the owner asked for no tests that take screen focus (Session 26). Run them only when the owner says so; until then, leave them pending in [progress](../records/progress.md).

## As built

- **Model.** `SourceInput` → `RowView` (`make_row`), `GlobalInput` → `SettingsView` (`make_settings`) and `FooterView` (`make_footer`), and `make_list`. `make_view` and `PanelInput` are removed (the panel was the only caller). `test_panel_model` has 27 cases: the M9 receiver and follow words are unchanged except the conflict line, now "SOURCES DISAGREE · NONE ACTS".
- **Help line.** Always shown under the switches: "Needs OBS Settings › Output › Recording: Advanced, split only manually." (amber while follow and split are both on), or "OBS is set up to split files manually." Without the companion: "Install Patient Zero Follow to use this."; with a companion from before R9: "Update Patient Zero Follow to use this." (amber), and the footer reads "UPDATE PATIENT ZERO FOLLOW".
- **FOLLOWED mark.** Built (owner's option in [15](15-r9-master-plan.md#phase-b--dock-list)): while following, the controlling source's row adds "· FOLLOWED" after its status.
- **Footer transport.** The controlling source's transport; when nothing follows, the first source in Program.
- **Trial hook.** One `trial view:` line per change, keeping M9's leading fields (`big=… status=… switch=… cubase=… rec=… split=…`) and adding `help=…` and `rows=[name:letter:STATUS[:followed],…]`, so `Invoke-M9PanelTrial.ps1` keeps its patterns. It opens the first row and clicks C at 5 s, and clicks follow through the popover at 8 s.
- **Not built.** Pulsing dots (as M9).

## Docs to update when built

- [13](13-obs-panel.md) · As built: point to this chapter for the list layout.
- [10](10-operations.md) and `docs/release/INSTALL.md`: the recording settings now live behind the gear in the Patient Zero dock and apply to every source.
- [12](12-transport-follow.md): which source controls when follow is global (Dependency, item 4).
- Canvas *Patient Zero plugin UI concepts*: mark the R7 dock board as superseded, and link the Ledger board.

## Effort

Medium-small: one or two sessions. The model split is mechanical, and the row widget reuses M9's painting helpers (`css`, `Dot`, `Switch`). The risks are the popover on multi-monitor and HiDPI setups (`Qt::Popup` positioning) and keeping focus stable while rows update every 250 ms.

## Not in scope

Renaming sources from the dock, reordering rows by hand, meters, per-source recording settings, and any change to the audio path, the protocol or the VST3 side.
