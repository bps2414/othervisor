#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# What a fresh Ubuntu 24.04 runner needs, and only what it does not have yet:
#   ci_setup.sh [tests] [network] [ps5] [quest]
# clang 18, ffmpeg for the network tests, the open PS5 payload SDK (pinned version and hash), the Android NDK.
# On your own machine see docs/BUILDING.md.
set -euo pipefail

SDK_VERSION=0.43
SDK_SHA256=a9cc9929f21b2b2c5d5b309f3bab4997067c45281c0622cf4838b1aecba66fcb
NDK_VERSION=28.2.13676358

packages=()
[ -x /usr/lib/llvm-18/bin/ld.lld ] && [ -x /usr/lib/llvm-18/bin/llvm-objcopy ] && command -v clang-18 > /dev/null ||
    packages+=(clang-18 llvm-18 lld-18)
for part in "$@"; do
    [ "$part" != network ] || command -v ffmpeg > /dev/null || packages+=(ffmpeg)
done
if [ ${#packages[@]} != 0 ]; then
    sudo apt-get update -qq
    sudo apt-get install -y -qq --no-install-recommends "${packages[@]}"
fi

for part in "$@"; do
    case "$part" in
    tests | network) # each test uses a network namespace of its own
        sudo sysctl -w kernel.apparmor_restrict_unprivileged_userns=0
        ;;
    ps5)
        kept=build/downloads/ps5-payload-sdk-$SDK_VERSION.zip # kept between runs, checked every time
        mkdir -p build/downloads
        [ -e "$kept" ] || curl -fsSL --retry 5 --retry-all-errors --retry-delay 10 -o "$kept" \
            "https://github.com/ps5-payload-dev/sdk/releases/download/v$SDK_VERSION/ps5-payload-sdk.zip"
        echo "$SDK_SHA256  $kept" | sha256sum -c -
        unzip -q "$kept" -d /tmp/sdk
        mv /tmp/sdk/ps5-payload-sdk "$HOME/ps5-payload-sdk-$SDK_VERSION"
        ;;
    quest)
        [ -d "$ANDROID_HOME/ndk/$NDK_VERSION" ] ||
            "$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager" "ndk;$NDK_VERSION" < <(yes) > /dev/null
        ;;
    esac
done
