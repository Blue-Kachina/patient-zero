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
// Retired by R9 (docs/15): the per-source keys "follow_transport" and "follow_split" (M8, R8) are
// no longer read or written. They may remain in old scene collections. Never reuse these names.
// Global proc registered only by the optional patient-zero-follow companion module.
#define SB_OBS_FOLLOW_PRESENT_PROC "patient_zero_follow_present"
// M9 (docs/13): read-only companion state for the OBS panel (any thread).
#define SB_OBS_FOLLOW_STATE_PROC "patient_zero_follow_state"
// R9 (docs/15): OBS-wide recording settings, owned by the companion and stored in OBS's user
// config. get: (out bool follow, out bool split, out int version); set: (in bool follow, in bool split).
#define SB_OBS_FOLLOW_SETTINGS_GET_PROC "patient_zero_follow_settings_get"
#define SB_OBS_FOLLOW_SETTINGS_SET_PROC "patient_zero_follow_settings_set"
#define SB_OBS_FOLLOW_SETTINGS_VERSION 1
#define SB_OBS_FOLLOW_CONFIG_SECTION "PatientZero"
#define SB_OBS_FOLLOW_CONFIG_FOLLOW "FollowTransport"
#define SB_OBS_FOLLOW_CONFIG_SPLIT "FollowSplit"
// M9: optional panel module. Persisted: OBS stores the dock layout under this ID.
#define SB_OBS_PANEL_DOCK_ID "patient_zero_panel"

void sb_obs_register_source(void);

#ifdef __cplusplus
}
#endif
