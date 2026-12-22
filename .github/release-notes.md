**Experimental.** Tried on one PS5 (firmware 13.60) and a Quest 2. Most of what works was seen with the build from
before the rename to Othervisor; since then one game entered VR with it. A game crashed that console once while
Othervisor was running; the cause is not known.

### New in 0.2.1

Only the PS5 side changed: **the headset app is still 0.2.0**, there is nothing to update on the headset.

- **Steadier hands.** The tremble of a hand held still no longer grows on the way to the game. **Steady hands** on
  the page of the PS5 sets how much.
- **Stick dead zone**, 15% to begin with, against sticks that drift. Raise it on the page if yours drifts more.
- **Sharper Maximum level**: 3840×2160 at up to 80 Mbit/s (it was 30), lowering by itself when the network worsens.
  Choose it on the page. **Test and set up** on the headset still brings it down to 30.
- The Sense triggers now report the finger on them and the state of their effect.
- The headset app has its own version number and is only offered when it changed.

Tried in Resident Evil Village on one PS5 and a Quest 2: the hands and the picture were fine. **Known problems:** in
that game, pulling the trigger moves the finger but the gun did not fire, and the cause is not known yet; a badly worn
stick still drifts with the 15% dead zone.

Right after the update from 0.2.0, close and open the game.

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
