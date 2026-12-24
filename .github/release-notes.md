**Experimental.** Tried on one PS5 (firmware 13.60) and a Quest 2, with three games.

### New in 0.3.6

Only the PS5 changed: the headset app stays at 0.3.5.

- **The sound of Resident Evil Village reaches the headset.** It came out only on the TV.
- **Subtitles, tutorials and notices show on the TV too**, a little smaller than in the headset, so that they fit.

**What was tried.** On one PS5, with a simulated headset: the wind, the menu and a loaded save of Village were heard, and the
caption of its menu showed on the TV. The voices and the vibration of Village, Horizon Call of the Mountain and a real headset
were not tried with this version: reports help.

Right after the update, close and open the game. All the changes are in the
[changelog](https://github.com/bps2414/othervisor/blob/main/CHANGELOG.md).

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

   It copies the four libraries and the service (`othervisor.elf`) to the console, starts it, creates the
   shortcut in the Media tab and installs `Othervisor.apk` on the headset.

The other files are the same ones, one by one. Read `docs/INSTALL.md` (or `docs/INSTALL.pt-BR.md`) first.

### Check what you downloaded

Compare with `SHA256SUMS.txt`. The app is signed with the certificate
`SHA-256 e9f5639c7157cd8d6052525531fe7a736f4843431474c5addad3c53afc55775e`
(`apksigner verify --print-certs Othervisor.apk`).
