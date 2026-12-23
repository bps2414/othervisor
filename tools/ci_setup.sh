#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# What a fresh Ubuntu 24.04 runner needs to build: clang 18, the open PS5 payload SDK (pinned version and
# hash) and the Android NDK. Used by the workflows; on your own machine see docs/BUILDING.md.
set -euo pipefail

SDK_VERSION=0.43
SDK_SHA256=a9cc9929f21b2b2c5d5b309f3bab4997067c45281c0622cf4838b1aecba66fcb
NDK_VERSION=28.2.13676358

sudo apt-get update -qq
sudo apt-get install -y -qq clang-18 llvm-18 lld-18

curl -fsSL --retry 5 --retry-all-errors --retry-delay 10 -o /tmp/sdk.zip \
    "https://github.com/ps5-payload-dev/sdk/releases/download/v$SDK_VERSION/ps5-payload-sdk.zip"
echo "$SDK_SHA256  /tmp/sdk.zip" | sha256sum -c -
unzip -q /tmp/sdk.zip -d /tmp/sdk
mv /tmp/sdk/ps5-payload-sdk "$HOME/ps5-payload-sdk-$SDK_VERSION"

"$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager" "ndk;$NDK_VERSION" < <(yes) > /dev/null
