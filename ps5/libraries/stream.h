/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Internal parts of libOthervisorStream. */
#pragma once

#include "../../protocol/stream_proto.h"
#include "stream_api.h"
#include "stream_os.h"

extern stream_api *g_api;
#define CONFIG (g_api->config)

/* ---- stream_gpu.c ---- */

typedef struct {
    volatile uint32_t drawn, done;
    volatile uint64_t drawn_clock, done_clock;
    volatile uint32_t step, reserved; /* between two shaders of the same picture */
} gpu_marks;

typedef uint32_t *(*gpu_dma)(void *dcb, uint8_t engine, uint8_t dst, uint8_t dst_policy,
                             uint64_t to, uint8_t src, uint8_t src_policy, uint64_t from,
                             uint32_t bytes, uint8_t wait, uint8_t confirm, uint8_t block);

enum { GPU_NV12, GPU_TV, GPU_LENS }; /* the shaders */
typedef struct {
    uint64_t code; /* in memory the GPU sees, multiple of 256 */
    uint32_t resources[3], args_register;
} gpu_program;
size_t gpu_code_size(int shader);
gpu_program gpu_place(int shader, void *address);

typedef struct {
    const gpu_program *shader;
    const void *args;
    uint32_t groups_x, groups_y;
} gpu_work;

/* 1 = commands written. If the list of the game has no room, nothing useful was written.
 * Each work sees what the one before it wrote. */
int gpu_run(void *dcb, gpu_marks *marks, uint32_t sequence, const gpu_work *work, uint32_t count);
/* The same in a list of ours, for a game that flips from the CPU. list: memory the GPU sees, not in use. */
typedef int (*gpu_submit)(const void *packet);
int gpu_run_alone(gpu_submit submit, uint32_t *list, uint32_t capacity, gpu_marks *marks, uint32_t sequence,
                  const gpu_work *work, uint32_t count);
/* Only the mark at the end of the drawing: the CPU is the one who reads the image. */
int gpu_mark(void *dcb, gpu_marks *marks, uint32_t sequence);
int gpu_copy_image(void *dcb, gpu_marks *marks, uint32_t sequence, gpu_dma dma, uint64_t to,
                   uint64_t from, uint32_t bytes);

/* ---- stream_image.c ---- */

/* The game may draw the middle larger and the edges squeezed, for the PS VR2 to undo. lens takes a point
 * of the straight image (0 to 1 along one axis) to the point of its image. */
#define LENS 128
typedef struct {
    uint32_t x, y, width, height;
    float middle_x, middle_y; /* optical axis, 0 to 1 */
    int curved;
    float lens[2][LENS + 1]; /* horizontal and vertical */
    /* The part of the straight image that goes in the video, 0 to 1, across and down; part 0 = all of it. */
    float from[2], part[2];
} image_view;

typedef struct {
    int layout; /* AVR_STEREO or AVR_FLAT */
    int center;
    /* With one eye per slice, x keeps counting from the first to the second, as if they were side by side,
     * each with that many columns of 128 pixels. */
    uint32_t columns, rows, slices;
    float aspect; /* of what one eye sees: width / height */
    image_view view[2]; /* only the first in AVR_FLAT */
    /* Last, because it may change without changing the picture: where the game keeps each lens. */
    struct {
        uint64_t base;
        uint32_t count, reserved;
    } table[2][2];
} image_layout;
#define LAYOUT_BYTES offsetof(image_layout, table) /* what decides the sampling tables */

typedef struct {
    uint64_t columns, rows, luma, chroma, source;
    uint32_t pitch, red, green, blue, mask, scale, width, height;
    uint32_t deep; /* 1 = P010, 10 bits a colour in 16; only the GPU writes it */
    uint32_t overs; /* the layers over it; only the GPU mixes them */
    uint64_t over, seen;
} image_job; /* the same as nv12_args in stream_nv12.h */

/* 0 = a format the conversion does not know. */
int image_format(const stream_image *image, image_job *job);
/* The colours and the opacity of a layer over the image. 0 = none, or a format we cannot mix. */
typedef struct {
    uint64_t source[2], columns, rows;
    uint32_t red, green, blue, alpha;
} image_over; /* the same as nv12_layer in stream_nv12.h */
int image_over_format(const layer_over *over, image_over *out);
/* One pixel of the image of the game, as it is in memory; x and y as in image_view. */
uint32_t image_pixel(const image_layout *layout, uint64_t base, uint32_t x, uint32_t y);
/* NV12_STEP words per output column and line (stream_nv12.h). */
#define IMAGE_STEP 5
void image_tables(const image_layout *layout, uint32_t width, uint32_t height, uint32_t *columns,
                  uint32_t *rows);

/* The same tables for a layer over the image, with no weight where it does not reach. */
void image_over_tables(const image_layout *layout, uint32_t width, uint32_t height, uint32_t *columns, uint32_t *rows);

/* 4 words per column and line of the TV picture (stream_tv.h). */
void image_tv_tables(const image_layout *layout, uint32_t width, uint32_t height, uint32_t tv_columns,
                     uint32_t *columns, uint32_t *rows);

/* Where the TV picture falls on a layer over the image, in pixels of the layer: the first and the step, across and down.
 * A little smaller than the image under it, to show the subtitles too. */
void image_tv_place(const image_layout *under, const image_layout *over, uint32_t width, uint32_t height, float place[4]);

/* The same two tables made by the GPU (stream_lens.h), from the lens as it is when the picture is ready.
 * Fills the arguments, at most LENS_ARGS bytes, and returns the groups of the dispatch. */
#define LENS_ARGS 256
uint32_t image_lens_args(const image_layout *layout, uint32_t width, uint32_t height, uint64_t columns,
                         uint64_t rows, void *args);
uint32_t image_tv_lens_args(const image_layout *layout, uint32_t width, uint32_t height, uint32_t tv_columns,
                            uint64_t columns, uint64_t rows, void *args);
/* The shader on the CPU, to compare: entries that differ from what is in the tables. */
uint32_t image_lens_check(const void *args, uint32_t *total);

#define IMAGE_MAX_WIDTH 8192 /* of the image of the game, all slices together */
#define VIDEO_MAX_WIDTH 4096
#define VIDEO_MAX_HEIGHT 2304
typedef struct {
    uint32_t group[IMAGE_MAX_WIDTH / 4 + 2]; /* where 4 pixels in a row are */
    uint16_t pick[VIDEO_MAX_WIDTH + 16];     /* source column of each output column */
    uint32_t rows[VIDEO_MAX_HEIGHT * 2];     /* two source lines per output line */
} image_cpu;
typedef struct { /* one per thread: too large for the stack */
    uint32_t line[IMAGE_MAX_WIDTH + 16], out[2][VIDEO_MAX_WIDTH + 16];
} image_scratch;
/* The width image_convert has to read from each line. */
uint32_t image_line(const image_layout *layout, uint32_t width);
void image_cpu_tables(const image_layout *layout, uint32_t width, image_cpu *cpu);
void image_cpu_rows(const image_layout *layout, uint32_t height, uint32_t *rows);
/* Output lines [first, last), multiples of 2; width a multiple of 16. */
void image_convert(const image_job *job, const image_cpu *cpu, uint32_t source_width,
                   uint32_t first, uint32_t last, image_scratch *scratch);

/* ---- stream_venc.c ---- */

#define VENC_INPUTS 3
int venc_open(int depth); /* bits a colour, 8 or 10. Granted and ready: 0. Blocks for up to about 5 s. */
int venc_depth(void); /* what it opened with */
void venc_close(void);
int venc_lost(void); /* the system asked for the encoder back */
int venc_weak(void); /* opened, but with only part of the encoder */
uint32_t venc_inputs(void);
void venc_input(uint32_t index, uint8_t **luma, uint8_t **chroma, uint32_t *pitch);
void venc_size(uint32_t *width, uint32_t *height, uint32_t *codec);
void venc_key(void);
void venc_bitrate(uint32_t kbits, uint32_t fps);
int venc_submit(uint32_t index); /* 0 = ok; the picture stays in use until it is collected */
/* 1 = one picture came out, 0 = not yet, -1 = failed. The data is valid until the next call. */
int venc_collect(const uint8_t **data, uint32_t *size, int *key);
void venc_stuck(void); /* it never answered: closing must not free its memory */

/* ---- stream_net.c ---- */

int net_start(void);
void net_stop(void);
int net_connected(void);
void net_video(const avr_frame *frame, const uint8_t *data, uint32_t size);
void net_sound(const int16_t *samples, uint32_t sequence, uint64_t time);
void net_rumble(int hand, uint8_t strength);
int net_take_key(void);          /* 1 = the headset asked for a whole picture */
uint32_t net_bitrate(void);      /* kbit/s the network holds now */
/* 1 = connected. What the headset said about itself; battery = 255 when it did not. */
int net_headset(avr_device *device, uint32_t *latency_us);
int net_losing(void);            /* 1 = packets are not arriving */
int net_depth(void);             /* bits a colour the headset decodes in H.265 */
int net_view(float tangents[4]); /* 1 = the headset said what it shows of each eye (avr_view) */
extern int net_source;           /* AVR_FROM_* */
/* From whoever uses the network (stream_main.c or the service's screen.c): 1 = it is our turn to talk to
 * the headset. When it becomes 0, the session ends. */
int net_may_call(void);

/* ---- stream_record.c ---- */

#define LAYER_KNOWN 0x98 /* bytes of a listed layer that stream_main.c reads */
void record_start(stream_api *api); /* after every function of ours is there */
void record_stop(void);

/* ---- stream_main.c ---- */

void stream_mark(void); /* the person marked the moment; network thread */
size_t stream_status(char *out, size_t size); /* lines for state.txt */
uint32_t stream_fps(void); /* pictures a second wanted now */
/* Where each eye is in the game's image, from the layer it described. */
void stream_layout(image_layout *out, int64_t flip_arg, const stream_image *image);
/* The same for layer n over it, so that each point of the video is the same direction in both. 0 = none. */
int stream_over_layout(image_layout *out, const image_layout *under, int64_t flip_arg, const stream_image *image, int n);
/* The layers are there all the time and nearly always empty, and looking takes time from the game: a layer with
 * nothing for OVER_RESTS pictures is only looked at once every OVER_LOOKS. */
enum { OVER_RESTS = 30, OVER_LOOKS = 6 };

/* ---- stream_tv.c ---- */

typedef struct {
    int connected, losing, hot, charging;
    uint32_t fps, kbits, delay_us, battery;
} tv_facts;
/* Drawing thread. 1 = drawn at target, width across, 0 = not ours to draw, -1 = leave the picture that is there.
 * dcb = 0 draws in a list of our own, and the picture is only complete a little later. */
int tv_draw(void *dcb, const stream_image *image, int64_t flip_arg, uint64_t target, uint32_t width);
/* Drawing thread: TV_IMAGES images for a game that gave none, and their width. 0 = not yet, or no room. */
uint64_t tv_images(uint32_t *width);
void tv_find_images(uint64_t now); /* video thread, once the encoder has its memory */
int tv_ready(void); /* it has its memory already */
void tv_update(uint64_t now, uint32_t fps, uint32_t kbits); /* video thread, as often as it likes */
int tv_busy(void); /* the GPU still has a picture to draw */
void tv_release(void);

/* ---- a sample passed from the network thread to the game's threads ---- */

/* Two copies and a count for each. The writer, only one at a time, fills the copy not in use and then
 * points at it; a reader so late that the writer came back to the copy it is reading sees the count change
 * and takes the newer one. If that keeps happening, it takes the last one some reader got whole, kept in a
 * second pair. Nobody waits.
 * copies is STREAM_COPIES words of memory; size is a multiple of 4, the same in every call. */
#define STREAM_COPIES(type) (4 * sizeof(type) / 4) /* two of the writer's, two kept */
#define STREAM_TRIES 32
typedef struct {
    uint32_t current, count[2]; /* 0 = never written, odd = being written */
} stream_pair;
typedef struct {
    stream_pair fresh, kept;
    uint32_t keeping; /* a reader is writing the kept pair */
} stream_pass;

static inline void stream_publish(stream_pair *pair, uint32_t *copies, const void *data, size_t size)
{
    uint32_t next = !pair->current, count = pair->count[next]; /* only the writer changes them */
    uint32_t *to = copies + next * (size / 4);
    __atomic_store_n(&pair->count[next], count + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    for (size_t i = 0; i < size / 4; i++) {
        uint32_t word;
        __builtin_memcpy(&word, (const uint8_t *)data + i * 4, 4);
        __atomic_store_n(&to[i], word, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&pair->count[next], count + 2, __ATOMIC_RELEASE);
    __atomic_store_n(&pair->current, next, __ATOMIC_RELEASE);
}

/* One attempt: 1 = out is a whole copy. */
static inline int stream_copy(const stream_pair *pair, const uint32_t *copies, uint32_t *out, size_t words)
{
    uint32_t current = __atomic_load_n(&pair->current, __ATOMIC_ACQUIRE);
    uint32_t count = __atomic_load_n(&pair->count[current], __ATOMIC_ACQUIRE);
    if (!count || (count & 1))
        return 0;
    for (size_t i = 0; i < words; i++)
        out[i] = __atomic_load_n(&copies[current * words + i], __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return __atomic_load_n(&pair->count[current], __ATOMIC_RELAXED) == count;
}

/* 0 = nothing to give: nothing was published yet. out: aligned to 4. */
static inline int stream_take(stream_pass *pass, uint32_t *copies, void *out, size_t size)
{
    size_t words = size / 4;
    uint32_t *kept = copies + 2 * words;
    for (int attempt = 0; attempt < STREAM_TRIES; attempt++) {
        if (stream_copy(&pass->fresh, copies, (uint32_t *)out, words)) {
            if (!__atomic_exchange_n(&pass->keeping, 1, __ATOMIC_ACQUIRE)) {
                stream_publish(&pass->kept, kept, out, size);
                __atomic_store_n(&pass->keeping, 0, __ATOMIC_RELEASE);
            }
            return 1;
        }
        if (attempt >= 3 && stream_copy(&pass->kept, kept, (uint32_t *)out, words))
            return 1;
    }
    return 0;
}

/* ---- stream_pose.c ---- */

void pose_receive(const avr_state *state, uint64_t now);
void pose_forget(void);
int pose_active(void);
int pose_tracker(int device, uint32_t system, uint8_t *result);
int pose_locate(uint32_t system, uint32_t current, float pose[8]);
/* The headset pose (in its own room) the game used for the picture. 0 = not found. */
int pose_of_frame(uint64_t time, avr_frame *frame);
/* How the pictures since the last call found their pose: the very one we gave, one close to it, only by
 * the time, or none. */
enum { POSE_EXACT, POSE_NEAR, POSE_FAR, POSE_LOST, POSE_MATCHES };
void pose_matches(uint32_t out[POSE_MATCHES]);
void pose_trace_write(void); /* video thread: what the trace collected goes to the disk */

/* ---- stream_pad.c ---- */

void pad_receive(const avr_state *state, uint64_t now);
void pad_forget(void);
void pad_direct(const avr_pad *pad); /* only the service uses it */
int pad_hand(int hand, stream_hand *out);

/* ---- stream_sound.c ---- */

/* Several sources at once, each on its own thread. */
#define SOUND_SOURCES 9
void sound_mix(uint32_t source, const float *stereo, uint32_t frames);
