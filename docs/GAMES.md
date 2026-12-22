# Games

[Português](GAMES.pt-BR.md)

Tried on one PS5 (firmware 13.60) with a Quest 2, using the build from before the rename to Othervisor.

| Game | Engine style | Seen | Not seen or still wrong |
|---|---|---|---|
| Resident Evil Village (VR mode) | side-by-side eyes, hybrid | menus and gameplay in VR at about 59 pictures per second and about 70 ms; head and hands; full picture on the TV | sharpness of menus; long sessions |
| Beat Saber | Unity, one eye per slice | VR, tracked sabers, about 59 pictures per second and about 70 ms on the first screens; full song and vibration not checked | no TV picture during VR; delay spikes. From 0.3.0 the graphics processor converts it (2.8 ms instead of about 10) and, with 120 asked, it drew 91–119 pictures per second on the first screen, seen with a simulated headset |

Other PS VR2 games are unknown. A game may ask for something the fake libraries do not answer yet, and then it
can refuse to start in VR or show nothing.

## Reporting a game

Open an issue with the game, console firmware, headset, what you saw and the logs
(`othervisor.py log`). Do not attach game files, executables or memory dumps.

## Per-game tuning

Settings that only one game needs go in its profile (see [SETTINGS.md](SETTINGS.md)). The code itself knows no
game.
