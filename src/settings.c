/*
Censor Buffer
Copyright (C) 2026 micsthepick <micsthepick@gmail.com>

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#include "settings.h"

#include <obs-frontend-api.h>
#include <util/bmem.h>
#include <util/config-file.h>
#include <string.h>

#define SECTION CB_CONFIG_SECTION

static const char *const fill_names[] = {
	[CB_FILL_COLOUR] = "colour",
	[CB_FILL_IMAGE] = "image",
	[CB_FILL_FIRST_FRAME] = "first-frame",
	[CB_FILL_FIRST_FRAME_BLUR] = "first-frame-blur",
};

static const char *const censor_names[] = {
	[CB_CENSOR_COLOUR] = "colour",
	[CB_CENSOR_IMAGE] = "image",
	[CB_CENSOR_BLUR] = "blur",
};

static int lookup(const char *value, const char *const *names, size_t count, int fallback)
{
	if (!value)
		return fallback;
	for (size_t i = 0; i < count; i++) {
		if (strcmp(value, names[i]) == 0)
			return (int)i;
	}
	return fallback;
}

void cb_settings_set_defaults(void)
{
	config_t *config = obs_frontend_get_profile_config();
	if (!config)
		return;

	config_set_default_uint(config, SECTION, "DelayMs", CB_DELAY_DEFAULT_MS);
	config_set_default_string(config, SECTION, "FillMode", fill_names[CB_FILL_COLOUR]);
	config_set_default_uint(config, SECTION, "FillColour", 0xFF000000);
	config_set_default_string(config, SECTION, "FillImage", "");
	config_set_default_string(config, SECTION, "CensorMode", censor_names[CB_CENSOR_COLOUR]);
	config_set_default_uint(config, SECTION, "CensorColour", 0xFF000000);
	config_set_default_string(config, SECTION, "CensorImage", "");
	config_set_default_bool(config, SECTION, "MuteAudio", false);
}

void cb_settings_load(struct cb_settings *out)
{
	memset(out, 0, sizeof(*out));
	out->delay_ms = CB_DELAY_DEFAULT_MS;
	out->fill_colour = 0xFF000000;
	out->censor_colour = 0xFF000000;

	config_t *config = obs_frontend_get_profile_config();
	if (!config) {
		out->fill_image = bstrdup("");
		out->censor_image = bstrdup("");
		return;
	}

	uint64_t delay = config_get_uint(config, SECTION, "DelayMs");
	if (delay < CB_DELAY_MIN_MS)
		delay = CB_DELAY_MIN_MS;
	if (delay > CB_DELAY_MAX_MS)
		delay = CB_DELAY_MAX_MS;
	out->delay_ms = (uint32_t)delay;

	out->fill_mode = (enum cb_fill_mode)lookup(config_get_string(config, SECTION, "FillMode"), fill_names,
						   sizeof(fill_names) / sizeof(fill_names[0]), CB_FILL_COLOUR);
	out->fill_colour = (uint32_t)config_get_uint(config, SECTION, "FillColour");
	out->fill_image = bstrdup(config_get_string(config, SECTION, "FillImage"));

	out->censor_mode = (enum cb_censor_mode)lookup(config_get_string(config, SECTION, "CensorMode"), censor_names,
						       sizeof(censor_names) / sizeof(censor_names[0]),
						       CB_CENSOR_COLOUR);
	out->censor_colour = (uint32_t)config_get_uint(config, SECTION, "CensorColour");
	out->censor_image = bstrdup(config_get_string(config, SECTION, "CensorImage"));

	out->mute_audio = config_get_bool(config, SECTION, "MuteAudio");
}

void cb_settings_free(struct cb_settings *s)
{
	bfree(s->fill_image);
	bfree(s->censor_image);
	s->fill_image = NULL;
	s->censor_image = NULL;
}

void cb_settings_save(const struct cb_settings *s)
{
	config_t *config = obs_frontend_get_profile_config();
	if (!config)
		return;

	uint32_t delay = s->delay_ms;
	if (delay < CB_DELAY_MIN_MS)
		delay = CB_DELAY_MIN_MS;
	if (delay > CB_DELAY_MAX_MS)
		delay = CB_DELAY_MAX_MS;

	config_set_uint(config, SECTION, "DelayMs", delay);
	config_set_string(config, SECTION, "FillMode", fill_names[s->fill_mode]);
	config_set_uint(config, SECTION, "FillColour", s->fill_colour);
	config_set_string(config, SECTION, "FillImage", s->fill_image ? s->fill_image : "");
	config_set_string(config, SECTION, "CensorMode", censor_names[s->censor_mode]);
	config_set_uint(config, SECTION, "CensorColour", s->censor_colour);
	config_set_string(config, SECTION, "CensorImage", s->censor_image ? s->censor_image : "");
	config_set_bool(config, SECTION, "MuteAudio", s->mute_audio);
	config_save_safe(config, "tmp", NULL);
}

bool cb_stream_delay_enabled(void)
{
	config_t *config = obs_frontend_get_profile_config();
	return config && config_get_bool(config, "Output", "DelayEnable");
}
