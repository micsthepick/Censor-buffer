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

#ifdef __cplusplus
}
#endif
