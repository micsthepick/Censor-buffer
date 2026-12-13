#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Registers the censor-buffer vendor requests with obs-websocket, if it's installed. Call after all modules
 * have loaded. */
void cb_websocket_register(void);

#ifdef __cplusplus
}
#endif
