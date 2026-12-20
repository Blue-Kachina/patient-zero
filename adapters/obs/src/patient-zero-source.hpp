/*
Patient Zero for OBS (Otitis Media)
SPDX-License-Identifier: GPL-2.0-or-later

This program is free software; you can redistribute it and/or modify it under the terms of the
GNU General Public License as published by the Free Software Foundation; either version 2 of the
License, or (at your option) any later version. See LICENSE.
*/
#pragma once

#include <obs-module.h>

#ifdef __cplusplus
extern "C" {
#endif

// Stable identifiers (docs/05 "Module contract"). Persisted interfaces: never change.
#define SB_OBS_SOURCE_ID "patient_zero_audio_v1"
#define SB_OBS_SETTING_ROUTE "route"
// M8 (docs/12): persisted bool, default false; a missing key (older collections) reads false.
#define SB_OBS_SETTING_FOLLOW "follow_transport"
// M8 (docs/12): persisted bool, default false. With follow on, each time Cubase plays again during
// the take the companion asks OBS to split the recording into a new file.
#define SB_OBS_SETTING_FOLLOW_SPLIT "follow_split"
// Global proc registered only by the optional patient-zero-follow companion module.
#define SB_OBS_FOLLOW_PRESENT_PROC "patient_zero_follow_present"
// M9 (docs/13): read-only companion state for the OBS panel (atomics only, any thread).
#define SB_OBS_FOLLOW_STATE_PROC "patient_zero_follow_state"
// M9: optional panel module. Persisted: OBS stores the dock layout under this ID.
#define SB_OBS_PANEL_DOCK_ID "patient_zero_panel"

void sb_obs_register_source(void);

#ifdef __cplusplus
}
#endif
