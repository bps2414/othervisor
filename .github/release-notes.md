**Experimental.** Tried on one PS5 (firmware 13.60) and a Quest 2, with three games.

### New in 0.3.5

Update the PS5 first, then the headset app.

- **Light in place of the black while a game loads.** The first time a game goes into VR, a stream of dust of light opens
  around you and forms the sun of Othervisor, with a soft sound, until the game has a picture. Loads in the middle of a game
  get only a few calm grains, without sound. It never holds the game back, and **While loading**, in the Picture tab of the
  panel, leaves it without sound or all black.
- **The PS5 is found at once** by the installer, and `othervisor.py remember` keeps your devices.

**What was tried.** Only on a PC: the headset app in a window, with a simulated PS5. This version was not run on a PS5 or
inside a headset before it was published, and the program of the PS5 was built in a new way. If something goes wrong, 0.3.4
is still in the releases: reports help.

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
