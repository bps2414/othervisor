# Roadmap and known limits

[Português](ROADMAP.pt-BR.md)

No dates are promised.

## Next

### The workbench: what is left

The tools that find the devices, build, send, play rounds, compare, explain faults and run the headset app on a PC are in
[tools/WORKBENCH.md](tools/WORKBENCH.md). Still open:

- Run it on a console and a headset: until then, rounds were only played against a made-up console.
- In the page: what the game drew beside the two screens, battery and heat in the charts, the log of the headset on the same clock as
  that of the game, pointing on the live picture of the headset, and settings changed while playing with a button to go back.
- The numbers of Quest 3, 3S and Pro taken from the headsets themselves.

Limits kept on purpose: a wait always ends, a round never leaves the console without a way back, the headset gets its
sleep back at the end, nothing leaves the local network, and the PC never installs or controls a device that its owner
did not accept once. What the picture feels like in motion, comfort and sound still need a person.

## Before 1.0

- Run the renamed build on a console and a headset: install, the three games, PS5 screen, panel, test and set up,
  uninstall, and the move from the old AnyVR installation.

## Not checked on a device

- The workbench: the PS5 answering a search, `send`, `round`, `soak`, `bisect`, recording the calls of a game, and the live
  screens of the page.
- The numbers over the game, the Mark button and the last picture staying while a game loads, inside a headset: the drawing was
  looked at on a PC, and the console side was tried with the fake headset.
- The dust of light while a game loads, inside a headset: it was only seen in the app on a PC, with a fake PS5 that loads in the
  dark. Left to look at: comfort, the size of the sun, how much it asks of a Quest 2, the sound together with that of a game, and
  whether a real game closed and opened again gets its opening.
- Subtitles and tutorials of Horizon during play: a notice of its menu was seen to come back.
- The layers of Resident Evil Village with something in them, and the place of its flat panels.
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

- Subtitles and notices that a game draws in a layer of their own do not show on the TV, nor when the processor converts the
  video instead of the graphics chip.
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
