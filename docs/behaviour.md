# Censor Buffer — behaviour

> **Status:** design. This describes how the plugin is intended to behave; it is not implemented yet.

The censor buffer holds your program output back by a fixed number of seconds before it reaches your
stream, recording and other outputs. If something happens that shouldn't air, you press the censor
hotkey and the buffered picture is replaced before anyone sees it, without stopping the broadcast.

## What is delayed

The censor buffer delays OBS's **main canvas**, so it applies to every output that uses it:

| Output | Delayed? |
|---|---|
| Stream | Yes |
| Recording | Yes |
| Replay buffer | Yes |
| Virtual camera (Program) | Yes |
| Virtual camera (Scene or Source) | No — see [Other canvases](#other-canvases) |
| Vertical or extra canvases (e.g. Aitum Vertical, Enhanced Broadcasting's extra canvas) | No — see [Other canvases](#other-canvases) |

There is no option for an undelayed recording: recordings contain exactly what aired, censored
sections included.

## Arming

The censor buffer **arms when the first output starts** and **disarms when the last output stops**.

- When it arms, nothing is old enough to air yet, so for the length of the delay your outputs show a
  fill picture with silence. The fill is configurable:
  - a **solid colour** (black by default) or an **image** from a file path; or
  - the **first frame, frozen** or **blurred** (optional). That frame airs as soon as the output
    starts, so it is **not protected by the delay**. It suits streams that start on a "Going live"
    screen.
- If an output is already running when you start another (for example, you start recording, then
  streaming), the new output joins the delayed program straight away with no gap.
- When it disarms, the GPU buffer and the audio delay are freed.
- The delay length can't be changed while any output is running.

## Censoring

- Pressing the censor hotkey censors **the whole buffer**: everything that hasn't aired yet.
- There is no cooldown. Press it again at any time, even before the buffer has refilled, and it
  censors the whole buffer again, including whatever has entered it since the last press. Holding
  the hotkey does nothing extra.
- There is no uncensoring. Once censored, a section airs censored.
- The censored picture is configurable: a **solid colour** (black by default), a **static image**
  (chosen by file path; falls back to the solid colour if the file is missing), or a **blur** of the
  original picture. A light blur may still leave text or faces readable.

### Audio during a censored section

Audio is delayed by exactly the same amount as the picture. What happens to it during a censored
section is up to you, with a **Mute audio** checkbox:

- **Off** (default): the original audio still airs over the censored picture.
- **On**: the audio is silenced for the censored section, along with the picture.

## Audio

- Audio is delayed by holding back OBS's **mixed output audio** on every audio track. Your sources
  and their settings, including *Sync Offset* in *Advanced Audio Properties*, are not changed, and
  you can adjust them while live as normal.
- **Audio monitoring is not delayed.** You hear your sources live, capture cards included.
- Known limitation: in rare cases an output that starts while another is already live (for example,
  you start the replay buffer while recording) may get one short block (about 21 ms) of undelayed
  audio at its very start, which then repeats once the delay has passed. In most cases OBS discards
  that audio anyway, because it arrives before the output's first video frame.
- Every canvas shares OBS's audio, so outputs on other canvases can get delayed audio without a
  delayed picture. See [Other canvases](#other-canvases).

## Stopping

- **Stop after delay** (Controls dock button, hotkey or obs-websocket) follows the same pattern as OBS's own Stream Delay:
  1. The moment you press it is marked as the stop point.
  2. Your outputs keep running so everything already in the buffer still airs, with a countdown on
     the Stop after delay button.
  3. When the last moment before the stop point has aired, the plugin stops **all** delayed outputs:
     stream, recording, replay buffer and virtual camera.
  - There is no cancel once it has started (OBS's Stream Delay doesn't offer one either).
- OBS's normal **Stop** buttons stop immediately, like OBS's *Force Stop Streaming*: whatever is
  still in the buffer (the last few seconds) never airs or gets recorded.
- Difference from OBS's Stream Delay: with Stream Delay, a recording started by *Record when
  streaming* stops straight away while the stream counts down, because Stream Delay doesn't delay
  recordings. Here the recording is delayed too, so it waits and stops with everything else.

## Preview and studio mode

- **Normal mode:** the preview shows the delayed picture, which is what's airing.
- **Studio mode:** *Program* shows the delayed picture; *Preview* stays live.

## OBS's Stream Delay

OBS's built-in Stream Delay (*Settings → Advanced*) can't be censored, and stacking it with the
censor buffer only adds confusion, so the two aren't supported together:

- The censor buffer **won't arm** while Stream Delay is on, and tells you why.
- If Stream Delay is turned on while nothing is live, the censor buffer disarms with a warning when
  the next output starts.
- If Stream Delay is turned on while something is already live, the censor buffer shows an
  *Unsupported configuration* warning but **stays armed**, so nothing skips. If you then start
  streaming, both delays apply and only the censor buffer can be censored.

## Replay buffer

The replay buffer records the delayed program, so it never contains censored content. Saved replays
end at what was airing, which is the delay length behind real time.

## Captions

Captions are **not delayed or censored**. Caption text is attached when it is sent, so it arrives
ahead of the delayed picture and can reveal censored speech. (OBS's own Stream Delay doesn't delay
captions either.)

## Other canvases

The censor buffer delays the main canvas only. Other canvases — Aitum Vertical, Enhanced
Broadcasting's extra canvas, or the virtual camera in Scene or Source mode — are **not delayed**,
but their **audio is**, because every canvas shares OBS's audio. Their outputs are out of sync by the
delay length. The plugin warns, naming the output, when an output on another canvas is running.
Support for other canvases may come later.

Aitum Vertical's **Backtrack** keeps a replay buffer of the vertical canvas running in the
background, so it triggers this warning every time you go live or record. We recommend turning
Backtrack off in Aitum Vertical's settings while you use the censor buffer: a backtrack you save
would have its sound out of sync with its picture.

## Enhanced Broadcasting

Enhanced Broadcasting (multitrack video) is delayed along with the main canvas. Known limitation: if
your canvas uses 10-bit or HDR colour while a track uses standard 8-bit colour (or the other way
round), that track may air undelayed.

## Memory

The buffer is kept in GPU memory, at your canvas resolution (not your output resolution). With an
8-bit colour format it's stored as NV12. Approximate size at 60 fps:

| Canvas | 2 s | 5 s | 10 s |
|---|---|---|---|
| 1920×1080 | 0.37 GB | 0.93 GB | 1.87 GB |
| 2560×1440 | 0.66 GB | 1.66 GB | 3.32 GB |

With a 10-bit or HDR colour format (*Settings → Advanced → Video*), frames are stored at half-float
precision so HDR highlights survive, which takes **twice** the memory shown above. The settings
window shows the estimate for your current canvas.

The whole buffer is reserved on the GPU as soon as the censor buffer arms. If it doesn't fit in the
GPU memory free at that moment, the censor buffer won't arm and asks you to shorten the delay, lower
your canvas resolution or close other programs using the GPU. There is no fallback to system memory.
The settings window shows how much GPU memory is free (on Windows, and on Linux with NVIDIA or AMD
drivers).

The censor buffer arms before OBS starts its encoders, so leave GPU memory free for them. Measured
with NVIDIA's HEVC encoder, one encoder takes about 0.3 GB at 720p, 0.45 GB at 1080p, 0.6 GB at
1080p HDR, 0.8 GB at 4K and 1.2 GB at 4K HDR, and a little more while it starts. Every encoder
needs its own: streaming and recording with separate encoders, or an output on another canvas such
as Aitum Vertical's recording or Backtrack. If one can't get memory, OBS reports that the output
failed to start, or falls back to a slower encoder (and Aitum Vertical 1.6.4 then crashes when OBS
quits).

## Settings

- Settings are in *Tools → Censor Buffer* and are stored **per profile**.
- While an output is running, changes other than the delay apply the next time the censor buffer
  arms.
- Triggers are OBS hotkeys, the **Censor** and **Stop after delay** buttons in the Controls dock, and
  obs-websocket requests. On Linux under Wayland, OBS hotkeys only work while OBS is focused, so use
  obs-websocket to bind a desktop shortcut instead.

## obs-websocket requests

Send `CallVendorRequest` with `vendorName` set to `censor-buffer` and one of these `requestType`
values:

| Request | What it does | Response data |
|---|---|---|
| `Censor` | Same as pressing Censor | `censored`: whether it censored; `error` if not armed |
| `StopAfterDelay` | Same as pressing Stop after delay | `stopping`: whether it started; `error` if not armed |
| `GetStatus` | Reports the censor buffer's state | `armed`; `delayMs` (0 when not armed); `censoring` (censored content is airing or still to air); `stopping` and `stopRemainingMs` (−1 when not stopping) |

Requests made while no output is running do nothing.
