/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 theghostonline
 *
 * gv_avcap.h: the console's own screen capture and hardware encoder, for the
 * WiVRn remote backend inside a Ghost VR title. Copied from Ghost Stream's
 * ps5stream/payload/ps5s_avcap.h (same authors, 1.0.1) and changed to run in
 * a title instead of a payload: no kernel R/W helpers (firmware version from
 * sceKernelGetSystemSwVersion; HEVC's encoder memory functions, found by NID
 * there, are looked up by dlsym and HEVC is refused without them), and the
 * capture can leave the system UI out (avc_no_ui: sources 1/5/7).
 *
 * libSceAvcap2 is the client side of SceAvCapture, the service Remote Play and
 * Share use. It captures the composited screen (home menu and games), encodes it
 * on the console's video encoder and hands back finished H.264/HEVC access units
 * plus the system audio mix. A payload reaches it with dlopen; the only grant it
 * needs is a running ResourceArbitrator profile (180 up to 1080p, 182 above).
 *
 * While PS VR2 is in use it captures what the TV shows (avc_source_for_mode).
 *
 * Flow: load -> RA "RUNNING" -> Initialize -> GetVideoOutMode -> OpenVideo(record)
 * -> GetNonVclNalUnitStream (parameter sets) -> Start -> ReadVideo (nonblocking)
 * ... -> Stop -> Close -> RA "STOP" -> Terminate.
 *
 * The OpenVideo record is a tree of size-prefixed blocks. Its layout moves with
 * the firmware: on 13.40 to 13.60 the encoder block at 0xb8 is 8 bytes longer and
 * everything from 0x198 on moves by 8. Layout and field meanings were checked on
 * our 13.60 console; see docs/AVCAP2.md of Ghost VR.
 */
#ifndef PS5S_AVCAP_H
#define PS5S_AVCAP_H

#include <dlfcn.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "gv_avcap_api.h" /* gv_avcap_res_size, gv_avcap_kbps_below */

extern int sceKernelGetSystemSwVersion(void *info);

#define AVC_ERR_INVALID  ((int)0x81950001)
#define AVC_ERR_EMPTY    ((int)0x81950002)
#define AVC_ERR_OVERRUN  ((int)0x81950004)
#define AVC_ERR_RESOURCE ((int)0x81950008)

#define AVC_RES_720P  3
#define AVC_RES_1080P 4
#define AVC_RES_1440P 5
#define AVC_RES_2160P 6

#define AVC_RA_SMALL 0xb4  /* 180: capture up to 1080p */
#define AVC_RA_LARGE 0xb6  /* 182: 1440p and 4K */

#define AVC_CLOCK_HZ 240000ull  /* the service's media clock */

typedef void (*avc_log_fn)(const char *fmt, ...);

typedef struct {
  int res;          /* AVC_RES_* */
  int fps;          /* 30 or 60 */
  int hevc;         /* 0 = H.264, 1 = HEVC */
  uint32_t kbps;    /* average bitrate */
  int audio;        /* 1 = open the system audio mix too */
} avc_cfg_t;

typedef struct {
  avc_cfg_t cfg;
  void *video, *audio;
  int audio_aac;               /* 1 = AAC packets, 0 = float PCM */
  int started, audio_started;
  int resource;
  int width, height;
  int out_mode;                /* video out mode the session was opened for */
  int asked_res;               /* the size the caller asked for; cfg.res is the one that opened */
  uint8_t params[512];        /* Annex-B parameter sets (HEVC: VPS SPS PPS) */
  size_t params_len;
  uint8_t mem_a[0x20], mem_b[0x20];
  int has_mem;
  /* clock: first native stamps and the TSC-derived anchor they map to */
  int vclock, aclock;
  uint64_t v0, a0, vanchor, aanchor;
  uint32_t open_rc, start_rc, last_step_rc;
  const char *failed_step;
  int shift;                   /* the record layout the open used (avc_shift_for) */
} avc_t;

/* ---- library binding -------------------------------------------------------- */

static struct {
  int loaded;
  uint32_t av_handle;
  int (*Initialize)(void);
  int (*Terminate)(void);
  int (*OpenVideo)(void **, const void *, int);
  int (*OpenAudio)(void **, const void *, uint8_t);
  int (*Start)(void *);
  int (*Stop)(void *);
  int (*Close)(void *);
  int (*ReadVideo)(void *, void *, uint64_t, void *, int);
  int (*ReadVideo2)(void *, void *, uint64_t, void *, int);
  int (*ReadAudio)(void *, void *, uint64_t, void *, int);
  int (*GetVideoOutMode)(int *);
  int (*GetParams)(void *, void *);
  int (*RequestKeyFrame)(void *);
  int (*ReserveMemory)(const void *, void *, void *);  /* NID yN0w4tWivqs */
  int (*FreeMemory)(void *, void *);                    /* NID 96UQhNnBlxc */
  int (*RaSetCallback)(int, void (*)(int, int, void *), void *);
  int (*RaIsExecutable)(int, const char *);
  int (*RaChangeState)(int, const char *, void *, int);
  uint64_t (*ReadTsc)(void);
  uint64_t (*TscFrequency)(void);
  int ra_registered;            /* bit 0: 180, bit 1: 182 (kept for the process) */
  int ra_owned;                 /* resource we hold RUNNING, 0 = none */
  atomic_int ra_waiting;        /* resource we wait on */
  atomic_int ra_want_running;
  atomic_int ra_result;         /* 0 pending, 1 ok, -1 refused */
  int initialized;
  avc_log_fn log;
} g_avc;

#define AVC_LOG(...) do { if (g_avc.log) g_avc.log(__VA_ARGS__); } while (0)

static void avc_put32(uint8_t *p, size_t at, uint32_t v) { memcpy(p + at, &v, 4); }
static void avc_put64(uint8_t *p, size_t at, uint64_t v) { memcpy(p + at, &v, 8); }
static uint32_t avc_get32(const uint8_t *p, size_t at) { uint32_t v; memcpy(&v, p + at, 4); return v; }
static uint64_t avc_get64(const uint8_t *p, size_t at) { uint64_t v; memcpy(&v, p + at, 8); return v; }

static void *avc_sym(void *lib, const char *name) {
  void *p = dlsym(lib, name);
  if (!p) AVC_LOG("avcap: %s missing", name);
  return p;
}

static int avc_load(avc_log_fn log) {
  g_avc.log = log;
  if (g_avc.loaded) return 0;
  /* Avcap2 imports Ipmi: load it first. */
  void *ipmi = dlopen("libSceIpmi.sprx", RTLD_NOW | RTLD_GLOBAL);
  void *av = dlopen("libSceAvcap2.sprx", RTLD_NOW | RTLD_GLOBAL);
  void *ra = dlopen("libSceResourceArbitrator.sprx", RTLD_NOW | RTLD_GLOBAL);
  void *kern = dlopen("libkernel.sprx", RTLD_NOW | RTLD_GLOBAL);
  if (!ipmi || !av || !ra || !kern) {
    AVC_LOG("avcap: load ipmi=%p avcap2=%p ra=%p kernel=%p", ipmi, av, ra, kern);
    return -1;
  }
  g_avc.Initialize = avc_sym(av, "sceAvcap2Initialize");
  g_avc.Terminate = avc_sym(av, "sceAvcap2Terminate");
  g_avc.OpenVideo = avc_sym(av, "sceAvcap2OpenVideo");
  g_avc.OpenAudio = avc_sym(av, "sceAvcap2OpenAudio");
  g_avc.Start = avc_sym(av, "sceAvcap2Start");
  g_avc.Stop = avc_sym(av, "sceAvcap2Stop");
  g_avc.Close = avc_sym(av, "sceAvcap2Close");
  g_avc.ReadVideo = avc_sym(av, "sceAvcap2ReadVideo");
  g_avc.ReadVideo2 = avc_sym(av, "sceAvcap2ReadVideo2");
  g_avc.ReadAudio = avc_sym(av, "sceAvcap2ReadAudio");
  g_avc.GetVideoOutMode = avc_sym(av, "sceAvcap2GetVideoOutMode");
  g_avc.GetParams = avc_sym(av, "sceAvcap2GetNonVclNalUnitStream");
  g_avc.RequestKeyFrame = avc_sym(av, "sceAvcap2RequestKeyFrame");
  g_avc.RaSetCallback = avc_sym(ra, "sceResourceArbitratorSetCallback");
  g_avc.RaIsExecutable = avc_sym(ra, "sceResourceArbitratorIsExecutable");
  g_avc.RaChangeState = avc_sym(ra, "sceResourceArbitratorChangeState");
  g_avc.ReadTsc = avc_sym(kern, "sceKernelReadTsc");
  g_avc.TscFrequency = avc_sym(kern, "sceKernelGetTscFrequency");
  /* NID-only in the library: a title has no kernel resolver, so HEVC needs these by name */
  g_avc.ReserveMemory = dlsym(av, "sceAvcap2ReserveMemory");
  g_avc.FreeMemory = dlsym(av, "sceAvcap2FreeMemory");
  if (!g_avc.Initialize || !g_avc.Terminate || !g_avc.OpenVideo || !g_avc.Start || !g_avc.Stop ||
      !g_avc.Close || !g_avc.ReadVideo || !g_avc.GetVideoOutMode || !g_avc.GetParams ||
      !g_avc.RaSetCallback || !g_avc.RaIsExecutable || !g_avc.RaChangeState)
    return -1;
  g_avc.loaded = 1;
  return 0;
}

/* ---- ResourceArbitrator ------------------------------------------------------ */

/* Completion: success byte at +0, state count at +4, up to five 32-byte state
 * names from +0x18. Match resource AND state, so a late RUNNING can't end a STOP. */
static void avc_ra_callback(int resource, int event, void *info) {
  if (event != 1 || !info || resource != atomic_load(&g_avc.ra_waiting)) return;
  const uint8_t *r = info;
  uint32_t count = avc_get32(r, 4);
  if (count > 5) return;
  const char *want = atomic_load(&g_avc.ra_want_running) ? "RUNNING" : "STOP";
  for (uint32_t i = 0; i < count; i++)
    if (!strncmp((const char *)r + 0x18 + i * 0x20, want, 0x20)) {
      atomic_store(&g_avc.ra_result, r[0] == 1 ? 1 : -1);
      return;
    }
}

static int avc_ra_wait(void) {
  for (int i = 0; i < 3000; i++) {  /* a 4K grant renegotiates other media: up to 15 s */
    int r = atomic_load(&g_avc.ra_result);
    if (r) return r > 0 ? 0 : AVC_ERR_RESOURCE;
    usleep(5000);
  }
  return AVC_ERR_RESOURCE;
}

static int avc_ra_release(void) {
  if (!g_avc.ra_owned) return 0;
  int res = g_avc.ra_owned;
  atomic_store(&g_avc.ra_waiting, res);
  atomic_store(&g_avc.ra_want_running, 0);
  atomic_store(&g_avc.ra_result, 0);
  int r = g_avc.RaChangeState(res, "STOP", NULL, getpid());
  if (r >= 0) r = avc_ra_wait();
  AVC_LOG("avcap: RA %#x STOP rc=%#x", res, r);
  if (r >= 0) g_avc.ra_owned = 0;
  return r;
}

static int avc_ra_acquire(int res) {
  if (g_avc.ra_owned == res) return 0;
  if (g_avc.ra_owned && avc_ra_release() < 0) return AVC_ERR_RESOURCE;
  int bit = res == AVC_RA_LARGE ? 2 : 1;
  atomic_store(&g_avc.ra_waiting, res);
  if (!(g_avc.ra_registered & bit)) {
    /* Register once per process: clear/register cycles can block in the firmware. */
    int r = g_avc.RaSetCallback(res, avc_ra_callback, NULL);
    if (r < 0) { AVC_LOG("avcap: RA %#x SetCallback rc=%#x", res, r); return r; }
    g_avc.ra_registered |= bit;
  }
  int r = g_avc.RaIsExecutable(res, "RUNNING");
  if (r != 1) { AVC_LOG("avcap: RA %#x IsExecutable=%d", res, r); return r < 0 ? r : AVC_ERR_RESOURCE; }
  atomic_store(&g_avc.ra_want_running, 1);
  atomic_store(&g_avc.ra_result, 0);
  r = g_avc.RaChangeState(res, "RUNNING", NULL, getpid());
  if (r < 0) { AVC_LOG("avcap: RA %#x RUNNING request rc=%#x", res, r); return r; }
  g_avc.ra_owned = res;
  r = avc_ra_wait();
  AVC_LOG("avcap: RA %#x RUNNING rc=%#x", res, r);
  if (r < 0) { avc_ra_release(); return r; }
  return 0;
}

/* ---- the OpenVideo record ---------------------------------------------------- */

#define AVC_RECORD_CAP 0x300

/* The version the system reports, as 0xMMmmpppp. Many consoles report a newer one than they run
 * (10.01 says 12.09, 9.00 says 11.59, 13.60 says 13.59: reports 416-434), so it only stands in
 * when the kernel's own isn't there. */
static uint32_t avc_system_version(void) {
  /* SceKernelSwVersion: size, 0x1c bytes of text, then the version as 0xMMmmpppp */
  uint8_t v[0x28];
  memset(v, 0, sizeof v);
  avc_put64(v, 0, sizeof v);
  return sceKernelGetSystemSwVersion(v) == 0 ? avc_get32(v, 0x24) : 0;
}
#ifdef GV_AVCAP_KERNEL_FW
/* gv-capture.elf is a payload: the payload SDK reads the firmware from the kernel, as gv-tool's does. */
extern uint32_t kernel_get_fw_version(void);
#endif
static int avc_fw_from_kernel; /* 1: avc_fw_version() is the kernel's */
static uint32_t avc_fw_version(void) {
#ifdef GV_AVCAP_KERNEL_FW
  const uint32_t k = kernel_get_fw_version();
  if (k) { avc_fw_from_kernel = 1; return k; }
#endif
  avc_fw_from_kernel = 0;
  return avc_system_version();
}

/* Where the record's fields from 0x198 on sit, relative to 13.00's 0x2e0-byte record. The encoder
 * block at 0xb8 grows with the firmware and everything after it moves with it. Sizes measured on
 * consoles and published by other capture projects (facts only): 9.60 0x2c0 (-0x20), 10.20 and
 * 10.40 0x2c8 (-0x18), 12.40 to 13.00 0x2e0, 13.40 and 13.60 0x2e8 (+8). Below 9.60 the record of
 * 9.60 is a guess; 11.x and 13.01 to 13.39 aren't measured (0). A record of the wrong size gets
 * 0x81950008 (10.01 here, reports 425/426, every size from 4K to 720p) or 0x81950001 at OpenVideo. */
static int avc_shift_for(uint32_t fw) {
  fw &= 0xffff0000u;
  if (!fw) return 0;
  if (fw < 0x10000000u) return -0x20;
  if (fw < 0x11000000u) return -0x18;
  return fw >= 0x13400000u && fw < 0x14000000u ? 8 : 0;
}
static int avc_shift_found = 1000; /* a layout that opened in this process (avc_open's probe); 1000 = none */
static int avc_trying_shift = 1000; /* the layout avc_open's probe asks avc_open_at for; 1000 = the usual */
static int avc_record_shift(void) {
  return avc_shift_found != 1000 ? avc_shift_found : avc_shift_for(avc_fw_version());
}

/* The picture the service captures (record 0x2a4), picked from the video out mode
 * the way the system's own web remote viewer does (NPXS40266, right after its
 * GetVideoOutMode): no VR bit -> 2, the composited screen with the home menu; bit 0
 * -> 6 and bit 1 -> 8, the same picture while a PS VR session holds the output,
 * i.e. what the TV shows. On our 13.60 console the TV alone is 0x13c and PS VR2 in
 * use is 0x13e. (Its other variants, 1/5/7, leave the system UI out.) */
#define AVC_MODE_VR 3
static int avc_no_ui; /* 1: the same pictures without the system UI (1, 5, 7) */
/* Console test only (gv_avcap.c reads /data/ghostvr/remote/capture-test.ini): OpenVideo above this
 * res answers "resource" without asking the service, as a smaller TV's console does. 0 = off. */
static int avc_test_refuse_above;
static int avc_source_for(int output, int no_ui) {
  if (output & 1) return 6 - no_ui;
  if (output & 2) return 8 - no_ui;
  return 2 - no_ui;
}
/* The pictures without the system UI were found in 13.x's web remote viewer; a short record
 * (below 11.00) is only known to open with the composited screen, so it gets that one. */
static int avc_record_source(int output, int shift) {
  return avc_source_for(output, shift < 0 ? 0 : avc_no_ui);
}
static int avc_source_for_mode(int output) { return avc_record_source(output, avc_record_shift()); }

static void avc_build_record(uint8_t *p, const avc_cfg_t *c, int resource, int output, int shift) {
  static const struct { uint16_t at, size; } blocks[] = {
    {0, 0x2e0}, {0x08, 0x28}, {0x30, 0x58}, {0x38, 0x18}, {0x50, 0x10}, {0x88, 0x30},
    {0xb8, 0xe0}, {0xc0, 0x20}, {0xe0, 0x20}, {0x100, 0x20}, {0x120, 0x18},
    {0x1e8, 0xf8}, {0x1f0, 0x28}, {0x218, 0x88}, {0x2a8, 0x10},
  };
  memset(p, 0, AVC_RECORD_CAP);
  for (size_t i = 0; i < sizeof blocks / sizeof blocks[0]; i++) {
    size_t at = blocks[i].at;
    uint64_t size = blocks[i].size;
    /* The short record (below 11.00) has none of 13.00's sub-blocks inside the encoder block. */
    if (shift < 0 && at > 0xb8 && at < 0x198) continue;
    if (at == 0 || at == 0xb8) size += shift;  /* the two blocks that grew */
    avc_put64(p, at >= 0x198 ? at + shift : at, size);
  }
  const uint64_t fps = c->fps >= 60 ? 60 : 30;
  const uint64_t avg = (uint64_t)c->kbps * 1000, peak = avg * (c->hevc ? 110 : 112) / 100;
  avc_put32(p, 0x14, c->hevc && c->res >= AVC_RES_1440P ? 6 : 2);  /* purpose: 2 Remote Play, 6 video chat */
  avc_put32(p, 0x18, (uint32_t)c->res);
  avc_put32(p, 0x1c, fps == 60 ? 1 : 0);
  avc_put32(p, 0x20, 0);                   /* 8 bit */
  avc_put32(p, 0x24, c->hevc ? 1 : 0);
  avc_put32(p, 0x28, (uint32_t)resource);
  avc_put32(p, 0x94, (uint32_t)(fps * 2)); /* periodic IDR, a safety net: viewers ask for one */
  if (shift >= 0) {
    /* Rate fields. In the short record these offsets are other encoder fields (Start refuses), and
     * the encoder keeps its own rate there. */
    avc_put32(p, 0xc8, (uint32_t)avg);
    avc_put32(p, 0xcc, (uint32_t)peak);
    avc_put32(p, 0xd0, (uint32_t)(peak * 1001 / (fps * 1000)));
  }
  avc_put32(p, 0x2a0 + shift, (uint32_t)output);
  avc_put32(p, 0x2a4 + shift, (uint32_t)avc_record_source(output, shift));
  avc_put32(p, 0x2b0 + shift, 1);
  p[0x2b4 + shift] = 1;
  /* Short record: HEVC starts with 0x24 alone (measured on 10.20); Remote Play's set below is 13.x's. */
  if (c->hevc && shift >= 0) {
    /* HEVC starts only with Remote Play's full encoder set; with fewer fields
     * Start answers 0x80c78000. */
    static const uint32_t budgets[] = {0, 0x20000, 0x20000, 0x40000, 0x60000, 0xc0000, 0x100000};
    avc_put32(p, 0x44, 1);
    avc_put32(p, 0x48, 1);
    p[0x58] = 1;
    avc_put32(p, 0x5c, 9);
    avc_put64(p, 0x60, 0x18);
    p[0x68] = 1;
    avc_put32(p, 0x98, 1);
    avc_put32(p, 0xd4, 35);
    avc_put32(p, 0xd8, 0x33);
    p[0x108] = 1;
    avc_put32(p, 0x10c, budgets[c->res >= 0 && c->res < 7 ? c->res : 0]);
    p[0x128] = 1;
    avc_put32(p, 0x12c, 0x19);
    avc_put64(p, 0x188, 0x10);
    p[0x190] = 1;
    avc_put32(p, 0x194, 1);
    memset(p + 0x220 + shift, 0xff, 0x80);
    avc_put64(p, 0x2b8 + shift, 0x10);
    avc_put32(p, 0x2c0 + shift, 1);
    avc_put32(p, 0x2c4 + shift, 0x6e);
  }
}

/* ---- parameter sets -------------------------------------------------------- */

/* GetNonVclNalUnitStream fills 0x1a8 bytes: size, then up to three
 * {u64 length, 128 bytes} slots at 0x10/0x98/0x120. H.264: SPS, PPS without
 * start codes. HEVC: SPS, PPS, VPS with start codes; decoders want VPS first. */
static int avc_fetch_params(avc_t *a) {
  uint8_t nal[0x1a8];
  memset(nal, 0, sizeof nal);
  avc_put64(nal, 0, sizeof nal);
  int r = g_avc.GetParams(a->video, nal);
  if (r) return r;
  const size_t slots[3] = {0x10, 0x98, 0x120};
  const int order_avc[3] = {0, 1, -1}, order_hevc[3] = {2, 0, 1};
  const int *order = a->cfg.hevc ? order_hevc : order_avc;
  size_t n = 0;
  for (int i = 0; i < 3; i++) {
    if (order[i] < 0) continue;
    size_t at = slots[order[i]];
    uint64_t len = avc_get64(nal, at);
    if (!len || len > 0x80) continue;
    const uint8_t *d = nal + at + 8;
    int has_sc = len >= 4 && d[0] == 0 && d[1] == 0 && (d[2] == 1 || (d[2] == 0 && d[3] == 1));
    if (n + len + 4 > sizeof a->params) break;
    if (!has_sc) { memcpy(a->params + n, "\0\0\0\1", 4); n += 4; }
    memcpy(a->params + n, d, len);
    n += len;
  }
  a->params_len = n;
  return n ? 0 : -1;
}

/* ---- open / close ------------------------------------------------------------ */

static int avc_close(avc_t *a);

static uint64_t avc_tsc_now(void) {
  if (!g_avc.ReadTsc || !g_avc.TscFrequency) return 0;
  uint64_t f = g_avc.TscFrequency();
  if (!f) return 0;
  return (uint64_t)((__uint128_t)g_avc.ReadTsc() * AVC_CLOCK_HZ / f);
}

static int avc_open_audio(avc_t *a, int aac) {
  if (!g_avc.OpenAudio || !g_avc.ReadAudio) return -1;
  uint8_t c[0x38];
  memset(c, 0, sizeof c);
  avc_put64(c, 0x00, sizeof c);
  avc_put64(c, 0x08, 0x18);
  avc_put32(c, 0x10, 2);                   /* AudioSecond: this client's own device on the full mix */
  avc_put32(c, 0x14, 2);                   /* Remote Play: the full game mix */
  avc_put32(c, 0x18, aac ? 1 : 0);         /* 1 AAC, 0 float PCM */
  avc_put32(c, 0x1c, (uint32_t)a->resource);
  avc_put64(c, 0x20, 0x10);
  avc_put32(c, 0x28, aac ? 128000 : 0);
  int r = g_avc.OpenAudio(&a->audio, c, 0);
  AVC_LOG("avcap: OpenAudio %s rc=%#x", aac ? "aac" : "pcm", r);
  if (r) { a->audio = NULL; return r; }
  r = g_avc.Start(a->audio);
  AVC_LOG("avcap: audio Start rc=%#x", r);
  if (r) { g_avc.Close(a->audio); a->audio = NULL; return r; }
  a->audio_aac = aac;
  a->audio_started = 1;
  return 0;
}

/* One open at cfg->res; OpenVideo is asked again up to `retries` times while it answers
 * "resource busy" (the output has no settled mode yet while a title starts). */
static int avc_open_at(avc_t *a, const avc_cfg_t *cfg, int retries) {
  memset(a, 0, sizeof *a);
  a->cfg = *cfg;
  int r;
  a->resource = cfg->res >= AVC_RES_1440P ? AVC_RA_LARGE : AVC_RA_SMALL;
#define AVC_STEP(name, expr) do { a->failed_step = name; r = (expr); a->last_step_rc = (uint32_t)r; if (r) goto fail; } while (0)
  AVC_STEP("resource", avc_ra_acquire(a->resource));
  AVC_STEP("initialize", g_avc.Initialize());
  g_avc.initialized = 1;
  int output = 0;
  /* While a title starts the output has no mode for about a second. */
  for (int i = 0; i < 100; i++) {
    AVC_STEP("video out mode", g_avc.GetVideoOutMode(&output));
    if (output) break;
    usleep(20000);
  }
  const int shift = avc_trying_shift != 1000 ? avc_trying_shift : avc_record_shift();
  AVC_LOG("avcap: video out mode %#x source %d", output, avc_record_source(output, shift));
  a->out_mode = output;
  a->shift = shift;
  uint8_t rec[AVC_RECORD_CAP];
  avc_build_record(rec, cfg, a->resource, output, shift);
  if (cfg->hevc && shift >= 0) {
    /* Remote Play reserves the encoder's memory itself for HEVC (memory mode 1). */
    a->failed_step = "encoder memory";
    if (!g_avc.ReserveMemory || !g_avc.FreeMemory) { r = -1; goto fail; }
    uint8_t req[0x90];
    memset(req, 0, sizeof req);
    avc_put64(req, 0, sizeof req);
    memcpy(req + 0x08, rec + 0x08, 0x28);
    memcpy(req + 0x30, rec + 0x30, 0x58);
    avc_put64(rec, 0x198 + shift, 0x50);
    avc_put32(rec, 0x1a0 + shift, 1);
    r = g_avc.ReserveMemory(req, rec + 0x1a8 + shift, rec + 0x1c8 + shift);
    AVC_LOG("avcap: encoder memory rc=%#x", r);
    if (r) goto fail;
    memcpy(a->mem_a, rec + 0x1a8 + shift, 0x20);
    memcpy(a->mem_b, rec + 0x1c8 + shift, 0x20);
    a->has_mem = 1;
  }
  a->failed_step = "OpenVideo";
  for (int i = 0;; i++) {
    r = avc_test_refuse_above && cfg->res > avc_test_refuse_above ? AVC_ERR_RESOURCE : g_avc.OpenVideo(&a->video, rec, 0);
    if (r != AVC_ERR_RESOURCE || i >= retries) break;
    usleep(40000);
    int now = 0;
    if (g_avc.GetVideoOutMode(&now) == 0 && now && now != output) {
      AVC_LOG("avcap: video out mode now %#x source %d", now, avc_record_source(now, shift));
      output = now;
      avc_put32(rec, 0x2a0 + shift, (uint32_t)output);
      avc_put32(rec, 0x2a4 + shift, (uint32_t)avc_record_source(output, shift));
    }
  }
  a->out_mode = output;
  a->open_rc = (uint32_t)r;
  AVC_LOG("avcap: OpenVideo %s res=%d fps=%d %u kbps shift=%d rc=%#x", cfg->hevc ? "hevc" : "h264",
          cfg->res, cfg->fps, cfg->kbps, shift, r);
  if (r) { a->video = NULL; a->last_step_rc = (uint32_t)r; goto fail; }
  AVC_STEP("parameter sets", avc_fetch_params(a));
  r = g_avc.Start(a->video);
  a->start_rc = (uint32_t)r;
  AVC_LOG("avcap: Start rc=%#x", r);
  a->failed_step = "Start";
  a->last_step_rc = (uint32_t)r;
  if (r) goto fail;
  a->started = 1;
  {
    uint32_t w, h;
    gv_avcap_res_size(cfg->res, &w, &h);
    a->width = (int)w;
    a->height = (int)h;
  }
  /* PCM first: the headset plays PCM, and nothing in the console can decode AAC for it (Ghost Stream wants AAC) */
  if (cfg->audio && avc_open_audio(a, 0) != 0) avc_open_audio(a, 1);
  a->failed_step = NULL;
#undef AVC_STEP
  return 0;
fail:
  AVC_LOG("avcap: open failed at %s rc=%#x", a->failed_step ? a->failed_step : "?", (uint32_t)r);
  {
    const char *step = a->failed_step;
    uint32_t rc = a->last_step_rc;
    avc_close(a);
    a->failed_step = step;
    a->last_step_rc = rc;
  }
  return r ? r : -1;
}

/* Opens at the asked size, or the largest smaller one the service takes. A title asks for the
 * TV's size as PS5_Mesa's display reports it, and that display offers 3840x2160 on every TV; a
 * console whose output is smaller refuses the 4K capture at OpenVideo with 0x81950008 however
 * often it is asked (adam 11-14: out mode 0x10, res 6 refused seven times in two minutes, while
 * our 4K TV's 0x13c takes it). Each smaller size is a whole new open with the resource grant for
 * its size (180 up to 1080p, 182 above), at no more than the title's own bitrate for it.
 * a->cfg.res, a->width and a->height are then the capture's; a->asked_res what was asked. */
/* OpenVideo turned the record down: the size (0x81950008, a smaller TV) or the record's layout
 * (0x81950008 / 0x81950001 below 11.00, 0x80c70010 on 13.40 with 13.00's record). */
static int avc_refused_record(const avc_t *a, int r) {
  return a->failed_step && !strcmp(a->failed_step, "OpenVideo") &&
         (r == AVC_ERR_RESOURCE || r == AVC_ERR_INVALID || r == (int)0x80c70010);
}

/* Steps down from cfg->res while OpenVideo refuses the size (see below), and to 1080p when the
 * console won't give out the 4K recorder at all: IsExecutable says 0 for it for as long as
 * something else on the console holds it (reports 594/595, 13.60: refused on every try for 45 s,
 * and the headset sat on its connected screen while the TV showed the game). The recorder for
 * 1080p and below is another resource, so it may still be free. */
static int avc_open_down(avc_t *a, const avc_cfg_t *cfg, avc_cfg_t *c, int retries) {
  int r = avc_open_at(a, c, retries);
  if (r && a->failed_step && !strcmp(a->failed_step, "resource") && c->res > AVC_RES_1080P) {
    const int was = c->res;
    c->res = AVC_RES_1080P;
    c->kbps = gv_avcap_kbps_below(c->res, cfg->kbps);
    AVC_LOG("avcap: the recorder for res %d isn't free (%#x): trying res %d at %u kbps", was, (unsigned)r, c->res, c->kbps);
    r = avc_open_at(a, c, retries);
  }
  while (r == AVC_ERR_RESOURCE && a->failed_step && !strcmp(a->failed_step, "OpenVideo") && c->res > AVC_RES_720P) {
    const int was = c->res;
    c->res--;
    c->kbps = gv_avcap_kbps_below(c->res, cfg->kbps);
    AVC_LOG("avcap: res %d refused at OpenVideo (%#x): trying res %d at %u kbps", was, (unsigned)r, c->res, c->kbps);
    r = avc_open_at(a, c, 5);
  }
  return r;
}

static int avc_open(avc_t *a, const avc_cfg_t *cfg) {
  avc_cfg_t c = *cfg;
  const uint32_t fw = avc_fw_version(), sys = avc_system_version();
  if (avc_shift_found == 1000)
    AVC_LOG("avcap: firmware %x.%02x (%s), system says %x.%02x: record %#x bytes", fw >> 24, (fw >> 16) & 0xff,
            avc_fw_from_kernel ? "kernel" : "system", sys >> 24, (sys >> 16) & 0xff, 0x2e0 + avc_shift_for(fw));
  int r = avc_open_down(a, cfg, &c, 25);
  if (r && avc_shift_found == 1000 && avc_refused_record(a, r)) {
    /* Every size refused with this firmware's layout. The layout may not be the one the firmware
     * uses (a firmware no one has measured, or the system's version standing in for the kernel's):
     * each other known layout gets one open at 1080p (or the asked size below it), which every
     * measured firmware takes; the one that opens is kept for this process. */
    static const int shifts[] = {8, 0, -0x18, -0x20};
    const int tried = avc_record_shift();
    for (size_t i = 0; r && i < sizeof shifts / sizeof shifts[0]; i++) {
      if (shifts[i] == tried) continue;
      avc_cfg_t p = *cfg;
      p.res = cfg->res < AVC_RES_1080P ? cfg->res : AVC_RES_1080P;
      p.kbps = gv_avcap_kbps_below(p.res, cfg->kbps);
      AVC_LOG("avcap: record of %#x bytes refused at every size: trying %#x bytes at res %d", 0x2e0 + tried,
              0x2e0 + shifts[i], p.res);
      avc_trying_shift = shifts[i];
      int pr = avc_open_at(a, &p, 5);
      avc_trying_shift = 1000;
      if (pr) continue;
      avc_shift_found = shifts[i];
      AVC_LOG("avcap: the %#x-byte record opens on this console (firmware %x.%02x); kept", 0x2e0 + shifts[i],
              fw >> 24, (fw >> 16) & 0xff);
      if (p.res == cfg->res) { c = p; r = 0; break; }
      /* Bigger asked: start again from it with the layout that works. */
      avc_close(a);
      c = *cfg;
      r = avc_open_down(a, cfg, &c, 5);
    }
  } else if (!r && avc_shift_found == 1000) {
    avc_shift_found = a->shift;
  }
  a->asked_res = cfg->res;
  if (r == 0 && c.res != cfg->res)
    AVC_LOG("avcap: capture open at res %d (%dx%d), smaller than the asked res %d", c.res, a->width, a->height, cfg->res);
  return r;
}

static int avc_close(avc_t *a) {
  if (a->audio) {
    if (a->audio_started) g_avc.Stop(a->audio);
    g_avc.Close(a->audio);
    a->audio = NULL;
    a->audio_started = 0;
  }
  if (a->video) {
    if (a->started) g_avc.Stop(a->video);
    g_avc.Close(a->video);
    a->video = NULL;
    a->started = 0;
  }
  if (a->has_mem && g_avc.FreeMemory) {
    int r = g_avc.FreeMemory(a->mem_a, a->mem_b);
    AVC_LOG("avcap: free encoder memory rc=%#x", r);
    a->has_mem = 0;
  }
  if (g_avc.ra_owned) avc_ra_release();
  if (g_avc.initialized) {
    g_avc.Terminate();
    g_avc.initialized = 0;
  }
  return 0;
}

/* 1 when PS VR started or stopped holding the output since the session opened, so
 * the session captures the wrong picture and has to be opened again. *now gets the
 * current mode. A mode of 0 (a title starting) or a failed query is no change. */
static int avc_vr_flipped(const avc_t *a, int *now) {
  int m = 0;
  if (!a->video || g_avc.GetVideoOutMode(&m) != 0 || !m) return 0;
  if (now) *now = m;
  return (m & AVC_MODE_VR) != (a->out_mode & AVC_MODE_VR);
}

/* ---- reads --------------------------------------------------------------------- */

typedef struct {
  int key;          /* IDR */
  uint64_t pts_us;  /* on the TSC timeline (same epoch as audio) */
  uint32_t width, height;
  uint32_t frame;   /* encoder's frame counter */
  uint64_t age_us;  /* capture to now, from the frame's TSC capture stamp (0 = unknown) */
} avc_frame_t;

/* How long ago a TSC stamp was, in microseconds (0 if it isn't plausible). */
static uint64_t avc_tsc_age_us(uint64_t stamp) {
  if (!stamp || !g_avc.ReadTsc || !g_avc.TscFrequency) return 0;
  uint64_t f = g_avc.TscFrequency(), now = g_avc.ReadTsc();
  if (!f || now < stamp) return 0;
  uint64_t us = (uint64_t)((__uint128_t)(now - stamp) * 1000000u / f);
  return us < 2000000u ? us : 0;
}

static uint64_t avc_map(uint64_t raw, uint64_t *origin, uint64_t *anchor, int *set, int64_t lead) {
  if (!*set) { *origin = raw; *anchor = (uint64_t)((int64_t)avc_tsc_now() + lead); *set = 1; }
  int64_t d = (int64_t)(raw - *origin);
  int64_t t = (int64_t)*anchor + d;
  if (t < 0) t = 0;
  return (uint64_t)((__uint128_t)(uint64_t)t * 1000000u / AVC_CLOCK_HZ);
}

/* Nonblocking. >0: bytes of one access unit (Annex-B slices, no parameter sets),
 * 0: nothing yet, <0: error (the session is gone). */
static int avc_read_video(avc_t *a, uint8_t *dst, size_t cap, avc_frame_t *f) {
  uint8_t d[0x90];
  memset(d, 0, sizeof d);
  int r;
  if (a->cfg.hevc) {
    avc_put64(d, 0, 0x88);
    r = g_avc.ReadVideo2(a->video, dst, cap, d, 1);
  } else {
    avc_put64(d, 0, 0x70);
    r = g_avc.ReadVideo(a->video, dst, cap, d, 1);
  }
  if (r == AVC_ERR_EMPTY || r == AVC_ERR_OVERRUN) return 0;
  if (r <= 0) return r ? r : 0;
  uint64_t pts;
  if (a->cfg.hevc) {
    f->key = avc_get32(d, 0x2c) == 1;
    f->frame = avc_get32(d, 0x30);
    f->width = avc_get32(d, 0x4c);
    f->height = avc_get32(d, 0x50);
    pts = avc_get64(d, 0x38) * AVC_CLOCK_HZ + avc_get64(d, 0x40) * AVC_CLOCK_HZ / 1000000000ull;
    f->age_us = avc_tsc_age_us(avc_get64(d, 0x58));
  } else {
    f->key = avc_get32(d, 0x1c) == 1;
    f->frame = avc_get32(d, 0x20);
    f->width = avc_get32(d, 0x3c);
    f->height = avc_get32(d, 0x40);
    pts = avc_get64(d, 0x08);
    f->age_us = avc_tsc_age_us(avc_get64(d, 0x48));
  }
  /* The first frame's time is when it was captured, not when it arrived. */
  f->pts_us = avc_map(pts, &a->v0, &a->vanchor, &a->vclock, -(int64_t)(f->age_us * AVC_CLOCK_HZ / 1000000u));
  if (f->width) a->width = (int)f->width;
  if (f->height) a->height = (int)f->height;
  return r;
}

/* Nonblocking. >0: bytes of one audio packet (AAC frame, or 1024 stereo float
 * samples), 0: nothing yet, <0: error. */
static int avc_read_audio(avc_t *a, uint8_t *dst, size_t cap, uint64_t *pts_us) {
  if (!a->audio_started) return 0;
  uint8_t h[0x10];
  memset(h, 0, sizeof h);
  avc_put64(h, 0, sizeof h);
  int r = g_avc.ReadAudio(a->audio, dst, cap, h, 1);
  if (r == AVC_ERR_EMPTY || r == AVC_ERR_OVERRUN) return 0;
  if (r <= 0) return r ? r : 0;
  /* The audio counter runs on the same 240 kHz rate from its own epoch; anchor
   * it to the TSC on the first packet, one 1024-sample block ahead. */
  *pts_us = avc_map(avc_get64(h, 8), &a->a0, &a->aanchor, &a->aclock, 5120);
  return r;
}

static int avc_request_key(avc_t *a) {
  return a->video && g_avc.RequestKeyFrame ? g_avc.RequestKeyFrame(a->video) : -1;
}

#endif
