/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Our own work at the end of the game's command list (RDNA2 PM4, the same packets libSceAgc
 * writes): wait for the drawing to finish, convert or copy the image and write a mark that the
 * CPU polls. Nothing here waits on the CPU. */
#include "stream.h"
#include "stream_nv12_code.h" /* made by the build from ps5/libraries/stream_nv12.cl */
#include "stream_tv_code.h"   /* the same, from ps5/libraries/stream_tv.cl */
#include "stream_lens_code.h" /* the same, from ps5/libraries/stream_lens.cl */

#define PM4(op, dwords) (0xC0000000u | ((dwords) - 2u) << 16 | (op) << 8)
#define LO(address) ((uint32_t)(uint64_t)(address))
#define HI(address) ((uint32_t)((uint64_t)(address) >> 32))

enum {
    OP_DISPATCH_DIRECT = 0x15,
    OP_WAIT_REG_MEM = 0x3C,
    OP_DMA_DATA = 0x50,
    OP_ACQUIRE_MEM = 0x58,
    OP_RELEASE_MEM = 0x49,
    OP_SET_SH_REG = 0x76,
};
enum { EVENT_FLUSH_COLOR = 0x14, EVENT_BOTTOM_OF_PIPE = 0x28 };
enum { DATA_32 = 1, DATA_CLOCK = 3 };
#define GCR_RELEASE 0x30Eu  /* flushes and invalidates up to L2, as the game does */
#define GCR_ACQUIRE 0x8381u /* invalidates instructions, constants, L0 and L1 */

enum {
    REG_START_X = 0x204,
    REG_NUM_THREAD_X = 0x207,
    REG_PGM_LO = 0x20C,
    REG_PGM_RSRC1 = 0x212,
    REG_PGM_RSRC3 = 0x228,
    REG_USER_DATA_0 = 0x240,
};

/* ---- room in the game's list ---- */

typedef struct {
    uint64_t start, unknown;
    uint32_t *cursor, *end;
    uint8_t (*grow)(void *dcb, uint32_t dwords, void *user);
    void *user;
    uint32_t reserved;
} command_buffer;
_Static_assert(offsetof(command_buffer, cursor) == 0x10, "cursor");
_Static_assert(offsetof(command_buffer, reserved) == 0x30, "reserved");

/* The same as each libSceAgc function does before writing. */
static uint32_t *reserve(void *dcb, uint32_t dwords)
{
    command_buffer *list = dcb;
    for (int attempt = 0; attempt < 2; attempt++) {
        int64_t left = list->end - list->cursor - (int64_t)list->reserved;
        if (left >= (int64_t)dwords) {
            uint32_t *at = list->cursor;
            list->cursor += dwords;
            return at;
        }
        if (attempt || !list->grow || !list->grow(dcb, dwords + list->reserved, list->user))
            break;
    }
    return 0;
}

/* ---- packets ---- */

static uint32_t *release(uint32_t *at, uint32_t event, uint32_t gcr, uint32_t kind,
                         const volatile void *address, uint32_t value)
{
    *at++ = PM4(OP_RELEASE_MEM, 8);
    *at++ = event | 5u << 8 | gcr << 12;
    *at++ = kind << 29;
    *at++ = LO(address);
    *at++ = HI(address);
    *at++ = value;
    *at++ = 0;
    *at++ = 0;
    return at;
}

static uint32_t *wait_equal(uint32_t *at, const volatile void *address, uint32_t value)
{
    *at++ = PM4(OP_WAIT_REG_MEM, 7);
    *at++ = 3u | 1u << 4; /* equal, in memory */
    *at++ = LO(address);
    *at++ = HI(address);
    *at++ = value;
    *at++ = 0xFFFFFFFFu;
    *at++ = 10;
    return at;
}

static uint32_t *acquire(uint32_t *at)
{
    *at++ = PM4(OP_ACQUIRE_MEM, 8);
    *at++ = 0;
    *at++ = 0xFFFFFFFFu;
    *at++ = 0xFFu;
    *at++ = 0;
    *at++ = 0;
    *at++ = 10;
    *at++ = GCR_ACQUIRE;
    return at;
}

static uint32_t *set_registers(uint32_t *at, uint32_t first, const uint32_t *values, uint32_t count)
{
    *at++ = PM4(OP_SET_SH_REG, count + 2);
    *at++ = first;
    while (count--)
        *at++ = *values++;
    return at;
}

#define BEFORE_DWORDS (8 + 8 + 7 + 8)
#define STEP_DWORDS (8 + 7 + 8)
#define AFTER_DWORDS (8 + 8)
#define DISPATCH_DWORDS (5 + 5 + 4 + 4 + 3 + 4 + 5)

/* Waits for everything the game already asked for in this list and makes the image readable. */
static uint32_t *before(uint32_t *at, gpu_marks *marks, uint32_t sequence)
{
    at = release(at, EVENT_FLUSH_COLOR, GCR_RELEASE, DATA_32, &marks->drawn, sequence);
    at = release(at, EVENT_BOTTOM_OF_PIPE, 0, DATA_CLOCK, &marks->drawn_clock, 0);
    at = wait_equal(at, &marks->drawn, sequence);
    return acquire(at);
}

static uint32_t *after(uint32_t *at, gpu_marks *marks, uint32_t sequence)
{
    at = release(at, EVENT_BOTTOM_OF_PIPE, GCR_RELEASE, DATA_CLOCK, &marks->done_clock, 0);
    return release(at, EVENT_BOTTOM_OF_PIPE, GCR_RELEASE, DATA_32, &marks->done, sequence);
}

static uint32_t *dispatch(uint32_t *at, const gpu_work *work)
{
    const gpu_program *shader = work->shader;
    const uint32_t start[3] = {0, 0, 0}, threads[3] = {8, 8, 1};
    const uint32_t program[2] = {(uint32_t)(shader->code >> 8), (uint32_t)(shader->code >> 40)};
    const uint32_t user[2] = {LO(work->args), HI(work->args)};
    at = set_registers(at, REG_START_X, start, 3);
    at = set_registers(at, REG_NUM_THREAD_X, threads, 3);
    at = set_registers(at, REG_PGM_LO, program, 2);
    at = set_registers(at, REG_PGM_RSRC1, shader->resources, 2);
    at = set_registers(at, REG_PGM_RSRC3, &shader->resources[2], 1);
    at = set_registers(at, REG_USER_DATA_0 + shader->args_register, user, 2);
    *at++ = PM4(OP_DISPATCH_DIRECT, 5);
    *at++ = work->groups_x;
    *at++ = work->groups_y;
    *at++ = 1;
    *at++ = 0x8041; /* enable, in order, waves of 32 */
    return at;
}

int gpu_run(void *dcb, gpu_marks *marks, uint32_t sequence, const gpu_work *work, uint32_t count)
{
    uint32_t *at = reserve(dcb, BEFORE_DWORDS + DISPATCH_DWORDS * count + STEP_DWORDS * (count - 1) + AFTER_DWORDS);
    if (!at)
        return 0;
    at = before(at, marks, sequence);
    for (uint32_t i = 0; i < count; i++) {
        if (i) {
            uint32_t step = sequence * 4 + i; /* never the value of another step still in memory */
            at = release(at, EVENT_BOTTOM_OF_PIPE, GCR_RELEASE, DATA_32, &marks->step, step);
            at = wait_equal(at, &marks->step, step);
            at = acquire(at);
        }
        at = dispatch(at, &work[i]);
    }
    after(at, marks, sequence);
    return 1;
}

int gpu_mark(void *dcb, gpu_marks *marks, uint32_t sequence)
{
    uint32_t *at = reserve(dcb, 8);
    if (!at)
        return 0;
    release(at, EVENT_FLUSH_COLOR, GCR_RELEASE, DATA_32, &marks->done, sequence);
    return 1;
}

/* Copies whole blocks through the command processor: the same as copy_to_tv already does. */
#define COPY_BYTES 0x200000u
int gpu_copy_image(void *dcb, gpu_marks *marks, uint32_t sequence, gpu_dma dma, uint64_t to,
                   uint64_t from, uint32_t bytes)
{
    enum { ENGINE_ME, THROUGH_L2 = 3 };
    uint32_t *at = reserve(dcb, BEFORE_DWORDS);
    if (!at)
        return 0;
    before(at, marks, sequence);
    for (uint32_t done = 0; done < bytes; done += COPY_BYTES) {
        uint32_t size = bytes - done < COPY_BYTES ? bytes - done : COPY_BYTES;
        if (!dma(dcb, ENGINE_ME, THROUGH_L2, 0, to + done, THROUGH_L2, 0, from + done, size, 0, 0,
                 done + size == bytes))
            return 0;
    }
    at = reserve(dcb, AFTER_DWORDS);
    if (!at)
        return 0;
    after(at, marks, sequence);
    return 1;
}

/* ---- a list of our own ---- */

/* What sceAgcDriverSubmitDcb takes: the game's libSceAgc fills the same. */
typedef struct {
    uint64_t start;
    uint32_t dwords;
    uint32_t reserved;
} submission;

int gpu_run_alone(gpu_submit submit, uint32_t *list, uint32_t capacity, gpu_marks *marks, uint32_t sequence,
                  const gpu_work *work, uint32_t count)
{
    command_buffer own = {.start = (uint64_t)list, .cursor = list, .end = list + capacity};
    if (!gpu_run(&own, marks, sequence, work, count))
        return 0;
    submission packet = {(uint64_t)list, (uint32_t)(own.cursor - list), 0};
    int result = submit(&packet);
    static uint32_t logged;
    if ((result || sequence == 1) && vr_should_log(&logged))
        vr_log("  gpu: own list of %u words -> 0x%x\n", packet.dwords, (uint32_t)result);
    return !result;
}

/* ---- shaders ---- */

static const struct {
    const uint32_t *code;
    size_t size;
    gpu_program program;
} g_shaders[] = {
    [GPU_NV12] = {nv12_code, sizeof(nv12_code), {0, {NV12_RSRC1, NV12_RSRC2, NV12_RSRC3}, NV12_ARGS_SGPR}},
    [GPU_TV] = {tv_code, sizeof(tv_code), {0, {TV_RSRC1, TV_RSRC2, TV_RSRC3}, TV_ARGS_SGPR}},
    [GPU_LENS] = {lens_code, sizeof(lens_code), {0, {LENS_RSRC1, LENS_RSRC2, LENS_RSRC3}, LENS_ARGS_SGPR}},
};

size_t gpu_code_size(int shader)
{
    return g_shaders[shader].size;
}

gpu_program gpu_place(int shader, void *address)
{
    gpu_program program = g_shaders[shader].program;
    memcpy(address, g_shaders[shader].code, g_shaders[shader].size);
    program.code = (uint64_t)address;
    return program;
}
