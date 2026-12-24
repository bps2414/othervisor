<p align="center"><img src="brand/readme/banner.svg" width="100%" alt="Othervisor: the sun sets into the gap of a visor and becomes the logo"></p>

<h1 align="center">Play PS VR2 (PSVR2) games with the headset you already have.</h1>

<p align="center">
<a href="https://bps2414.github.io/othervisor/"><b>Website</b></a> ·
<a href="https://github.com/bps2414/othervisor-releases/releases"><b>Download</b></a> ·
<a href="#get-started"><b>Install</b></a> ·
<a href="docs/GAMES.md"><b>Games</b></a> ·
<a href="docs/TROUBLESHOOTING.md"><b>Help</b></a> ·
<a href="README.pt-BR.md"><b>Português (Brasil)</b></a>
</p>

<p align="center">
<a href="https://github.com/bps2414/othervisor-releases/releases"><img src="https://img.shields.io/github/v/release/bps2414/othervisor-releases?include_prereleases&label=release&labelColor=0b1a20&color=ff8f5e" alt="Latest release"></a>
<a href="https://github.com/bps2414/othervisor/actions/workflows/ci.yml"><img src="https://github.com/bps2414/othervisor/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
<a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0--or--later-46656f?labelColor=0b1a20" alt="GPL-3.0-or-later"></a>
<img src="https://img.shields.io/badge/status-experimental-ffcf7a?labelColor=0b1a20" alt="Experimental">
</p>

Othervisor runs on a PS5 that can already run homebrew and streams PlayStation VR2 (PS VR2 / PSVR2) games wirelessly to
another VR headset (Meta Quest 2 first). The game believes a PS VR2 is connected; both eyes go over your local network in
6DoF VR, and your head, hands and buttons go back to the game. No PS VR2 and no PC in between.

A PS VR2 is expensive or hard to find in many places, and plenty of people already own another headset. The games are on
the console you have; this connects the two.

> [!IMPORTANT]
> **Experimental.** It was tried with one console, one headset and three games, and long sessions were not tried: see
> [what was not checked](docs/ROADMAP.md). Releases before 1.0 are marked as pre-releases.

<table>
<tr>
<td width="50%"><img src="brand/readme/waiting.webp" alt="Inside the headset: an evening sky and a card that says Looking for the PS5"></td>
<td width="50%"><img src="brand/readme/settings.webp" alt="The settings page of the console: all set, Quest 2 is on the network"></td>
</tr>
<tr>
<td align="center">In the headset, while it finds the PS5</td>
<td align="center">The settings page, served by the console</td>
</tr>
</table>

## What works today

| Game | In VR | What a person played |
|---|:---:|---|
| Resident Evil Village | ✅ | the whole VR tutorial: head, hands and shooting |
| Horizon Call of the Mountain | ✅ | the start of the game |
| Beat Saber | ✅ | started a song; barely tried |
| Other PS VR2 games | ? | unknown |

| | Works | Nobody tried yet |
|---|---|---|
| **Headset** | Meta Quest 2 | Quest 3, 3S, Pro and the first Quest |
| **Console firmware** | 13.60 | any other |

What was seen and what is still wrong in each one: [games](docs/GAMES.md) and [headsets and firmware](docs/HEADSETS.md).

## How it works

<p align="center"><img src="brand/readme/how-it-works.svg" width="100%" alt="The PS5 sends picture and sound over Wi-Fi to the headset, and the headset sends back head, hands and buttons"></p>

1. Three fake system libraries answer the game where a PS VR2 would.
2. A fourth one, `libOthervisorStream`, compresses the images for both eyes with the PS5's own video encoder and sends them.
3. The app on the headset shows them and sends back head, hands and buttons.
4. Outside VR, a small service sends the PS5 screen and serves the settings page.

The details are in [the architecture](docs/ARCHITECTURE.md).

## What it does

**In the game**

- Both eyes, H.264 or H.265, up to 2560×1440 at 60 pictures per second. Higher is possible and uses extra game memory.
- Head and both hands tracked. The headset controllers act as PS VR2 Sense controllers, with vibration.
- Sound on the TV, the headset or both.

**Outside VR**

- The PS5 screen on a big virtual screen, with the headset controllers as a DualSense.

**Settings and updates**

- A web page on the console and a panel inside the headset, with a connection test that picks the best picture.
- Updates the console and the headset over the network, when you ask.
- English, Português (Brasil) and Español.

## Latency

Preliminary numbers measured on one PS5 and one Meta Quest 2 over 5 GHz Wi-Fi (still being measured on more setups and
versions; these describe that setup, not a promise):

| Setup | Measured result |
|---|---|
| 2560×1440 at 60 fps, 30 Mbit/s (Recommended) | **64–72 ms** game to display (Resident Evil Village: ~71 ms at 59 fps) |
| 2560×1440 at 120 Hz, 10-bit (Beat Saber, first screen) | **~61 ms**, 103–119 fps |
| 3840×2160 (4K) at 60 fps, 10-bit, 60 Mbit/s | **85–88 ms** (75–79 ms in 8-bit with 32 MB extra) |
| PS5 side alone (wired to PC, 1440p60 H.265) | **0.9 ms** GPU conversion, **4.5–6 ms** encoding, **22–23 ms** to the PC |

The headset app redraws each picture for your latest head pose, which hides most delay when looking around; hands and
game events still carry the full pipeline delay. Full tables are in [architecture measurements](docs/ARCHITECTURE.md#measurements).

## Get started

**You need**

| | What |
|---|---|
| **PS5** | already running homebrew, with [ShadowMount+](https://github.com/drakmor/ShadowMountPlus) (global fake libraries), Payload Manager (pldmgr), an FTP server and an ELF loader. Setting those up is **not** covered here |
| **Headset** | a Meta Quest 2 with developer mode. Other Quests may work; not tried |
| **Network** | both on the same one. Best with the PS5 on a cable and the Quest on 5 GHz Wi-Fi |
| **Computer** | only to install: Windows, Linux or macOS |

**Install**

1. Download the zip from [Releases](https://github.com/bps2414/othervisor-releases/releases) and unzip it. It has the
   installer and everything it installs.
2. On Windows, double-click `Install-Windows.bat`. On other systems, run `uv run --no-project python installer/ui.py`.
   An installer opens in your browser: it finds the PS5, shows when the Quest is ready and installs with one button.
3. Open **Othervisor** on the headset, and start a PS VR2 game from scratch.

The same installer removes everything. Step by step, with the first run: [installing](docs/INSTALL.md).

<details>
<summary><b>Install by hand, from the command line</b></summary>

<br>

With the console on and homebrew running, the Quest on USB with developer mode allowed, and `adb` available (Android
platform-tools):

```sh
uv run --no-project python othervisor.py install --host PS5_ADDRESS
```

It copies the libraries and the service, adds the service to the autoload, creates a shortcut in the Media tab of the
home screen and installs the app. `uninstall` puts the console back.

</details>

<details>
<summary><b>Check a downloaded file</b></summary>

<br>

Compare the files of a release with its `SHA256SUMS.txt` (`sha256sum -c SHA256SUMS.txt`, or `Get-FileHash` on
PowerShell) and check who signed the app:

```sh
apksigner verify --print-certs Othervisor.apk
```

Releases of this project are signed with the certificate
`SHA-256 e9f5639c7157cd8d6052525531fe7a736f4843431474c5addad3c53afc55775e`. An app you build yourself is signed with
your own key.

</details>

## Help wanted: tell what happened with yours

Have a Quest 3, 3S or Pro, a firmware other than 13.60, or another PS VR2 game? Try it and
**[say what happened](https://github.com/bps2414/othervisor/issues/new?template=report.md)**, also if it just worked.
What is missing, and how to bring it to another headset: [headsets and firmware](docs/HEADSETS.md).

## Guides

| To play | To develop |
|---|---|
| [Installing](docs/INSTALL.md) | [Architecture](docs/ARCHITECTURE.md) |
| [Using it, controls](docs/USAGE.md) | [Protocol](docs/PROTOCOL.md) |
| [Settings](docs/SETTINGS.md) | [Building](docs/BUILDING.md) |
| [Games](docs/GAMES.md) | [Tests](docs/TESTS.md) |
| [Headsets and firmware](docs/HEADSETS.md) | [The workbench](docs/tools/WORKBENCH.md) |
| [Troubleshooting](docs/TROUBLESHOOTING.md) | Tools: [simulators](docs/tools/SIMULATORS.md), [console](docs/tools/CONSOLE.md), [headset](docs/tools/QUEST.md), [measuring](docs/tools/MEASURE.md) |
| [Changelog](CHANGELOG.md) and [history](docs/HISTORY.md) | [Contributing](CONTRIBUTING.md) |
| [Roadmap and limits](docs/ROADMAP.md) | [Security](SECURITY.md) |

## Build

Only for who wants to change it: the ready files are in [Releases](https://github.com/bps2414/othervisor-releases/releases).
The PS5 parts build on Linux or WSL with the PS5 payload SDK; the headset app builds on Windows, Linux or macOS with the
Android SDK. [Building](docs/BUILDING.md) says how to prepare each one.

```sh
python3 ps5/libraries/build.py
python3 ps5/service/build.py
uv run --no-project python quest/build.py
```

Everything ends up in `dist/`.

## Questions

<details>
<summary><b>Does it work with my game?</b></summary>
<br>

Three games ran in VR, one of them barely tried: see [games](docs/GAMES.md). Others are unknown.

</details>

<details>
<summary><b>Can a game be harmed?</b></summary>
<br>

Game files are not changed. The libraries are replaced only in memory, through ShadowMount+, and `uninstall` removes them.

</details>

<details>
<summary><b>Is it safe for the console?</b></summary>
<br>

It is homebrew on a modified console: no promise can be made. See [security](SECURITY.md).

</details>

<details>
<summary><b>Does it need the internet?</b></summary>
<br>

Not to play: everything stays on your network. The PS5 asks GitHub now and then whether there is a new version, and
downloads it only when you say so.

</details>

<details>
<summary><b>What about Meta Quest 3, 3S or Pro?</b></summary>
<br>

Nobody has tested them yet. The headset app uses OpenXR and declares support for Quest 2, 3, 3S and Pro, so they may
work (controller models may look wrong). Only Meta Quest 2 has been tested so far; [reports](https://github.com/bps2414/othervisor/issues/new?template=report.md)
are welcome.

</details>

<details>
<summary><b>How is it different from PS Remote Play or Chiaki?</b></summary>
<br>

Remote Play and Chiaki stream only the flat 2D TV screen. Othervisor replaces the PS VR2 (PSVR2) libraries in memory so
PS5 VR games run in stereoscopic 6DoF VR, encodes both eyes on the console in H.264 or H.265, and sends head, hand and
Sense controller inputs back over your network with no PC.

</details>

<details>
<summary><b>What about PC VR headsets?</b></summary>
<br>

Not supported. The protocol does not depend on the Quest, but only the Quest app exists.

</details>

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
