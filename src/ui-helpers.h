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
