# Censor-buffer

An OBS plugin that delays your output so you can censor the delayed output retroactively.

## How-to

Configure the hotkey, the delay length, and what to censor with (a solid colour, an image from a path, or blur). You can also trigger it from obs-websocket.

What airs for the first part of a recording or stream (the length of the delay) is configurable too (a solid colour, the first frame frozen or blurred, or an image from a path).

Press the hotkey and it will censor all of the delayed output. There is no cooldown: you can keep pressing at any time, even before the buffer has refilled, and it will censor the whole buffer again.
