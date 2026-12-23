# Headsets and firmware

[Português](HEADSETS.pt-BR.md)

Othervisor was made with one PS5 and one headset. What happens with yours is worth knowing, **also when everything
works**: without those reports nobody can tell which combinations are fine.

## Tried so far

| Headset | State |
|---|---|
| Meta Quest 2 | works; it is the one used to make Othervisor |
| Meta Quest 3, 3S and Pro | nobody tried yet; the app says it supports them, and may show the wrong drawings of the controllers |
| Meta Quest (first) | nobody tried yet |
| Others with Android and OpenXR, such as Pico | the app was not adapted: see [another headset](#another-headset) |

| Console firmware | State |
|---|---|
| 13.60 | works |
| Any other | nobody tried yet |

The games are in [GAMES.md](GAMES.md).

## Tell what happened

[Open a report](https://github.com/bps2414/othervisor/issues/new?template=report.md), in English or Portuguese, with
the headset, the firmware, the game and what you saw. "It worked, I played for 20 minutes" is a good report. If
something went wrong, add what **Copy report** on the Othervisor page gives right after it happens: it leaves out network
addresses and headset names, so write the model yourself.

Most useful now:

- any Quest other than the 2: does it connect, do both hands and all the buttons work, is the picture sharp;
- any firmware other than 13.60: does the game enter VR, is there a picture on the TV;
- sessions of 30 minutes or more: heat, battery, anything that got worse;
- games that are not in the list, even if they do not start.

## Another headset

The PS5 side does not know which headset is there: it speaks the [protocol](PROTOCOL.md), over UDP. There are two ways.

**Adapt the app in `quest/`**, for a headset with Android and OpenXR. It is C++ with OpenGL ES and the loader of
Khronos. What to look at:

| Where | What |
|---|---|
| `quest/src/main.cpp`, interaction profiles | buttons are only bound for the Touch controllers (`oculus/touch_controller`); add the profile of the other controllers, and its extension if it needs one |
| `quest/src/main.cpp`, extensions | three are required: Android instance, OpenGL ES and time conversion. The refresh rate, sharpening, curved screen and performance ones are used only when present |
| `quest/src/draw.cpp` | extra frames need `GL_QCOM_motion_estimation`, of Snapdragon chips |
| `quest/src/checkup.cpp` | the data per second the test stops at was measured on the decoder of a Quest 2 |
| `quest/AndroidManifest.xml` | the categories and supported devices of Meta; other systems may ask for their own |
| `othervisor.py`, `quests()` | the installer only accepts a Quest; until that changes, install the app with `adb install` |

**Write another client**, for a headset connected to a PC, for example. [PROTOCOL.md](PROTOCOL.md) describes the packets,
[`protocol/stream_proto.h`](../protocol/stream_proto.h) is the source of truth, and
[`tools/simulators/fake_headset.py`](../tools/simulators/fake_headset.py) is a small client in Python that connects and
receives the picture. `fake_ps5.py`, beside it, stands in for the console, so a client can start without one.

Open an issue before a big change, so two people do not do the same. The rules are in [CONTRIBUTING.md](../CONTRIBUTING.md).
