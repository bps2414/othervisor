# Changelog

[Português](CHANGELOG.pt-BR.md)

What changed for who plays, newest first. It starts at 0.3.2; earlier versions are described in their
[releases](https://github.com/bps2414/othervisor/releases).

## 0.4.0 (2026-12-25)

Update the PS5 first, then the headset app.

### Added

- **A new panel**, with seven tabs named after what you are looking for: Home, Big screen, Picture, Comfort, Controllers, TV and sound,
  and Connection. Each option says what it does right under its name, and which ones wait for the game to be opened again.
- **Comfort**: standing or sitting, your height in the game and the tilt of the hands, changed from inside the headset and at once.
- **Visitor mode**, in the panel and on the page of the PS5, to pass the headset to someone: the TV with only the game, the sound on both,
  and the guide to the controllers for the next person.
- The first time, the app lets you try the shortcut of the panel once.
- The colors of the PS5 screen light up what is around it. It can be turned off.
- Light vibration and short sounds in the panel, on Mark and Recenter, when the PS5 is found and at the end of a long load. They can
  be turned off.
- Notices under the picture: the battery at 15% and at 5%, the connection that dropped and is coming back, and for how long a game loads.
- A small sign on the TV while a game loads in the dark or the panel is open.
- When a game opens with everything of Othervisor loaded, the TV greets you for a moment, and the PS5 shows one notice in place of one
  for each library.

### Changed

- The PS5 screen, the game and the waiting place take turns through a short fade, in place of a cut.
- The place where you wait is colder while the app looks for the PS5, and warms up when it finds it.

### Fixed

- **Five Nights at Freddy's: Help Wanted** no longer stays black after three pictures, and shows on the TV. It should help other games
  that pace themselves the same way.
- The PS5 and the app deal better with a network that drops, a cable that is swapped, and damaged packets or requests.

## 0.3.6 (2026-12-24)

Only the PS5 changed: the headset app stays at 0.3.5.

### Fixed

- **The sound of Resident Evil Village reaches the headset.** It came out only on the TV.
- **Subtitles, tutorials and notices show on the TV too**, a little smaller than in the headset, so that they fit.

## 0.3.5 (2026-12-23)

Update the PS5 first, then the headset app.

### Added

- **Light in place of the black while a game loads.** The first time a game goes into VR, a stream of dust of light opens around
  you and forms the sun of Othervisor, with a soft sound, until the game has a picture. Loads in the middle of a game get only a
  few calm grains, and no sound. It never holds the game back, and the Picture tab of the panel has **While loading** to leave it
  without sound or all black.
- The PS5 answers a computer of the same network that looks for it, so the installer finds it at once. On the command line,
  `remember` keeps your PS5 and your headset, and `--host` is no longer needed.

## 0.3.4 (2026-12-23)

Update the PS5 first, then the headset app.

### Added

- **Numbers over the game**, off until turned on in the new Numbers tab of the panel: a simple list or everything, in the
  corner you choose.
- **Mark**, in the same tab, for when something odd happens: the logs keep the last 30 seconds of numbers and a photo of
  the game.

### Fixed

- Subtitles, tutorials and notices were missing in games that draw them apart from the picture, such as Horizon Call of
  the Mountain, which seemed stuck while it waited for a button.
- The headset left the game and came back when it stopped for some seconds to load. The last picture now stays, with a line
  saying that it is loading.

## 0.3.3 (2026-12-23)

Only the PS5 changed: the headset app stays at 0.3.2.

### Added

- A picture on the TV for games that show nothing there during VR, such as Horizon Call of the Mountain.

### Fixed

- Horizon Call of the Mountain showed the world through a narrow egg. Every game now starts with the whole view of a PS
  VR2, and only one seen painting its whole picture is asked for less, which makes it sharper.
- Games that wait for the display lost time at each picture: Horizon drew about 53 a second instead of 60.

## 0.3.2 (2026-12-23)

Update the PS5 first, then the headset app.

### Added

- **Copy report**, on the page: what a request for help needs, without network addresses or headset names.
- The headset says that a game is loading while its picture is black, and what to do if it takes too long.
- The page and the headset say in one line whether the network or the game is behind a problem.
- In the headset, the Picture tab explains the option you point at.
- The log names each function a game asked for that has only a default answer.

### Changed

- The page shows only what you need to play; the rest is under **Advanced**, in groups.
- Clearer texts in English, Portuguese and Spanish.
- Every quality level lowers the bitrate when the network worsens, not only Maximum.

### Fixed

- The controller stopped working after changing the PS5 profile.
- Functions that a copy of a game skips are put back whatever that copy wrote over them. This is what kept the triggers
  of Resident Evil Village from shooting; it is the only real game with the problem that was tried.
- Plugins of a game are found in any folder, and large ones are read too.
- Video packets are spaced more while the network loses them.
- The video could stay slow when another program held the video encoder as the game opened. Only tested on a computer.
