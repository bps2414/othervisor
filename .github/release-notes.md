**Experimental.** Tried on one PS5 (firmware 13.60) and a Quest 2. Most of the play was with the build from
before the rename to Othervisor; the builds since then drew three games in VR but were hardly played.

### New in 0.3.1

Both sides changed: update the PS5 first, then the headset app.

- **Horizon Call of the Mountain starts.** It closed at launch: its file has another header, and it leaves little
  memory for the headset. A game that does so is now asked for less and gets 1440p in 8 bits, whatever was chosen,
  with nothing to set. The TV shows no picture of the game then.
- **Triggers that did nothing.** In Resident Evil Village the finger could move and nothing was shot, because the
  functions that tell the game a trigger was pulled were skipped. They are put back in memory; no file of the game is
  changed.
- **Sound.** Games that send sound from all around (Resident Evil Village) lost what came from some sides. Each sound
  now comes from its side, and one that stopped no longer keeps playing.
- **Extra frames** wobble less: they leave out the shake the game adds to its picture and movements too small to trust,
  and rest for ten seconds when pictures keep coming late.
- **Stutter.** The headset tells the PS5 about pictures that came late: the bitrate goes down sooner, and the log tells
  the network from a slow game.

**What was tried.** On one PS5: Horizon Call of the Mountain draws in VR at 60 pictures a second, and Resident Evil
Village enters VR and reads the triggers. **Nobody has played with it yet**: the shot, the sound and the extra frames were
not judged by a person, and the new headset app was only built and tested on a computer.

Right after the update, close and open the game.

### Install on Windows

1. Download `Othervisor-*.zip` below and unzip it.
2. Turn on the PS5 with homebrew running and connect the Quest by USB (developer mode on).
3. Double-click `Install-Windows.bat`. If Windows warns about a downloaded file, choose **More info** and
   **Run anyway**. It offers to install what is missing ([uv](https://docs.astral.sh/uv/) and `adb`), then opens
   the installer in your browser (English, Português, Español): it finds the PS5, shows when the Quest is ready
   and installs with one button. It also removes.

On Linux or macOS, with uv and `adb`:

   ```
   uv run --no-project python othervisor.py install --host PS5_ADDRESS
   ```

   It copies the four libraries and the service (`othervisor.elf`) to the console, starts it, creates the home
   screen shortcut and installs `Othervisor.apk` on the headset.

The other files are the same ones, one by one. Read `docs/INSTALL.md` (or `docs/INSTALL.pt-BR.md`) first.

### Check what you downloaded

Compare with `SHA256SUMS.txt`. The app is signed with the certificate
`SHA-256 e9f5639c7157cd8d6052525531fe7a736f4843431474c5addad3c53afc55775e`
(`apksigner verify --print-certs Othervisor.apk`).
