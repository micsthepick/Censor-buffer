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

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What airs while the buffer fills, right after arming. */
enum cb_fill_mode {
	CB_FILL_COLOUR,
	CB_FILL_IMAGE,
	CB_FILL_FIRST_FRAME,
	CB_FILL_FIRST_FRAME_BLUR,
};

/* What replaces censored video. */
enum cb_censor_mode {
	CB_CENSOR_COLOUR,
	CB_CENSOR_IMAGE,
	CB_CENSOR_BLUR,
};

#define CB_DELAY_MIN_MS 1000u
#define CB_DELAY_MAX_MS 60000u
#define CB_DELAY_DEFAULT_MS 5000u

#define CB_CONFIG_SECTION "CensorBuffer"

/* Colours use OBS's colour property layout, 0xAABBGGRR. */
struct cb_settings {
	uint32_t delay_ms;
	enum cb_fill_mode fill_mode;
	uint32_t fill_colour;
	char *fill_image;
	enum cb_censor_mode censor_mode;
	uint32_t censor_colour;
	char *censor_image;
	bool mute_audio;
};

/* All of these use the current profile's config and must run on the UI thread. */
void cb_settings_set_defaults(void);
void cb_settings_load(struct cb_settings *out);
void cb_settings_free(struct cb_settings *s);
void cb_settings_save(const struct cb_settings *s);

/* OBS's own Stream Delay (Settings → Advanced), from the current profile. */
bool cb_stream_delay_enabled(void);

#ifdef __cplusplus
}
#endif
