# Building

Run everything from the repository root. The results go to `dist/`.

## PS5 libraries and service

Linux x86-64 (tested on Ubuntu 24.04, also under WSL):

```sh
sudo apt-get install -y clang-18 llvm-18 lld-18 curl unzip python3
curl -fLO https://github.com/ps5-payload-dev/sdk/releases/download/v0.43/ps5-payload-sdk.zip
echo "a9cc9929f21b2b2c5d5b309f3bab4997067c45281c0622cf4838b1aecba66fcb  ps5-payload-sdk.zip" | sha256sum -c
unzip -q ps5-payload-sdk.zip && mv ps5-payload-sdk ~/ps5-payload-sdk-0.43

python3 ps5/libraries/build.py
python3 ps5/service/build.py
```

`OTHERVISOR_SDK` points elsewhere if the SDK is not at `~/ps5-payload-sdk-0.43`.

Results: `libSceHmd2.sprx`, `libSceVrTracker2.sprx`, `libSceVrSetupDialog.sprx`, `libOthervisorStream.sprx` and
`othervisor.elf`.

`build.py --check MODULE` lists how many of the VR functions imported by a decrypted module of yours the
libraries answer.

`ps5/service/build.py --host OUTPUT FOLDER` builds the service for Linux, with its files in `FOLDER`, to work on
the web page without a console.

## Headset app

Needs [uv](https://docs.astral.sh/uv/), a JDK 17 (`JAVA_HOME`) and the Android SDK (`ANDROID_HOME`) with
`ndk;28.*`, any recent `build-tools` and `platforms`.

```sh
uv run --no-project python quest/build.py
```

The Khronos OpenXR loader is downloaded from Maven Central on the first build and checked against a pinned
SHA-256. `OTHERVISOR_OPENXR` can point to an already unpacked copy. The PS5 service gets Mbed TLS and the certificate
authorities of Mozilla the same way, into `build/`.

The number of the version is in the file `VERSION`. The headset app has its own in `quest/VERSION`: raise it, to
the number in `VERSION`, only when something in the app changed. That is what makes headsets ask for an update.

## Signing

| | |
|---|---|
| Nothing set | a key is made once in `signing/` (ignored by git) and used from then on |
| `OTHERVISOR_KEY` | path of your keystore (alias `othervisor`) |
| `OTHERVISOR_KEY_PASSWORD` | its password; or a file next to it with the extension `.password` |

Keep your key: an app signed with another one does not replace the installed app.

## Package

```sh
uv run --no-project python tools/package.py --version 0.2.1
python3 tools/privacy_scan.py dist
```

`dist/release/` gets each file, a zip with the installer, `SHA256SUMS.txt`, and `update.txt`, which the PS5
reads to update itself.

## GitHub Actions

- `.github/workflows/ci.yml` runs the tests and all builds on every push and pull request, with a throwaway key
  and no secrets.
- `.github/workflows/release.yml` runs only on a tag `v*`, signs with the repository secrets
  `OTHERVISOR_KEYSTORE_BASE64` and `OTHERVISOR_KEY_PASSWORD`, and publishes the release (a pre-release for 0.x),
  with the text of `.github/release-notes.md`. The workflow of
  [othervisor-releases](https://github.com/bps2414/othervisor-releases) then copies it there: that is where the PS5
  looks for updates.
