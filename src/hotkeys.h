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

void cb_hotkeys_register(void);
void cb_hotkeys_unregister(void);

/* Bindings are stored per profile. UI thread only. */
void cb_hotkeys_load(void);
void cb_hotkeys_save(void);

/* Saves the outgoing profile's bindings and holds off saving until the next load. */
void cb_hotkeys_profile_changing(void);

#ifdef __cplusplus
}
#endif
