**Experimental.** Tried on one PS5 (firmware 13.60) and a Quest 2, with three games.

### New in 0.3.2

Both sides changed: update the PS5 first, then the headset app.

- **More games should work.** The fix for the triggers of Resident Evil Village no longer depends on how that copy was
  made: whatever a copy wrote over the functions it skips, they are put back, in memory only. Village is the only real
  game with this problem that was tried. Plugins are found in any folder of the game,
  large ones are read too, and the log names what a game asked for and nobody answered.
- **Changing the PS5 profile** no longer takes the controller away.
- **Black screen while loading.** Horizon Call of the Mountain is black for about 45 seconds. The headset now says that
  the game is loading, and what to do if it takes too long.
- **Stutter.** The PS5 spaces the video more when the network loses packets, every quality level lowers the bitrate when
  it must, and the video no longer stays slow when another program held the encoder as the game opened.
- **Easier to use.** The page shows only what you need to play, with the rest under Advanced. Both the page and the
  headset say in one line whether the network or the game is behind a problem. Clearer words in the three languages.
- **Copy report**, on the page, puts together what a request for help needs, without network addresses or headset names.

**What was tried.** On the console: the three games start and draw in VR, both hands are seen, and the controller survives
a change of profile. The new app ran on a Quest 2 that nobody was wearing. The spacing of the video was measured with a
simulated bad network: 2.5–3.5% of the packets lost instead of 6.9%. **Nobody has played a long session with it yet**, and
other firmware, headsets and games are unknown: reports help.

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
