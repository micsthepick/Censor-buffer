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

#include "audio-delay.h"
#include "censor-buffer.h"

#include <obs-module.h>
#include <plugin-support.h>
#include <util/bmem.h>
#include <util/darray.h>
#include <util/threading.h>

#include <string.h>

/*
 * Delays OBS's mixed audio without touching any source.
 *
 * OBS hands each track's mixed audio to everything connected to that track: encoders, raw outputs and plugin
 * callbacks. A connection that asks for no conversion is given the shared mix buffer itself, and connections are
 * called newest first (libobs/media-io/audio-io.c in OBS 33). So a callback connected after the encoders can swap
 * each block for the one from the delay earlier, and every encoder called after it gets delayed audio. Audio
 * monitoring takes each source's audio before mixing, so it stays live.
 *
 * This relies on undocumented libobs behaviour (the callback is documented as "typically used internally").
 *
 * Each track has two buffers: a clamped one, and an unclamped copy for connections that allow clipping (in OBS 33,
 * only the FFmpeg PCM float encoder). Both are delayed.
 *
 * An encoder that connects later is called before this callback, so the callback reconnects whenever an output
 * activates. To reconnect without missing or double-delaying a block, each buffer has two interchangeable
 * connections that only process a block they haven't seen: the spare one is connected (newest, so first) before
 * the old one is disconnected.
 *
 * libobs tells connections apart by callback and param together, and refuses a second connection with the same
 * pair. The two connections share one callback and differ by param (each points at its own slot in `handles`).
 * They must not differ only by callback: two functions with identical bodies can be merged into one address by
 * the linker (MSVC's /OPT:ICF does this in release builds), and the spare connection would then be refused.
 */

#define KINDS 2 /* 0: clamped buffer, 1: unclamped buffer */

struct mix_delay {
	size_t mix;
	bool unclamped;
	size_t planes;
	size_t frames; /* ring length: exactly the delay, in samples */
	size_t pos;
	float *ring[MAX_AV_PLANES];
	uint64_t last_timestamp; /* audio thread only */
	int connected;           /* which of the two connections is live: 0, 1, or -1 for none */
	/* Both point back at this struct; their addresses are the two connections' params. */
	struct mix_delay *handles[2];
};

static struct {
	bool armed; /* UI thread */
	uint32_t rate;
	uint64_t delay_ns;
	bool mute;
	struct mix_delay delays[MAX_AUDIO_MIXES][KINDS];

	pthread_mutex_t mutex; /* serialises connecting and disconnecting, which happens on several threads */
	bool mutex_ready;
	DARRAY(obs_weak_output_t *) watched;
} ad;

/* ------------------------------------------------------------------------- */
/* Audio thread                                                              */

static void delay_block(struct mix_delay *d, struct audio_data *data)
{
	/* Both callbacks may be connected for a moment while reconnecting; only the first to see a block takes it. */
	if (data->timestamp == d->last_timestamp)
		return;
	d->last_timestamp = data->timestamp;

	uint32_t frames = data->frames;

	/* With Mute audio on, silence the delayed samples captured at or before the censor point. */
	size_t mute_count = 0;
	if (ad.mute) {
		uint64_t until = cb_censor_until();
		if (until && data->timestamp > ad.delay_ns) {
			uint64_t captured = data->timestamp - ad.delay_ns;
			if (until >= captured) {
				uint64_t n = (until - captured) * ad.rate / 1000000000ULL + 1;
				mute_count = n < frames ? (size_t)n : frames;
			}
		}
	}

	for (size_t p = 0; p < d->planes; p++) {
		float *buf = (float *)data->data[p];
		float *ring = d->ring[p];
		if (!buf || !ring)
			continue;

		size_t pos = d->pos;
		for (uint32_t i = 0; i < frames; i++) {
			float delayed = ring[pos];
			ring[pos] = buf[i];
			buf[i] = i < mute_count ? 0.0f : delayed;
			if (++pos == d->frames)
				pos = 0;
		}
	}
	d->pos = (d->pos + frames) % d->frames;
}

static void delay_callback(void *param, size_t mix_idx, struct audio_data *data)
{
	(void)mix_idx;
	delay_block(*(struct mix_delay **)param, data);
}

/* ------------------------------------------------------------------------- */
/* Connecting (any thread, under ad.mutex)                                    */

static bool connect_delay(struct mix_delay *d, int which)
{
	struct audio_convert_info conversion = {0}; /* no conversion: get the shared mix buffer */
	conversion.allow_clipping = d->unclamped;
	/* audio_output_connect, unlike obs_add_raw_audio_callback, says whether it connected. */
	return audio_output_connect(obs_get_audio(), d->mix, &conversion, delay_callback, &d->handles[which]);
}

static void disconnect_delay(struct mix_delay *d, int which)
{
	obs_remove_raw_audio_callback(d->mix, delay_callback, &d->handles[which]);
}

/* Moves every connection to the front of its track's queue, ahead of encoders connected since. Returns false if
 * any couldn't be connected; that track keeps its previous connection, if it had one. */
static bool reconnect_all(void)
{
	bool ok = true;
	pthread_mutex_lock(&ad.mutex);
	if (ad.armed) {
		for (size_t m = 0; m < MAX_AUDIO_MIXES; m++) {
			for (size_t k = 0; k < KINDS; k++) {
				struct mix_delay *d = &ad.delays[m][k];
				int spare = d->connected == 0 ? 1 : 0;
				if (!connect_delay(d, spare)) {
					obs_log(LOG_WARNING, "Couldn't connect the audio delay to track %zu (%s)",
						m + 1, d->unclamped ? "unclamped" : "clamped");
					ok = false;
					continue;
				}
				if (d->connected >= 0)
					disconnect_delay(d, d->connected);
				d->connected = spare;
			}
		}
	}
	pthread_mutex_unlock(&ad.mutex);
	return ok;
}

static void disconnect_all(void)
{
	for (size_t m = 0; m < MAX_AUDIO_MIXES; m++) {
		for (size_t k = 0; k < KINDS; k++) {
			struct mix_delay *d = &ad.delays[m][k];
			if (d->connected >= 0)
				disconnect_delay(d, d->connected);
			d->connected = -1;
		}
	}
}

/* ------------------------------------------------------------------------- */
/* Watching outputs                                                           */

/* "activate" is raised just after an output connects its encoders (obs_output_begin_data_capture), on the thread
 * starting it, without OBS's audio lock held. Reconnecting here leaves at most one audio block, usually discarded
 * by the encoder anyway, before the new encoder gets delayed audio. */
static void on_output_activate(void *data, calldata_t *cd)
{
	(void)data;
	(void)cd;
	reconnect_all();
}

static bool watch_output(void *param, obs_output_t *output)
{
	(void)param;
	for (size_t i = 0; i < ad.watched.num; i++) {
		if (obs_weak_output_references_output(ad.watched.array[i], output))
			return true;
	}
	signal_handler_connect(obs_output_get_signal_handler(output), "activate", on_output_activate, NULL);
	obs_weak_output_t *weak = obs_output_get_weak_output(output);
	da_push_back(ad.watched, &weak);
	return true;
}

void cb_audio_watch_outputs(void)
{
	if (!ad.armed)
		return;
	obs_enum_outputs(watch_output, NULL);
}

static void unwatch_outputs(void)
{
	for (size_t i = 0; i < ad.watched.num; i++) {
		obs_weak_output_t *weak = ad.watched.array[i];
		obs_output_t *output = obs_weak_output_get_output(weak);
		if (output) {
			signal_handler_disconnect(obs_output_get_signal_handler(output), "activate", on_output_activate,
						  NULL);
			obs_output_release(output);
		}
		obs_weak_output_release(weak);
	}
	da_free(ad.watched);
}

/* ------------------------------------------------------------------------- */
/* Arming (UI thread)                                                         */

static void free_rings(void)
{
	for (size_t m = 0; m < MAX_AUDIO_MIXES; m++) {
		for (size_t k = 0; k < KINDS; k++) {
			struct mix_delay *d = &ad.delays[m][k];
			for (size_t p = 0; p < MAX_AV_PLANES; p++)
				bfree(d->ring[p]);
			memset(d, 0, sizeof(*d));
			d->connected = -1;
		}
	}
}

bool cb_audio_arm(const struct cb_settings *settings)
{
	if (!ad.mutex_ready) {
		pthread_mutex_init(&ad.mutex, NULL);
		ad.mutex_ready = true;
	}

	audio_t *audio = obs_get_audio();
	const struct audio_output_info *info = audio ? audio_output_get_info(audio) : NULL;
	if (!info || info->format != AUDIO_FORMAT_FLOAT_PLANAR) {
		obs_log(LOG_ERROR, "Unexpected audio format; audio can't be delayed");
		return false;
	}

	cb_audio_disarm();

	ad.rate = info->samples_per_sec;
	ad.delay_ns = (uint64_t)settings->delay_ms * 1000000ULL;
	ad.mute = settings->mute_audio;

	size_t planes = audio_output_get_planes(audio);
	size_t frames = (size_t)((uint64_t)settings->delay_ms * ad.rate / 1000);

	for (size_t m = 0; m < MAX_AUDIO_MIXES; m++) {
		for (size_t k = 0; k < KINDS; k++) {
			struct mix_delay *d = &ad.delays[m][k];
			d->mix = m;
			d->unclamped = k == 1;
			d->planes = planes;
			d->frames = frames;
			d->pos = 0;
			d->last_timestamp = 0;
			d->connected = -1;
			d->handles[0] = d;
			d->handles[1] = d;
			for (size_t p = 0; p < planes; p++)
				d->ring[p] = bzalloc(sizeof(float) * frames); /* starts as silence */
		}
	}

	pthread_mutex_lock(&ad.mutex);
	ad.armed = true;
	pthread_mutex_unlock(&ad.mutex);

	if (!reconnect_all()) {
		obs_log(LOG_ERROR, "Couldn't connect the audio delay; audio can't be delayed");
		cb_audio_disarm();
		return false;
	}
	cb_audio_watch_outputs();

	obs_log(LOG_INFO, "Audio delay: %zu samples on %d tracks, %zu channels (about %zu MB of memory)", frames,
		MAX_AUDIO_MIXES, planes,
		(size_t)((uint64_t)sizeof(float) * frames * planes * MAX_AUDIO_MIXES * KINDS / 1000000));
	return true;
}

void cb_audio_disarm(void)
{
	if (!ad.mutex_ready)
		return;

	unwatch_outputs();

	/* After disconnecting returns, the audio thread can no longer be inside a callback, so the rings can go. */
	pthread_mutex_lock(&ad.mutex);
	ad.armed = false;
	disconnect_all();
	pthread_mutex_unlock(&ad.mutex);

	free_rings();
}
