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

#ifdef __cplusplus
extern "C" {
#endif

/* Qt helpers for the C code. Call these on the UI thread only. */

typedef void (*cb_ui_func)(void *data);

/* Shows a warning over OBS's main window without blocking the caller. */
void cb_ui_warning(const char *title, const char *text);

/* Calls func(data) on the UI thread every interval_ms until cb_ui_timer_stop(). */
void *cb_ui_timer_start(int interval_ms, cb_ui_func func, void *data);
void cb_ui_timer_stop(void *timer);

/* Calls func(data) once on the UI thread after delay_ms. */
void cb_ui_call_later(int delay_ms, cb_ui_func func, void *data);

#ifdef __cplusplus
}
#endif
