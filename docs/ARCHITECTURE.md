# Architecture

## The parts

| Part | Where it runs | Source | What it does |
|---|---|---|---|
| `libSceHmd2.sprx` | inside the game | `ps5/libraries/hmd2.c`, `hooks.c` | answers as the headset; receives the eye pictures |
| `libSceVrTracker2.sprx` | inside the game | `ps5/libraries/vrtracker2.c` | head and hand poses |
| `libSceVrSetupDialog.sprx` | inside the game | `ps5/libraries/vrsetupdialog.c` | the setup screen a game may open: already done |
| `libOthervisorStream.sprx` | inside the game | `ps5/libraries/stream_*.c`, `*.cl` | conversion, encoding, sound, network, pose prediction, TV picture |
| `othervisor.elf` | PS5 background | `ps5/service/` | web page, settings, pairing, connection test, PS5 screen capture, virtual DualSense, updates |
| `Othervisor.apk` | Quest | `quest/src/` | OpenXR app: decodes, redraws for the current head pose, panel, big screen |

The libraries take the place of the system ones through the global fake-library folder of ShadowMount+. A game
imports functions by identifier (NID); the fake libraries export every identifier a game may import from those
three system libraries (`ps5/link/exports.tsv`), most of them with a harmless default answer.

Without `/data/othervisor/config.ini`, `libOthervisorStream` is not loaded and nothing is sent.

## Path of a picture

1. The game submits its two eyes to the headset library for display.
2. The stream library converts them to NV12 on the graphics processor (a compute shader compiled at build time,
   `stream_nv12.cl`), applying the center-focus stretch.
3. The hardware encoder produces H.264 or H.265. A separate thread does this; if it is still busy, the new
   picture is dropped. The game's render thread never waits.
4. The picture goes out in UDP chunks with the pose it was drawn for. Missing chunks are asked again; if too
   late, a whole picture is requested.
5. The app decodes it in hardware and draws it reprojected to the newest head pose.

The protocol is in [PROTOCOL.md](PROTOCOL.md).

## Path of an input

The app sends poses, velocities, buttons and sticks at the display rate. The stream library keeps the newest,
predicts to the time the picture will be seen (measured delay, or `prediction`), and the tracker and controller
functions answer the game with it.

## Path of an update

The service reads `update.txt` (version, hash and size of each file) from GitHub every six hours. Its last line,
`signature=`, is an ECDSA P-256 signature of every byte before it, made with one of the two keys built into the
service; nothing of a list is used before that is checked. Keeping it in the same file means a cache never
serves a list with the signature of another one, and the parser of 0.2.0 ignores the extra line. When asked, it
downloads all files, checks them, keeps the current ones in `/data/othervisor/previous`, swaps them by renaming and
sends the new service to the ELF loader (port 9021). The new one asks the old one to leave; if that does not happen
in 40 seconds, the old one puts its files back. The app then gets its APK from the service (`/api/app`) and hands it
to Android's package installer, through the only Java class of the project. The app has a version of its own
(`quest/VERSION`), so a version that only changes the PS5 does not ask for a new app.

## Problems met and how they were solved

| Problem | Solution |
|---|---|
| The console's FTP server decrypts signed modules when reading them, so a copy never matched | toggle that off while checking |
| Some games call the headset through import tables of their own plugins, or load the tracker late | hook the import tables of loaded modules, again when new ones appear |
| Unity draws one eye per texture slice and checks the Sense controllers in other places | handle both layouts; report the controllers connected |
| A function a game needs was missing from the public lists | implement the graphics one it expects |
| The encoder refused to allocate its memory | lend it the reprojection buffer the game already gave the headset |
| 4K needs more memory than the game leaves | take 32 MB at the game's start (`extra_memory`) |
| Lens distortion of the game's picture | read the game's own correction table and undo it |
| "Jelly" warping | the lens table changed after the processor read it; the graphics processor now reads it at the right time |
| Sub-pixel jitter from the game's antialiasing | removed by the app |
| Uneven pace | pictures paced to the headset display |
| A periodic whole picture froze the image for 20 ms | low-delay encoding without periodic whole pictures |
| Arrivals counted as lost when only late | wait before asking again |
| Recentering | holding Options raises the system recenter event and a tracker counter the game watches |
| "Who is using this controller?" stuck the PS5 screen | the virtual controller signs in as the current user |
| Building an APK without Gradle | `quest/build.py` drives the SDK tools |

## Measurements

One PS5, one Quest 2, 5 GHz Wi-Fi, before the rename. They describe that setup, not a promise.

| What | Result |
|---|---|
| 2560×1440, 30 Mbit/s | 59–60 pictures per second, 64–72 ms from game to display |
| 3840×2160 with 32 MB extra | 75–79 ms |
| 60 Mbit/s | 96–312 ms, delay piling up |
| Game to PC, H.265 1440p60 at 60 Mbit/s | 22–23 ms |
| Picture conversion | 0.9 ms on the graphics processor, 8 ms on the processor |
| Encoding | 4.5–6 ms at 1440p, 9.6 ms at 4K |
| Encoder share | resource 130 of the arbiter gives about 80%; 120 gave 20% and capped the rate at 46 fps |
| Resident Evil Village on the Quest | 59 fps, 71 ms |
| Beat Saber, language screen | 59 fps, 71 ms |
| Straight lines with the head still / turning 60–150°/s | off by up to 0.5 / 0.5–0.9 point (1 point = 0.133°) |

Only one encoder session exists on the console.

## Rules the code follows

The core knows no game. Every return value is checked, every wait is bounded, and any failure in streaming
leaves the game running without it.
