**Experimental.** Tried on one PS5 (firmware 13.60) and a Quest 2. Most of what works was seen with the build from
before the rename to Othervisor; since then one game entered VR with it. A game crashed that console once while
Othervisor was running; the cause is not known.

### New in 0.2.0

- **Updates without a computer or a cable.** The PS5 looks for new versions and installs them when you press
  **Update** on its page or in the headset panel (**Connection**). The headset then gets its app from the PS5.
- If a new version does not start on the PS5, the previous one comes back.
- The panel shows the version of the app and of the PS5.

This version still has to be installed once from a computer, as below. The PS5 side was tried on the console;
the update of the headset app **has not been tried on a headset yet**. If it fails, install the app over USB.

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
