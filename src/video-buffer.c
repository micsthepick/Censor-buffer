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

#include "video-buffer.h"
#include "censor-buffer.h"
#include "gpu-memory.h"

#include <graphics/image-file.h>
#include <obs-module.h>
#include <plugin-support.h>
#include <util/bmem.h>

#include <math.h>
#include <string.h>

/*
 * Delays OBS's main canvas on the GPU.
 *
 * After OBS renders the main canvas each frame, the render hook stores the frame in a ring of Y and UV planes,
 * tagged with OBS's frame time, then overwrites the canvas with the newest stored frame that is at least the delay
 * old. Matching frames by time, not by count, keeps the picture exactly as late as the audio, even when OBS
 * drops or lags frames.
 *
 * Frames are stacked in a few tall "page" textures rather than one texture each: drivers pad every texture (by
 * about 2 MB each on NVIDIA), which made separate 1080p frames take 70% more memory than their pixels.
 *
 * Drivers also only reserve a texture's memory when it's first drawn to, so arming clears every page straight
 * away. Otherwise the buffer would grow over the first few seconds and could run the GPU out of memory after the
 * encoder had already started, which crashed NVIDIA's encoder rather than failing cleanly.
 *
 * Everything the render hook reads is set up or torn down inside obs_enter_graphics(), which the graphics thread
 * also holds while rendering, so the hook never sees a half-built buffer. The hook itself is added after arming
 * and removed before disarming, outside the graphics lock: OBS holds its callback lock inside the graphics lock
 * while rendering, so taking them the other way round could deadlock.
 */

/* The blur works on the picture shrunk to this many pixels on its longer side, so it's equally strong at every
 * canvas size. The box blur there averages 8 pixels each side (radius set in the effect), about 7% of the picture.
 * BLUR_LEVELS covers halving the largest canvas down to that size, plus one step. */
#define BLUR_SIZE 240
#define BLUR_LEVELS 8

#define MAX_PAGE_SIZE 16384 /* the largest texture Direct3D 11 guarantees; OpenGL drivers allow at least this */

struct page {
	gs_texture_t *y;  /* width × (height × frames) */
	gs_texture_t *uv; /* width/2 × (height/2 × frames) */
	uint32_t frames;
};

struct slot {
	struct page *page;
	uint32_t row;  /* position in the page, in frames */
	uint64_t time; /* OBS frame time; 0 for empty */
};

struct picture {
	enum { PICTURE_COLOUR, PICTURE_IMAGE, PICTURE_BLUR, PICTURE_FIRST_FRAME, PICTURE_FIRST_FRAME_BLUR } kind;
	struct vec4 colour;
	gs_image_file_ex_t image;
	bool image_loaded;
};

static struct {
	bool active;
	bool hdr; /* 10-bit/HDR canvas: linear half-float values, stored in half-float planes */
	uint32_t width;
	uint32_t height;
	uint64_t delay_ns;

	struct page *pages;
	size_t page_count;
	struct slot *slots;
	size_t slot_count;
	size_t next;  /* slot written next */
	size_t first; /* slot holding the first frame after arming */
	bool have_first;

	gs_effect_t *effect;
	gs_eparam_t *p_image;
	gs_eparam_t *p_plane_y;
	gs_eparam_t *p_plane_uv;
	gs_eparam_t *p_chroma_v_range;
	gs_eparam_t *p_blur_step;
	gs_technique_t *t_encode_y; /* the 8-bit or float variant, to suit the canvas */
	gs_technique_t *t_encode_uv;
	gs_technique_t *t_decode;
	gs_technique_t *t_copy;
	gs_technique_t *t_box_blur;

	gs_texrender_t *blur[BLUR_LEVELS + 1];
	gs_texrender_t *blur_across; /* the box blur's first pass */

	struct picture fill;
	struct picture censor;
} vb;

/* ------------------------------------------------------------------------- */
/* Drawing helpers (graphics thread)                                         */

static void run_technique(gs_technique_t *tech, uint32_t cx, uint32_t cy)
{
	size_t passes = gs_technique_begin(tech);
	for (size_t i = 0; i < passes; i++) {
		if (gs_technique_begin_pass(tech, i)) {
			gs_draw_sprite(NULL, 0, cx, cy);
			gs_technique_end_pass(tech);
		}
	}
	gs_technique_end(tech);
}

/* Targets one frame's rows of a page texture. */
static void set_target_rows(gs_texture_t *tex, uint32_t row, uint32_t cx, uint32_t cy)
{
	gs_set_render_target_with_color_space(tex, NULL, GS_CS_SRGB);
	gs_set_viewport(0, (int)(row * cy), (int)cx, (int)cy);
	gs_ortho(0.0f, (float)cx, 0.0f, (float)cy, -100.0f, 100.0f);
}

/* gs_technique_end() clears every effect parameter, so each technique needs its textures set again. */
static void encode(gs_texture_t *source, const struct slot *slot)
{
	set_target_rows(slot->page->y, slot->row, vb.width, vb.height);
	gs_effect_set_texture(vb.p_image, source);
	run_technique(vb.t_encode_y, vb.width, vb.height);

	set_target_rows(slot->page->uv, slot->row, vb.width / 2, vb.height / 2);
	gs_effect_set_texture(vb.p_image, source);
	run_technique(vb.t_encode_uv, vb.width / 2, vb.height / 2);
}

/* Draws a stored frame at 0,0, canvas-sized. */
static void decode(const struct slot *slot)
{
	float chroma_rows = (float)(slot->page->frames * (vb.height / 2));
	float first = (float)(slot->row * (vb.height / 2));
	struct vec2 range;
	vec2_set(&range, (first + 0.5f) / chroma_rows, (first + (float)(vb.height / 2) - 0.5f) / chroma_rows);

	gs_effect_set_texture(vb.p_plane_y, slot->page->y);
	gs_effect_set_texture(vb.p_plane_uv, slot->page->uv);
	gs_effect_set_vec2(vb.p_chroma_v_range, &range);
	size_t passes = gs_technique_begin(vb.t_decode);
	for (size_t i = 0; i < passes; i++) {
		if (gs_technique_begin_pass(vb.t_decode, i)) {
			gs_draw_sprite_subregion(slot->page->y, 0, 0, slot->row * vb.height, vb.width, vb.height);
			gs_technique_end_pass(vb.t_decode);
		}
	}
	gs_technique_end(vb.t_decode);
}

static void copy_texture(gs_texture_t *tex, uint32_t cx, uint32_t cy)
{
	gs_effect_set_texture(vb.p_image, tex);
	run_technique(vb.t_copy, cx, cy);
}

/* Runs one direction of the box blur from tex onto the current target. */
static void box_blur_pass(gs_texture_t *tex, uint32_t cx, uint32_t cy, float step_x, float step_y)
{
	struct vec2 step;
	vec2_set(&step, step_x, step_y);
	gs_effect_set_texture(vb.p_image, tex);
	gs_effect_set_vec2(vb.p_blur_step, &step);
	run_technique(vb.t_box_blur, cx, cy);
}

/*
 * Draws a heavily blurred version of a stored frame onto the current target. Shrinking alone only lowers the
 * resolution, which can leave shapes recognisable, so the frame is shrunk to BLUR_SIZE on its longer side, box
 * blurred there across and down, and grown back. Shrinking and growing go in steps of at most a halving, each
 * sampling between pixels, so they average every pixel instead of skipping any.
 */
static void draw_blurred(const struct slot *slot, gs_texture_t *main_target, enum gs_color_space space)
{
	uint32_t cx[BLUR_LEVELS + 1], cy[BLUR_LEVELS + 1];
	cx[0] = vb.width;
	cy[0] = vb.height;

	/* Halve while the result is still at least BLUR_SIZE on the longer side, then take one last smaller step
	 * down to exactly BLUR_SIZE. A canvas no bigger than BLUR_SIZE is blurred at its own size. */
	uint32_t longest = vb.width > vb.height ? vb.width : vb.height;
	uint32_t final_cx = vb.width, final_cy = vb.height;
	if (longest > BLUR_SIZE) {
		final_cx = (uint32_t)((uint64_t)vb.width * BLUR_SIZE / longest);
		final_cy = (uint32_t)((uint64_t)vb.height * BLUR_SIZE / longest);
		final_cx = final_cx ? final_cx : 1;
		final_cy = final_cy ? final_cy : 1;
	}
	int levels = 0;
	while (levels < BLUR_LEVELS && (cx[levels] > final_cx || cy[levels] > final_cy)) {
		uint32_t next_cx = cx[levels] / 2, next_cy = cy[levels] / 2;
		if (next_cx < final_cx || next_cy < final_cy) {
			next_cx = final_cx;
			next_cy = final_cy;
		}
		levels++;
		cx[levels] = next_cx;
		cy[levels] = next_cy;
	}

	for (int i = 0; i <= levels; i++)
		gs_texrender_reset(vb.blur[i]);
	gs_texrender_reset(vb.blur_across);

	if (gs_texrender_begin(vb.blur[0], cx[0], cy[0])) {
		gs_ortho(0.0f, (float)cx[0], 0.0f, (float)cy[0], -100.0f, 100.0f);
		decode(slot);
		gs_texrender_end(vb.blur[0]);
	}

	/* Shrink: level i from level i - 1. */
	for (int i = 1; i <= levels; i++) {
		if (gs_texrender_begin(vb.blur[i], cx[i], cy[i])) {
			gs_ortho(0.0f, (float)cx[i], 0.0f, (float)cy[i], -100.0f, 100.0f);
			copy_texture(gs_texrender_get_texture(vb.blur[i - 1]), cx[i], cy[i]);
			gs_texrender_end(vb.blur[i]);
		}
	}

	/* Box blur the smallest level: across into blur_across, then down back into the smallest level. */
	uint32_t bx = cx[levels], by = cy[levels];
	if (gs_texrender_begin(vb.blur_across, bx, by)) {
		gs_ortho(0.0f, (float)bx, 0.0f, (float)by, -100.0f, 100.0f);
		box_blur_pass(gs_texrender_get_texture(vb.blur[levels]), bx, by, 1.0f / (float)bx, 0.0f);
		gs_texrender_end(vb.blur_across);
	}
	gs_texrender_reset(vb.blur[levels]);
	if (gs_texrender_begin(vb.blur[levels], bx, by)) {
		gs_ortho(0.0f, (float)bx, 0.0f, (float)by, -100.0f, 100.0f);
		box_blur_pass(gs_texrender_get_texture(vb.blur_across), bx, by, 0.0f, 1.0f / (float)by);
		gs_texrender_end(vb.blur[levels]);
	}

	/* Grow back: level i - 1 from level i, reusing the shrink textures, up to level 1. */
	for (int i = levels; i > 1; i--) {
		gs_texrender_reset(vb.blur[i - 1]);
		if (gs_texrender_begin(vb.blur[i - 1], cx[i - 1], cy[i - 1])) {
			gs_ortho(0.0f, (float)cx[i - 1], 0.0f, (float)cy[i - 1], -100.0f, 100.0f);
			copy_texture(gs_texrender_get_texture(vb.blur[i]), cx[i - 1], cy[i - 1]);
			gs_texrender_end(vb.blur[i - 1]);
		}
	}

	gs_set_render_target_with_color_space(main_target, NULL, space);
	gs_set_viewport(0, 0, (int)vb.width, (int)vb.height);
	gs_ortho(0.0f, (float)vb.width, 0.0f, (float)vb.height, -100.0f, 100.0f);
	copy_texture(gs_texrender_get_texture(vb.blur[levels ? 1 : 0]), vb.width, vb.height);
}

/* Fits the image inside the canvas, keeping its shape, over the picture's colour. */
static void draw_image(const struct picture *pic)
{
	gs_clear(GS_CLEAR_COLOR, &pic->colour, 1.0f, 0);

	gs_texture_t *tex = pic->image.texture;
	float iw = (float)pic->image.cx, ih = (float)pic->image.cy;
	float scale = fminf((float)vb.width / iw, (float)vb.height / ih);
	float w = iw * scale, h = ih * scale;

	gs_enable_blending(true);
	gs_blend_function(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA);
	gs_matrix_push();
	gs_matrix_translate3f(((float)vb.width - w) / 2.0f, ((float)vb.height - h) / 2.0f, 0.0f);
	/* Images are sRGB-encoded; 10-bit/HDR canvases hold linear values, with 1.0 as SDR white. */
	if (vb.hdr)
		gs_effect_set_texture_srgb(vb.p_image, tex);
	else
		gs_effect_set_texture(vb.p_image, tex);
	size_t passes = gs_technique_begin(vb.t_copy);
	for (size_t i = 0; i < passes; i++) {
		if (gs_technique_begin_pass(vb.t_copy, i)) {
			gs_draw_sprite(tex, 0, (uint32_t)w, (uint32_t)h);
			gs_technique_end_pass(vb.t_copy);
		}
	}
	gs_technique_end(vb.t_copy);
	gs_matrix_pop();
	gs_enable_blending(false);
}

static void draw_picture(const struct picture *pic, const struct slot *slot, gs_texture_t *main_target,
			 enum gs_color_space space)
{
	switch (pic->kind) {
	case PICTURE_IMAGE:
		if (pic->image_loaded) {
			draw_image(pic);
			return;
		}
		break;
	case PICTURE_BLUR:
	case PICTURE_FIRST_FRAME_BLUR:
		if (slot) {
			draw_blurred(slot, main_target, space);
			return;
		}
		break;
	case PICTURE_FIRST_FRAME:
		if (slot) {
			decode(slot);
			return;
		}
		break;
	case PICTURE_COLOUR:
		break;
	}
	gs_clear(GS_CLEAR_COLOR, &pic->colour, 1.0f, 0);
}

/* The newest stored frame at least the delay old, or NULL while the buffer is still filling. */
static const struct slot *frame_to_air(uint64_t now)
{
	if (now < vb.delay_ns)
		return NULL;
	uint64_t due = now - vb.delay_ns;

	const struct slot *best = NULL;
	for (size_t i = 0; i < vb.slot_count; i++) {
		const struct slot *s = &vb.slots[i];
		if (s->time && s->time <= due && (!best || s->time > best->time))
			best = s;
	}
	return best;
}

/* ------------------------------------------------------------------------- */
/* Render hook (graphics thread)                                             */

static void on_rendered(void *data)
{
	(void)data;

	if (!vb.active)
		return;

	/* The hook runs for every canvas's mix; only the main canvas is delayed. */
	gs_texture_t *target = gs_get_render_target();
	if (!target || target != obs_get_main_texture())
		return;
	if (gs_texture_get_width(target) != vb.width || gs_texture_get_height(target) != vb.height)
		return;

	uint64_t now = obs_get_video_frame_time();
	enum gs_color_space space = gs_get_color_space();
	gs_zstencil_t *zs = gs_get_zstencil_target();
	bool srgb = gs_framebuffer_srgb_enabled();

	gs_viewport_push();
	gs_projection_push();
	gs_matrix_push();
	gs_matrix_identity();
	gs_blend_state_push();
	gs_enable_blending(false);
	gs_enable_framebuffer_srgb(false);

	/* Store this frame. */
	struct slot *written = &vb.slots[vb.next];
	encode(target, written);
	written->time = now;
	if (!vb.have_first) {
		vb.first = vb.next;
		vb.have_first = true;
	}
	vb.next = (vb.next + 1) % vb.slot_count;

	/* Air the delayed frame, censored, or the fill picture while the buffer fills. */
	gs_set_render_target_with_color_space(target, zs, space);
	gs_set_viewport(0, 0, (int)vb.width, (int)vb.height);
	gs_ortho(0.0f, (float)vb.width, 0.0f, (float)vb.height, -100.0f, 100.0f);

	const struct slot *airing = frame_to_air(now);
	if (!airing) {
		/* The first frame's slot isn't overwritten until well after the buffer has filled. */
		draw_picture(&vb.fill, &vb.slots[vb.first], target, space);
	} else if (cb_is_censored(airing->time)) {
		draw_picture(&vb.censor, airing, target, space);
	} else {
		decode(airing);
	}

	gs_set_render_target_with_color_space(target, zs, space);
	gs_enable_framebuffer_srgb(srgb);
	gs_blend_state_pop();
	gs_matrix_pop();
	gs_projection_pop();
	gs_viewport_pop();
}

/* ------------------------------------------------------------------------- */
/* Arming (UI thread)                                                        */

static size_t slots_for(uint32_t delay_ms, const struct obs_video_info *ovi)
{
	/* Frames that fit in the delay, rounded up, plus a few spare so the due frame is never overwritten. */
	uint64_t frames = ((uint64_t)delay_ms * ovi->fps_num + (uint64_t)ovi->fps_den * 1000 - 1) /
			  ((uint64_t)ovi->fps_den * 1000);
	return (size_t)frames + 3;
}

/* Mirrors obs_init_textures() in libobs/obs.c (OBS 33): these formats render the canvas in half float. */
static bool is_high_precision(enum video_format format)
{
	switch (format) {
	case VIDEO_FORMAT_I010:
	case VIDEO_FORMAT_P010:
	case VIDEO_FORMAT_I210:
	case VIDEO_FORMAT_I412:
	case VIDEO_FORMAT_YA2L:
	case VIDEO_FORMAT_P216:
	case VIDEO_FORMAT_P416:
		return true;
	default:
		return false;
	}
}

/* 8-bit planes take 1.5 bytes a pixel; half-float planes take 3. Stacking frames keeps padding to a few percent. */
static uint64_t frame_bytes(uint32_t width, uint32_t height, bool hdr)
{
	uint64_t pixels = (uint64_t)width * height;
	return hdr ? pixels * 3 : pixels * 3 / 2;
}

uint64_t cb_video_free_gpu_bytes(void)
{
	uint64_t free_bytes = 0;
	obs_enter_graphics();
	bool measured = cb_gpu_free_bytes(&free_bytes);
	obs_leave_graphics();
	return measured ? free_bytes : UINT64_MAX;
}

uint64_t cb_video_buffer_bytes(uint32_t delay_ms)
{
	struct obs_video_info ovi;
	if (!obs_get_video_info(&ovi))
		return 0;
	return frame_bytes(ovi.base_width, ovi.base_height, is_high_precision(ovi.output_format)) *
	       slots_for(delay_ms, &ovi);
}

static void colour_to_vec4(struct vec4 *out, uint32_t colour)
{
	/* 8-bit canvases hold sRGB-encoded values, written as they are. 10-bit/HDR canvases hold linear values. */
	if (vb.hdr)
		vec4_from_rgba_srgb(out, colour);
	else
		vec4_from_rgba(out, colour);
}

static void set_up_picture(struct picture *pic, int kind, uint32_t colour, const char *image_path)
{
	pic->kind = kind;
	colour_to_vec4(&pic->colour, colour);
	pic->image_loaded = false;

	if (kind == PICTURE_IMAGE && image_path && *image_path) {
		gs_image_file_ex_init(&pic->image, image_path, GS_IMAGE_ALPHA_STRAIGHT);
		gs_image_file_ex_init_texture(&pic->image);
		pic->image_loaded = pic->image.loaded && pic->image.texture && pic->image.cx && pic->image.cy;
		if (!pic->image_loaded)
			obs_log(LOG_WARNING, "Couldn't load image '%s'; using the colour instead", image_path);
	}
}

static void free_picture(struct picture *pic)
{
	if (pic->kind == PICTURE_IMAGE)
		gs_image_file_ex_free(&pic->image);
	memset(pic, 0, sizeof(*pic));
}

/* Inside obs_enter_graphics(). */
static void free_buffer(void)
{
	vb.active = false;

	for (size_t i = 0; i < vb.page_count; i++) {
		gs_texture_destroy(vb.pages[i].y);
		gs_texture_destroy(vb.pages[i].uv);
	}
	bfree(vb.pages);
	vb.pages = NULL;
	vb.page_count = 0;
	bfree(vb.slots);
	vb.slots = NULL;
	vb.slot_count = 0;

	for (int i = 0; i <= BLUR_LEVELS; i++) {
		gs_texrender_destroy(vb.blur[i]);
		vb.blur[i] = NULL;
	}
	gs_texrender_destroy(vb.blur_across);
	vb.blur_across = NULL;

	free_picture(&vb.fill);
	free_picture(&vb.censor);

	gs_effect_destroy(vb.effect);
	vb.effect = NULL;
}

static bool load_effect(void)
{
	char *path = obs_module_file("effects/censor-buffer.effect");
	vb.effect = path ? gs_effect_create_from_file(path, NULL) : NULL;
	bfree(path);
	if (!vb.effect)
		return false;

	vb.p_image = gs_effect_get_param_by_name(vb.effect, "image");
	vb.p_plane_y = gs_effect_get_param_by_name(vb.effect, "plane_y");
	vb.p_plane_uv = gs_effect_get_param_by_name(vb.effect, "plane_uv");
	vb.p_chroma_v_range = gs_effect_get_param_by_name(vb.effect, "chroma_v_range");
	vb.t_encode_y = gs_effect_get_technique(vb.effect, vb.hdr ? "EncodeYFloat" : "EncodeY");
	vb.t_encode_uv = gs_effect_get_technique(vb.effect, vb.hdr ? "EncodeUVFloat" : "EncodeUV");
	vb.t_decode = gs_effect_get_technique(vb.effect, vb.hdr ? "DecodeFloat" : "Decode");
	vb.t_copy = gs_effect_get_technique(vb.effect, "Copy");
	vb.p_blur_step = gs_effect_get_param_by_name(vb.effect, "blur_step");
	vb.t_box_blur = gs_effect_get_technique(vb.effect, "BoxBlur");
	return vb.p_image && vb.p_plane_y && vb.p_plane_uv && vb.p_chroma_v_range && vb.t_encode_y && vb.t_encode_uv &&
	       vb.t_decode && vb.t_copy && vb.p_blur_step && vb.t_box_blur;
}

/*
 * Inside obs_enter_graphics(), with vb.width, vb.height, vb.hdr, vb.slots and vb.slot_count set. Creates the
 * pages, assigns slots to them in order, and clears every page so the driver reserves its memory now.
 */
static bool allocate_pages(void)
{
	uint32_t per_page = MAX_PAGE_SIZE / vb.height;
	if (per_page < 1)
		return false;
	vb.page_count = (vb.slot_count + per_page - 1) / per_page;
	vb.pages = bzalloc(sizeof(struct page) * vb.page_count);

	gs_texture_t *prev_target = gs_get_render_target();
	gs_zstencil_t *prev_zs = gs_get_zstencil_target();
	struct vec4 zero = {0};
	bool ok = true;

	for (size_t p = 0; p < vb.page_count && ok; p++) {
		struct page *page = &vb.pages[p];
		size_t remaining = vb.slot_count - p * per_page;
		page->frames = (uint32_t)(remaining < per_page ? remaining : per_page);

		page->y = gs_texture_create(vb.width, vb.height * page->frames, vb.hdr ? GS_R16F : GS_R8, 1, NULL,
					    GS_RENDER_TARGET);
		page->uv = gs_texture_create(vb.width / 2, vb.height / 2 * page->frames, vb.hdr ? GS_RG16F : GS_R8G8, 1,
					     NULL, GS_RENDER_TARGET);
		if (!page->y || !page->uv) {
			obs_log(LOG_WARNING, "GPU buffer allocation failed at texture %zu of %zu", p + 1,
				vb.page_count);
			ok = false;
			break;
		}

		gs_set_render_target(page->y, NULL);
		gs_clear(GS_CLEAR_COLOR, &zero, 1.0f, 0);
		gs_set_render_target(page->uv, NULL);
		gs_clear(GS_CLEAR_COLOR, &zero, 1.0f, 0);

		for (uint32_t row = 0; row < page->frames; row++) {
			struct slot *slot = &vb.slots[p * per_page + row];
			slot->page = page;
			slot->row = row;
		}
	}

	gs_set_render_target(prev_target, prev_zs);
	gs_flush();
	return ok;
}

static int fill_kind(enum cb_fill_mode mode)
{
	switch (mode) {
	case CB_FILL_IMAGE:
		return PICTURE_IMAGE;
	case CB_FILL_FIRST_FRAME:
		return PICTURE_FIRST_FRAME;
	case CB_FILL_FIRST_FRAME_BLUR:
		return PICTURE_FIRST_FRAME_BLUR;
	default:
		return PICTURE_COLOUR;
	}
}

static int censor_kind(enum cb_censor_mode mode)
{
	switch (mode) {
	case CB_CENSOR_IMAGE:
		return PICTURE_IMAGE;
	case CB_CENSOR_BLUR:
		return PICTURE_BLUR;
	default:
		return PICTURE_COLOUR;
	}
}

enum cb_video_result cb_video_arm(const struct cb_settings *settings)
{
	struct obs_video_info ovi;
	if (!obs_get_video_info(&ovi))
		return CB_VIDEO_UNSUPPORTED_CANVAS;
	if (ovi.base_width % 2 || ovi.base_height % 2)
		return CB_VIDEO_UNSUPPORTED_CANVAS;

	enum cb_video_result result = CB_VIDEO_OK;

	obs_enter_graphics();
	free_buffer();

	/* OBS renders 8-bit canvases to GS_BGRA, and 10-bit/HDR ones to GS_RGBA16F. */
	gs_texture_t *main_tex = obs_get_main_texture();
	enum gs_color_format main_format = main_tex ? gs_texture_get_color_format(main_tex)
						    : (is_high_precision(ovi.output_format) ? GS_RGBA16F : GS_BGRA);
	if (main_format == GS_RGBA16F) {
		vb.hdr = true;
	} else if (main_format == GS_BGRA || main_format == GS_RGBA) {
		vb.hdr = false;
	} else {
		result = CB_VIDEO_UNSUPPORTED_CANVAS;
		goto done;
	}

	if (!load_effect()) {
		result = CB_VIDEO_EFFECT_FAILED;
		goto done;
	}

	vb.width = ovi.base_width;
	vb.height = ovi.base_height;
	vb.delay_ns = (uint64_t)settings->delay_ms * 1000000ULL;
	vb.slot_count = slots_for(settings->delay_ms, &ovi);
	vb.slots = bzalloc(sizeof(struct slot) * vb.slot_count);
	vb.next = 0;
	vb.first = 0;
	vb.have_first = false;

	uint64_t free_before = 0, free_after = 0;
	bool measured = cb_gpu_free_bytes(&free_before);

	/* A reservation bigger than the free memory doesn't fail on every driver: NVIDIA's OpenGL driver moves the
	 * overflow to system memory, freezing OBS while it does. So check that the buffer fits first. Textures
	 * take a little more than their pixels, hence the 2%. */
	uint64_t needed = frame_bytes(vb.width, vb.height, vb.hdr) * vb.slot_count / 100 * 102;
	if (measured && needed > free_before) {
		obs_log(LOG_WARNING, "Not enough GPU memory: the buffer needs about %llu MB and %llu MB is free",
			(unsigned long long)(needed / 1000000), (unsigned long long)(free_before / 1000000));
		result = CB_VIDEO_NO_GPU_MEMORY;
		goto done;
	}

	if (!allocate_pages()) {
		result = CB_VIDEO_NO_GPU_MEMORY;
		goto done;
	}

	uint64_t bytes = frame_bytes(vb.width, vb.height, vb.hdr) * vb.slot_count;
	if (measured && cb_gpu_free_bytes(&free_after)) {
		obs_log(LOG_INFO, "GPU memory: %llu MB free before arming, %llu MB after",
			(unsigned long long)(free_before / 1000000), (unsigned long long)(free_after / 1000000));
	} else {
		obs_log(LOG_INFO, "GPU memory: can't measure free memory with this graphics driver");
	}

	for (int i = 0; i <= BLUR_LEVELS; i++)
		vb.blur[i] = gs_texrender_create(vb.hdr ? GS_RGBA16F : GS_RGBA, GS_ZS_NONE);
	vb.blur_across = gs_texrender_create(vb.hdr ? GS_RGBA16F : GS_RGBA, GS_ZS_NONE);

	set_up_picture(&vb.fill, fill_kind(settings->fill_mode), settings->fill_colour, settings->fill_image);
	set_up_picture(&vb.censor, censor_kind(settings->censor_mode), settings->censor_colour, settings->censor_image);

	vb.active = true;
	obs_log(LOG_INFO, "Video buffer: %zu %s frames at %ux%u in %zu textures (about %llu MB of GPU memory)",
		vb.slot_count, vb.hdr ? "half-float" : "8-bit", vb.width, vb.height, vb.page_count,
		(unsigned long long)(bytes / 1000000));

done:
	if (result != CB_VIDEO_OK)
		free_buffer();
	obs_leave_graphics();

	if (result == CB_VIDEO_OK)
		obs_add_main_rendered_callback(on_rendered, NULL);
	return result;
}

void cb_video_disarm(void)
{
	obs_remove_main_rendered_callback(on_rendered, NULL);

	obs_enter_graphics();
	free_buffer();
	obs_leave_graphics();
}
