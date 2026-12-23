# Tests

## On a PC

```sh
bash tests/run.sh            # Linux or WSL, with clang-18
python3 tests/installer.py   # installer against a fake console (FTP, loader, page)
python3 tests/installer_ui.py
python3 tests/translations.py
python3 tools/privacy_scan.py
```

`tests/run.sh` builds the real source files of the PS5 and headset for Linux, with the address and
undefined-behaviour sanitizers, and checks: poses and prediction, buttons, the samples passing between the
network thread and the game's threads, the video being turned on and off, the reading of a game's
files, the fake headset library, configuration, the mix of the game's sound, memory, encoder
setup, bitrate control, packets on both sides, the network and the fake devices talking to each other, picture
pacing, TV picture, lens correction, the layers a game puts over its picture, the numbers over the game and the headset
panel.

- The update test runs the updater against a made-up server and loader: signed and tampered lists, broken
  downloads, a swap that fails half way and a new service that does not start. It needs `openssl`.
- `SANITIZE=thread bash tests/run.sh` looks for data races instead. A case with any report fails. Reports known
  to be there: the retransmission ring and the status counters of
  `stream_net.c` (guarded by their own frame numbers), and the history of answers in `pose_tracker`, which the
  stress test wraps around in a way a game at 120 calls a second does not.
- The ELF test feeds `hooks.c` made-up and damaged executables; `hmd2.c` is called in every order. That the
  hooks take in a real game can only be seen on a console.
- The web test builds the service for this computer and checks that a slow browser or headset does not stop
  it from hearing announcements. It downloads Mbed TLS into `build/` the first time.
- The network tests use a private network namespace (`unshare -rn`). On Ubuntu 24.04 that may need
  `sudo sysctl kernel.apparmor_restrict_unprivileged_userns=0`.
- The simulator test uses `ffmpeg` when it is installed.
- The picture test needs photos taken on a console and is skipped without them.

## Without one of the devices

`tools/simulators/fake_headset.py` plays the headset against a real console; `tools/simulators/fake_ps5.py`
plays the console against a real headset. See [tools/SIMULATORS.md](tools/SIMULATORS.md).

## Only on the devices

Whether a game accepts the libraries, the encoder, real delay, comfort and heat can only be seen on a console
and a headset. A change in `ps5/` or `quest/` is not done because it compiled: say in the pull request what was
seen and what was not.
