/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* One per exported function; the build makes the table from ps5/link/exports.tsv.
 * The trampoline in trampoline.S relies on this layout. */
typedef struct {
    const char *name; /* the name, or the NID when the name is not known */
    const char *lib;
    void *impl;
    uint32_t count;
    uint32_t is_default; /* 1 = no implementation, only a vr_default_* */
} vr_entry;

typedef struct {
    uint64_t size;
    uint64_t align;
} size_align;

void vr_log(const char *fmt, ...); /* %s %d %u %x (32 bits) %X (64 bits) */
int vr_should_log(uint32_t *counter);
void vr_zero(void *dst, size_t size);
uint64_t vr_time_us(void);
extern const char othervisor_build[]; /* written by the build: a hash of what went in */
void vr_module_start(const char *module);
void vr_notice(const char *text); /* on the screen of the PS5, for some seconds */
void vr_log_start(const char *module); /* only the log file */
const char *vr_title(void); /* title of the open game, after vr_module_start */
size_t vr_text(char *buffer, size_t size, const char *fmt, ...); /* same % as vr_log */

/* Only in libSceHmd2 (hooks.c). */
void vr_hooks_install(void);
void vr_hooks_finish(void);
void vr_hooks_remove(void);
void vr_set_period(uint32_t microseconds);
void vr_set_pace(uint32_t microseconds, int32_t slower); /* stream_api.pace */
void vr_tv_memory(uint64_t address, uint32_t width); /* of TV_IMAGES images, and how wide they fit */
void vr_tv_stop(void);

/* Unused fields where the fake libSceVrTracker2 tells our hooks which coordinate system is in use;
 * they clear them before the game sees the answer. */
#define TRACKER_SYSTEM_RESULT 0x0C
#define TRACKER_SYSTEM_LOCATE 0x0C

/* Functions with behavior of their own are named impl_<exported name>; the build connects them by itself.
 * The others go to the vr_default_* chosen in build.py. */

#define RET(value)                                                        \
    do {                                                                  \
        static uint32_t logged_;                                          \
        int32_t result_ = (int32_t)(value);                               \
        if (vr_should_log(&logged_))                                      \
            vr_log("  %s -> 0x%x\n", __func__ + 5, (uint32_t)result_);    \
        return result_;                                                   \
    } while (0)
