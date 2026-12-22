**Experimental.** Tried on one PS5 (firmware 13.60) and a Quest 2. Most of what works was seen with the build from
before the rename to Othervisor; since then one game entered VR with it. A game crashed that console once while
Othervisor was running; the cause is not known.

### New in 0.3.0

Both sides changed: update the PS5 first, then the headset app.

- **More detail for the same bitrate.** The game is told what your headset shows and stops drawing the rest; the
  app draws the middle of the picture on a finer layer of its own.
- **10-bit color**, optional: smoother dark skies and fog. It takes 80 MB more from the game.
- **90 and 120 pictures per second**, optional, for the games that can draw them. One that does not keep up goes down
  to 90 and then to 60 by itself.
- **Beat Saber is converted by the graphics processor**, no longer by the processor.
- **Steadier pace.** The PS5 keeps step with the display of the headset, so pictures wait less before being shown.
- **Extra frames**, off by default, in the panel: the headset makes the pictures between the ones of the game.
- Video goes ahead of downloads on Wi-Fi networks that respect it.
- A hot headset first does less work and only later slows its display down.
- Opening the app again right after closing it no longer leaves the head and hands frozen for as long as it had been open.

**What was tried.** On one PS5, with a simulated headset on a computer: Resident Evil Village at 60 with 8 and 10 bits, up to 4K
(at 90 it draws only about 70) and Beat Saber's first screen at 120 asked (it drew 91 to 119). Then the same two
screens on a Quest 2 lying on a table: 10-bit video, both layers and the extra frames ran at a steady 120 Hz. **Nobody
has played with it yet**: how the extra frames look in motion, a long session and the heat steps are open.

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
