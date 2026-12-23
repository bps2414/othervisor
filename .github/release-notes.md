**Experimental.** Tried on one PS5 (firmware 13.60) and a Quest 2, with three games.

### New in 0.3.3

Only the PS5 changed: the headset app stays at 0.3.2.

- **Horizon Call of the Mountain, whole view.** It showed the world through a narrow egg. Every game now starts with the
  whole view of a PS VR2, and only one seen painting its whole picture is asked for less, which makes it sharper.
- **Picture on the TV** for games that show nothing there during VR, such as Horizon.
- **Steadier pace.** Games that wait for the display lost time at each picture: Horizon drew about 53 a second instead
  of 60.

**What was tried.** On one PS5 and a Quest 2, a person played the whole VR tutorial of Resident Evil Village (0.3.2) and the
start of Horizon with the new view and TV. Longer sessions, other firmware, headsets and games are unknown: reports help.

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
