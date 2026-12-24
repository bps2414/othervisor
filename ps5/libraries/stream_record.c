/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Writes down what the game asks of the streaming, to play it back on a PC (tools/bench/calls.py) with the same code:
 * calls=SECONDS in config.ini. Off, nothing of this is between the game and the streaming.
 *
 * The threads of the game only copy into a ring and never wait: with no room, the call is counted as lost and goes on
 * as always. The pictures themselves, the lens tables and the sound stay out: only their shapes, times and order. */
#include "stream.h"

#define RING (512u << 10) /* power of 2 */
#define FILE_LIMIT (96u << 20)
#define READY 0x80000000u

typedef struct {
    uint32_t size;          /* of all of it, multiple of 8; with READY when whole. 0 = nothing here yet */
    uint32_t kind;          /* CALL_* */
    uint64_t time;
} call_head;
_Static_assert(sizeof(call_head) == 16, "call_head");

/* The same as in tools/bench/player.c. */
enum { CALL_SKIP, CALL_FLIP, CALL_LAYER, CALL_TRACKER, CALL_LOCATE, CALL_HAND, CALL_RUMBLE, CALL_SOUND, CALL_LEND,
       CALL_GIVE_BACK, CALL_QUIET, CALL_LEFT, CALL_TV, CALL_LOST };

static os_memory g_memory;
static uint8_t *g_ring;
static uint64_t g_head, g_tail; /* bytes ever asked for and written out */
static uint32_t g_lost, g_stopping, g_recording;
static void *g_writer;
static uint64_t g_until;
static stream_api g_real;

static void record(uint32_t kind, const void *a, size_t a_size, const void *b, size_t b_size)
{
    if (!__atomic_load_n(&g_recording, __ATOMIC_ACQUIRE))
        return;
    uint32_t size = (uint32_t)(sizeof(call_head) + a_size + b_size + 7) & ~7u;
    uint64_t head = __atomic_load_n(&g_head, __ATOMIC_RELAXED);
    for (int attempt = 0;; attempt++) {
        uint32_t at = (uint32_t)head & (RING - 1), end = RING - at, skip = end < size ? end : 0;
        if (attempt == 16 || head + skip + size - __atomic_load_n(&g_tail, __ATOMIC_ACQUIRE) > RING) {
            __atomic_fetch_add(&g_lost, 1, __ATOMIC_RELAXED);
            return;
        }
        if (!__atomic_compare_exchange_n(&g_head, &head, head + skip + size, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            continue;
        if (skip) { /* what is left before the end is not enough: always room for a size, as all are multiples of 8 */
            ((call_head *)(g_ring + at))->kind = CALL_SKIP;
            __atomic_store_n(&((call_head *)(g_ring + at))->size, skip | READY, __ATOMIC_RELEASE);
            at = 0;
        }
        call_head *call = (call_head *)(g_ring + at);
        call->kind = kind;
        call->time = vr_time_us();
        memcpy(call + 1, a, a_size);
        if (b_size)
            memcpy((uint8_t *)(call + 1) + a_size, b, b_size);
        __atomic_store_n(&call->size, size | READY, __ATOMIC_RELEASE);
        return;
    }
}

static void *writer_thread(void *arg)
{
    (void)arg;
    uint64_t written = 0;
    uint32_t told = 0;
    int fd = sceKernelOpen(STREAM_FOLDER "/calls.bin", OS_WRITE_NEW, 0666);
    struct {
        char magic[8];
        uint32_t version, config_size;
        uint64_t start;
        char title[16];
    } start = {"AVRCALL", STREAM_API_VERSION, sizeof(stream_config), vr_time_us(), {0}};
    for (int i = 0; i < 15 && g_api->title && g_api->title[i]; i++)
        start.title[i] = g_api->title[i];
    int failed = fd < 0 || sceKernelWrite(fd, &start, sizeof(start)) != sizeof(start) ||
                 sceKernelWrite(fd, CONFIG, sizeof(stream_config)) != sizeof(stream_config);
    vr_log("  calls: recording for %d s%s\n", CONFIG->calls, failed ? ", but the file does not open" : "");
    while (!failed) {
        int stopping = __atomic_load_n(&g_stopping, __ATOMIC_ACQUIRE) || vr_time_us() > g_until || written > FILE_LIMIT;
        if (stopping)
            __atomic_store_n(&g_recording, 0, __ATOMIC_RELEASE);
        else
            sceKernelUsleep(20000);
        for (;;) {
            /* All that is whole and follows without a gap, in one go. */
            uint32_t from = (uint32_t)g_tail & (RING - 1), bytes = 0;
            while (from + bytes < RING) {
                uint32_t size = __atomic_load_n(&((call_head *)(g_ring + from + bytes))->size, __ATOMIC_ACQUIRE);
                if (!(size & READY))
                    break;
                ((call_head *)(g_ring + from + bytes))->size = size & ~READY;
                bytes += size & ~READY;
            }
            if (!bytes)
                break;
            if (sceKernelWrite(fd, g_ring + from, bytes) != (long)bytes) {
                failed = 1;
                break;
            }
            written += bytes;
            memset(g_ring + from, 0, bytes); /* no size of before where another call will begin */
            __atomic_store_n(&g_tail, g_tail + bytes, __ATOMIC_RELEASE);
        }
        uint32_t lost = __atomic_load_n(&g_lost, __ATOMIC_RELAXED);
        if (lost != told) {
            struct { call_head head; uint32_t lost, none; } note = {{sizeof(note), CALL_LOST, vr_time_us()}, lost, 0};
            failed |= sceKernelWrite(fd, &note, sizeof(note)) != sizeof(note);
            told = lost;
        }
        if (stopping)
            break;
    }
    __atomic_store_n(&g_recording, 0, __ATOMIC_RELEASE);
    if (fd >= 0)
        sceKernelClose(fd);
    vr_log("  calls: %u KiB written, %u calls lost%s\n", (uint32_t)(written >> 10), told, failed ? ", stopped: the file failed" : "");
    return 0;
}

/* ---- between the game and the streaming ---- */

static void on_flip(void *dcb, const stream_image *image, int64_t flip_arg)
{
    int64_t facts[2] = {flip_arg, dcb != 0};
    record(CALL_FLIP, facts, sizeof(facts), image, sizeof(*image));
    g_real.flip(dcb, image, flip_arg);
}
static void on_layer(uint32_t index, int64_t flip_arg, const void *layer, uint32_t count)
{
    uint32_t listed = count > OVERS + 1 ? OVERS + 1 : count ? count : 1;
    int64_t facts[2] = {flip_arg, (int64_t)((uint64_t)index << 32 | listed)};
    /* The last one is only read up to the end of what is known of it, as stream_layer does. */
    record(CALL_LAYER, facts, sizeof(facts), layer, (listed - 1) * PICTURE_LAYER_STEP * 4 + LAYER_KNOWN);
    g_real.layer(index, flip_arg, layer, count);
}
static int on_tracker(int device, uint32_t system, uint8_t *result)
{
    uint32_t facts[2] = {(uint32_t)device, system};
    record(CALL_TRACKER, facts, sizeof(facts), result, 0x60);
    return g_real.tracker(device, system, result);
}
static int on_locate(uint32_t system, uint32_t current, float pose[8])
{
    uint32_t facts[2] = {system, current};
    record(CALL_LOCATE, facts, sizeof(facts), 0, 0);
    return g_real.locate(system, current, pose);
}
static int on_hand(int hand, stream_hand *out)
{
    uint64_t facts = (uint64_t)hand;
    record(CALL_HAND, &facts, sizeof(facts), 0, 0);
    return g_real.hand(hand, out);
}
static void on_rumble(int hand, uint8_t strength)
{
    uint32_t facts[2] = {(uint32_t)hand, strength};
    record(CALL_RUMBLE, facts, sizeof(facts), 0, 0);
    g_real.rumble(hand, strength);
}
static void on_sound(uint32_t source, const float *stereo, uint32_t frames)
{
    uint32_t facts[2] = {source, frames};
    record(CALL_SOUND, facts, sizeof(facts), 0, 0);
    g_real.sound(source, stereo, frames);
}
static void on_lend(void *address, size_t size)
{
    uint64_t facts[2] = {(uint64_t)address, size};
    record(CALL_LEND, facts, sizeof(facts), 0, 0);
    g_real.lend(address, size);
}
static void on_give_back(void)
{
    record(CALL_GIVE_BACK, 0, 0, 0, 0);
    g_real.give_back();
}
static void on_quiet(void)
{
    record(CALL_QUIET, 0, 0, 0, 0);
    g_real.quiet();
}
static void on_left(void)
{
    record(CALL_LEFT, 0, 0, 0, 0);
    g_real.left();
}
static int on_tv(void *dcb, const stream_image *image, int64_t flip_arg, uint64_t target, uint32_t width)
{
    int64_t facts[2] = {flip_arg, (int64_t)((uint64_t)width << 32 | (dcb != 0))};
    record(CALL_TV, facts, sizeof(facts), 0, 0);
    return g_real.tv(dcb, image, flip_arg, target, width);
}

void record_start(stream_api *api)
{
    if (!api->flip || os_memory_get(&g_memory, RING)) {
        vr_log("  calls: not recorded, there is no %s\n", api->flip ? "memory" : "video");
        return;
    }
    g_ring = g_memory.address;
    memset(g_ring, 0, RING);
    g_until = vr_time_us() + (uint64_t)CONFIG->calls * 1000000;
    g_real = *api;
    __atomic_store_n(&g_recording, 1, __ATOMIC_RELEASE);
    if (os_thread(&g_writer, writer_thread, "othervisor-calls")) {
        __atomic_store_n(&g_recording, 0, __ATOMIC_RELEASE);
        g_writer = 0;
        return;
    }
    api->flip = on_flip, api->layer = on_layer, api->tracker = on_tracker, api->locate = on_locate, api->hand = on_hand;
    api->rumble = on_rumble, api->sound = on_sound, api->lend = on_lend, api->give_back = on_give_back;
    api->quiet = on_quiet, api->left = on_left, api->tv = on_tv;
}

/* The memory stays: a thread of the game may still be copying into it, and the game is ending. */
void record_stop(void)
{
    __atomic_store_n(&g_stopping, 1, __ATOMIC_RELEASE);
    if (g_writer)
        scePthreadJoin(g_writer, 0);
    g_writer = 0;
}
