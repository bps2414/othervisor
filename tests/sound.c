/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The sound a game gives to libSceAudioOut2 on its way to the headset. stream_link.c comes in whole; the
 * system functions are imitated here. */
#include "../ps5/libraries/stream_link.c"

#include "case.h"

#include <string.h>

#define GRAIN 256u
#define FLOAT_1 0x100u /* one channel, float */
#define FLOAT_8 0x880u
enum { CONTEXT = 7 };

static float g_out[GRAIN * 2];
static int g_grains;
static uint64_t g_next_port;

static int connected(void) { return 1; }
static void take(uint32_t source, const float *stereo, uint32_t frames)
{
    (void)source;
    CHECK(frames == GRAIN, "%u", frames);
    memcpy(g_out, stereo, sizeof(g_out));
    g_grains++;
}
static int make_context(const uint32_t *param, void *memory, uint64_t size, uint64_t *context)
{
    (void)param, (void)memory, (void)size;
    *context = CONTEXT;
    return 0;
}
static int make_port(uint64_t context, const uint32_t *param, uint64_t *port)
{
    (void)context, (void)param;
    *port = g_next_port++;
    return 0;
}
static int with_handle(uint64_t handle) { (void)handle; return 0; }
static int set_nothing(uint64_t port, const audio_attribute *a, uint32_t count) { (void)port, (void)a, (void)count; return 0; }

static void start(void)
{
    uint32_t param[8] = {[4] = GRAIN};
    uint64_t context;
    orig_sceAudioOut2ContextCreate = make_context;
    orig_sceAudioOut2PortCreate = make_port;
    orig_sceAudioOut2ContextDestroy = orig_sceAudioOut2PortDestroy = orig_sceAudioOut2ContextAdvance = with_handle;
    orig_sceAudioOut2PortSetAttributes = set_nothing;
    g_config.sound = SOUND_BOTH;
    g_api.connected = connected;
    g_api.sound = take;
    hook_sceAudioOut2ContextCreate(param, 0, 0, &context);
}

static uint64_t port(uint32_t type, uint32_t format)
{
    uint32_t param[8] = {type, format, 48000};
    uint64_t made;
    hook_sceAudioOut2PortCreate(CONTEXT, param, &made);
    return made;
}

static void tell(uint64_t to, uint32_t id, const void *value, uint64_t size)
{
    audio_attribute a = {.id = id, .value = value, .size = size};
    hook_sceAudioOut2PortSetAttributes(to, &a, 1);
}

static void fill(uint64_t to, const float *samples) { tell(to, 0, &samples, 8); }

static void constant(float *samples, float value, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++)
        samples[i] = value;
}

/* A sound at any side is heard, and louder in the ear it is nearer. Channels as in ACN: all, left, up, front... */
static size_t g_spare;
size_t sceKernelGetDirectMemorySize(void) { return (size_t)12 << 30; }
int sceKernelAvailableDirectMemorySize(int64_t start, int64_t end, size_t align, int64_t *physical, size_t *size)
{
    (void)start, (void)end, (void)align;
    *physical = 0;
    *size = g_spare;
    return 0;
}

/* A game that counted what it leaves gets the smaller picture; the others keep what was chosen. */
static void little_memory(void)
{
    static const uint32_t left[] = {0, 241, 4000};
    for (int i = 0; i < 3; i++) {
        stream_config_defaults(&g_config);
        g_active = g_config.video = 1;
        g_config.width = 3840, g_config.height = 2160, g_config.depth = 10, g_config.extra_memory = 80;
        g_spare = (size_t)left[i] << 20;
        size_t extra = vr_link_extra_memory();
        CHECK(extra == (i == 1 ? 0 : (size_t)80 << 20), "%u MB left: %zu", left[i], extra);
        CHECK(g_config.width == (i == 1 ? 2560 : 3840) && g_config.depth == (i == 1 ? 8 : 10));
    }
    g_active = 0;
}

static void field(void)
{
    static float samples[36][GRAIN];
    uint64_t ports[36];
    start();
    for (uint32_t c = 0; c < 36; c++) {
        uint32_t channel = FIELD_ALL + c;
        ports[c] = port(PORT_OBJECT, FLOAT_1);
        tell(ports[c], SOUND_FIELD, &channel, 4);
    }
    for (int degrees = 0; degrees < 360; degrees += 15) {
        float angle = (float)degrees * 0.0174533f, left = sinf(angle), front = cosf(angle);
        for (uint32_t c = 0; c < 36; c++) {
            /* the finer ones only have to be something that could spoil it */
            constant(samples[c], c == 0 ? 1 : c == 1 ? left : c == 2 ? 0 : c == 3 ? front : -0.4f, GRAIN);
            fill(ports[c], samples[c]);
        }
        hook_sceAudioOut2ContextAdvance(CONTEXT);
        CHECK(g_out[0] > 0.2f && g_out[1] > 0.2f && g_out[0] + g_out[1] > 1.3f, "%d degrees: %g %g", degrees,
              (double)g_out[0], (double)g_out[1]);
        CHECK(fabsf(left) < 0.01f || (left > 0) == (g_out[0] > g_out[1]), "%d degrees: the wrong side", degrees);
    }
}

static void sides(void)
{
    static float one[GRAIN];
    static const float right[3] = {3, 0, 0}, behind[3] = {0, 0, 2}, none[3] = {0, 0, 0}, broken[3] = {NAN, 1, 1};
    uint32_t ear = 1;
    start();
    constant(one, 1, GRAIN);
    uint64_t sound = port(PORT_OBJECT, FLOAT_1);
    tell(sound, SOUND_POSITION, right, 12);
    fill(sound, one);
    hook_sceAudioOut2ContextAdvance(CONTEXT);
    CHECK(g_out[1] > 0.9f && g_out[0] > 0.2f && g_out[0] < 0.5f, "%g %g", (double)g_out[0], (double)g_out[1]);
    const float *const middle[] = {behind, none, broken};
    for (int i = 0; i < 3; i++) {
        tell(sound, SOUND_POSITION, middle[i], 12);
        fill(sound, one);
        hook_sceAudioOut2ContextAdvance(CONTEXT);
        NEAR(g_out[0], 0.7071, 0.001);
        NEAR(g_out[1], 0.7071, 0.001);
    }
    tell(sound, SOUND_EAR, &ear, 4);
    fill(sound, one);
    hook_sceAudioOut2ContextAdvance(CONTEXT);
    CHECK(g_out[0] == 1 && g_out[1] == 0);
}

/* As Village does: always the same place, cleaned before the grain ends, and in its main port the size is the one
 * of the samples. */
static void cleaned(void)
{
    static float bed[GRAIN * 8], one[GRAIN];
    const float *samples = bed;
    start();
    uint64_t main_port = port(0, FLOAT_8), sound = port(PORT_OBJECT, FLOAT_1);
    for (int i = 1; i <= 3; i++) {
        constant(one, 0.1f * (float)i, GRAIN);
        fill(sound, one);
        constant(one, 0, GRAIN);
        hook_sceAudioOut2ContextAdvance(CONTEXT);
        NEAR(g_out[0], 0.0707f * (float)i, 0.001f);
    }
    for (int i = 1; i <= 3; i++) {
        constant(bed, 0.1f * (float)i, GRAIN * 8);
        tell(main_port, 0, &samples, sizeof(bed));
        constant(bed, 0, GRAIN * 8);
        hook_sceAudioOut2ContextAdvance(CONTEXT);
        CHECK(g_out[0] > 0.3f * (float)i && g_out[1] > 0.3f * (float)i, "grain %d: %g %g", i, (double)g_out[0], (double)g_out[1]);
    }
}

static void old_sound(void)
{
    static float one[GRAIN], bed[GRAIN * 8];
    start();
    constant(one, 1, GRAIN);
    constant(bed, 0.1f, GRAIN * 8);
    uint64_t sound = port(PORT_OBJECT, FLOAT_1), kept = port(0, FLOAT_8);
    fill(kept, bed); /* once for all: the game writes over it */
    fill(sound, one);
    hook_sceAudioOut2ContextAdvance(CONTEXT);
    float with = g_out[0];
    for (int i = 0; i < 6; i++)
        hook_sceAudioOut2ContextAdvance(CONTEXT);
    NEAR(with - g_out[0], 0.707, 0.001);
    CHECK(g_out[0] > 0.1f, "the one filled once went silent");
    fill(kept, bed); /* now it is filled every time, and then stops */
    for (int i = 0; i < 4; i++)
        hook_sceAudioOut2ContextAdvance(CONTEXT);
    CHECK(g_out[0] == 0, "an old grain is still playing: %g", (double)g_out[0]);
}

static void gone(void)
{
    static float one[GRAIN];
    start();
    constant(one, 1, GRAIN);
    for (int i = 0; i < PORTS * 3; i++) { /* the game drops everything without a word for each port */
        fill(port(PORT_OBJECT, FLOAT_1), one);
        if (i % 40 == 39) {
            hook_sceAudioOut2ContextDestroy(CONTEXT);
            start();
        }
    }
    g_next_port = 5; /* a handle used again */
    port(PORT_OBJECT, FLOAT_1);
    g_next_port = 5;
    uint64_t again = port(PORT_OBJECT, FLOAT_1);
    int count = 0;
    for (int i = 0; i < PORTS; i++)
        count += g_ports[i].used == USED && g_ports[i].handle == again;
    CHECK(count == 1, "%d ports with one handle", count);
}

int main(void)
{
    run_case("a game that leaves little memory", little_memory);
    run_case("a sound field, from every side", field);
    run_case("sounds with a place", sides);
    run_case("samples cleaned right after they are given", cleaned);
    run_case("sounds that stopped", old_sound);
    run_case("ports that left with their context", gone);
    return finish("sound");
}
