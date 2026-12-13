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

enum cb_video_result {
	CB_VIDEO_OK,
	CB_VIDEO_NO_GPU_MEMORY,
	CB_VIDEO_UNSUPPORTED_CANVAS, /* odd width or height, or an unexpected canvas texture format */
	CB_VIDEO_EFFECT_FAILED,
};

/* UI thread. Allocates the GPU buffer and starts delaying the main canvas. */
enum cb_video_result cb_video_arm(const struct cb_settings *settings);
void cb_video_disarm(void);

/* Approximate GPU memory the buffer needs for the current canvas, in bytes. */
uint64_t cb_video_buffer_bytes(uint32_t delay_ms);

/* GPU memory free now, in bytes, or UINT64_MAX where it can't be measured. Takes the graphics lock. */
uint64_t cb_video_free_gpu_bytes(void);

#ifdef __cplusplus
}
#endif
