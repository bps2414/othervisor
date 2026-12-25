/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * stream_main.c turning the video on and off, with the graphics processor, the encoder, the network and the
 * memory imitated. The source is included whole, to reach what is inside it. */
#include "../ps5/libraries/stream_main.c"

#include "case.h"

#include <math.h>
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
    __atomic_fetch_add(&g_held, 1, __ATOMIC_RELEASE);
    return 0;
}
void os_memory_free(os_memory *memory)
{
    if (!memory->address)
        return;
    g_given[g_given_count++ % 64] = memory->address;
    free(memory->address); /* whoever still writes there is caught by ASan */
    memset(memory, 0, sizeof(*memory));
    __atomic_fetch_sub(&g_held, 1, __ATOMIC_RELEASE);
}
void os_memory_lend(void *address, size_t size) { (void)address, (void)size; }
void os_memory_unlend(void) {}
int os_memory_peek(const void *address, size_t size) { (void)size; return (uint64_t)address > 0x10000; }
int os_memory_readable(const void *address, size_t size) { (void)address, (void)size; return 1; }

/* a flip may be stopped half way, where the picture's format is read */
static sem_t g_inside, g_resume;
static int g_hold;

int image_over_format(const layer_over *over, image_over *out) { (void)over, (void)out; return 1; }
void image_over_tables(const image_layout *layout, uint32_t width, uint32_t height, uint32_t *columns, uint32_t *rows)
{
    (void)layout, (void)width, (void)height, (void)columns, (void)rows;
}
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
static int g_encoders, g_opened, g_refuse_open, g_lost;
static uint8_t g_plane[16];
static uint8_t g_coded[64];

int venc_depth(void) { return 8; }
int pose_active(void) { return 1; }
int net_depth(void) { return 8; }
int net_view(float tangents[4]) { (void)tangents; return 0; }
int venc_open(int depth)
{
    (void)depth;
    if (__atomic_load_n(&g_refuse_open, __ATOMIC_ACQUIRE))
        return -1;
    __atomic_fetch_add(&g_encoders, 1, __ATOMIC_RELEASE);
    __atomic_fetch_add(&g_opened, 1, __ATOMIC_RELEASE);
    return 0;
}
void venc_close(void)
{
    __atomic_fetch_sub(&g_encoders, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&g_lost, 0, __ATOMIC_RELEASE);
}
int venc_lost(void) { return __atomic_load_n(&g_lost, __ATOMIC_ACQUIRE); }
int venc_weak(void) { return 0; }
uint32_t venc_inputs(void) { return VENC_INPUTS; }
void venc_input(uint32_t index, uint8_t **luma, uint8_t **chroma, uint32_t *pitch)
{
    (void)index;
    *luma = g_plane, *chroma = g_plane, *pitch = 16;
}
void venc_size(uint32_t *width, uint32_t *height, uint32_t *codec) { *width = 1280, *height = 720, *codec = 1; }
void venc_key(void) {}
void venc_bitrate(uint32_t kbits, uint32_t fps) { (void)kbits, (void)fps; }
int venc_submit(uint32_t index) { (void)index; return 0; }
int venc_collect(const uint8_t **data, uint32_t *size, int *key)
{
    *data = g_coded, *size = sizeof(g_coded), *key = 1;
    return 1;
}
void venc_stuck(void) {}

/* the network */
static int g_watching, g_sent, g_net;
int net_start(void) { g_net++; return 0; } /* module_start and module_stop only */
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

int tv_draw(void *dcb, const stream_image *image, int64_t flip_arg, uint64_t target, uint32_t width)
{
    (void)dcb, (void)image, (void)flip_arg, (void)target, (void)width;
    return 0;
}
int tv_ready(void) { return 0; }
void tv_update(uint64_t now, uint32_t fps, uint32_t kbits) { (void)now, (void)fps, (void)kbits; }
int tv_busy(void) { return 0; }
void tv_release(void) {}
uint32_t image_pixel(const image_layout *layout, uint64_t base, uint32_t x, uint32_t y) { return (void)layout, (void)base, x ^ y; }
uint64_t tv_images(uint32_t *width) { return *width = 0, 0; }
void tv_find_images(uint64_t now) { (void)now; }
int sceVideoOutOpen(int a, int b, int c, const void *d) { return (void)a, (void)b, (void)c, (void)d, -1; }
int sceVideoOutRegisterBuffers2(int a, int b, int c, const void *d, int e, const void *f, int g, void *h) { return (void)a, (void)b, (void)c, (void)d, (void)e, (void)f, (void)g, (void)h, -1; }
int sceVideoOutIsFlipPending(int a) { return (void)a, 0; }
int sceVideoOutUnregisterBuffers(int a, int b) { return (void)a, (void)b, -1; }
int sceVideoOutSubmitFlip(int a, int b, uint32_t c, int64_t d) { return (void)a, (void)b, (void)c, (void)d, -1; }
void record_start(stream_api *api) { (void)api; }
void record_stop(void) {}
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

/* ---- the module as the game loads and unloads it ---- */

#define SEEN(value) __atomic_load_n(&(value), __ATOMIC_ACQUIRE)
#define PUT(value, to) __atomic_store_n(&(value), to, __ATOMIC_RELEASE)

static const stream_api *const g_argument = &g_table;

static void load(void)
{
    start();
    g_config.fps = 120;
    CHECK(!module_start(sizeof(g_argument), &g_argument));
    CHECK(g_table.flip && g_table.give_back && g_table.lend && g_table.stop && g_net == 1);
}

static void unload(void)
{
    module_stop(0, 0);
    CHECK(!SEEN(g_encoders) && !SEEN(g_held) && !g_net, "%d encoders, %d pieces of memory, %d network",
          SEEN(g_encoders), SEEN(g_held), g_net);
    module_stop(0, 0); /* a second time does nothing */
}

/* The game drawing until a value gets there; 0 = it did not in time. */
static int draw_until(const int *value, int wanted, int milliseconds)
{
    for (int i = 0; i < milliseconds / 2; i++) {
        flip();
        if (__atomic_load_n(value, __ATOMIC_ACQUIRE) == wanted)
            return 1;
        usleep(2000);
    }
    return 0;
}

static int draw_until_sent(int more)
{
    int before = SEEN(g_sent);
    for (int i = 0; i < 2000 && SEEN(g_sent) < before + more; i++) {
        flip();
        usleep(2000);
    }
    return SEEN(g_sent) >= before + more;
}

static void on_and_off(void)
{
    load();
    CHECK(!draw_until(&g_opened, 1, 200), "an encoder with nobody watching");
    CHECK(!SEEN(g_held), "memory with nobody watching");
    PUT(g_watching, 1);
    CHECK(draw_until_sent(20), "%d sent", SEEN(g_sent));
    PUT(g_watching, 0); /* the headset leaves: after a while the encoder and the memory go back */
    CHECK(draw_until(&g_encoders, 0, 4000));
    CHECK(draw_until(&g_held, 0, 1000));
    PUT(g_watching, 1);
    CHECK(draw_until_sent(5) && SEEN(g_opened) == 2, "%d opened", SEEN(g_opened));
    unload();
}

static void suspend_and_resume(void)
{
    static char lent[64];
    load();
    PUT(g_watching, 1);
    CHECK(draw_until_sent(5));
    g_table.give_back(); /* returns once everything is released */
    CHECK(!SEEN(g_encoders) && !SEEN(g_held), "%d encoders, %d pieces of memory", SEEN(g_encoders),
          SEEN(g_held));
    CHECK(!draw_until(&g_opened, 2, 200), "opened while suspended");
    g_table.lend(lent, sizeof(lent));
    CHECK(draw_until_sent(5) && SEEN(g_opened) == 2, "%d opened", SEEN(g_opened));
    unload();
}

static void encoder_taken_back(void)
{
    load();
    PUT(g_watching, 1);
    CHECK(draw_until_sent(5));
    PUT(g_lost, 1);
    CHECK(draw_until(&g_held, 0, 2000) && !SEEN(g_encoders));
    CHECK(!draw_until(&g_opened, 2, 300), "no pause before trying again");
    unload();
}

static void encoder_that_does_not_open(void)
{
    PUT(g_refuse_open, 1);
    load();
    PUT(g_watching, 1);
    CHECK(!draw_until(&g_held, 1, 100) || draw_until(&g_held, 0, 500), "kept memory with no encoder");
    CHECK(!SEEN(g_opened) && !SEEN(g_sent));
    unload();
}

static int g_stop_drawing;
static void *game_thread(void *arg)
{
    (void)arg;
    while (!SEEN(g_stop_drawing)) {
        flip();
        usleep(500);
    }
    return 0;
}

static void unloaded_while_drawing(void)
{
    pthread_t game;
    load();
    PUT(g_watching, 1);
    pthread_create(&game, 0, game_thread, 0);
    for (int i = 0; i < 2000 && SEEN(g_sent) < 20; i++)
        usleep(1000);
    CHECK(SEEN(g_sent) >= 20, "%d sent", SEEN(g_sent));
    unload();
    PUT(g_stop_drawing, 1);
    pthread_join(game, 0);
}

/* A game that loads stops drawing for some seconds: whoever is in the session stays in it. */
static void stops_to_load(void)
{
    static const struct { uint64_t still; int watching, left, stays; } cases[] = {
        {1000000, 1, 0, 1}, {5000000, 1, 0, 1}, {15000000, 1, 0, 1}, {21000000, 1, 0, 0},
        {5000000, 0, 0, 0}, /* nobody to keep: the PS5 screen is worth more */
        {2000000, 1, 1, 1}, {4000000, 1, 1, 0}, /* turned VR off */
    };
    start();
    g_config.daemon = 1;
    CHECK(!net_may_call(), "before the first picture");
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        flip();
        PUT(g_watching, cases[i].watching);
        if (cases[i].left)
            stream_left();
        g_last_flip = vr_time_us() - cases[i].still;
        CHECK(net_may_call() == cases[i].stays, "case %zu", i);
    }
    flip(); /* drawing again takes it back */
    g_last_flip = vr_time_us() - 5000000;
    CHECK(net_may_call());
}

/* Lists as a game may give them: with a count that cannot be, with a second layer. */
static void other_layers(void)
{
    static uint64_t layers[PICTURE_LAYER_STEP] = {[0] = 0x10, [PICTURE_LAYER_STEP / 2] = 0x13};
    const uint64_t lists[][2] = {{(uint64_t)layers, 1}, {(uint64_t)layers, 0xFFFFFFFF}, {(uint64_t)layers, 2}, {0, 0}};
    start();
    for (int i = 0; i < 400 && !g_listed.ready; i++)
        stream_layers(lists[i / 16 % 4], 0);
    CHECK(g_listed.ready && g_listed.count == 2 && g_listed.which == 2, "%x of %u", g_listed.which, g_listed.count);
    write_layers();
    for (int i = 0; i < 400; i++)
        stream_layers(lists[i / 16 % 4], 0);
    CHECK(!g_listed.ready, "the same kind twice");
    stream_mark();
    stream_layers(lists[2], 0);
    CHECK(g_listed.ready && g_listed.which == 3, "%x", g_listed.which);
    write_layers();
    for (int i = 0; i < 4; i++)
        stream_layers(lists[i], 1);
    stream_layers(0, 1);
    CHECK(stream_marked() && !stream_marked(), "one photo for each mark");
}

/* The layer over the picture may be of another size and see more or less: each point is still the same direction. */
static void over_the_picture(void)
{
    static const stream_image image = {.width = 4000, .height = 2040, .columns = 32, .rows = 16, .slices = 1,
                                       .over = {{.type = LAYER_STEREO, .width = 1000, .height = 1000},
                                                {.type = LAYER_PANEL, .width = 1920, .height = 1080}}};
    static uint32_t list[3 * PICTURE_LAYER_STEP];
    game_layer below = {.type = LAYER_STEREO}, over = {.type = LAYER_STEREO};
    game_panel panel = {.type = LAYER_PANEL, .width = 2, .height = 1, .position = {0, 0.5f, -2}, .orientation = {0, 0, 0, 1}};
    image_layout under, out;
    for (int i = 0; i < 2; i++) {
        below.eye[i].width = 2000, below.eye[i].height = 2040, below.eye[i].x = (uint32_t)i * 2000;
        over.eye[i].width = over.eye[i].height = 1000;
        for (int k = 0; k < 4; k++)
            below.tangents[i][k] = 1.0f + 0.2f * (float)k, over.tangents[i][k] = 2.0f;
    }
    memcpy(list, &below, sizeof(below));
    memcpy(list + PICTURE_LAYER_STEP, &over, sizeof(over));
    memcpy(list + 2 * PICTURE_LAYER_STEP, &panel, sizeof(panel));
    start();
    stream_layer(0, 77, list, 1);
    stream_layout(&under, 77, &image);
    CHECK(!stream_over_layout(&out, &under, 77, &image, 0), "no second layer");
    stream_layer(0, 78, list, 3);
    stream_layout(&under, 78, &image);
    CHECK(stream_over_layout(&out, &under, 78, &image, 0) && out.columns == 8 && out.view[1].width == 1000);
    /* from 1 of 2 to the left of the middle to 1.2 of 2 to the right */
    CHECK(fabsf(out.view[0].from[0] - 0.25f) < 1e-4f && fabsf(out.view[0].part[0] - 0.55f) < 1e-4f, "%f %f",
          (double)out.view[0].from[0], (double)out.view[0].part[0]);
    CHECK(fabsf(out.view[0].middle_x - 0.5f) < 1e-4f);
    /* 2 m away, 2 m wide: a tangent of 1 to the left is 2 m, and the left eye is already 3.2 cm to that side */
    CHECK(stream_over_layout(&out, &under, 78, &image, 1) && out.columns == 15);
    CHECK(fabsf(out.view[0].from[0] - (-0.516f)) < 1e-4f && fabsf(out.view[1].from[0] - (-0.484f)) < 1e-4f, "%f %f",
          (double)out.view[0].from[0], (double)out.view[1].from[0]);
    CHECK(fabsf(out.view[0].part[0] - 2.2f) < 1e-4f && fabsf(out.view[0].middle_x - 0.484f) < 1e-4f, "%f %f",
          (double)out.view[0].part[0], (double)out.view[0].middle_x);
    CHECK(fabsf(out.view[0].middle_y - 1.0f) < 1e-4f, "half a metre up: %f", (double)out.view[0].middle_y);
    CHECK(!stream_over_layout(&out, &under, 78, &image, 2));
    under.layout = AVR_FLAT;
    CHECK(!stream_over_layout(&out, &under, 78, &image, 0));
}

static void wrong_version(void)
{
    start();
    g_table.version = STREAM_API_VERSION + 1;
    CHECK(!module_start(sizeof(g_argument), &g_argument));
    CHECK(!g_table.flip && !g_table.stop && !g_net, "turned something on");
    module_stop(0, 0);
}

int main(void)
{
    run_case("closing waits for a flip under way", waits_for_the_flip);
    run_case("a flip that never ends keeps the memory", flip_that_never_ends);
    run_case("video on while someone watches, off after", on_and_off);
    run_case("suspending releases everything, resuming opens again", suspend_and_resume);
    run_case("an encoder the system takes back", encoder_taken_back);
    run_case("an encoder that does not open", encoder_that_does_not_open);
    run_case("unloaded while the game draws", unloaded_while_drawing);
    run_case("a game that stops to load keeps its session", stops_to_load);
    run_case("lists with other layers", other_layers);
    run_case("a layer over the picture", over_the_picture);
    run_case("another version of the library turns nothing on", wrong_version);
    return finish("stream_cycle");
}
