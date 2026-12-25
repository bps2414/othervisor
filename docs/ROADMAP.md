# Roadmap and known limits

[Português](ROADMAP.pt-BR.md)

No dates are promised.

## Before 1.0

1. **The workbench on a real console and headset**: finding them, `send`, `round`, `ab`, `soak`, `bisect` and the calls of a
   game. With it: install, uninstall, the move from the old AnyVR installation, a network drop in the middle of a game (once,
   swapping the console's cable froze it), a suspended and resumed game, and the console's automatic clip recording on.
   Seen on 2026-12-23: finding both, `send` to the PS5, photos of its screen, and short rounds of Horizon and Beat Saber with the
   fake headset. Not seen yet: a round with the headset itself, and `send` leaving alone an app that came from a release, whose
   key is another.
2. **A person with the headset on**:
   - the dust of light while a game loads (comfort, the size of the sun, its sound), the numbers over the game, the Mark button
     and the last picture staying while a game loads;
   - subtitles and tutorials of Horizon during play, and more of it than its beginning;
   - Resident Evil Village: its voices and vibration, its subtitles during play, and the place of its flat panels;
   - Beat Saber with a full song, sound and vibration;
   - how the extra frames look in motion;
   - what is new in the app and was only seen on a PC: the dark between two pictures, the light of the PS5 screen around it, the
     vibration and sounds of the app, Sitting and the height and tilt of the panel in a real game, and Visitor mode with two people;
   - the sign on the TV while a game loads or the panel is open, on a real PS5.
3. **Faults**: what the two steps above show, the start of Beat Saber that stays black, and the menu text of Resident Evil
   Village, which is not very sharp.
4. **Long sessions**: 45 minutes alone and 30 with a person, for heat, battery and the steps against heat, with both in the charts
   of the workbench.

## Known limits

- Subtitles and notices that a game draws in a layer of their own do not show when the processor converts the video instead of
  the graphics chip.
- One console firmware tried (13.60) and one headset (Quest 2): for the others, [reports](HEADSETS.md) are needed.
- A USB-tethered connection was never tried, and the wider spacing of the video on a bad Wi-Fi was only measured with a simulated one.
- Beat Saber: at 120 it draws 91 to 120 pictures a second. One start stayed black
  until the game was opened again, and the reason is not known.
- Horizon Call of the Mountain is black for about 45 seconds while it loads; the app says so.
- Resident Evil Village draws about 70 pictures a second at most: 60 is its steady rate.
- Menu text in Resident Evil Village is not very sharp.
- One video encoder session: recording features that need the encoder may not work at the same time.
- No password on the web page and no encryption on the stream (see [SECURITY.md](../SECURITY.md)).

## After 1.0

- More games, with profiles.
- Other headsets (the protocol does not depend on the Quest).
