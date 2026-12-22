**Experimental.** Tried on one PS5 (firmware 13.60), a Quest 2 and two games with the build from before the
rename to Othervisor. Version 0.1.0 was installed on that PS5 and that Quest 2, but no game has been opened with it
yet; the files below have been built and tested on a PC only.

### Changes in 0.1.1

Only the installer changed:

- It no longer stops halfway when the FTP server of the PS5 answers `226` to a deleted file.
- It recognizes its own libraries again. With 0.1.0, a second `install` refused to run and `uninstall` left them
  on the console. Consoles that already have 0.1.0 are recognized too: just run the new installer.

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
