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

void sb_obs_register_source(void);

#ifdef __cplusplus
}
#endif
