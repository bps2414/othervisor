// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <android/log.h>
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "Othervisor", __VA_ARGS__)
