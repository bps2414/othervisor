<p align="center"><img src="brand/logo.svg" width="380" alt="Othervisor"></p>

<p align="center"><b>Play PS VR2 games with the headset you already have.</b></p>

<p align="center">
<a href="https://github.com/bps2414/othervisor/actions/workflows/ci.yml"><img src="https://github.com/bps2414/othervisor/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
<a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0--or--later-blue" alt="GPL-3.0-or-later"></a>
<img src="https://img.shields.io/badge/status-experimental-orange" alt="Experimental">
</p>

<p align="center">English · <a href="README.pt-BR.md">Português (Brasil)</a></p>

Othervisor runs on a PS5 that can already run homebrew. A VR game believes a PS VR2 is connected; the images
for both eyes are compressed by the PS5's own video encoder and sent over your network to the headset, and
your head, hands and buttons go back to the game. No PS VR2 and no PC in between.

> [!IMPORTANT]
> **Experimental.** It was tried with one console (firmware 13.60), one headset (Quest 2) and three games,
> which all start and draw in VR: [Resident Evil Village, Horizon Call of the Mountain and Beat Saber](docs/GAMES.md).
> A person played the whole VR tutorial of Village and the start of Horizon; longer sessions were not tried: see
> [what was not checked](docs/ROADMAP.md). Other firmware,
> headsets and games are unknown, and [reports](docs/GAMES.md#reporting-a-game) help. Releases before 1.0 are marked
> as pre-releases.

## Help wanted: tell what happened with yours

Have a Quest 3, 3S or Pro, a firmware other than 13.60, or another PS VR2 game? Try it and
[say what happened](https://github.com/bps2414/othervisor/issues/new?template=report.md), **also if it just worked**.
What was tried so far, what is missing and how to bring it to another headset: [headsets and firmware](docs/HEADSETS.md).

## Why

A PS VR2 is expensive or hard to find in many places, and plenty of people already own another headset.
The games are on the console you have; this connects the two.

## How it works

```
PS5                                                     Quest
┌───────────────────────────────┐        Wi-Fi         ┌──────────────────────┐
│ game ── fake PS VR2 libraries │ ── picture, sound ─▶ │ Othervisor app       │
│         libOthervisorStream   │ ◀─ head, hands ───── │ (OpenXR)             │
│ Othervisor service + web page │ ── PS5 screen ─────▶ │ big screen outside VR│
└───────────────────────────────┘                      └──────────────────────┘
```

Three fake system libraries answer the game where a PS VR2 would, a fourth one does the streaming, and a
small service serves the settings page. Details in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## What it does

- Both eyes of the game on the headset, H.264 or H.265, up to 2560×1440 at 60 frames per second (higher is
  possible and uses extra game memory).
- Head and both hands tracked; headset controllers act as PS VR2 Sense controllers, with vibration.
- Game sound on the TV, the headset or both.
- Outside VR, the PS5 screen on a big virtual screen, with the headset controllers as a DualSense.
- Settings and a connection test on a web page of the console and in a panel inside the headset.
- Updates the console and the headset over the network, when you ask.
- English, Português (Brasil) and Español.

## What you need

- A PS5 that already runs homebrew, with [ShadowMount+](https://github.com/drakmor/ShadowMountPlus) (global
  fake libraries), Payload Manager (pldmgr), an FTP server and an ELF loader. Setting those up is **not**
  covered here.
- A Meta Quest 2 with developer mode (other Quests may work; not tried).
- Both on the same network. The PS5 on a cable and the Quest on 5 GHz Wi-Fi is best.
- A computer to install: Windows, Linux or macOS. Building the PS5 parts yourself needs Linux, or Windows with
  WSL.

## Build

The PS5 parts, on Ubuntu 24.04 (WSL is fine):

```sh
sudo apt-get install -y clang-18 llvm-18 lld-18 curl unzip python3
curl -fLO https://github.com/ps5-payload-dev/sdk/releases/download/v0.43/ps5-payload-sdk.zip
echo "a9cc9929f21b2b2c5d5b309f3bab4997067c45281c0622cf4838b1aecba66fcb  ps5-payload-sdk.zip" | sha256sum -c
unzip -q ps5-payload-sdk.zip && mv ps5-payload-sdk ~/ps5-payload-sdk-0.43

python3 ps5/libraries/build.py
python3 ps5/service/build.py
```

The headset app, on Windows, Linux or macOS, needs [uv](https://docs.astral.sh/uv/), a JDK 17 (`JAVA_HOME`)
and the Android SDK (`ANDROID_HOME`) with NDK 28, build-tools and a platform:

```sh
uv run --no-project python quest/build.py
```

Everything ends up in `dist/`. More in [docs/BUILDING.md](docs/BUILDING.md).

## Install

The ready files are in [Releases](https://github.com/bps2414/othervisor-releases/releases): the zip has the installer and
everything it installs, so building is not needed.

**On Windows:** unzip it and double-click `Install-Windows.bat`. An installer opens in your browser: it finds
the PS5, shows when the Quest is ready, installs with one button and also removes. On other systems:
`uv run --no-project python installer/ui.py`.

By hand, on any system: with the console on and homebrew running, the Quest on USB with developer mode allowed, and `adb` available
(Android platform-tools):

```sh
uv run --no-project python othervisor.py install --host PS5_ADDRESS
```

It copies the libraries and the service, adds the service to the autoload, creates a shortcut in the Media tab of the home
screen and installs the app. Then open **Othervisor** on the headset, and start a PS VR2 game from scratch.
`uninstall` puts the console back. Step by step in [docs/INSTALL.md](docs/INSTALL.md).

## Check a downloaded file

For files from a release, compare them with its `SHA256SUMS.txt`
(`sha256sum -c SHA256SUMS.txt`, or `Get-FileHash` on PowerShell) and check who signed the app:

```sh
apksigner verify --print-certs Othervisor.apk
```

Releases of this project are signed with the certificate
`SHA-256 e9f5639c7157cd8d6052525531fe7a736f4843431474c5addad3c53afc55775e`. An app you build yourself is
signed with your own key.

## Guides

| Guide | |
|---|---|
| [Installing](docs/INSTALL.md) | [Português](docs/INSTALL.pt-BR.md) |
| [Using it, controls](docs/USAGE.md) | [Português](docs/USAGE.pt-BR.md) |
| [Settings](docs/SETTINGS.md) | [Português](docs/SETTINGS.pt-BR.md) |
| [Games](docs/GAMES.md) | [Português](docs/GAMES.pt-BR.md) |
| [Headsets and firmware](docs/HEADSETS.md) | [Português](docs/HEADSETS.pt-BR.md) |
| [Troubleshooting](docs/TROUBLESHOOTING.md) | [Português](docs/TROUBLESHOOTING.pt-BR.md) |
| [Changelog](CHANGELOG.md) | [Português](CHANGELOG.pt-BR.md) |
| [History](docs/HISTORY.md) | [Português](docs/HISTORY.pt-BR.md) |
| [Roadmap and limits](docs/ROADMAP.md) | [Português](docs/ROADMAP.pt-BR.md) |

For developers: [architecture](docs/ARCHITECTURE.md), [protocol](docs/PROTOCOL.md),
[building](docs/BUILDING.md), [tests](docs/TESTS.md), tools ([simulators](docs/tools/SIMULATORS.md),
[console](docs/tools/CONSOLE.md), [headset](docs/tools/QUEST.md), [measuring](docs/tools/MEASURE.md)),
[contributing](CONTRIBUTING.md) and [security](SECURITY.md).

## FAQ

**Does it work with my game?** Three games ran in VR, one of them barely tried: see [docs/GAMES.md](docs/GAMES.md). Others are unknown.

**Can a game be harmed?** Game files are not changed. The libraries are replaced only in memory, through
ShadowMount+, and `uninstall` removes them.

**Is it safe for the console?** It is homebrew on a modified console: no promise can be made. See
[SECURITY.md](SECURITY.md).

**Does it need the internet?** Not to play: everything stays on your network. The PS5 asks GitHub now and then
whether there is a new version, and downloads it only when you say so.

**PC VR headsets?** Not supported. The protocol does not depend on the Quest, but only the Quest app exists.

## Credits

Built on the work of others: [ampr_emu](https://github.com/drakmor/ampr_emu),
[Ghost VR](https://github.com/theghostonline1/Ghost-VR), [OmniPad-PS5](https://github.com/diegobarbosaa/OmniPad-PS5),
[ps5-encoder](https://github.com/jpsantosbembe/ps5-encoder), [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk)
and others, listed with what came from each in [NOTICE.md](NOTICE.md).

## License and disclaimer

[GPL-3.0-or-later](LICENSE). No warranty.

Othervisor is an independent project. It is not affiliated with, endorsed by or supported by Sony Interactive
Entertainment or Meta. "PlayStation", "PS5", "PS VR2", "Quest" and game names belong to their owners. The
project ships no Sony, Meta or game file. Use it only with your own console and games you bought. It does not
explain how to modify a console and does not help obtain games or firmware; modifying a console may break its
warranty and the terms of the services it uses, and is your own responsibility.
