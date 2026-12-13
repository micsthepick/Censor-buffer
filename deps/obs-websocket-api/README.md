# obs-websocket-api.h

Copied unchanged from obs-websocket (API version 3, as installed with OBS Studio 33.0.3), under its
GPL-2.0-or-later licence. obs-websocket ships as a git submodule of OBS Studio, so the OBS source
archive that CI builds against doesn't include this header.

The header only talks to obs-websocket at runtime, through libobs's procedure handler. If
obs-websocket isn't installed, the plugin's requests just aren't registered.
