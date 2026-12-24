# Contributing

[Português](CONTRIBUTING.pt-BR.md)

Issues and pull requests are welcome, especially reports of games, headsets and firmware tried,
also when everything worked. What is missing, and where to start with another headset: [docs/HEADSETS.md](docs/HEADSETS.md).

## Rules

- Everything in the repository is written in English. Interface texts go in `locales/*.json`, in all three
  languages. Guides have a `.pt-BR.md` copy; change both.
- No Sony, Meta or game files of any kind: no firmware, libraries, SDKs, keys, executables, dumps, artwork or
  logos. No logs or captures.
- Nothing about obtaining games or firmware, bypassing copy protection or jailbreaking a console.
- Code must be GPL-3.0-or-later compatible. Credit what you reuse in [NOTICE.md](NOTICE.md). No GPL-2.0-only code.
- The core knows no game: no title IDs or executable offsets. Per-game tuning goes in a profile.
- On the console, check every return value, bound every wait, and keep the game running when the streaming
  fails.
- Say in the pull request what you saw on a console or headset, and what you only compiled or tested on a PC.

## Before a pull request

```sh
python3 tests/run.py
python3 tools/privacy_scan.py
```

See [docs/TESTS.md](docs/TESTS.md), [docs/BUILDING.md](docs/BUILDING.md) and [docs/tools/WORKBENCH.md](docs/tools/WORKBENCH.md),
which also runs the headset app in a window, without any device.
