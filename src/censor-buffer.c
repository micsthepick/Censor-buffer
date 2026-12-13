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

#include "censor-buffer.h"
#include "audio-delay.h"
#include "controls.h"
#include "hotkeys.h"
#include "settings.h"
#include "settings-dialog.h"
#include "ui-helpers.h"
#include "video-buffer.h"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <plugin-support.h>
#include <util/platform.h>
#include <util/dstr.h>
#include <util/threading.h>

#include <stdint.h>
#include <string.h>

/*
 * Arming follows the frontend's outputs: the censor buffer arms when the first one starts and disarms when the
 * last one stops. Everything in this file except the "any thread" functions runs on the UI thread, where
 * frontend events and Qt timers are delivered.
 */

enum output_kind {
	OUTPUT_STREAM,
	OUTPUT_RECORDING,
	OUTPUT_REPLAY_BUFFER,
	OUTPUT_VIRTUALCAM,
	OUTPUT_KINDS,
};

static const char *const output_names[OUTPUT_KINDS] = {"stream", "recording", "replay buffer", "virtual camera"};

#define SEC_NS 1000000000ULL

/*
 * When a start fails straight away, OBS emits a STARTING event but no STOPPED event. An output still marked as
 * starting after this long, and not active, is treated as stopped. Streams get longer because connecting can
 * take a while before the output becomes active.
 */
static const uint64_t start_grace_ns[OUTPUT_KINDS] = {60 * SEC_NS, 10 * SEC_NS, 10 * SEC_NS, 10 * SEC_NS};

/* Stop after delay waits this much longer than the delay, so the last buffered frame has aired. */
#define STOP_MARGIN_MS 200

struct output_state {
	bool live;
	uint64_t starting_since; /* 0 once the output is confirmed started */
};

static struct {
	/* UI thread only. */
	struct output_state outputs[OUTPUT_KINDS];
	struct cb_settings settings; /* locked while armed */
	bool refused;                /* this session started with Stream Delay on, so it stays unarmed */
	bool unsupported_warned;
	bool other_canvas_warned;
	uint64_t armed_at;      /* os_gettime_ns() when armed */
	bool gpu_memory_logged; /* free GPU memory logged once outputs settled */
	void *tick_timer;
	bool stopping;
	uint32_t stop_generation; /* bumped to cancel a pending stop */

	/* Any thread. The rest is under mutex, so status requests from other threads see a consistent picture. */
	volatile bool armed;
	pthread_mutex_t mutex;
	uint64_t censor_until_ns; /* content captured at or before this airs censored; 0 for none */
	uint32_t delay_ms;        /* delay of the current arming; 0 when not armed */
	uint64_t stop_at_ns;      /* when stop after delay stops the outputs; 0 when not counting down */
} cb;

/* ------------------------------------------------------------------------- */
/* Censoring (any thread)                                                     */

static void reset_status(void)
{
	pthread_mutex_lock(&cb.mutex);
	cb.censor_until_ns = 0;
	cb.delay_ms = 0;
	cb.stop_at_ns = 0;
	pthread_mutex_unlock(&cb.mutex);
}

void cb_get_status(struct cb_status *status)
{
	uint64_t now = os_gettime_ns();

	pthread_mutex_lock(&cb.mutex);
	status->armed = os_atomic_load_bool(&cb.armed);
	status->delay_ms = status->armed ? cb.delay_ms : 0;
	status->stopping = status->armed && cb.stop_at_ns;
	status->stop_remaining_ms =
		status->stopping ? (cb.stop_at_ns > now ? (int64_t)((cb.stop_at_ns - now) / 1000000ULL) : 0) : -1;
	/* Censored content is airing or still to air while the last censored capture hasn't aired yet. */
	status->censoring = status->armed && cb.censor_until_ns &&
			    cb.censor_until_ns + (uint64_t)cb.delay_ms * 1000000ULL > now;
	pthread_mutex_unlock(&cb.mutex);
}

bool cb_is_armed(void)
{
	return os_atomic_load_bool(&cb.armed);
}

void cb_censor_press(void)
{
	if (!cb_is_armed())
		return;

	/* Everything captured up to now that hasn't aired yet airs censored. Each press moves this point forward. */
	uint64_t now = os_gettime_ns();
	pthread_mutex_lock(&cb.mutex);
	cb.censor_until_ns = now;
	pthread_mutex_unlock(&cb.mutex);

	obs_log(LOG_INFO, "Censoring the buffer");
}

uint64_t cb_censor_until(void)
{
	uint64_t until;

	pthread_mutex_lock(&cb.mutex);
	until = cb.censor_until_ns;
	pthread_mutex_unlock(&cb.mutex);
	return until;
}

bool cb_is_censored(uint64_t capture_ns)
{
	bool censored;

	pthread_mutex_lock(&cb.mutex);
	censored = cb.censor_until_ns && capture_ns <= cb.censor_until_ns;
	pthread_mutex_unlock(&cb.mutex);
	return censored;
}

/* ------------------------------------------------------------------------- */
/* Arming                                                                     */

static void warn(const char *lookup)
{
	cb_ui_warning(obs_module_text("CensorBuffer.Warning.Title"), obs_module_text(lookup));
}

static bool arm(void)
{
	cb_settings_free(&cb.settings);
	cb_settings_load(&cb.settings);
	reset_status();

	enum cb_video_result video = cb_video_arm(&cb.settings);
	if (video != CB_VIDEO_OK) {
		switch (video) {
		case CB_VIDEO_NO_GPU_MEMORY:
			obs_log(LOG_WARNING, "Not arming: not enough GPU memory for a %u ms buffer",
				cb.settings.delay_ms);
			warn("CensorBuffer.Warning.NoGpuMemory");
			break;
		case CB_VIDEO_UNSUPPORTED_CANVAS:
			obs_log(LOG_WARNING, "Not arming: canvas has an odd width or height, or an unexpected format");
			warn("CensorBuffer.Warning.UnsupportedCanvas");
			break;
		default:
			obs_log(LOG_ERROR, "Not arming: couldn't load the censor buffer's shaders");
			warn("CensorBuffer.Warning.EffectFailed");
			break;
		}
		return false;
	}

	if (!cb_audio_arm(&cb.settings)) {
		cb_video_disarm();
		warn("CensorBuffer.Warning.AudioFailed");
		return false;
	}

	pthread_mutex_lock(&cb.mutex);
	cb.delay_ms = cb.settings.delay_ms;
	pthread_mutex_unlock(&cb.mutex);
	os_atomic_set_bool(&cb.armed, true);
	cb.armed_at = os_gettime_ns();
	cb.gpu_memory_logged = false;
	obs_log(LOG_INFO, "Armed with a %u ms delay", cb.settings.delay_ms);
	return true;
}

static void disarm(void)
{
	if (!os_atomic_load_bool(&cb.armed))
		return;

	os_atomic_set_bool(&cb.armed, false);

	cb_audio_disarm();
	cb_video_disarm();

	reset_status();
	cb.stopping = false;
	cb.stop_generation++;
	obs_log(LOG_INFO, "Disarmed");
}

static bool any_live(void)
{
	for (int i = 0; i < OUTPUT_KINDS; i++) {
		if (cb.outputs[i].live)
			return true;
	}
	return false;
}

static bool frontend_active(enum output_kind kind)
{
	switch (kind) {
	case OUTPUT_STREAM:
		return obs_frontend_streaming_active();
	case OUTPUT_RECORDING:
		return obs_frontend_recording_active();
	case OUTPUT_REPLAY_BUFFER:
		return obs_frontend_replay_buffer_active();
	case OUTPUT_VIRTUALCAM:
		return obs_frontend_virtualcam_active();
	default:
		return false;
	}
}

static void tick(void *data);

static void check_stream_delay_while_live(void)
{
	if (!os_atomic_load_bool(&cb.armed))
		return;

	if (!cb_stream_delay_enabled()) {
		cb.unsupported_warned = false;
		return;
	}
	if (!cb.unsupported_warned) {
		/* Disarming now would make live outputs skip, so stay armed and warn. */
		cb.unsupported_warned = true;
		obs_log(LOG_WARNING, "OBS Stream Delay was turned on while live: unsupported configuration");
		warn("CensorBuffer.Warning.Unsupported");
	}
}

static void output_starting(enum output_kind kind, bool confirmed)
{
	bool first = !any_live();

	cb.outputs[kind].live = true;
	cb.outputs[kind].starting_since = confirmed ? 0 : os_gettime_ns();

	if (!first) {
		check_stream_delay_while_live();
		return;
	}

	cb.refused = false;
	cb.unsupported_warned = false;
	cb.other_canvas_warned = false;
	if (!cb.tick_timer)
		cb.tick_timer = cb_ui_timer_start(1000, tick, NULL);

	if (cb_stream_delay_enabled()) {
		cb.refused = true;
		obs_log(LOG_WARNING, "Not arming: OBS Stream Delay is on (%s starting)", output_names[kind]);
		warn("CensorBuffer.Warning.StreamDelayRefused");
		return;
	}

	obs_log(LOG_INFO, "Arming: %s starting", output_names[kind]);
	if (!arm())
		cb.refused = true; /* stays off until all outputs stop, like the Stream Delay case */
}

static void output_started(enum output_kind kind)
{
	if (!cb.outputs[kind].live) {
		/* Missed the STARTING event; arm now rather than not at all. */
		output_starting(kind, true);
		return;
	}
	cb.outputs[kind].starting_since = 0;

	/* Some outputs (e.g. Enhanced Broadcasting's) are created as they start; make sure they're watched. */
	cb_audio_watch_outputs();
}

static void output_stopped(enum output_kind kind)
{
	if (!cb.outputs[kind].live)
		return;

	cb.outputs[kind].live = false;
	cb.outputs[kind].starting_since = 0;

	if (any_live())
		return;

	obs_log(LOG_INFO, "Last output stopped (%s)", output_names[kind]);
	cb_ui_timer_stop(cb.tick_timer);
	cb.tick_timer = NULL;
	cb.refused = false;
	disarm();
}

/*
 * Outputs on another canvas (Aitum Vertical, Enhanced Broadcasting's extra canvas, the virtual camera in Scene or
 * Source mode) aren't delayed, but every canvas shares OBS's audio, which is. Each video encoder's parent video is
 * the canvas it draws from: Enhanced Broadcasting's scaled encoders have the main canvas as parent and reuse its
 * delayed picture, so they don't count. Raw outputs such as the virtual camera have no encoders, so their own
 * video is checked instead.
 */
struct other_canvas {
	struct dstr name;
	bool replay_buffer; /* a replay buffer, such as Aitum Vertical's Backtrack */
};

static bool find_other_canvas(void *param, obs_output_t *output)
{
	struct other_canvas *found = param;
	if (!obs_output_active(output))
		return true;

	video_t *main_video = obs_get_video();
	bool has_encoder = false;
	bool other = false;

	for (size_t i = 0; i < MAX_OUTPUT_VIDEO_ENCODERS; i++) {
		obs_encoder_t *encoder = obs_output_get_video_encoder2(output, i);
		if (!encoder)
			continue;
		has_encoder = true;
		video_t *video = obs_encoder_parent_video(encoder);
		if (video && video != main_video)
			other = true;
	}
	if (!has_encoder) {
		video_t *video = obs_output_video(output);
		if (video && video != main_video)
			other = true;
	}

	if (other) {
		/* OBS names its virtual camera output internally; say what the user knows it as. */
		const char *id = obs_output_get_id(output);
		if (id && strcmp(id, "virtualcam_output") == 0)
			dstr_copy(&found->name, obs_module_text("CensorBuffer.Output.VirtualCamera"));
		else
			dstr_copy(&found->name, obs_output_get_name(output));
		found->replay_buffer = id && strcmp(id, "replay_buffer") == 0;
		return false;
	}
	return true;
}

static void check_other_canvases(void)
{
	if (!os_atomic_load_bool(&cb.armed) || cb.other_canvas_warned)
		return;

	struct other_canvas found = {0};
	obs_enum_outputs(find_other_canvas, &found);
	struct dstr name = found.name;
	if (name.len) {
		cb.other_canvas_warned = true;
		obs_log(LOG_WARNING, "Output '%s' uses another canvas: its picture isn't delayed but its audio is",
			name.array);

		struct dstr text = {0};
		dstr_copy(&text, obs_module_text("CensorBuffer.Warning.OtherCanvas"));
		dstr_replace(&text, "%1", name.array);
		char seconds[32];
		snprintf(seconds, sizeof(seconds), "%g", cb.settings.delay_ms / 1000.0);
		dstr_replace(&text, "%2", seconds);
		if (found.replay_buffer) {
			dstr_cat(&text, "\n\n");
			dstr_cat(&text, obs_module_text("CensorBuffer.Warning.OtherCanvasReplay"));
		}
		cb_ui_warning(obs_module_text("CensorBuffer.Warning.Title"), text.array);
		dstr_free(&text);
	}
	dstr_free(&name);
}

/* Once the encoders have started, records how much GPU memory is left, to show whether the memory kept free at
 * arming was enough. */
static void log_gpu_memory_once(void)
{
	if (!os_atomic_load_bool(&cb.armed) || cb.gpu_memory_logged || os_gettime_ns() - cb.armed_at < 10000000000ULL)
		return;
	cb.gpu_memory_logged = true;
	uint64_t free_bytes = cb_video_free_gpu_bytes();
	if (free_bytes != UINT64_MAX)
		obs_log(LOG_INFO, "GPU memory: %llu MB free with outputs running",
			(unsigned long long)(free_bytes / 1000000));
}

static void tick(void *data)
{
	(void)data;
	uint64_t now = os_gettime_ns();

	for (int i = 0; i < OUTPUT_KINDS; i++) {
		struct output_state *o = &cb.outputs[i];
		if (!o->live || !o->starting_since || now - o->starting_since < start_grace_ns[i])
			continue;

		if (frontend_active((enum output_kind)i)) {
			o->starting_since = 0;
		} else {
			obs_log(LOG_INFO, "The %s never started; treating it as stopped", output_names[i]);
			output_stopped((enum output_kind)i);
		}
	}

	check_stream_delay_while_live();
	cb_audio_watch_outputs();
	check_other_canvases();
	log_gpu_memory_once();
}

/* ------------------------------------------------------------------------- */
/* Stop after delay                                                           */

static void finish_stop(void *data)
{
	uint32_t generation = (uint32_t)(uintptr_t)data;
	if (!cb.stopping || generation != cb.stop_generation)
		return;

	cb.stopping = false;
	pthread_mutex_lock(&cb.mutex);
	cb.stop_at_ns = 0;
	pthread_mutex_unlock(&cb.mutex);
	obs_log(LOG_INFO, "Stop after delay: stopping all outputs");

	if (obs_frontend_streaming_active())
		obs_frontend_streaming_stop();
	if (obs_frontend_recording_active())
		obs_frontend_recording_stop();
	if (obs_frontend_replay_buffer_active())
		obs_frontend_replay_buffer_stop();
	if (obs_frontend_virtualcam_active())
		obs_frontend_stop_virtualcam();
}

static void begin_stop(void *data)
{
	(void)data;

	if (!os_atomic_load_bool(&cb.armed)) {
		obs_log(LOG_INFO, "Stop after delay ignored: not armed");
		return;
	}
	if (cb.stopping)
		return; /* already counting down; like OBS's Stream Delay, there's no cancel or restart */

	cb.stopping = true;
	cb.stop_generation++;
	pthread_mutex_lock(&cb.mutex);
	cb.stop_at_ns = os_gettime_ns() + (uint64_t)(cb.settings.delay_ms + STOP_MARGIN_MS) * 1000000ULL;
	pthread_mutex_unlock(&cb.mutex);
	obs_log(LOG_INFO, "Stop after delay: stopping in %u ms", cb.settings.delay_ms);
	cb_ui_call_later((int)cb.settings.delay_ms + STOP_MARGIN_MS, finish_stop,
			 (void *)(uintptr_t)cb.stop_generation);
}

int64_t cb_stop_remaining_ms(void)
{
	struct cb_status status;
	cb_get_status(&status);
	return status.stop_remaining_ms;
}

void cb_request_stop_after_delay(void)
{
	obs_queue_task(OBS_TASK_UI, begin_stop, NULL, false);
}

/* ------------------------------------------------------------------------- */
/* Frontend events                                                            */

static void shut_down(void)
{
	cb_controls_remove();
	cb_hotkeys_save();
	cb_hotkeys_unregister();

	cb_ui_timer_stop(cb.tick_timer);
	cb.tick_timer = NULL;
	for (int i = 0; i < OUTPUT_KINDS; i++)
		cb.outputs[i] = (struct output_state){0};
	disarm();
	cb_settings_free(&cb.settings);
}

static void on_event(enum obs_frontend_event event, void *data)
{
	(void)data;

	switch (event) {
	case OBS_FRONTEND_EVENT_STREAMING_STARTING:
		output_starting(OUTPUT_STREAM, false);
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
		output_started(OUTPUT_STREAM);
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
		output_stopped(OUTPUT_STREAM);
		break;

	case OBS_FRONTEND_EVENT_RECORDING_STARTING:
		output_starting(OUTPUT_RECORDING, false);
		break;
	case OBS_FRONTEND_EVENT_RECORDING_STARTED:
		output_started(OUTPUT_RECORDING);
		break;
	case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
		output_stopped(OUTPUT_RECORDING);
		break;

	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTING:
		output_starting(OUTPUT_REPLAY_BUFFER, false);
		break;
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTED:
		output_started(OUTPUT_REPLAY_BUFFER);
		break;
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPED:
		output_stopped(OUTPUT_REPLAY_BUFFER);
		break;

	/* The virtual camera has no STARTING event. */
	case OBS_FRONTEND_EVENT_VIRTUALCAM_STARTED:
		output_starting(OUTPUT_VIRTUALCAM, true);
		break;
	case OBS_FRONTEND_EVENT_VIRTUALCAM_STOPPED:
		output_stopped(OUTPUT_VIRTUALCAM);
		break;

	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		cb_settings_set_defaults();
		cb_hotkeys_load();
		cb_controls_add();
		break;
	case OBS_FRONTEND_EVENT_PROFILE_CHANGING:
		cb_hotkeys_profile_changing();
		break;
	case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
		cb_settings_set_defaults();
		cb_hotkeys_load();
		check_stream_delay_while_live();
		break;

	case OBS_FRONTEND_EVENT_EXIT:
		shut_down();
		break;

	default:
		break;
	}
}

static void on_save(obs_data_t *save_data, bool saving, void *data)
{
	(void)save_data;
	(void)data;
	if (saving)
		cb_hotkeys_save();
}

void cb_load(void)
{
	pthread_mutex_init(&cb.mutex, NULL);
	cb_hotkeys_register();
	cb_settings_dialog_register();
	obs_frontend_add_event_callback(on_event, NULL);
	obs_frontend_add_save_callback(on_save, NULL);
}

void cb_unload(void)
{
	obs_frontend_remove_save_callback(on_save, NULL);
	obs_frontend_remove_event_callback(on_event, NULL);
	pthread_mutex_destroy(&cb.mutex);
}
