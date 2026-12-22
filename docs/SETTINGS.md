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
| Maximum | 3840×2160, up to 80 Mbit/s | 2160p | lowers the bitrate when the network worsens; takes 32 MB more memory from the game; some games may not open |

All three use H.265, 60 frames per second, the graphics processor for conversion and center focus 40.

## Keys

| Key | Values (default) | What it does |
|---|---|---|
| `video`, `head`, `controllers` | 0/1 | picture to the headset, head tracking, headset controllers |
| `audio` | `tv`, `headset`, `both` | where the game sound plays |
| `app` | 0/1 | only allowed headsets; find them by their app |
| `quality` | 0/1 | unlocks `codec`, `hz`, `center`, `adaptive` and more than 60 fps |
| `width`, `height` | 640–3840 × 360–2160 (2560×1440) | size of the picture with both eyes |
| `fps` | 10–120 (60) | pictures sent per second |
| `bitrate` | 1000–200000 kbit/s (30000) | |
| `codec` | `h264`, `h265` | |
| `conversion` | `gpu`, `cpu` | who converts the picture for the encoder |
| `hz` | 0–120 (0) | pace the game aims for; 0 follows `fps` |
| `center` | 0–60 | more resolution in the middle |
| `adaptive` | 0/1 | lower the bitrate when the network worsens |
| `extra_memory` | 0–256 MB (0) | asked from the game to encode at higher resolution; above 2560 wide, 32 |
| `headset` | `always`, `auto` | `auto` reports no headset if none was seen for 30 s, so hybrid games open on the TV |
| `headset_ip` | address | when broadcast does not reach the headset |
| `height_cm` | −100–200 (0) | raise or lower the floor |
| `hand_angle` | −90–90 | tilt of the hands |
| `stick_dead` | 0–60 (15) | % of a stick's way the game does not see: raise it against drift |
| `hand_steady` | 0–100 (50) | smooths hands held still; 0 passes them on as they came, with the full prediction |
| `prediction` | −1–100 (−1) | motion prediction in ms; −1 measures by itself |
| `tv` | 0/1 (1) | full-screen, undistorted picture on the TV during VR |
| `tv_info` | 0–2 (0) | information drawn on the TV |
| `screen` | 0/1 (1) | show the PS5 screen on the headset outside VR |
| `screen_height` | 720–2160 (1440) | |
| `screen_bitrate` | 2000–100000 kbit/s (50000) | |
| `record` | 0/1 | save 10 s of video in `/data/othervisor` when a game enters VR |

For developers: `exact_pose`, `prediction_order` (0–2), `own_gpu`, `gpu_lens`, `trace`, `photos`.

## Per game

Choose a game under **Applies to** on the page: only what differs is kept, in
`/data/othervisor/profiles/<title>.ini`. Profiles count only when `config.ini` exists.

## Headset-side settings

Screen size and distance, scenery, sharpness, performance, stick and button swaps stay in the app.
