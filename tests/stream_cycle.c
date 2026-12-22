/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * stream_main.c turning the video on and off, with the graphics processor, the encoder, the network and the
 * memory imitated. The source is included whole, to reach what is inside it. */
#include "../ps5/libraries/stream_main.c"

#include "case.h"

#include <pthread.h>
#include <semaphore.h>

/* ---- what is imitated ---- */

static stream_config g_config;
static void *no_function(const char *name) { (void)name; return 0; }
static stream_api g_table = {.version = STREAM_API_VERSION, .config = &g_config, .title = "TEST",
                             .find = no_function};

/* memory: from malloc; what was given back is remembered */
static void *g_given[64];
static int g_given_count, g_held;

int os_memory_get(os_memory *memory, size_t size)
{
    memory->address = aligned_alloc(0x10000, (size + 0xFFFF) & ~(size_t)0xFFFF);
    if (!memory->address)
        return -1;
    memset(memory->address, 0, size);
    memory->size = size;
    g_held++;
    return 0;
}
void os_memory_free(os_memory *memory)
{
    if (!memory->address)
        return;
    g_given[g_given_count++ % 64] = memory->address;
    free(memory->address); /* whoever still writes there is caught by ASan */
    memset(memory, 0, sizeof(*memory));
    g_held--;
}
void os_memory_lend(void *address, size_t size) { (void)address, (void)size; }
void os_memory_unlend(void) {}
int os_memory_readable(const void *address, size_t size) { (void)address, (void)size; return 1; }

/* a flip may be stopped half way, where the picture's format is read */
static sem_t g_inside, g_resume;
static int g_hold;

int image_format(const stream_image *image, image_job *job)
{
    (void)image;
    memset(job, 0, sizeof(*job));
    if (__atomic_exchange_n(&g_hold, 0, __ATOMIC_ACQ_REL)) {
        sem_post(&g_inside);
        sem_wait(&g_resume);
    }
    return 1;
}
void image_tables(const image_layout *layout, uint32_t width, uint32_t height, uint32_t *columns,
                  uint32_t *rows)
{
    (void)layout, (void)width, (void)height;
    columns[0] = rows[0] = 1; /* in the memory that teardown gives back */
}
uint32_t image_line(const image_layout *layout, uint32_t width) { (void)layout; return width; }
void image_cpu_tables(const image_layout *layout, uint32_t width, image_cpu *cpu)
{
    (void)layout, (void)width, (void)cpu;
}
void image_cpu_rows(const image_layout *layout, uint32_t height, uint32_t *rows)
{
    (void)layout, (void)height, (void)rows;
}
void image_convert(const image_job *job, const image_cpu *cpu, uint32_t source_width, uint32_t first,
                   uint32_t last, image_scratch *scratch)
{
    (void)job, (void)cpu, (void)source_width, (void)first, (void)last, (void)scratch;
}
uint32_t image_lens_args(const image_layout *layout, uint32_t width, uint32_t height, uint64_t columns,
                         uint64_t rows, void *args)
{
    (void)layout, (void)width, (void)height, (void)columns, (void)rows, (void)args;
    return 1;
}
uint32_t image_lens_check(const void *args, uint32_t *total) { (void)args; *total = 0; return 0; }

/* the graphics processor: done as soon as asked */
size_t gpu_code_size(int shader) { (void)shader; return 256; }
gpu_program gpu_place(int shader, void *address) { (void)shader; return (gpu_program){(uint64_t)address, {0}, 0}; }
static int finished(gpu_marks *marks, uint32_t sequence)
{
    marks->drawn = marks->done = sequence;
    return 1;
}
int gpu_run(void *dcb, gpu_marks *marks, uint32_t sequence, const gpu_work *work, uint32_t count)
{
    (void)dcb, (void)work, (void)count;
    return finished(marks, sequence);
}
int gpu_run_alone(gpu_submit submit, uint32_t *list, uint32_t capacity, gpu_marks *marks, uint32_t sequence,
                  const gpu_work *work, uint32_t count)
{
    (void)submit, (void)list, (void)capacity, (void)work, (void)count;
    return finished(marks, sequence);
}
int gpu_mark(void *dcb, gpu_marks *marks, uint32_t sequence) { (void)dcb; return finished(marks, sequence); }
int gpu_copy_image(void *dcb, gpu_marks *marks, uint32_t sequence, gpu_dma dma, uint64_t to, uint64_t from,
                   uint32_t bytes)
{
    (void)dcb, (void)dma, (void)to, (void)from, (void)bytes;
    return finished(marks, sequence);
}

/* the encoder: gives back every picture at once */
static int g_encoders, g_opened, g_submitted, g_collected, g_refuse_open, g_lost;
static uint8_t g_plane[16];
static uint8_t g_coded[64];

int venc_open(void)
{
    if (g_refuse_open)
        return -1;
    g_encoders++, g_opened++;
    return 0;
}
void venc_close(void) { g_encoders--, g_lost = 0; }
int venc_lost(void) { return __atomic_load_n(&g_lost, __ATOMIC_ACQUIRE); }
uint32_t venc_inputs(void) { return VENC_INPUTS; }
void venc_input(uint32_t index, uint8_t **luma, uint8_t **chroma, uint32_t *pitch)
{
    (void)index;
    *luma = g_plane, *chroma = g_plane, *pitch = 16;
}
void venc_size(uint32_t *width, uint32_t *height, uint32_t *codec) { *width = 1280, *height = 720, *codec = 1; }
void venc_key(void) {}
void venc_bitrate(uint32_t kbits, uint32_t fps) { (void)kbits, (void)fps; }
int venc_submit(uint32_t index) { (void)index; g_submitted++; return 0; }
int venc_collect(const uint8_t **data, uint32_t *size, int *key)
{
    *data = g_coded, *size = sizeof(g_coded), *key = 1;
    g_collected++;
    return 1;
}
void venc_stuck(void) {}

/* the network */
static int g_watching, g_sent, g_net;
int net_start(void) { g_net++; return 0; }
void net_stop(void) { g_net--; }
int net_connected(void) { return __atomic_load_n(&g_watching, __ATOMIC_ACQUIRE); }
void net_video(const avr_frame *frame, const uint8_t *data, uint32_t size)
{
    (void)frame, (void)data, (void)size;
    __atomic_fetch_add(&g_sent, 1, __ATOMIC_RELEASE);
}
void net_rumble(int hand, uint8_t strength) { (void)hand, (void)strength; }
int net_take_key(void) { return 0; }
uint32_t net_bitrate(void) { return 20000; }

int tv_draw(void *dcb, const stream_image *image, int64_t flip_arg, uint64_t target)
{
    (void)dcb, (void)image, (void)flip_arg, (void)target;
    return 0;
}
void tv_update(uint64_t now, uint32_t fps, uint32_t kbits) { (void)now, (void)fps, (void)kbits; }
int tv_busy(void) { return 0; }
void tv_release(void) {}
void sound_mix(uint32_t source, const float *stereo, uint32_t frames) { (void)source, (void)stereo, (void)frames; }
int pose_tracker(int device, uint32_t system, uint8_t *result) { (void)device, (void)system, (void)result; return 0; }
int pose_locate(uint32_t system, uint32_t current, float pose[8]) { (void)system, (void)current, (void)pose; return 0; }
int pose_of_frame(uint64_t time, avr_frame *frame) { (void)time, (void)frame; return 0; }
void pose_matches(uint32_t out[POSE_MATCHES]) { memset(out, 0, POSE_MATCHES * sizeof(*out)); }
void pose_trace_write(void) {}
int pad_hand(int hand, stream_hand *out) { (void)hand, (void)out; return 0; }

int sceKernelCreateSema(void **sema, const char *name, uint32_t attributes, int start, int max,
                        const void *option)
{
    (void)name, (void)attributes, (void)max, (void)option;
    sem_t *out = malloc(sizeof(*out));
    sem_init(out, 0, (unsigned)start);
    *sema = out;
    return 0;
}
int sceKernelWaitSema(void *sema, int need, uint32_t *timeout_us)
{
    (void)need;
    for (uint32_t waited = 0; sem_trywait(sema); waited += 100) {
        if (timeout_us && waited >= *timeout_us)
            return -1;
        usleep(100);
    }
    return 0;
}
int sceKernelSignalSema(void *sema, int count) { (void)count; return sem_post(sema); }

/* ---- tools ---- */

static stream_image g_image = {.base = 0x1000, .width = 1280, .height = 720, .columns = 10, .rows = 6,
                               .slices = 1};
static int64_t g_flips;

static void flip(void)
{
    stream_flip((void *)1, &g_image, ++g_flips);
}

static void start(void)
{
    stream_config_defaults(&g_config);
    g_config.video = 1;
    g_config.gpu = 1;
    g_config.daemon = 0;
    g_config.record = 0;
    g_config.fps = 1000; /* no picture is skipped for coming early */
    g_api = &g_table;
    sem_init(&g_inside, 0, 0);
    sem_init(&g_resume, 0, 0);
}

static void *flip_thread(void *arg)
{
    (void)arg;
    flip();
    return 0;
}

static int g_closed;
static void *teardown_thread(void *arg)
{
    (void)arg;
    teardown();
    __atomic_store_n(&g_closed, 1, __ATOMIC_RELEASE);
    return 0;
}

/* Sets up, stops a flip half way and starts closing. */
static void close_under_a_flip(pthread_t *render, pthread_t *video)
{
    start();
    __atomic_store_n(&g_through_gpu, 1, __ATOMIC_RELEASE);
    CHECK(!setup() && g_ready == 1);
    g_hold = 1;
    pthread_create(render, 0, flip_thread, 0);
    sem_wait(&g_inside);
    pthread_create(video, 0, teardown_thread, 0);
}

/* ---- cases ---- */

static void waits_for_the_flip(void)
{
    pthread_t render, video;
    close_under_a_flip(&render, &video);
    usleep(300000); /* much longer than any fixed pause */
    CHECK(!__atomic_load_n(&g_closed, __ATOMIC_ACQUIRE), "closed under a flip");
    CHECK(!g_given_count, "gave memory back under a flip");
    sem_post(&g_resume);
    pthread_join(render, 0);
    pthread_join(video, 0);
    CHECK(g_closed && !g_stuck && !g_encoders && !g_held, "stuck %d, %d encoders, %d pieces of memory",
          g_stuck, g_encoders, g_held);
}

static void flip_that_never_ends(void)
{
    pthread_t render, video;
    close_under_a_flip(&render, &video);
    uint64_t before = vr_time_us();
    pthread_join(video, 0); /* the wait has a limit */
    CHECK(vr_time_us() - before < 10000000, "%llu us", (unsigned long long)(vr_time_us() - before));
    CHECK(g_stuck && !g_slot_count && !g_ready);
    CHECK(!g_given_count && g_held == 1, "gave memory back with a flip inside");
    sem_post(&g_resume); /* it may still write where it was writing */
    pthread_join(render, 0);
}

int main(void)
{
    run_case("closing waits for a flip under way", waits_for_the_flip);
    run_case("a flip that never ends keeps the memory", flip_that_never_ends);
    return finish("stream_cycle");
}
