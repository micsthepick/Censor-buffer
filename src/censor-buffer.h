#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Lifecycle, called from plugin-main.c. */
void cb_load(void);
void cb_unload(void);

/* Any thread. */
bool cb_is_armed(void);

/* Censor hotkey press, any thread: censors everything in the buffer that hasn't aired yet. */
void cb_censor_press(void);

/* True if content captured at capture_ns (os_gettime_ns clock) must air censored. Any thread. */
bool cb_is_censored(uint64_t capture_ns);

/* Content captured at or before this time (os_gettime_ns clock) airs censored; 0 if nothing is. Any thread. */
uint64_t cb_censor_until(void);

/* Stop after delay, any thread: stops all delayed outputs once everything buffered has aired. */
void cb_request_stop_after_delay(void);

/* UI thread: milliseconds until stop after delay stops the outputs, or -1 if it isn't counting down. */
int64_t cb_stop_remaining_ms(void);

#ifdef __cplusplus
}
#endif
