/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The PS5 video encoder the system's way: ask the arbiter for the encoder slot, open libSceVenc
 * with it and give it back at the end. Structures, call order and limits come from ps5-encoder,
 * by jpsantosbembe (public domain, tested on 13.60):
 * https://github.com/jpsantosbembe/ps5-encoder */
#include "stream.h"

/* ---- libSceResourceArbitrator ---- */

typedef void (*arbiter_callback)(uint32_t resource, uint32_t kind, void *data);
int sceResourceArbitratorSetCallback(uint32_t resource, arbiter_callback callback, void *user);
int sceResourceArbitratorClearCallback(uint32_t resource);
int sceResourceArbitratorChangeState(uint32_t resource, const char *state, uint64_t hint,
                                     uint32_t pid);

/* What the system lets a game hold, best first. The number decides the share of the encoder:
 * measured on 13.60 at 2560x1440, 130 (system 4K recording) takes 6 ms a picture and 120 (manual
 * encode) 21.5 ms, because it only gets 20% of the hardware. */
static const uint32_t g_resources[] = {130, 120};
static uint32_t g_resource;
enum { ARBITER_ANSWER = 1, ARBITER_REQUEST = 2 };

static uint32_t g_run_answers, g_stop_answers;
static int g_granted, g_taken_back, g_callback_set;

/* Data: +0 result (1 = granted), +4 number of states, +0x18 the states, 0x20 bytes each. */
static int has_state(const uint8_t *data, const char *state, size_t size)
{
    uint32_t count = *(const uint32_t *)(data + 4);
    for (uint32_t i = 0; i < count && i < 5; i++)
        if (memcmp(data + 0x18 + i * 0x20, state, size) == 0)
            return 1;
    return 0;
}

static void on_arbiter(uint32_t resource, uint32_t kind, void *data)
{
    if (resource != __atomic_load_n(&g_resource, __ATOMIC_ACQUIRE) || !data)
        return;
    if (kind == ARBITER_ANSWER && has_state(data, "RUNNING", 8)) {
        __atomic_store_n(&g_granted, *(const uint8_t *)data == 1, __ATOMIC_RELEASE);
        __atomic_fetch_add(&g_run_answers, 1, __ATOMIC_ACQ_REL);
    } else if (kind == ARBITER_ANSWER) {
        __atomic_fetch_add(&g_stop_answers, 1, __ATOMIC_ACQ_REL);
    } else if (kind == ARBITER_REQUEST && has_state(data, "STOP", 5)) {
        __atomic_store_n(&g_taken_back, 1, __ATOMIC_RELEASE);
    }
}

static int wait_answer(uint32_t *counter, uint32_t before, int milliseconds)
{
    for (int i = 0; i < milliseconds / 5; i++) {
        if (__atomic_load_n(counter, __ATOMIC_ACQUIRE) != before)
            return 1;
        sceKernelUsleep(5000);
    }
    return 0;
}

static int arbiter_take(uint32_t wanted)
{
    __atomic_store_n(&g_resource, wanted, __ATOMIC_RELEASE);
    __atomic_store_n(&g_granted, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_taken_back, 0, __ATOMIC_RELEASE);
    int result = sceResourceArbitratorSetCallback(wanted, on_arbiter, 0);
    if (result < 0) {
        vr_log("  encoder: the arbiter refused the callback (0x%x)\n", (uint32_t)result);
        return -1;
    }
    g_callback_set = 1;
    uint32_t before = __atomic_load_n(&g_run_answers, __ATOMIC_ACQUIRE);
    result = sceResourceArbitratorChangeState(wanted, "RUNNING", 0, (uint32_t)getpid());
    int answered = result >= 0 && wait_answer(&g_run_answers, before, 5000);
    int granted = __atomic_load_n(&g_granted, __ATOMIC_ACQUIRE);
    vr_log("  encoder: resource %u, arbiter 0x%x, answer=%d, granted=%d\n", wanted,
           (uint32_t)result, answered, granted);
    return answered && granted ? 0 : -1;
}

/* Holding a slot that gets only part of the encoder. */
int venc_weak(void)
{
    return g_callback_set && __atomic_load_n(&g_resource, __ATOMIC_RELAXED) != g_resources[0];
}

static void arbiter_give_back(void)
{
    if (!g_callback_set)
        return;
    for (int attempt = 0; attempt < 3; attempt++) {
        uint32_t before = __atomic_load_n(&g_stop_answers, __ATOMIC_ACQUIRE);
        if (sceResourceArbitratorChangeState(g_resource, "STOP", 0, (uint32_t)getpid()) >= 0 &&
            wait_answer(&g_stop_answers, before, 2000))
            break;
    }
    sceResourceArbitratorClearCallback(g_resource);
    g_callback_set = 0;
}

int venc_lost(void)
{
    return __atomic_load_n(&g_taken_back, __ATOMIC_ACQUIRE);
}

/* ---- libSceVenc ---- */

/* USAGE_NORMAL makes a whole picture every 30, seven times larger than the others: it filled the network
 * for 20 ms and the image froze twice a second. The other one only makes them when asked. */
enum { USAGE_NORMAL = 100, USAGE_LOW_DELAY = 300 };

typedef struct {
    uint64_t size;
    uint32_t codec, width, height, depth;
    uint32_t rate; /* pictures per second x 100: 2997 or 5994 */
    uint32_t usage; /* USAGE_* */
    uint32_t mode;
    uint32_t resource;
    uint64_t one;
    uint32_t reserved[2];
} venc_preset;
typedef struct { uint64_t size; void *part[12]; } venc_config;
typedef struct { uint64_t size; uint32_t data[12]; } venc_block38;
typedef struct { uint64_t size; uint32_t data[2]; } venc_block10;
typedef struct { uint64_t size; uint32_t data[6]; } venc_block20;
typedef struct { uint64_t size; uint32_t data[8]; } venc_block28;
typedef struct { uint64_t size; void *part[3]; } venc_start;
typedef struct { uint64_t size, length; void *address; } venc_span;
typedef struct { uint64_t size, length; void *address; uint8_t flag, reserved[7]; } venc_region;
typedef struct { uint64_t size; venc_span *a; venc_region *b, *c; } venc_memory;
typedef struct { uint64_t size; venc_region *region; uint32_t width, pitch, height, zero; } venc_picture;
typedef struct { uint64_t size; uint32_t data[10]; } venc_picture_info;
typedef struct {
    uint64_t size;
    uint64_t valid, reserved0;
    venc_picture_info *picture;
    uint64_t reserved1[2];
    venc_block10 *extra;
    uint64_t reserved2[3];
} venc_info;
typedef struct { uint64_t size, status; venc_span *stream; venc_info *info; void *extra; } venc_output;
typedef struct { uint64_t size; struct { uint8_t data[0x80]; uint64_t length; } set[3]; } venc_header;
typedef struct { uint64_t size; void *part[11]; } venc_params;
typedef struct {
    uint64_t size;
    uint32_t target, peak, frame_bits, max_qp_key, max_qp, reserved;
} venc_rate;
typedef struct { uint64_t size; uint32_t type, mode; } venc_next_picture;

_Static_assert(sizeof(venc_preset) == 0x38, "preset");
_Static_assert(sizeof(venc_config) == 0x68, "config");
_Static_assert(sizeof(venc_region) == 0x20, "region");
_Static_assert(sizeof(venc_picture) == 0x20, "picture");
_Static_assert(sizeof(venc_picture_info) == 0x30, "picture_info");
_Static_assert(sizeof(venc_info) == 0x50, "info");
_Static_assert(offsetof(venc_info, picture) == 0x18, "picture");
_Static_assert(offsetof(venc_info, extra) == 0x30, "extra");
_Static_assert(sizeof(venc_output) == 0x28, "output");
_Static_assert(sizeof(venc_header) == 0x1A0, "header");
_Static_assert(sizeof(venc_params) == 0x60, "params");
_Static_assert(sizeof(venc_rate) == 0x20, "rate");

int sceVencQueryPreset(venc_preset *preset, venc_config *config, venc_start *start);
int sceVencQueryHeader(venc_config *config, void *header);
int sceVencQueryMemorySize(venc_config *config, venc_memory *memory);
int sceVencCreateEncoder(venc_config *config, venc_memory *memory, void **encoder);
int sceVencDeleteEncoder(void *encoder);
int sceVencStartEncode(void *encoder, venc_start *start);
int sceVencStopEncode(void *encoder);
int sceVencMapMemory(void *encoder, venc_region *region);
int sceVencUnmapMemory(void *encoder, venc_region *region);
int sceVencSetDecodedFrame(void *encoder, venc_picture *picture);
int sceVencGetCoded(void *encoder, venc_output *output);
int sceVencGetConfig(void *encoder, venc_params *params);
int sceVencSetConfig(void *encoder, venc_params *params);

#define NOT_READY 0x80C70101u
#define PARTIAL 0x80C70200u
#define H264_HEADER_SIZE 0x118
#define SETS_SIZE 0x1A0 /* VPS, SPS and PPS with their start codes */

static struct {
    void *encoder;
    int started, stuck, want_key, drew;
    uint32_t width, height, pitch, codec, inputs;
    uint32_t depth; /* bits a colour; 10 = P010 at the input */
    uint32_t factory_target; /* the rate Venc chose */
    uint32_t ceiling;        /* kbit/s it opened with: more was refused. 0 = none */
    venc_preset preset;
    venc_block38 config1;
    venc_block10 config2;
    venc_block20 config3;
    venc_config config;
    venc_block28 start1;
    venc_block10 start2, start3;
    venc_start start;
    venc_span span;
    venc_region region[2], input[VENC_INPUTS];
    venc_memory memory;
    os_memory work[3], frame[VENC_INPUTS], coded;
    uint8_t sets[SETS_SIZE];
    uint32_t sets_size;
} g;
static int g_leaks;
static uint32_t g_hung_height; /* where the encoder hung: only smaller sizes from then on. 0 = never */

static void add_set(const uint8_t *data, uint64_t size)
{
    static const uint8_t start[4] = {0, 0, 0, 1};
    if (size < 4 || size > 0x80)
        return;
    uint32_t prefix = memcmp(data, start, 4) && memcmp(data, start + 1, 3) ? 4u : 0u;
    if (g.sets_size + prefix + size > sizeof(g.sets))
        return;
    if (prefix) {
        memcpy(g.sets + g.sets_size, start, 4);
        g.sets_size += 4;
    }
    memcpy(g.sets + g.sets_size, data, size);
    g.sets_size += (uint32_t)size;
}

/* With 10 bits the encoder announces HDR (BT.2020 with the PQ curve) in a fixed header, and the headset
 * would paint an ordinary picture with it. Here the three bytes that say so become BT.709, in the SPS of
 * data, which has room for capacity bytes. What they are and that nothing else changes was found by
 * ps5-encoder (public domain). 1 = changed. */
static int announce_sdr(uint8_t *data, uint32_t *size, uint32_t capacity)
{
    static const uint8_t hdr[3] = {9, 16, 9};
    uint8_t plain[256], out[384];
    uint32_t start = 0, end, count = 0, length = 0, found = 0, zeros = 0;
    while (start + 4 < *size && (data[start] || data[start + 1] || data[start + 2] != 1 ||
                                 (data[start + 3] >> 1 & 0x3F) != 33))
        start++;
    if (start + 4 >= *size)
        return 0;
    start += 3;
    for (end = start; end < *size; end++)
        if (end + 2 < *size && !data[end] && !data[end + 1] && data[end + 2] <= 1)
            break;
    /* Without the 3 the encoder puts after two zeros, so that nothing looks like a start code. */
    for (uint32_t i = start; i < end; i++) {
        if (zeros >= 2 && data[i] == 3) {
            zeros = 0;
            continue;
        }
        if (count == sizeof(plain))
            return 0;
        plain[count++] = data[i];
        zeros = data[i] ? 0 : zeros + 1;
    }
    /* They sit at any bit; 24 bits that match in only one place are them. */
    for (uint32_t bit = 0; bit + 24 <= count * 8; bit++) {
        uint32_t same = 1;
        for (uint32_t i = 0; i < 24 && same; i++)
            same = (plain[(bit + i) >> 3] >> (7 - ((bit + i) & 7)) & 1) == (hdr[i >> 3] >> (7 - (i & 7)) & 1);
        if (same && found)
            return 0;
        if (same)
            found = bit;
    }
    if (!found)
        return 0;
    for (uint32_t i = 0; i < 24; i++) {
        uint8_t mask = (uint8_t)(0x80 >> ((found + i) & 7));
        if ((i & 7) == 7) /* 1, 1, 1 */
            plain[(found + i) >> 3] |= mask;
        else
            plain[(found + i) >> 3] &= (uint8_t)~mask;
    }
    zeros = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (length + 2 > sizeof(out))
            return 0;
        if (zeros >= 2 && plain[i] <= 3) {
            out[length++] = 3;
            zeros = 0;
        }
        out[length++] = plain[i];
        zeros = plain[i] ? 0 : zeros + 1;
    }
    if (*size - (end - start) + length > capacity)
        return 0;
    memmove(data + start + length, data + end, *size - end);
    memcpy(data + start, out, length);
    *size = *size - (end - start) + length;
    return 1;
}

/* NAL types present: bit 0 = key picture, bit 1 = parameters. */
static int scan(const uint8_t *data, uint32_t size)
{
    int found = 0;
    for (uint32_t i = 0; i + 3 < size && found != 3; i++) {
        if (data[i] || data[i + 1] || data[i + 2] != 1)
            continue;
        int type = g.codec == CODEC_HEVC ? data[i + 3] >> 1 & 0x3F : data[i + 3] & 0x1F;
        if (g.codec == CODEC_HEVC ? type >= 19 && type <= 21 : type == 5)
            found |= 1;
        if (type == (g.codec == CODEC_HEVC ? 32 : 7))
            found |= 2;
        if (g.codec == CODEC_HEVC ? type < 19 : type >= 1 && type < 5)
            break; /* ordinary picture: nothing else to look for */
    }
    return found;
}

static void close_encoder(void)
{
    int failed = g.stuck;
    for (uint32_t i = 0; i < g.inputs; i++)
        failed |= sceVencUnmapMemory(g.encoder, &g.input[i]) < 0;
    if (g.started)
        failed |= sceVencStopEncode(g.encoder) < 0;
    if (g.encoder)
        failed |= sceVencDeleteEncoder(g.encoder) < 0;
    if (failed) {
        /* The encoder may still be using the memory: giving it back to the system would be worse. */
        g_leaks++;
        g_hung_height = g.height;
        vr_log("  encoder: did not stop cleanly, memory kept (%d)\n", g_leaks);
    } else {
        for (int i = 0; i < 3; i++)
            os_memory_free(&g.work[i]);
        for (int i = 0; i < VENC_INPUTS; i++)
            os_memory_free(&g.frame[i]);
        os_memory_free(&g.coded);
    }
    memset(&g, 0, sizeof(g));
}

/* The real fps may pass the preset's 60: the bit budget is per picture. */
void venc_bitrate(uint32_t kbits, uint32_t fps)
{
    venc_rate rate = {.size = sizeof(rate)};
    venc_params params = {.size = sizeof(params)};
    params.part[2] = &rate;
    int result = g.encoder ? sceVencGetConfig(g.encoder, &params) : -1;
    if (result < 0 || !rate.target || !rate.peak)
        return;
    if (!g.factory_target) {
        g.factory_target = rate.target;
        vr_log("  encoder: factory rate %u (peak %u, %u bits a picture, QP up to %u/%u)\n",
               rate.target, rate.peak, rate.frame_bits, rate.max_qp_key, rate.max_qp);
    }
    if (!kbits)
        return;
    if (g.ceiling && kbits > g.ceiling)
        kbits = g.ceiling;
    uint64_t target = (uint64_t)kbits * 1000 * 60 / (fps ? fps : 60);
    if (g.factory_target < 100000) /* Venc uses kbit/s in some presets */
        target /= 1000;
    /* In low delay the encoder keeps the peak close to the target, and H.265 refuses every picture when
     * the peak goes over what its level allows. */
    uint32_t had[3] = {rate.target, rate.peak, rate.frame_bits};
    uint64_t peak = g.preset.usage == USAGE_LOW_DELAY ? target * rate.peak / rate.target : 2 * target;
    /* H.265 refuses the next picture if the peak changes after the first one. */
    if (!g.drew || g.codec != CODEC_HEVC) {
        rate.frame_bits = (uint32_t)(peak * rate.frame_bits / rate.peak);
        rate.peak = (uint32_t)peak;
    }
    rate.target = (uint32_t)target;
    result = sceVencSetConfig(g.encoder, &params);
    static uint32_t logged;
    if (result < 0 || vr_should_log(&logged))
        vr_log("  encoder: rate %u, peak %u, %u bits a picture (was %u, %u, %u) -> 0x%x\n", rate.target,
               rate.peak, rate.frame_bits, had[0], had[1], had[2], (uint32_t)result);
}

#define TRY(call)                                                       \
    do {                                                                \
        int result_ = (call);                                           \
        if (result_ < 0) {                                              \
            vr_log("  encoder: " #call " = 0x%x\n", (uint32_t)result_); \
            return -1;                                                  \
        }                                                               \
    } while (0)

#define NO_MEMORY (-2) /* a lower rate does not help: only a smaller size */

static int encode_once(void);

static int open_encoder(uint32_t codec, uint32_t depth, uint32_t width, uint32_t height, uint32_t kbits,
                        uint32_t usage, uint32_t inputs)
{
    g.codec = codec;
    g.depth = depth;
    g.width = width;
    g.height = height;
    g.pitch = (width + 255) & ~255u;
    g.preset = (venc_preset){.size = sizeof(g.preset), .codec = codec, .width = width,
                             .height = height, .depth = depth, .rate = 5994,
                             .usage = usage, .mode = 3,
                             .resource = g_resource, .one = 1};
    g.config1.size = sizeof(g.config1);
    g.config2.size = sizeof(g.config2);
    g.config3.size = sizeof(g.config3);
    g.config = (venc_config){.size = sizeof(g.config), .part = {&g.config1, &g.config2, &g.config3}};
    g.start1.size = codec == CODEC_HEVC ? 0x28 : 0x18;
    g.start2.size = g.start3.size = 0x10;
    g.start = (venc_start){.size = sizeof(g.start), .part = {&g.start1, &g.start2, &g.start3}};
    TRY(sceVencQueryPreset(&g.preset, &g.config, &g.start));
    /* Linear input with the pitch aligned to 256 points, like the system's capture: NV12, or P010. */
    g.config3.data[0] = 0x100;
    g.config3.data[1] = depth == 10 ? 0x90 : 0x7A;
    g.config3.data[2] = depth == 10 ? 0x78 : 0x6E;
    size_t coded = (g.config3.data[3] + 15u) & ~(size_t)15;
    if (!coded || coded > (32u << 20))
        coded = 4u << 20;

    venc_header header = {.size = codec == CODEC_HEVC ? sizeof(header) : H264_HEADER_SIZE};
    TRY(sceVencQueryHeader(&g.config, &header));
    for (int i = 0; i < (codec == CODEC_HEVC ? 3 : 2); i++)
        add_set(header.set[i].data, header.set[i].length);
    if (depth == 10 && !announce_sdr(g.sets, &g.sets_size, sizeof(g.sets)))
        vr_log("  encoder: the colours of the 10-bit header stay as they came\n");

    g.span.size = sizeof(g.span);
    g.region[0].size = g.region[1].size = sizeof(venc_region);
    g.memory = (venc_memory){sizeof(g.memory), &g.span, &g.region[0], &g.region[1]};
    TRY(sceVencQueryMemorySize(&g.config, &g.memory));
    if (os_memory_get(&g.work[0], g.span.length) || os_memory_get(&g.work[1], g.region[0].length) ||
        os_memory_get(&g.work[2], g.region[1].length) ||
        os_memory_get(&g.coded, coded + SETS_SIZE)) {
        vr_log("  encoder: no memory for %ux%u with %u bits (%u + %u + %u KiB)\n", width, height, depth,
               (uint32_t)(g.span.length >> 10), (uint32_t)(g.region[0].length >> 10),
               (uint32_t)(g.region[1].length >> 10));
        return NO_MEMORY;
    }
    g.span.address = g.work[0].address, g.span.length = g.work[0].size;
    for (int i = 0; i < 2; i++) {
        g.region[i].address = g.work[i + 1].address;
        g.region[i].length = g.work[i + 1].size;
    }
    TRY(sceVencCreateEncoder(&g.config, &g.memory, &g.encoder));
    if (!g.encoder)
        return -1;
    TRY(sceVencStartEncode(g.encoder, &g.start));
    g.started = 1;

    size_t line = (size_t)g.pitch * (depth == 10 ? 2 : 1), frame = line * ((height + 63) & ~63u) * 3 / 2;
    for (uint32_t i = 0; i < VENC_INPUTS; i++) {
        if (os_memory_get(&g.frame[i], frame))
            break;
        g.input[i] = (venc_region){.size = sizeof(venc_region), .length = g.frame[i].size,
                                   .address = g.frame[i].address, .flag = 1};
        int result = sceVencMapMemory(g.encoder, &g.input[i]);
        if (result < 0) {
            vr_log("  encoder: input %u refused (0x%x)\n", i, (uint32_t)result);
            os_memory_free(&g.frame[i]);
            break;
        }
        g.inputs++;
        uint8_t *chroma = (uint8_t *)g.frame[i].address + line * height;
        memset(chroma, 128, line * height / 2);
        for (size_t at = 0; depth == 10 && at < line * height / 2; at += 2)
            chroma[at] = 0;
    }
    if (g.inputs < inputs) {
        vr_log("  encoder: memory for %u inputs of %ux%u with %u bits, %u KiB each\n", g.inputs, width, height, depth,
               (uint32_t)(frame >> 10));
        return NO_MEMORY;
    }
    g.ceiling = kbits;
    venc_bitrate(kbits, (uint32_t)CONFIG->fps);

    /* Only counts as open if it really encodes: a rate that is too high only fails here. */
    return encode_once();
}

static int open_size(int codec, uint32_t depth, uint32_t width, uint32_t height, uint32_t inputs)
{
    /* Quarters of the bitrate; the last one leaves everything as the encoder prefers. */
    static const uint8_t quarters[] = {4, 3, 2, 1, 0};
    for (size_t attempt = 0; attempt < sizeof(quarters) && g_leaks < 2 && !venc_lost(); attempt++) {
        if (g_hung_height && height >= g_hung_height)
            return -1;
        uint32_t kbits = (uint32_t)CONFIG->bitrate * quarters[attempt] / 4;
        uint32_t usage = kbits ? USAGE_LOW_DELAY : USAGE_NORMAL;
        int result = open_encoder((uint32_t)codec, depth, width, height, kbits, usage, inputs);
        if (!result) {
            vr_log("  encoder: H.26%d %ux%u, %u bits, %u inputs, %u kbit/s asked, usage %u\n",
                   codec == CODEC_HEVC ? 5 : 4, g.width, g.height, depth, g.inputs, kbits, usage);
            return 0;
        }
        close_encoder();
        if (result == NO_MEMORY)
            break;
    }
    return -1;
}

#define DENIED 1 /* someone else has the slot; anything else that goes wrong is -1 */
static int open_with(uint32_t resource, uint32_t depth)
{
    static const uint16_t sizes[][2] = {{3840, 2160}, {2560, 1440}, {1920, 1080},
                                        {1280, 720}, {960, 540}, {640, 360}};
    if (arbiter_take(resource)) {
        arbiter_give_back();
        return DENIED;
    }
    /* With a single input half of the pictures are lost: a smaller size with two is better, down to 1080p.
     * Only then one will do. */
    for (uint32_t inputs = 2; inputs; inputs--)
        for (int codec = CONFIG->codec; codec >= CODEC_H264; codec--)
            for (size_t s = 0; s < sizeof(sizes) / sizeof(*sizes); s++) {
                if (sizes[s][0] > CONFIG->width || (sizes[s][1] > CONFIG->height && s < sizeof(sizes) / sizeof(*sizes) - 1))
                    continue;
                if (inputs == 2 && sizes[s][1] < 1080)
                    continue;
                for (uint32_t bits = codec == CODEC_HEVC ? depth : 8; bits >= 8; bits -= 2)
                    if (!open_size(codec, bits, sizes[s][0], sizes[s][1], inputs))
                        return 0;
            }
    arbiter_give_back();
    return -1;
}

#define BEST_TRIES 4
#define BEST_AGAIN_US 300000
int venc_open(int depth)
{
    if (g_leaks >= 2) {
        vr_log("  encoder: failed too often in this run, not opening again\n");
        return -1;
    }
    /* Whoever had the best slot (the PS5 screen of the service, a recording) may take a moment to let go of it,
     * and with the other one the video never goes above some 40 pictures a second. */
    for (size_t i = 0; i < sizeof(g_resources) / sizeof(*g_resources); i++)
        for (int tries = i ? 1 : BEST_TRIES; tries; tries--) {
            int result = open_with(g_resources[i], depth == 10 ? 10 : 8);
            if (!result)
                return 0;
            if (result != DENIED)
                break;
            if (tries > 1)
                sceKernelUsleep(BEST_AGAIN_US);
        }
    return -1;
}

void venc_close(void)
{
    if (g.encoder)
        close_encoder();
    arbiter_give_back();
}

uint32_t venc_inputs(void)
{
    return g.inputs;
}

void venc_input(uint32_t index, uint8_t **luma, uint8_t **chroma, uint32_t *pitch)
{
    *luma = g.frame[index].address;
    *pitch = g.pitch * (g.depth == 10 ? 2 : 1);
    *chroma = *luma + (size_t)*pitch * g.height;
}

void venc_size(uint32_t *width, uint32_t *height, uint32_t *codec)
{
    *width = g.width;
    *height = g.height;
    *codec = g.codec;
}

int venc_depth(void)
{
    return (int)g.depth;
}

void venc_key(void)
{
    g.want_key = 1;
}

/* Hands a picture to the encoder without waiting for it. Results come out in the same order. */
int venc_submit(uint32_t index)
{
    if (g.want_key) {
        venc_next_picture next = {.size = sizeof(next), .type = 1};
        venc_params params = {.size = sizeof(params)};
        params.part[1] = &next;
        g.want_key = 0;
        int result = sceVencSetConfig(g.encoder, &params);
        if (result < 0)
            vr_log("  encoder: whole picture request = 0x%x\n", (uint32_t)result);
    }
    venc_picture picture = {.size = sizeof(picture), .region = &g.input[index], .width = g.width,
                            .pitch = g.pitch, .height = g.height};
    TRY(sceVencSetDecodedFrame(g.encoder, &picture));
    g.drew = 1;
    return 0;
}

int venc_collect(const uint8_t **data, uint32_t *size, int *key)
{
    venc_span stream = {sizeof(stream), g.coded.size - SETS_SIZE, g.coded.address};
    venc_picture_info picture_info = {.size = sizeof(picture_info)};
    venc_block10 extra = {.size = sizeof(extra)};
    venc_info info = {.size = sizeof(info), .picture = &picture_info, .extra = &extra};
    venc_output output = {.size = sizeof(output), .stream = &stream, .info = &info};
    int result = sceVencGetCoded(g.encoder, &output);
    if ((uint32_t)result == NOT_READY)
        return 0;
    if ((result < 0 && (uint32_t)result != PARTIAL) || !stream.length ||
        stream.length > g.coded.size - SETS_SIZE) {
        vr_log("  encoder: no output (0x%x, %u bytes)\n", (uint32_t)result,
               (uint32_t)stream.length);
        g.stuck = 1;
        return -1;
    }
    uint8_t *at = g.coded.address;
    uint32_t length = (uint32_t)stream.length;
    int found = scan(at, length);
    *key = found & 1;
    if (*key && !(found & 2) && g.sets_size) {
        memmove(at + g.sets_size, at, length);
        memcpy(at, g.sets, g.sets_size);
        length += g.sets_size;
    } else if (*key && g.depth == 10) {
        announce_sdr(at, &length, (uint32_t)g.coded.size);
    }
    *data = at;
    *size = length;
    return 1;
}

void venc_stuck(void)
{
    g.stuck = 1;
}

/* One picture from start to end, to prove that the encoder works. */
static int encode_once(void)
{
    const uint8_t *data;
    uint32_t size;
    int key, result = venc_submit(0);
    uint64_t limit = vr_time_us() + 500000;
    while (!result && !(result = venc_collect(&data, &size, &key))) {
        if (vr_time_us() > limit) {
            vr_log("  encoder: no output\n");
            g.stuck = 1;
            return -1;
        }
        sceKernelUsleep(200);
    }
    return result < 0 ? -1 : 0;
}
