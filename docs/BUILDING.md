# Building

Run everything from the repository root. The results go to `dist/`.

Only what changed is compiled again: each object is kept by the content of what made it, in `~/.cache/othervisor` (`build/cache` on
Windows, or where `OTHERVISOR_CACHE` says), so changing branches and back costs nothing. The function names of each build stay in `build/symbols/`, to read crashes
with `othervisor.py explain`. `python othervisor.py build` runs all three builds, and [tools/WORKBENCH.md](tools/WORKBENCH.md) has the rest.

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

`quest/build.py --desktop OUTPUT` builds the same app for a window on Linux, with `clang-18` and nothing of Android;
`othervisor.py pc` does it by itself.

The number of the version is in the file `VERSION`. The headset app has its own in `quest/VERSION`: raise it, to
the number in `VERSION`, only when something in the app changed. That is what makes headsets ask for an update.

## Signing

| | |
|---|---|
| Nothing set | a key is made once in `signing/` (ignored by git) and used from then on |
| `OTHERVISOR_KEY` | path of your keystore (alias `othervisor`) |
| `OTHERVISOR_KEY_PASSWORD` | its password; or a file next to it with the extension `.password` |

Keep your key: an app signed with another one does not replace the installed app.

## Signing the updates

The PS5 service only takes a list of a version signed with one of the two keys in
`ps5/service/update_keys.pub` (the main one first, then the reserve), so the build needs that file. A fork puts
its own two keys there:

```sh
openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:prime256v1 -out update-main.pem
openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:prime256v1 -out update-reserve.pem
openssl pkey -in update-main.pem -pubout > ps5/service/update_keys.pub
openssl pkey -in update-reserve.pem -pubout >> ps5/service/update_keys.pub
```

Keep the `.pem` files outside the repository, and the reserve one offline. The main one goes to the repository
secret `OTHERVISOR_UPDATE_KEY_PEM`. If it is lost or leaks, sign the next version with the reserve and change
the keys in that version. With both lost, the consoles have to be installed again from a computer.

`tools/update_test.py` tries the updater on a console with keys and a server made for the test, without
publishing anything; `--help` has the steps.

## Package

```sh
uv run --no-project python tools/package.py --version 0.4.0 --key PATH/update-main.pem
python3 tools/privacy_scan.py dist
```

`dist/release/` gets each file, a zip with the installer, `SHA256SUMS.txt`, and `update.txt`, which the PS5
reads to update itself and is signed with `--key` (or `OTHERVISOR_UPDATE_KEY`, the path of the key). Without a
key there is no `update.txt`.

## GitHub Actions

- `.github/workflows/ci.yml` runs on every push and pull request, with a throwaway key and no secrets. The tests and the
  builds go side by side, in parts, with what they download and compile kept from one run to the next. A change of only
  texts gets the translations and the privacy scan, and no builds. **Passed** is the one to require.
- `.github/workflows/pages.yml` publishes the page of `site/` when it, `brand/` or `locales/` change on `main`.
- `.github/workflows/release.yml` runs only on a tag `v*`, does not repeat the tests that passed on that same commit, signs with the repository secrets
  `OTHERVISOR_KEYSTORE_BASE64`, `OTHERVISOR_KEY_PASSWORD` and `OTHERVISOR_UPDATE_KEY_PEM`, and publishes the
  release (a pre-release for 0.x), with the text of `.github/release-notes.md`. It fails without the update key,
  or if the key is not one of the two the service trusts. The `copy.yml` workflow of
  [othervisor-releases](https://github.com/bps2414/othervisor-releases) is then run by hand with the tag: that
  is where the PS5 looks for updates.
