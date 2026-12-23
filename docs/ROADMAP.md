# Roadmap and known limits

[Português](ROADMAP.pt-BR.md)

No dates are promised.

## Before 1.0

- Run the renamed build on a console and a headset: install, the three games, PS5 screen, panel, test and set up,
  uninstall, and the move from the old AnyVR installation.

## Not checked on a device

- 0.3.2 in play. It was seen on a Quest 2 nobody was wearing and with a simulated headset: the games start, the
  screens of the app are right and the profile of the console can change, but nobody played with it.
- How the extra frames look in motion, and the steps against heat.
- Horizon Call of the Mountain past its calibration scene, and the sound of Resident Evil Village.
- The wider spacing of the video on a Wi-Fi that really loses packets: it was measured with a simulated one.
- Beat Saber with a full song, sound and vibration.
- A play session of 30 minutes or more, and headset heat.
- A network drop in the middle of a game (only tested on a PC; once, swapping the console's cable froze it).
- A suspended and resumed game.
- The console's automatic clip recording running at the same time.
- A USB-tethered connection.
- Quest 3, 3S and Pro (controller drawings included).

## Known limits

- One console firmware tried (13.60) and one headset (Quest 2).
- Beat Saber: no picture on the TV during VR. At 120 it draws 91 to 120 pictures a second. One start stayed black
  until the game was opened again, and the reason is not known.
- Horizon Call of the Mountain is black for about 45 seconds while it loads; the app says so.
- Resident Evil Village draws about 70 pictures a second at most: 60 is its steady rate.
- Menu text in Resident Evil Village is not very sharp.
- One video encoder session: recording features that need the encoder may not work at the same time.
- No password on the web page and no encryption on the stream (see [SECURITY.md](../SECURITY.md)).

## Ideas

- More games, with profiles.
- Other headsets (the protocol does not depend on the Quest).
