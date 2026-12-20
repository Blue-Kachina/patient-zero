/*
SPDX-License-Identifier: GPL-2.0-or-later
StreamBridge M0 probe: registers a throwaway native audio input in an isolated portable OBS,
then checks from obs_module_post_load that libobs lists it and can instantiate it.
This is NOT the product source: its ID is deliberately distinct and it is never shipped.
Built by tools/scripts/Invoke-M0Probes.ps1 from a clean copy of the pinned obs-plugintemplate.
*/

#include <obs-module.h>
#include <plugin-support.h>
#include <string.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

#define SBPROBE_ID "streambridge_m0_probe_input"

static const char *probe_get_name(void *type_data)
{
	(void)type_data;
	return "StreamBridge M0 probe (not a product source)";
}

static void *probe_create(obs_data_t *settings, obs_source_t *source)
{
	(void)settings;
	return source; /* no state; the probe never outputs audio */
}

static void probe_destroy(void *data)
{
	(void)data;
}

static struct obs_source_info probe_info = {
	.id = SBPROBE_ID,
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_AUDIO,
	.get_name = probe_get_name,
	.create = probe_create,
	.destroy = probe_destroy,
};

bool obs_module_load(void)
{
	obs_log(LOG_INFO, "SBPROBE load: built against libobs API %d.%d.%d, runtime %s", LIBOBS_API_MAJOR_VER,
		LIBOBS_API_MINOR_VER, LIBOBS_API_PATCH_VER, obs_get_version_string());
	obs_register_source(&probe_info);
	obs_module_t *self = obs_current_module();
	obs_log(LOG_INFO, "SBPROBE registered id=%s binary=%s data=%s", SBPROBE_ID,
		self ? obs_get_module_binary_path(self) : "?", self ? obs_get_module_data_path(self) : "?");
	return true;
}

void obs_module_post_load(void)
{
	bool listed = false;
	const char *id = NULL;
	for (size_t i = 0; obs_enum_input_types(i, &id); i++) {
		if (id && strcmp(id, SBPROBE_ID) == 0) {
			listed = true;
			break;
		}
	}
	uint32_t flags = obs_get_source_output_flags(SBPROBE_ID);

	obs_source_t *src = obs_source_create_private(SBPROBE_ID, "sbprobe-private", NULL);
	bool created = src != NULL;
	bool audio = created && (obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO) != 0;
	obs_source_release(src);

	bool pass = listed && (flags & OBS_SOURCE_AUDIO) && created && audio;
	obs_log(LOG_INFO, "SBPROBE listed=%d type_flags=0x%x created=%d audio=%d RESULT=%s", listed, flags, created,
		audio, pass ? "PASS" : "FAIL");
}

void obs_module_unload(void)
{
	obs_log(LOG_INFO, "SBPROBE unloaded");
}
