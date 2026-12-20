/*
Patient Zero for OBS (Otitis Media)
SPDX-License-Identifier: GPL-2.0-or-later

This program is free software; you can redistribute it and/or modify it under the terms of the
GNU General Public License as published by the Free Software Foundation; either version 2 of the
License, or (at your option) any later version.

This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without
even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
General Public License for more details. You should have received a copy of the GNU General
Public License along with this program. If not, see <https://www.gnu.org/licenses/>
*/
#include <obs-module.h>
#include <plugin-support.h>

#include "patient-zero-source.hpp"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

extern "C" bool obs_module_load(void)
{
	sb_obs_register_source();
	obs_log(LOG_INFO, "loaded (version %s, source id %s, built against libobs API %d.%d.%d, runtime %s)",
		PLUGIN_VERSION, SB_OBS_SOURCE_ID, LIBOBS_API_MAJOR_VER, LIBOBS_API_MINOR_VER, LIBOBS_API_PATCH_VER,
		obs_get_version_string());
	return true;
}

extern "C" void obs_module_unload(void)
{
	obs_log(LOG_INFO, "unloaded");
}
