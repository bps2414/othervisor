# Settings

[Português](SETTINGS.pt-BR.md)

Change settings on the web page or in the panel. They are kept on the console in
`/data/othervisor/config.ini`, as `key=value` lines. Changes apply the next time a game opens; PS5 screen
settings apply right away.

Without `config.ini`, nothing is streamed, but the fake libraries still tell games a headset is there.
Uninstall to get games exactly as before.

## Quality levels

| Level | Game picture | PS5 screen | Note |
|---|---|---|---|
| Economy | 1920×1080, 15 Mbit/s | lower | weak Wi-Fi |
| Recommended | 2560×1440, 30 Mbit/s | 1440p | what `install` writes |
| Maximum | 3840×2160, up to 80 Mbit/s | 2160p | takes 32 MB more memory from the game; some games may not open |

All three use H.265, 60 frames per second, the graphics processor for conversion, center focus 40 and a bitrate that goes down
when the network worsens.

## Keys

| Key | Values (default) | What it does |
|---|---|---|
| `video`, `head`, `controllers` | 0/1 | picture to the headset, head tracking, headset controllers |
| `audio` | `tv`, `headset`, `both` | where the game sound plays |
| `app` | 0/1 | only allowed headsets; find them by their app |
| `quality` | 0/1 | unlocks `codec`, `depth`, `view`, `hz`, `center`, `adaptive` and more than 60 fps |
| `width`, `height` | 640–3840 × 360–2160 (2560×1440) | size of the picture with both eyes |
| `fps` | 10–120 (60) | pictures sent per second; above 60 the picture is at most 2560×1440, and a game that does not keep up goes down to 90 and then to 60, until it is opened again |
| `bitrate` | 1000–200000 kbit/s (30000) | |
| `codec` | `h264`, `h265` | |
| `depth` | 8, 10 (8) | bits per color, H.265 only; 10 smooths the bands in dark areas and takes 80 MB from the game |
| `view` | 0–2 (2) | 0 sends the whole picture of the game; 1 leaves out what the headset does not show; 2 also tells the game, which then draws less: only a game seen painting its picture to the corners, from the next time it opens, because others squeeze a mask of their own |
| `conversion` | `gpu`, `cpu` | who converts the picture for the encoder |
| `hz` | 0–120 (0) | pace the game aims for; 0 follows `fps` |
| `center` | 0–60 | more resolution in the middle |
| `adaptive` | 0/1 | lower the bitrate when the network worsens |
| `extra_memory` | 0–256 MB (0) | asked from the game to encode at higher resolution; above 2560 wide, 32; a game that leaves little memory is asked for none and sent in 1440p, 8 bits |
| `headset` | `always`, `auto` | `auto` reports no headset if none was seen for 30 s, so hybrid games open on the TV |
| `headset_ip` | address | when broadcast does not reach the headset |
| `height_cm` | −100–200 (0) | raise or lower the floor; the Comfort tab of the panel has its own, which adds to this one and changes at once |
| `hand_angle` | −90–90 | tilt of the hands; the panel has its own, as above |
| `stick_dead` | 0–60 (15) | % of a stick's way the game does not see: raise it against drift |
| `hand_steady` | 0–100 (50) | smooths hands held still; 0 passes them on as they came, with the full prediction |
| `hand_ahead` | 0–80 ms (40) | how far ahead of now the hands are shown |
| `prediction` | −1–100 (−1) | motion prediction in ms; −1 measures by itself |
| `tv` | 0/1 (1) | full-screen, undistorted picture on the TV during VR |
| `tv_info` | 0–2 (0) | information drawn on the TV |
| `tv_fps` | pictures per second (30) | how often the TV is drawn while a headset is connected |
| `screen` | 0/1 (1) | show the PS5 screen on the headset outside VR |
| `screen_height` | 720–2160 (1440) | |
| `screen_bitrate` | 2000–100000 kbit/s (50000) | |
| `record` | 0/1 | save 10 s of video in `/data/othervisor` when a game enters VR |

For developers: `exact_pose`, `follow` (keep step with the display of the headset), `prediction_order` (0–2), `own_gpu`, `gpu_lens`, `trace`, `photos`.

## Per game

Choose a game next to **Settings** on the page: only what differs is kept, in
`/data/othervisor/profiles/<title>.ini`. Profiles count only when `config.ini` exists.

## Headset-side settings

Screen size and distance, scenery, sharpness, performance, stick and button swaps stay in the app.
