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

/* Lifecycle, called from plugin-main.c. */
void cb_load(void);
void cb_unload(void);

/* Any thread. */
bool cb_is_armed(void);

/* Censor hotkey press, any thread: censors everything in the buffer that hasn't aired yet. */
void cb_censor_press(void);

/* True if content captured at capture_ns (os_gettime_ns clock) must air censored. Any thread. */
bool cb_is_censored(uint64_t capture_ns);

/* Content captured at or before this time (os_gettime_ns clock) airs censored; 0 if nothing is. Any thread. */
uint64_t cb_censor_until(void);

/* Stop after delay, any thread: stops all delayed outputs once everything buffered has aired. */
void cb_request_stop_after_delay(void);

/* Any thread: milliseconds until stop after delay stops the outputs, or -1 if it isn't counting down. */
int64_t cb_stop_remaining_ms(void);

struct cb_status {
	bool armed;
	uint32_t delay_ms;         /* 0 when not armed */
	bool stopping;             /* stop after delay is counting down */
	int64_t stop_remaining_ms; /* -1 when not stopping */
	bool censoring;            /* censored content is airing now or still to air */
};

/* Any thread. */
void cb_get_status(struct cb_status *status);

#ifdef __cplusplus
}
#endif
