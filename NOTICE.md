# Credits and third-party material

Othervisor is licensed under the **GNU General Public License, version 3 or later** ([LICENSE](LICENSE)).
Nothing under a GPL-2.0-only license is included.

No file in this repository or in its releases comes from Sony, Meta or a game studio: no firmware, system
library, SDK, key, executable, memory dump, artwork or logo. The fake PS5 libraries are written from scratch
and only share the **names and identifiers** of the functions a game imports.

## Code taken or adapted from other projects

| From | License | What is used here |
|---|---|---|
| [ampr_emu](https://github.com/drakmor/ampr_emu) by drakmor | GPL-3.0 | `ps5/link/make_fself.py`, `ps5/link/prx.script` and `ps5/link/crt/` are copies (`make_fself.py` is by John Törnblom, from [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk), GPL-3.0-or-later). The way a module is linked (SCE metadata, the `.hash` by full name, the unsigned SELF container) comes from the same project and is generalised in `ps5/libraries/build.py`. |
| [Ghost VR](https://github.com/theghostonline1/Ghost-VR), © theghostonline | GPL-3.0-or-later | `ps5/service/capture/` (PS5 screen capture and hardware encoder) is copied from its `remote/ps5`. The layout of the lens distortion table was learned from its `warp.h`. |
| [OmniPad-PS5](https://github.com/diegobarbosaa/OmniPad-PS5) by diegobarbosaa | GPL-3.0 | The order of calls and the data format of the virtual controller in `ps5/service/controller.c`. |
| [ps5-encoder](https://github.com/jpsantosbembe/ps5-encoder) by jpsantosbembe | Public domain (Unlicense) | Structures, call order and limits of the video encoder, and the colors its 10-bit video announces, in `ps5/libraries/stream_venc.c`. |

## Data

`ps5/link/exports.tsv` lists, for the three VR libraries, the export identifiers (NIDs) and the function names
where they are known. It is taken from the data-only inventory
[PS5-13.60-Function-Stub-Library](https://github.com/xdCloudy/PS5-13.60-Function-Stub-Library) (commit
`955de0aa`), which contains no code and no firmware. That repository states no license; only interface names
and identifiers are used, so that games can find the functions they ask for. Every name is checked against
its identifier when the libraries are built.

## Facts learned from other projects, without their code

The sizes and field positions of a few structures games exchange with these libraries were first read from
public discussions, among them [AnyPS5 issue 7649](https://github.com/boykopovar/AnyPS5/issues/7649). AnyPS5 is
GPL-2.0: no code of it is used.

The idea of replacing one system library per game, through the global fake-library folder of
[ShadowMount+](https://github.com/drakmor/ShadowMountPlus), is the one
[BackPork](https://github.com/BestPig/BackPork) introduced. Neither is included.

## Shipped inside the builds

| Component | License | Where |
|---|---|---|
| [Khronos OpenXR loader](https://github.com/KhronosGroup/OpenXR-SDK) 1.1.65, prebuilt | Apache-2.0 ([text](licenses/Apache-2.0.txt)) | inside `Othervisor.apk` |
| Android NDK: `android_native_app_glue` and the LLVM C++ runtime, statically linked | Apache-2.0, with the [LLVM exception](licenses/LLVM-exception.txt) | inside `Othervisor.apk` |
| [Onest](https://github.com/simpals/onest) typeface, © 2021 The Onest Project Authors | SIL OFL 1.1 ([text](brand/Onest-OFL.txt)) | app, PS5 page and the letters drawn on the TV |
| [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) 3.6.8, compiled without changes | Apache-2.0 or GPL-2.0-or-later, used here under Apache-2.0 ([text](licenses/Apache-2.0.txt)) | inside `othervisor.elf` |
| [Certificate authorities of Mozilla](https://curl.se/docs/caextract.html), as extracted by curl | MPL-2.0 | inside `othervisor.elf` |
| Startup code and headers of [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) | GPL-3.0-or-later | `othervisor.elf` and the `.sprx` files |

## Names

"PlayStation", "PS5", "PS VR2" and "DualSense" are trademarks of Sony Interactive Entertainment. "Meta" and
"Quest" are trademarks of Meta Platforms. Game names belong to their publishers. They are used here only to
say what Othervisor works with. Othervisor is an independent project, not affiliated with or endorsed by any
of them.
