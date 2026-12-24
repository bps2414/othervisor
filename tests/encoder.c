/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What stream_venc.c does when the console says no: too little memory, an encoder that refuses the rate
 * or never answers. The system libraries here are fake and count what was not given back, and so is the clock:
 * a pause only moves it, so that seconds of waiting take no time. */
#include <string.h>
#include "../ps5/libraries/stream_venc.c"

#include "case.h"

#define MIB (1 << 20)

static stream_config g_config;
static stream_api g_table = {.config = &g_config, .title = "TEST"};
stream_api *g_api = &g_table;

static uint64_t g_clock = 1000000;
uint64_t sceKernelGetProcessTime(void) { return g_clock; }
int sceKernelUsleep(uint32_t us) { g_clock += us; return 0; }

static int64_t g_left;       /* memory the console still has */
static int g_blocks, g_encoders, g_maps, g_running;
static uint32_t g_silent;    /* from this height up the encoder never answers */
static uint32_t g_max_target; /* bit/s from which the first picture is refused; 0 = any rate */
static uint32_t g_height, g_target;
static arbiter_callback g_answer;
static int g_denials;        /* requests for the best slot the arbiter still turns down */

int os_memory_get(os_memory *memory, size_t size)
{
    *memory = (os_memory){.size = (size + 0xFFFF) & ~(size_t)0xFFFF, .physical = -1};
    if ((int64_t)memory->size > g_left) {
        *memory = (os_memory){.physical = -1};
        return -1;
    }
    g_left -= (int64_t)memory->size;
    g_blocks++;
    memory->address = calloc(1, memory->size);
    return 0;
}
void os_memory_free(os_memory *memory)
{
    if (!memory->address)
        return;
    g_left += (int64_t)memory->size;
    g_blocks--;
    free(memory->address);
    *memory = (os_memory){.physical = -1};
}

int sceResourceArbitratorSetCallback(uint32_t resource, arbiter_callback callback, void *user)
{
    (void)resource, (void)user;
    g_answer = callback;
    return 0;
}
int sceResourceArbitratorClearCallback(uint32_t resource)
{
    (void)resource;
    g_answer = 0;
    return 0;
}
int sceResourceArbitratorChangeState(uint32_t resource, const char *state, uint64_t hint, uint32_t pid)
{
    uint8_t data[0x18 + 0x20] = {1, 0, 0, 0, 1};
    (void)hint, (void)pid;
    strcpy((char *)data + 0x18, state);
    g_running = !strcmp(state, "RUNNING");
    if (g_running && resource == g_resources[0] && g_denials > 0) {
        g_denials--;
        g_running = data[4] = 0;
    }
    g_answer(resource, ARBITER_ANSWER, data);
    return 0;
}

int sceVencQueryPreset(venc_preset *preset, venc_config *config, venc_start *start)
{
    (void)start;
    g_height = preset->height;
    ((venc_block20 *)config->part[2])->data[3] = 4 * MIB;
    return 0;
}
int sceVencQueryHeader(venc_config *config, void *header) { (void)config, (void)header; return 0; }
int sceVencQueryMemorySize(venc_config *config, venc_memory *memory)
{
    (void)config;
    memory->a->length = 0x20000;
    memory->b->length = memory->c->length = (uint64_t)g_height * 4096;
    return 0;
}
int sceVencCreateEncoder(venc_config *config, venc_memory *memory, void **encoder)
{
    (void)config, (void)memory;
    *encoder = &g_encoders;
    g_encoders++;
    return 0;
}
int sceVencDeleteEncoder(void *encoder) { (void)encoder; g_encoders--; return 0; }
int sceVencStartEncode(void *encoder, venc_start *start) { (void)encoder, (void)start; return 0; }
int sceVencStopEncode(void *encoder) { (void)encoder; return 0; }
int sceVencMapMemory(void *encoder, venc_region *region) { (void)encoder, (void)region; g_maps++; return 0; }
int sceVencUnmapMemory(void *encoder, venc_region *region) { (void)encoder, (void)region; g_maps--; return 0; }
int sceVencSetDecodedFrame(void *encoder, venc_picture *picture)
{
    (void)encoder, (void)picture;
    return g_max_target && g_target > g_max_target ? (int)0x80C78000 : 0;
}
int sceVencGetCoded(void *encoder, venc_output *output)
{
    (void)encoder;
    if (g_silent && g_height >= g_silent)
        return (int)NOT_READY;
    memcpy(output->stream->address, "\0\0\1\x65xxxx", 8);
    output->stream->length = 8;
    return 0;
}
int sceVencGetConfig(void *encoder, venc_params *params)
{
    venc_rate *rate = params->part[2];
    (void)encoder;
    rate->target = 60000000, rate->peak = 120000000, rate->frame_bits = 60000000;
    return 0;
}
int sceVencSetConfig(void *encoder, venc_params *params)
{
    (void)encoder;
    if (params->part[2])
        g_target = ((venc_rate *)params->part[2])->target;
    return 0;
}

static void start(int width, int height, int64_t memory)
{
    stream_config_defaults(&g_config);
    g_config.width = width, g_config.height = height, g_config.bitrate = 60000;
    g_left = memory;
}
static void all_returned(int64_t memory)
{
    venc_close();
    CHECK(!g_blocks && !g_encoders && !g_maps && g_left == memory, "%d blocks, %d encoders, %d inputs",
          g_blocks, g_encoders, g_maps);
    CHECK(!g_running, "the encoder was not given back to the system");
}

static void enough(void)
{
    start(3840, 2160, 256 * MIB);
    CHECK(!venc_open(8));
    CHECK(g.height == 2160 && g.inputs == 3, "%u, %u inputs", g.height, g.inputs);
    all_returned(256 * MIB);
}

/* Measured on the console: 4K opened with a single input and ran at 32 pictures a second. */
static void one_input_only(void)
{
    start(3840, 2160, 37 * MIB); /* work: 21 MiB in 4K; each input: 12 */
    CHECK(!venc_open(8));
    CHECK(g.height == 1440 && g.inputs == 3, "%u, %u inputs", g.height, g.inputs);
    all_returned(37 * MIB);
}

static void any_amount(void)
{
    for (int64_t memory = 0; memory < 80; memory++) {
        start(3840, 2160, memory * MIB);
        int result = venc_open(8);
        CHECK(!result || !g_running, "%d MiB", (int)memory);
        CHECK(result || g.inputs, "%d MiB", (int)memory);
        CHECK(memory < 28 || (!result && g.height >= 1080 && g.inputs >= 2), "%d MiB: %u, %u inputs",
              (int)memory, g.height, g.inputs);
        all_returned(memory * MIB);
    }
}

/* It hung in 4K: that memory is lost, but 1440p still gets its chance, now and when it reopens. */
static void hangs_in_4k(void)
{
    start(3840, 2160, 256 * MIB);
    g_silent = 2160;
    CHECK(!venc_open(8));
    CHECK(g.height == 1440 && g.inputs == 3 && g_leaks == 1, "%u, %u inputs, %d leaks", g.height,
          g.inputs, g_leaks);
    int64_t left = g_left;
    venc_close();
    CHECK(!venc_open(8) && g.height == 1440 && g_leaks == 1 && g_left == left);
}

static void always_hangs(void)
{
    start(3840, 2160, 512 * MIB);
    g_silent = 1;
    CHECK(venc_open(8) && !g_running && g_leaks == 2);
    CHECK(venc_open(8), "opened after two hangs");
}

/* It only took half of the rate: nobody may ask for all of it later. */
static void refused_rate(void)
{
    start(2560, 1440, 256 * MIB);
    g_max_target = 40000000;
    CHECK(!venc_open(8));
    CHECK(g.height == 1440 && g_target == 30000000, "%u, %u bit/s", g.height, g_target);
    venc_bitrate(60000, 60);
    CHECK(g_target == 30000000, "%u bit/s", g_target);
    venc_bitrate(20000, 60);
    CHECK(g_target == 20000000, "%u bit/s", g_target);
    all_returned(256 * MIB);
}

/* Someone else had the best slot at the start: it is worth a moment, and without it the other one will do. */
static void best_slot_taken(void)
{
    start(2560, 1440, 256 * MIB);
    g_denials = 2;
    CHECK(!venc_open(8) && !venc_weak(), "gave up on the best slot too soon");
    all_returned(256 * MIB);
    g_denials = 100;
    CHECK(!venc_open(8) && venc_weak(), "did not take the other slot");
    g_denials = 0;
    venc_close();
    CHECK(!venc_weak() && !venc_open(8) && !venc_weak());
    all_returned(256 * MIB);
}

int main(void)
{
    run_case("4K with room", enough);
    run_case("4K with room for one input", one_input_only);
    run_case("from 0 to 80 MiB", any_amount);
    run_case("hangs in 4K", hangs_in_4k);
    run_case("always hangs", always_hangs);
    run_case("rate refused", refused_rate);
    run_case("best slot taken", best_slot_taken);
    return finish("encoder");
}
