#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Adds the Censor and Stop after delay buttons to OBS's Controls dock, and removes them. UI thread only. */
void cb_controls_add(void);
void cb_controls_remove(void);

#ifdef __cplusplus
}
#endif
