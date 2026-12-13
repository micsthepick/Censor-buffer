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

#include "hotkeys.h"
#include "censor-buffer.h"
#include "settings.h"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/config-file.h>
#include <string.h>

#define BINDINGS_KEY "Hotkeys"

static obs_hotkey_id censor_id = OBS_INVALID_HOTKEY_ID;
static obs_hotkey_id stop_id = OBS_INVALID_HOTKEY_ID;

/* False until this profile's bindings are loaded, so a save can't overwrite them with empty ones. */
static bool loaded;

static void censor_pressed(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	(void)data;
	(void)id;
	(void)hotkey;
	/* Only the press counts; holding or releasing the key does nothing. */
	if (pressed)
		cb_censor_press();
}

static void stop_pressed(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	(void)data;
	(void)id;
	(void)hotkey;
	if (pressed)
		cb_request_stop_after_delay();
}

static const struct {
	obs_hotkey_id *id;
	const char *name;
} hotkeys[] = {
	{&censor_id, "CensorBuffer.Censor"},
	{&stop_id, "CensorBuffer.StopAfterDelay"},
};

#define HOTKEY_COUNT (sizeof(hotkeys) / sizeof(hotkeys[0]))

void cb_hotkeys_register(void)
{
	censor_id = obs_hotkey_register_frontend("CensorBuffer.Censor", obs_module_text("CensorBuffer.Hotkey.Censor"),
						 censor_pressed, NULL);
	stop_id = obs_hotkey_register_frontend("CensorBuffer.StopAfterDelay",
					       obs_module_text("CensorBuffer.Hotkey.StopAfterDelay"), stop_pressed,
					       NULL);
}

void cb_hotkeys_unregister(void)
{
	for (size_t i = 0; i < HOTKEY_COUNT; i++) {
		if (*hotkeys[i].id != OBS_INVALID_HOTKEY_ID) {
			obs_hotkey_unregister(*hotkeys[i].id);
			*hotkeys[i].id = OBS_INVALID_HOTKEY_ID;
		}
	}
	loaded = false;
}

void cb_hotkeys_load(void)
{
	config_t *config = obs_frontend_get_profile_config();
	if (!config)
		return;

	const char *json = config_get_string(config, CB_CONFIG_SECTION, BINDINGS_KEY);
	obs_data_t *data = json && *json ? obs_data_create_from_json(json) : NULL;
	if (!data)
		data = obs_data_create();

	for (size_t i = 0; i < HOTKEY_COUNT; i++) {
		if (*hotkeys[i].id == OBS_INVALID_HOTKEY_ID)
			continue;
		/* A missing entry loads as an empty array, which clears bindings left by the previous profile. */
		obs_data_array_t *array = obs_data_get_array(data, hotkeys[i].name);
		if (!array)
			array = obs_data_array_create();
		obs_hotkey_load(*hotkeys[i].id, array);
		obs_data_array_release(array);
	}

	obs_data_release(data);
	loaded = true;
}

void cb_hotkeys_save(void)
{
	if (!loaded)
		return;

	config_t *config = obs_frontend_get_profile_config();
	if (!config)
		return;

	obs_data_t *data = obs_data_create();
	for (size_t i = 0; i < HOTKEY_COUNT; i++) {
		if (*hotkeys[i].id == OBS_INVALID_HOTKEY_ID)
			continue;
		obs_data_array_t *array = obs_hotkey_save(*hotkeys[i].id);
		obs_data_set_array(data, hotkeys[i].name, array);
		obs_data_array_release(array);
	}

	const char *json = obs_data_get_json(data);
	const char *old = config_get_string(config, CB_CONFIG_SECTION, BINDINGS_KEY);
	if (!old || strcmp(old, json) != 0) {
		config_set_string(config, CB_CONFIG_SECTION, BINDINGS_KEY, json);
		config_save_safe(config, "tmp", NULL);
	}
	obs_data_release(data);
}

void cb_hotkeys_profile_changing(void)
{
	cb_hotkeys_save();
	loaded = false;
}
