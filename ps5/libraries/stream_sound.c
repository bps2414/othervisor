/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The sound of the game in packets of 5 ms, with the time of the PS5. The game mixes in more than one
 * context at once, each with its own size and its own thread: each source adds to the ring from where it
 * stopped, and only the part all active sources have filled goes out. */
#include "stream.h"

#define RING 8192u              /* samples; a power of 2, much larger than the largest grain */
#define SILENT_US 60000u        /* a source idle for longer than this does not hold the others */

static float g_ring[RING][2];
static uint64_t g_sent;         /* samples already handed to the network */
static struct {
    uint64_t at, when;          /* how far it added, and when */
} g_sources[SOUND_SOURCES];
static uint32_t g_sequence;
static int g_lock;

static int16_t clip(float v)
{
    v *= 32767.0f;
    return v >= 32767.0f ? 32767 : v <= -32768.0f ? -32768 : v == v ? (int16_t)v : 0;
}

static void send_ready(uint64_t until, uint64_t now)
{
    while (g_sent + AVR_SOUND_FRAMES <= until) {
        int16_t samples[AVR_SOUND_FRAMES * 2];
        for (uint32_t i = 0; i < AVR_SOUND_FRAMES; i++) {
            float *at = g_ring[(g_sent + i) % RING];
            samples[i * 2] = clip(at[0]);
            samples[i * 2 + 1] = clip(at[1]);
            at[0] = at[1] = 0;
        }
        g_sent += AVR_SOUND_FRAMES;
        net_sound(samples, ++g_sequence, now);
    }
}

void sound_mix(uint32_t source, const float *stereo, uint32_t frames)
{
    if (source >= SOUND_SOURCES || !frames || frames > RING / 4)
        return;
    /* The owner may be a thread that this one does not let run: sleep, and after a few ms lose the grain
     * instead of holding the game's sound. */
    for (int tries = 0; __atomic_exchange_n(&g_lock, 1, __ATOMIC_ACQUIRE); tries++) {
        if (tries < 1000)
            __builtin_ia32_pause();
        else if (tries < 1050)
            sceKernelUsleep(50);
        else
            return;
    }
    uint64_t now = vr_time_us(); /* with the lock: never before the time of the other sources */
    uint64_t *at = &g_sources[source].at;
    if (*at < g_sent || now - g_sources[source].when > SILENT_US)
        *at = g_sent; /* it just started, or came back */
    /* Far ahead of the others: they stopped without notice. */
    if (*at + frames > g_sent + RING)
        send_ready(*at + frames - RING / 2, now);
    for (uint32_t i = 0; i < frames; i++) {
        g_ring[(*at + i) % RING][0] += stereo[i * 2];
        g_ring[(*at + i) % RING][1] += stereo[i * 2 + 1];
    }
    *at += frames;
    g_sources[source].when = now;
    uint64_t ready = *at;
    for (uint32_t i = 0; i < SOUND_SOURCES; i++)
        if (g_sources[i].when && now - g_sources[i].when <= SILENT_US && g_sources[i].at < ready)
            ready = g_sources[i].at;
    send_ready(ready, now);
    __atomic_store_n(&g_lock, 0, __ATOMIC_RELEASE);
}
