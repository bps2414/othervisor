# Protocol

The source of truth is [`protocol/stream_proto.h`](../protocol/stream_proto.h): UDP, little-endian, packed
structures, version 2, magic `AVR1`. Nothing in it depends on the headset model.

## Ports

| Port | Who listens | For |
|---|---|---|
| 9777 | headset | calls and everything sent to it |
| 9778 | service | headset announcements, panel state, network test; the game reports to it inside the PS5 |

The game, or the service when showing the PS5 screen, answers from its own port, which is where the headset
sends back.

## Flow

1. The headset broadcasts `ANNOUNCE` to 9778 so the service knows it.
2. In VR, the game sends `HELLO` to 9777 until the headset answers `JOIN` with its identifier, display rates and
   whether it decodes H.265.
3. The PS5 sends `SESSION` every second (accepted or not, codec, size, rate, sound), then `VIDEO`, `SOUND`,
   `RUMBLE` and `CLOCK`.
4. The headset sends `STATE` (poses and inputs), `LOST` (chunks to resend), `KEY` (whole picture needed),
   `ASK_CLOCK`, `STATS`, `DEVICE` (battery, heat) and `BYE`.
5. Switching between game and PS5 screen is a new session from the same address.

## Packets

Every packet starts with `magic, version, type, size, session`.

| Type | Direction | Content |
|---|---|---|
| `HELLO` | PS5 → headset | title of the game |
| `JOIN` / `ANNOUNCE` | headset → PS5 | identifier, name, display rates, H.265, bits per color it decodes |
| `SESSION` | PS5 → headset | state, codec, sound, source (game or screen), size, rate |
| `VIDEO` | PS5 → headset | one chunk (≤ 1360 bytes, ≤ 1536 per picture); the block starts with the picture header: eyes or flat, pose, view angles, timings, center focus |
| `SOUND` | PS5 → headset | 240 stereo 16-bit samples at 48 kHz (5 ms) |
| `RUMBLE` | PS5 → headset | strength per hand, valid for 100 ms |
| `CLOCK` / `ASK_CLOCK` | both | clock of the PS5, to measure delay |
| `STATE` | headset → PS5 | head, hands (pose and velocities), buttons, touch, sticks, triggers, grips |
| `LOST`, `KEY`, `STATS`, `BYE` | headset → PS5 | resends, whole picture, counters, leaving |
| `PAD` | headset → service | DualSense buttons, on the PS5 screen |
| `HUB` | headset → service | panel buttons and whether to show the screen during a VR game |
| `GAME` | game → service | title, drawing in VR, headset linked |
| `ASK_PROBE` / `PROBE` | headset ↔ service | network test at a given rate |
| `FIND` / `HERE` | tool ↔ service | a computer searching the network, and who answers: identity of the console, version, name |
| `DEVICE` | headset → PS5 | battery, charging, heat, TV mode, rate, and whether a game is loading in the dark or the panel is open |
| `VIEW` | headset → PS5 and service | tangents of what the headset shows, with room for turns: outer, nose, up, down |
| `PACE` | headset → PS5 | how much later (or earlier, below 0) the pictures could leave and still be in time for the same refresh |
| `STALL` | headset → PS5 | pictures that stayed too long on the display: how many because the next came late, how many because the game was slow, the longest |
| `MARK` | headset → PS5 | the person marked the moment: the numbers of each half second of the last 30 seconds. Sent three times with the same number |

## Conventions

Times are microseconds of the PS5 clock. Poses are meters and quaternions `x, y, z, w`, Y up, −Z forward,
from the floor. View angles are tangents per eye: left, right, up, down, all positive. `avr_warp` gives, for a
point of the sent picture, the point of the eye image (center focus).

The codec is 1 for H.264, 2 for H.265 and 3 for H.265 with 10 bits. `VIEW` and `PACE` came in 0.3.0: older versions
ignore them, and one that never hears them works as before. So does `STALL`, from 0.3.1, and `MARK`, from 0.3.4.
`FIND` came in 0.3.5. An older service says nothing, and has to be given by its address.

The stream is neither authenticated beyond the allowed list nor encrypted: see [SECURITY.md](../SECURITY.md).
