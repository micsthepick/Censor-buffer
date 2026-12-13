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

#include "websocket.h"
#include "censor-buffer.h"

#include <obs-module.h>
#include <obs-websocket-api.h>
#include <plugin-support.h>

/*
 * obs-websocket vendor requests, so the censor buffer can be triggered from outside OBS (for example a desktop
 * shortcut on Wayland, where OBS hotkeys only work while OBS is focused). Send CallVendorRequest with
 * vendorName "censor-buffer" and one of the request types below. Requests run on obs-websocket's thread.
 */

#define VENDOR_NAME "censor-buffer"

static void set_not_armed(obs_data_t *response)
{
	obs_data_set_string(response, "error", "The censor buffer isn't armed: no output is running.");
}

static void request_censor(obs_data_t *request, obs_data_t *response, void *data)
{
	(void)request;
	(void)data;
	bool armed = cb_is_armed();
	if (armed)
		cb_censor_press();
	else
		set_not_armed(response);
	obs_data_set_bool(response, "censored", armed);
}

static void request_stop_after_delay(obs_data_t *request, obs_data_t *response, void *data)
{
	(void)request;
	(void)data;
	bool armed = cb_is_armed();
	if (armed)
		cb_request_stop_after_delay();
	else
		set_not_armed(response);
	obs_data_set_bool(response, "stopping", armed);
}

static void request_get_status(obs_data_t *request, obs_data_t *response, void *data)
{
	(void)request;
	(void)data;
	struct cb_status status;
	cb_get_status(&status);
	obs_data_set_bool(response, "armed", status.armed);
	obs_data_set_int(response, "delayMs", status.delay_ms);
	obs_data_set_bool(response, "censoring", status.censoring);
	obs_data_set_bool(response, "stopping", status.stopping);
	obs_data_set_int(response, "stopRemainingMs", status.stop_remaining_ms);
}

void cb_websocket_register(void)
{
	obs_websocket_vendor vendor = obs_websocket_register_vendor(VENDOR_NAME);
	if (!vendor) {
		obs_log(LOG_INFO, "obs-websocket not found; websocket requests unavailable");
		return;
	}

	bool ok = obs_websocket_vendor_register_request(vendor, "Censor", request_censor, NULL) &&
		  obs_websocket_vendor_register_request(vendor, "StopAfterDelay", request_stop_after_delay, NULL) &&
		  obs_websocket_vendor_register_request(vendor, "GetStatus", request_get_status, NULL);
	if (ok)
		obs_log(LOG_INFO, "Registered obs-websocket vendor '%s'", VENDOR_NAME);
	else
		obs_log(LOG_WARNING, "Couldn't register all obs-websocket requests");
}
