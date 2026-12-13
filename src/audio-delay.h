#pragma once

#include "settings.h"

#ifdef __cplusplus
extern "C" {
#endif

/* UI thread. Starts delaying OBS's mixed audio on every track by the settings' delay. */
bool cb_audio_arm(const struct cb_settings *settings);
void cb_audio_disarm(void);

/* UI thread, while armed: starts watching outputs created since arming, so their encoders get delayed audio. */
void cb_audio_watch_outputs(void);

#ifdef __cplusplus
}
#endif
