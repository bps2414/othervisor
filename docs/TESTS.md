# Tests

## On a PC

```sh
python3 tests/run.py               # all, side by side; Linux or WSL with clang-18, and from Windows by itself
python3 tests/run.py --changed     # only what did not pass yet as it is now
python3 tests/run.py network tv    # by name or group: network packets simulators timed others
python3 tests/run.py --long        # before a version: more random input, different each time, and the network three times
SANITIZE=thread python3 tests/run.py
python3 tools/privacy_scan.py
```

The installer, its window and the translations are among them; `tests/installer.py`, `tests/installer_ui.py` and
`tests/translations.py` also run alone.

`tests/run.py` builds the real source files of the PS5 and headset for Linux, with the address and
undefined-behaviour sanitizers, and checks: poses and prediction, buttons, the samples passing between the
network thread and the game's threads, the video being turned on and off, the reading of a game's
files, the fake headset library, configuration, the mix of the game's sound, memory, encoder
setup, bitrate control, packets on both sides, network drops and socket renewal, service settings and DNS/HTTP
parsers, the network and the fake devices talking to each other, picture
pacing, TV picture, lens correction, the layers a game puts over its picture, the numbers over the game, what shows
and sounds while a game loads, the shortcuts of the headset, and the small things around the game: the dark between two pictures, the
notice of the battery, the sounds of the app, the light around the PS5 screen, and that its settings are kept.

Each test runs in a folder of its own, and those of the network in a network of their own. Those that measure time get the
processors they need, and the others wait. What waits for a clock only to see it pass uses a made-up clock.

- The update test runs the updater against a made-up server and loader: signed and tampered lists, broken
  downloads, a swap that fails half way and a new service that does not start. It needs `openssl`.
- `SANITIZE=thread` looks for data races instead. A case with any report fails; the whole suite runs clean
  with zero data-race reports.
- The ELF test feeds `hooks.c` made-up and damaged executables; `hmd2.c` is called in every order. That the
  hooks take in a real game can only be seen on a console.
- The web test builds the service for this computer and checks that a slow browser, malformed HTTP/UDP inputs
  or abrupt client resets do not stop it from hearing announcements or serving the page. It downloads Mbed TLS
  into `build/` the first time.
- The network tests use a private network namespace (`unshare -rn`). On Ubuntu 24.04 that may need
  `sudo sysctl kernel.apparmor_restrict_unprivileged_userns=0`.
- The simulator test uses `ffmpeg` when it is installed.

## Without one of the devices

`tools/simulators/fake_headset.py` plays the headset against a real console; `tools/simulators/fake_ps5.py`
plays the console against a real headset. See [tools/SIMULATORS.md](tools/SIMULATORS.md).

With neither, `othervisor.py pc` opens the headset app in a window with a fake PS5, a network as bad as wanted, or the calls
recorded from a game. What it shows and what it cannot is in [tools/WORKBENCH.md](tools/WORKBENCH.md).

## Only on the devices

Whether a game accepts the libraries, the encoder, real delay, comfort and heat can only be seen on a console
and a headset. A change in `ps5/` or `quest/` is not done because it compiled: say in the pull request what was
seen and what was not.
