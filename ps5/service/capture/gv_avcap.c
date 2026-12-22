/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 theghostonline
 *
 * A plain C face for gv_avcap.h (C11 atomics, static functions), for the C++
 * capture encoder (backend/frame_encoder_avcap2.cpp). One capture at a time.
 *
 * Othervisor: copied from remote/ps5 of Ghost VR, without the test file capture-test.ini. */
#include "gv_avcap.h"
#include "gv_avcap_api.h"

#include <stdarg.h>

static avc_t cap;
static int open_ok;
static gv_avcap_log_fn log_fn;

static void forward_log(const char *fmt, ...)
{
    if (!log_fn)
        return;
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    log_fn(line);
}

int gv_avcap_open(const gv_avcap_config *c, gv_avcap_log_fn log)
{
    log_fn = log;
    if (open_ok)
        return 0;
    if (avc_load(forward_log) != 0)
        return -1;
    avc_no_ui = c->no_system_ui ? 1 : 0;
    avc_cfg_t cfg = {.res = c->res, .fps = c->fps, .hevc = c->hevc, .kbps = c->kbps, .audio = c->audio};
    int r = avc_open(&cap, &cfg);
    if (r) {
        forward_log("avcap: open failed at %s rc=%#x", cap.failed_step ? cap.failed_step : "?", (unsigned)r);
        return r;
    }
    if (cap.audio && cap.audio_aac)
        forward_log("avcap: audio is AAC only, not sent to the headset");
    open_ok = 1;
    return 0;
}

int gv_avcap_taken(void)
{
    return !open_ok && cap.failed_step && !strcmp(cap.failed_step, "resource");
}

int gv_avcap_opened(uint32_t *width, uint32_t *height)
{
    if (!open_ok)
        return 0;
    *width = (uint32_t)cap.width;
    *height = (uint32_t)cap.height;
    return cap.cfg.res;
}

const uint8_t *gv_avcap_params(size_t *len)
{
    *len = open_ok ? cap.params_len : 0;
    return cap.params;
}

int gv_avcap_read_video(uint8_t *dst, size_t cap_bytes, int *key, uint64_t *age_us, uint32_t *width, uint32_t *height)
{
    if (!open_ok)
        return -1;
    avc_frame_t f;
    memset(&f, 0, sizeof f);
    int r = avc_read_video(&cap, dst, cap_bytes, &f);
    if (r > 0) {
        *key = f.key;
        *age_us = f.age_us;
        *width = f.width;
        *height = f.height;
    }
    return r;
}

int gv_avcap_read_pcm(float *dst, size_t frames_cap)
{
    if (!open_ok || !cap.audio || cap.audio_aac)
        return 0;
    uint64_t pts;
    int r = avc_read_audio(&cap, (uint8_t *)dst, frames_cap * 2 * sizeof(float), &pts);
    return r > 0 ? r / (int)(2 * sizeof(float)) : r;
}

int gv_avcap_request_key(void)
{
    return open_ok ? avc_request_key(&cap) : -1;
}

void gv_avcap_close(void)
{
    if (!open_ok)
        return;
    avc_close(&cap);
    open_ok = 0;
}
