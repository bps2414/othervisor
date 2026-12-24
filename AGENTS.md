# Othervisor: guide for coding agents

Othervisor lets PS VR2 games on a PS5 that can run homebrew be played with another headset (Quest 2 first),
without a PS VR2 and without a PC in the middle. The game believes a PS VR2 is connected; its two eye images
are encoded on the PS5 and streamed to the headset, and head, hands and buttons come back to the game.

It was called AnyVR before its first publication.

## Read first

| Doc | What it answers |
|---|---|
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | How the parts fit, what was measured and why things are the way they are |
| [docs/PROTOCOL.md](docs/PROTOCOL.md) | The UDP protocol between the PS5 and the headset |
| [docs/BUILDING.md](docs/BUILDING.md) | How to build and sign every part |
| [docs/TESTS.md](docs/TESTS.md) | What the PC tests cover and what only a device can show |
| [docs/ROADMAP.md](docs/ROADMAP.md) | What is open and what was never seen on a device |

## Language

- **Everything is written in English**: identifiers, comments, commit messages, logs, command-line help and
  documentation.
- The guides for people are published in English and Brazilian Portuguese. English is the primary version; the
  Portuguese one sits next to it as `<NAME>.pt-BR.md`. Change both together.
- Every version gets an entry in `CHANGELOG.md` and `CHANGELOG.pt-BR.md` before its tag, in words for who plays;
  `.github/release-notes.md` tells the same.
- User-facing text never goes in the code: it lives in `locales/*.json` (`en`, `pt-BR`, `es`). Add every key
  to all of them. `app.*` goes only to the headset app; `level.*` and `test.*` go to the app and the page; `setup.*` only to
  the installer window; `bench.*` only to the workbench; `readme.*` only to the drawings of the README; `site.*` only to the page on the web.
  `tests/translations.py` checks this.
- Older Portuguese and AnyVR names of config keys, URLs and data files are still accepted: do not remove those
  tables, and do not add new names to them.

## Where things are

| Path | What |
|---|---|
| `protocol/stream_proto.h` | The UDP protocol, shared by the PS5, the headset app and the service |
| `ps5/libraries/` | Libraries loaded by the game. `stream_*.c` is `libOthervisorStream` (video, sound, pose, network) |
| `ps5/service/` | Background service: web page, PS5 screen capture, virtual controller |
| `ps5/link/` | What the PS5 builds need to link: export names and the tools that write the modules |
| `quest/` | Headset app (C++, OpenXR, OpenGL ES). `quest/desktop/` lets the same sources run in a window on a PC |
| `locales/` | Translations |
| `brand/` | Font, colors, logo and icon. `brand/brand.py` is the only place with the colors. `brand/readme_art.py` draws the SVGs of the README, in `brand/readme/`: run it again after changing `readme.*` |
| `site/` | The page on the web, https://bps2414.github.io/othervisor/. `site/build.py` writes it to `dist/site`, one per language; what changed in the games, headsets or install guides changes there too |
| `tests/` | Tests that run on a PC |
| `tools/bench/` | The workbench: every command of `othervisor.py` that is not the installer, and its page ([docs/tools/WORKBENCH.md](docs/tools/WORKBENCH.md)) |
| `tools/` | Fake PS5 and fake headset, console and headset automation, measurements, packaging, privacy scan |
| `othervisor.py` | Installer (command line), and the door to the workbench |
| `installer/` | The installer with a window: a local page over `othervisor.py`. `Install-Windows.bat` opens it |

## Rules

- The core knows no game: no title IDs, no executable offsets. Per-game tuning goes in a profile.
- Never take the console down: check every return value, bound every wait, and keep a path that turns video
  off and lets the game go on. Never block the game's render thread; drop the frame instead.
- With no headset, or the service off, games must open as they always did.
- Nothing specific to the Quest outside `quest/`.
- Never commit Sony binaries, logs, captures, game files, keys or passwords. The only pictures of a screen are the two of our own
  app and page in `brand/readme/`, with nothing of a game in them.
- GPL-3.0-or-later. GPL-3.0 and public-domain code may be reused with credit in [NOTICE.md](NOTICE.md);
  GPL-2.0-only code may not.
- Code that only compiled is not done. Say what was seen on a device and what was not.
- The documentation does not explain how to jailbreak a console and does not point to game or firmware
  downloads.

## Build and test

Run from the repository root. The PS5 parts build on Linux or WSL with the PS5 payload SDK.

```sh
python3 ps5/libraries/build.py                       # PS5 libraries (Linux/WSL)
python3 ps5/service/build.py                         # PS5 service (Linux/WSL)
uv run --no-project python quest/build.py            # headset app
python3 site/build.py                                # the page on the web
python3 tests/run.py                                 # every PC test (Linux/WSL); --changed while working
python3 tools/privacy_scan.py                        # nothing personal or foreign in the repository
```

With no device, `python othervisor.py pc` shows the headset app in a window. With them, `status`, `send`, `round` and `report`
take `--json` and never wait forever; `help` lists the rest.

`ps5/service/build.py --host OUTPUT FOLDER` builds the service for Linux, to see the web page without a PS5.
Close the game before installing on the console.
