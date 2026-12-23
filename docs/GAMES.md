# Games

[Português](GAMES.pt-BR.md)

Tried on one PS5 (firmware 13.60) with a Quest 2. All three start, enter VR and send their picture with 0.3.4.
"Simulated" means a program on a PC in the place of the headset.

| Game | Engine style | Seen | Not seen or still wrong |
|---|---|---|---|
| Resident Evil Village (VR mode) | side-by-side eyes, hybrid | a person played its whole VR tutorial in 0.3.2: head, hands and shooting; 60 pictures per second; full picture on the TV | sessions longer than that; menu text is not very sharp |
| Horizon Call of the Mountain | side-by-side eyes | black for about 45 seconds while it loads, then it plays: a person did in 0.3.3, with the whole field of view and the picture on the TV; its subtitles and notices are in a layer of their own, shown from 0.3.4 on; 1440p and 8 bits because it leaves little memory | long sessions |
| Beat Saber | Unity, one eye per slice | VR and tracked sabers; a person started a song; with 120 asked, 91–120 pictures per second on the first screens; the game draws its own picture on the TV | a full song, vibration; one start, simulated, stayed black and opening it again solved it |

Other PS VR2 games are unknown. A game may ask for something the fake libraries do not answer yet, and then it
can refuse to start in VR or show nothing. The log names each function nobody answered yet (`UNANSWERED`), which is
what a report needs most.

What was learned from these three is not tied to them: functions that a copy of a game skips are put back, plugins are
found in any folder, memory is asked for according to what the game leaves, the TV gets a picture when the game shows
none there, and only a game seen painting its whole picture is asked for the narrower view of the headset.

## Reporting a game

Reports of games that worked count too. Play until it happens, open the Othervisor page on a phone or computer and choose **Copy report**. Paste it in an
issue with the game, console firmware, headset and what you saw. Network addresses and headset names are left out.
Do not attach game files, executables or memory dumps.

## Per-game tuning

Settings that only one game needs go in its profile (see [SETTINGS.md](SETTINGS.md)). The code itself knows no
game.
