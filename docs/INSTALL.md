# Installing

[Português](INSTALL.pt-BR.md)

## Before you start

On the PS5:

- homebrew already running (how to get there is not covered by this project);
- [ShadowMount+](https://github.com/drakmor/ShadowMountPlus) with global fake libraries (its default);
- Payload Manager (`pldmgr`), which starts the service on every boot;
- an FTP server on port 2121 and an ELF loader on port 9021.

On the computer:

- [uv](https://docs.astral.sh/uv/);
- `adb`, from the Android platform-tools, in `PATH` or under `ANDROID_HOME`;
- the files in `dist/`: built by you ([BUILDING.md](BUILDING.md)) or from a release zip.

On the Quest: developer mode on, a USB cable to the computer, and "Allow USB debugging" accepted inside the
headset.

Close any VR game on the console.

## Install

### With the window (easiest)

On Windows, from the release zip, double-click `Install-Windows.bat`. It offers to install uv and `adb` with
winget if they are missing and opens the installer in your browser. On other systems:

```sh
uv run --no-project python installer/ui.py
```

It looks for the PS5 on your network (or takes its address), checks what the console has, watches for the
Quest and installs with one button. **Remove Othervisor** at the bottom undoes it. The page is served only to
your own computer.

### From the command line

```sh
uv run --no-project python othervisor.py install --host PS5_ADDRESS
```

`PS5_ADDRESS` is the console's address on your network (Settings > Network > View connection status). The
`PS5_HOST` environment variable works too.

What it does, in order:

1. refuses to go on if `/data/shadowmount/fakelib` already has one of these libraries from another project;
2. copies the four libraries to `/data/shadowmount/fakelib` and reads them back to check them;
3. copies the service to `/data/pldmgr/payloads/local/othervisor`, adds it to `autoload.txt` (keeping a copy
   of the original in `/data/othervisor`) and starts it;
4. creates the **Othervisor** shortcut in the Media tab of the home screen;
5. writes `/data/othervisor/config.ini` with the recommended quality, if there is none;
6. installs the app on the Quest and says what to do next.

Running it again is safe. `--only libraries`, `--only ps5` or `--only headset` do one part.

## First run

1. Open **Othervisor** on the headset (in the app library, under unknown sources).
2. It finds the PS5 by itself. The first headset is accepted right away; the next ones wait for you to choose
   **Allow** on the console page (`http://PS5_ADDRESS:9780`, or the shortcut).
3. In the panel (click both sticks with both triggers pulled), open **Connection** and use **Test and set up**.
4. Start a PS VR2 game from scratch.

If your network blocks broadcast and the headset does not show up, put its address in **Headset address** on
the page, under Advanced.

## Check

```sh
uv run --no-project python othervisor.py status --host PS5_ADDRESS
```

From 0.3.5 on, `othervisor.py remember` keeps your PS5 and your headset, and then no command needs `--host`.
`othervisor.py find` shows the ones around.

## Update

From 0.2.0 on, neither a computer nor a cable is needed:

1. **PS5**: close the VR game and press **Update** on the web page (`http://PS5_ADDRESS:9780`), or **Update PS5** in
   the headset panel, under **Connection**. If the new version does not start, the one you had comes back.
2. **Headset**: in the same place of the panel, press **Update app** and confirm in the window Android opens. The
   first time, it asks you to allow Othervisor to install apps. Open the app again afterwards.

The headset takes the app from the PS5, so update the PS5 first. This works only with the official builds: an app
you built yourself has another signature.

To come from an earlier version, or if that fails, build or download the new files and run `install` again. Settings and allowed headsets stay. A headset app
signed with a different key does not replace the installed one; remove it first
(`adb uninstall dev.othervisor.quest`), which erases the app's own settings.

If you had the earlier version called AnyVR, `install` moves its settings over and removes its parts from the
console.

## Remove

```sh
uv run --no-project python othervisor.py uninstall --host PS5_ADDRESS
adb uninstall dev.othervisor.quest
```

The first command removes the shortcut, the service, its autoload lines and the libraries. Settings and logs
in `/data/othervisor` stay unless you add `--erase-data`. Restart the console afterwards.
