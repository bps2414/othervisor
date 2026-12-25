**Experimental.** Tried on one PS5 (firmware 13.60) and a Quest 2, with three games.

### New in 0.4.0

Update the PS5 first, then the headset app: both changed.

- **A new panel**, with seven tabs named after what you are looking for. Each option says what it does right under its name, and which
  ones wait for the game to be opened again.
- **Comfort**: standing or sitting, your height in the game and the tilt of the hands, from inside the headset and at once.
- **Visitor mode**, to pass the headset to someone: the TV with only the game, the sound on both, and the guide to the controllers.
- Short fades between the PS5 screen, the game and the waiting place; the colors of the PS5 screen light up what is around it; light
  vibration and short sounds in the app. The light, and the vibration with the sounds, can be turned off.
- Notices for a low battery, a connection that dropped and a long load, and a small sign on the TV meanwhile.
- **Five Nights at Freddy's: Help Wanted** no longer stays black after three pictures.
- Better with a network that drops and with damaged packets.

**What was tried.** The panel, the fades, the notices and the comfort settings were only seen on a PC, with the real app and a simulated
PS5: how they look and feel on a Quest, and the greeting and the sign on a real TV, were not tried yet. Five Nights at Freddy's was seen on
a PS5 with a simulated headset, up to its license screen, at 60 pictures a second. Reports help. If something goes wrong, 0.3.6 is still
in the [releases](https://github.com/bps2414/othervisor/releases).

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
