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
   `stream_nv12.cl`), leaving out what the headset does not show and applying the
   center-focus stretch.
3. The hardware encoder produces H.264 or H.265. A separate thread does this; if it is still busy, the new
   picture is dropped. The game's render thread never waits.
4. The picture goes out in UDP chunks with the pose it was drawn for. Missing chunks are asked again; if too
   late, a whole picture is requested.
5. The app decodes it in hardware and draws it reprojected to the newest head pose, on two layers: one for the
   whole picture and a finer one over its middle, where the center focus put more points.

**Layers.** A game may list more layers to go over its picture, with opacity: one picture per eye (type `0x10`; Horizon puts
its notices, subtitles and tutorials there) or a flat panel at some place in front of the person (`0x11`; Village lists three,
and one holds the captions of its menus). The same shader mixes up to four of them, each point in the same direction. They are nearly always
empty, so one with nothing lately is only looked at every sixth picture. Panels are taken as fixed to the head and not turned.
The picture of the TV mixes them too, two thirds of their size around the middle: it shows less above and below than the headset,
and the captions are there. The CPU conversion, and the TV with `tv=0`, show only the first layer.

The first pictures of a game on the TV carry a greeting of three seconds (`tv_greeting` in `stream_tv.c`): the sun rises into the
visor, the name opens and a check says that everything loaded. Before that there is one notice of the system, `Othervisor: OK`, or the
name of the library that is missing and a `?`; each library still writes that it loaded in its log.

**Pauses.** Games stop drawing for some seconds to load. The headset stays in the session for up to 20 seconds, with the last
picture, unless the game turned VR off or the person asks for the PS5 screen.

**Field of view.** The app tells the service what its lenses show plus 5 degrees; the service keeps it in
`view.txt` and the fake headset library answers the next game with the smaller of that and the one of a PS VR2.
A game that obeys draws less; for one that does not, the rest is cut before encoding.

**Keeping step.** Twice a second the app says how long pictures wait for its display, and the PS5 stretches or
shortens the period it gives the game by at most 0.5%, so that the wait stays short instead of drifting.

**Extra frames.** With **Extra frames** on in the panel, a refresh with no new picture shows the last one with what
was moving a little farther along, found by the motion search of the headset's graphics chip. Off by default. Movements too small or
too uneven to trust are left alone, and it rests for ten seconds when pictures keep coming late.

**Heat.** A hot headset first gets less work for the same video (no extra frames, a smaller finer layer); the
slower display comes only if that is not enough.

The protocol is in [PROTOCOL.md](PROTOCOL.md).

## Path of an input

The app sends poses, velocities, buttons and sticks at the display rate. The stream library keeps the newest,
predicts to the time the picture will be seen (measured delay, or `prediction`), and the tracker and controller
functions answer the game with it.

## While a game loads

The app looks at the brightest point of the picture (`Draw::brightest`): only a picture with nothing in it, or none for a second
and a half, counts as loading, so a still menu or a notice is never covered. `waiting.hpp` decides what shows. The opening
is for the first load of a game, told by the count of pictures in `avr_frame.drawn`, which starts again with
each game; twenty seconds of picture end it for good. `dust.cpp` draws one layer over the game, with all of its grains computed by the
GPU from their number and the time, and `opening_sound.hpp` adds its sound to that of the game and goes silent when the game
plays anything.

## Path of an update

The service reads `update.txt` (version, hash and size of each file) from GitHub every six hours, and
again after a minute when the network failed. If the DNS of the console does not find GitHub, it asks 1.1.1.1 and
8.8.8.8. Its last line,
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
| Some copies of a game skip functions that older systems do not have (in Village, the one that says the trigger fired: no shot) | put the jump back, in memory, for the functions replaced here, whatever the copy wrote over it |
| A game keeps its plugins in a folder of its own, has large symbol tables, or keeps the address of a function instead of calling it through a jump | look for each plugin in the whole game, read the tables in pieces, replace the kept addresses too |
| Another user signed in on the console and the virtual controller stopped working | follow the user in front and sign the controller in again |
| Another program held the good place of the video encoder when the game opened, and the video stayed at a fifth of the speed | try for it four times, and again after 5, 20 and 80 seconds |
| A burst of packets did not fit the queue of a weak Wi-Fi | space the bursts more while packets are lost (200 to 800 µs) |
| Village sends part of its sound as ambisonics, a port for each of 36 channels, and adding them up cancelled what came from some sides | use the first two channels as what they are, and the position of each other sound |
| Village cleans its samples as soon as it has given them to a sound port, and says their size where others say that of a pointer: only silence reached the headset | mix each port when its samples are given, as the system does, and not when the block ends |
| Some games call the headset through import tables of their own plugins, or load the tracker late | hook the import tables of loaded modules, again when new ones appear |
| Unity draws one eye per texture slice and checks the Sense controllers in other places | handle both layouts; report the controllers connected |
| A function a game needs was missing from the public lists | implement the graphics one it expects |
| The encoder refused to allocate its memory | lend it the reprojection buffer the game already gave the headset |
| Horizon Call of the Mountain takes all the memory at its start, leaves a counted piece for the headset and closes when it ends | see what the system still has when the game asks how much we need; with little left, send 1440p in 8 bits and draw the TV in 1080p, in a quarter of what a PS VR2 asks for it |
| Horizon opens the TV and shows nothing there, because the compositor of the PS VR2 would | when the game has not changed the picture of the TV for half a second, show ours |
| Told of the narrower view of the headset, Horizon squeezed its own round mask and the player saw through an egg | look at the corners of the picture: only a game that paints them is told, from the next time it opens |
| Horizon drew 52–54 pictures a second even on a black screen | its wait for the display slept a whole period, on top of the time taken to draw; now it ends with the period |
| Horizon stopped at a notice nobody saw | it was in another layer, which was ignored: mix the layers over the first |
| Trading the game for the PS5 screen after 3 seconds without a picture, and back, at every load | wait 20 seconds while a headset is in the session |
| 4K needs more memory than the game leaves | take 32 MB at the game's start (`extra_memory`) |
| Lens distortion of the game's picture | read the game's own correction table and undo it |
| "Jelly" warping | the lens table changed after the processor read it; the graphics processor now reads it at the right time |
| Sub-pixel jitter from the game's antialiasing | removed by the app |
| Uneven pace | pictures paced to the headset display |
| A periodic whole picture froze the image for 20 ms | low-delay encoding without periodic whole pictures |
| Arrivals counted as lost when only late | wait before asking again |
| Recentering | holding Options raises the system recenter event and a tracker counter the game watches |
| "Who is using this controller?" stuck the PS5 screen | the virtual controller signs in as the current user |
| 10-bit video was announced as HDR, which would change its colors | rewrite the color description in the stream's header to BT.709 |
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

Measured in 0.3.0 on the same PS5 with the fake headset on a PC, wired, in Resident Evil Village:

| What | Result |
|---|---|
| 2560×1440, 60 Mbit/s asked, 60 pictures per second | encoding 4.8–5.1 ms, 22–23 ms to the PC |
| The same with 10 bits (30 Mbit/s) | encoding 4.8–5.1 ms; needs more memory from the game: 32 MB was not enough, 80 was |
| 3840×2160 with 10 bits, 80 Mbit/s, 80 MB extra | 56–59 pictures per second, encoding 10.1 ms, 30 ms to the PC |
| 90 pictures per second asked | the game draws 67–70; the PS5 goes back to 60 after 10 s |
| Beat Saber, first screen, 120 asked, 10 bits | 91–119 pictures per second, conversion 2.8 ms on the graphics processor, encoding 5 ms, 10–12 ms to the PC |
| 3200×1800 | refused by the encoder |
| Smaller field of view | the game obeys: it draws with the outer angle of the headset |

Measured in 0.3.2 with Beat Saber and a simulated Wi-Fi whose queue is too short (20 KB, 110 Mbit/s), 44 seconds each, bitrate fixed:

| What | Packets lost | Pictures lost |
|---|---|---|
| Bursts 200 µs apart, as before | 6.9% | 12 |
| Spacing that follows the loss, two runs | 2.5% and 3.5% | 2 and 7 |

On a Quest 2 over 5 GHz Wi-Fi, lying still, display at 120 Hz:

| What | Result |
|---|---|
| Village, 3840×2160 with 10 bits, 60 Mbit/s | 59 pictures per second, 85–88 ms from game to display, graphics chip at 63%, app 2.4 ms a refresh |
| The same with extra frames | 120 of 120 refreshes, graphics chip at 78%, app 3.8 ms a refresh |
| Beat Saber, first screen, 2560×1440 with 10 bits, 120 asked | 103–119 pictures per second, 61 ms |
| Motion search | 1.7 ms at 640×360, 7 ms at 1280×720; it counts from the older picture to the newer |

Only one encoder session exists on the console.

## Rules the code follows

The core knows no game. Every return value is checked, every wait is bounded, and any failure in streaming
leaves the game running without it.
