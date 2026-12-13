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

#include "settings.h"

#ifdef __cplusplus
extern "C" {
#endif

/* UI thread. Starts delaying OBS's mixed audio on every track by the settings' delay. */
bool cb_audio_arm(const struct cb_settings *settings);
void cb_audio_disarm(void);

/* UI thread, while armed: starts watching outputs created since arming, so their encoders get delayed audio. */
void cb_audio_watch_outputs(void);

#ifdef __cplusplus
}
#endif
