#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void cb_hotkeys_register(void);
void cb_hotkeys_unregister(void);

/* Bindings are stored per profile. UI thread only. */
void cb_hotkeys_load(void);
void cb_hotkeys_save(void);

/* Saves the outgoing profile's bindings and holds off saving until the next load. */
void cb_hotkeys_profile_changing(void);

#ifdef __cplusplus
}
#endif
