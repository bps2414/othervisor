# Roadmap and known limits

[Português](ROADMAP.pt-BR.md)

No dates are promised.

## Next

- Numbers inside the headset. Today they are only on the TV. An overlay over the game, off by default and turned
  on in the panel, to notice something odd without taking the headset off or reading logs:
  - frames per second the game draws, and the rate of the headset's screen (60 to 120, for example);
  - whether extra frames are being made, and how many pictures were repeated or late;
  - delay from the movement to the picture, and the round trip of the network;
  - data per second, and packets lost;
  - battery and heat of the headset.
- A button in the panel to mark a moment. When something odd happens, press it and keep playing: the log keeps the
  seconds before the panel was opened, with all the numbers above, so it can be found later.

Both stay in the panel, without a new combination on the controllers: they have few buttons and the game needs them.

### Tools, so fixes come faster

Most of the time of a fix goes into opening games on a real console, again and again, and into having a headset awake.
The aim is to find and fix most things on a PC, and to use the devices only for the last check.

- Record what a game asks of the fake libraries (calls, sizes, order and times, nothing of the game itself) and play it
  back on a PC. A problem seen once on a console could then be repeated in seconds. Recordings stay out of the repository.
- The headset app in a window on a PC, to work on the panel, the overlay and the video without a headset.
- One command for a round on the console: build, install, open each game, enter VR, keep the log, a photo of the TV and
  the frames per second, and compare them with the last round.
- Find the PS5 and the headset by themselves, instead of by address, and tell early when one is off or low on battery.
- Run only the tests of what changed while working, and split the slowest ones. All of them still run before a version.

## Before 1.0

- Run the renamed build on a console and a headset: install, the three games, PS5 screen, panel, test and set up,
  uninstall, and the move from the old AnyVR installation.

## Not checked on a device

- How the extra frames look in motion, and the steps against heat.
- Horizon Call of the Mountain for longer than its beginning.
- The picture on the TV on another firmware, when the game opened the TV before we were there.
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
- Beat Saber: at 120 it draws 91 to 120 pictures a second. One start stayed black
  until the game was opened again, and the reason is not known.
- Horizon Call of the Mountain is black for about 45 seconds while it loads; the app says so.
- Resident Evil Village draws about 70 pictures a second at most: 60 is its steady rate.
- Menu text in Resident Evil Village is not very sharp.
- One video encoder session: recording features that need the encoder may not work at the same time.
- No password on the web page and no encryption on the stream (see [SECURITY.md](../SECURITY.md)).

## Ideas

- More games, with profiles.
- Other headsets (the protocol does not depend on the Quest).
