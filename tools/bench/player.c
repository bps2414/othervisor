/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Plays back, on a PC, what a game asked of the streaming (ps5/libraries/stream_record.c), with the code of the PS5
 * itself: which picture goes, which is dropped, layers, poses, buttons, sound and network. The graphics processor,
 * the encoder and the memory are stand-ins, so a fault of theirs does not show here: the GPU is done as soon as it is
 * asked, and the encoder gives the pictures of a video made before.
 *
 *     player play   CALLS PICTURES [once]    from data/, the folder of the settings
 *     player sample SECONDS PICTURES         writes data/calls.bin as a simple game would, to try all this
 *
 * PICTURES: for each picture of the video, three words (order, whole, bytes) and its bytes. */
#include "../../ps5/libraries/stream_main.c"

#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { CALL_SKIP, CALL_FLIP, CALL_LAYER, CALL_TRACKER, CALL_LOCATE, CALL_HAND, CALL_RUMBLE, CALL_SOUND, CALL_LEND,
       CALL_GIVE_BACK, CALL_QUIET, CALL_LEFT, CALL_TV, CALL_LOST, CALLS };
static const char *const g_names[CALLS] = {"", "pictures", "layers", "head and hands", "coordinates", "buttons", "vibration", "sound",
                                           "memory lent", "memory back", "waits for quiet", "left VR", "TV pictures", "lost"};

static stream_config g_config;
static volatile sig_atomic_t g_end;
static void stop(int signal) { (void)signal; g_end = 1; }
static void on_pace(uint32_t period, int32_t slower) { (void)period, (void)slower; }
static void *no_function(const char *name) { (void)name; return 0; }
static stream_api g_table = {.version = STREAM_API_VERSION, .config = &g_config, .title = "PLAYER", .find = no_function,
                             .pace = on_pace};

/* ---- memory ---- */

int os_memory_get(os_memory *memory, size_t size)
{
    size = (size + 0xFFFF) & ~(size_t)0xFFFF;
    *memory = (os_memory){.address = aligned_alloc(0x10000, size), .size = size};
    if (memory->address)
        memset(memory->address, 0, size);
    return memory->address ? 0 : -1;
}
void os_memory_free(os_memory *memory)
{
    free(memory->address);
    memset(memory, 0, sizeof(*memory));
}
void os_memory_lend(void *address, size_t size) { (void)address, (void)size; }
void os_memory_unlend(void) {}
int os_memory_peek(const void *address, size_t size) { (void)address, (void)size; return 0; }
int os_memory_readable(const void *address, size_t size) { (void)address, (void)size; return 0; }
size_t os_memory_left(void) { return (size_t)1 << 30; }

int sceKernelCreateSema(void **sema, const char *name, uint32_t attributes, int start, int max, const void *option)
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

/* ---- graphics processor: done as soon as asked ---- */

size_t gpu_code_size(int shader) { (void)shader; return 256; }
gpu_program gpu_place(int shader, void *address) { (void)shader; return (gpu_program){(uint64_t)address, {0}, 0}; }
static int finished(gpu_marks *marks, uint32_t sequence)
{
    marks->drawn_clock = marks->done_clock = 0;
    __atomic_store_n(&marks->drawn, sequence, __ATOMIC_RELEASE);
    __atomic_store_n(&marks->done, sequence, __ATOMIC_RELEASE);
    return 1;
}
int gpu_run(void *dcb, gpu_marks *marks, uint32_t sequence, const gpu_work *work, uint32_t count)
{
    (void)dcb, (void)work, (void)count;
    return finished(marks, sequence);
}
int gpu_run_alone(gpu_submit submit, uint32_t *list, uint32_t capacity, gpu_marks *marks, uint32_t sequence, const gpu_work *work, uint32_t count)
{
    (void)submit, (void)list, (void)capacity, (void)work, (void)count;
    return finished(marks, sequence);
}
int gpu_mark(void *dcb, gpu_marks *marks, uint32_t sequence) { (void)dcb; return finished(marks, sequence); }
int gpu_copy_image(void *dcb, gpu_marks *marks, uint32_t sequence, gpu_dma dma, uint64_t to, uint64_t from, uint32_t bytes)
{
    (void)dcb, (void)dma, (void)to, (void)from, (void)bytes;
    return finished(marks, sequence);
}

/* ---- encoder: the pictures of a video, with the time a real one takes ---- */

#define ENCODE_US 7000
static struct { uint32_t key, size; const uint8_t *data; } *g_pictures;
static uint32_t g_picture_count, g_picture, g_want_key = 1, g_submitted, g_collected;
static uint64_t g_submit_at[16];
static uint8_t *g_plane;

static int load_pictures(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return -1;
    uint32_t head[3];
    while (fread(head, 4, 3, file) == 3) {
        g_pictures = realloc(g_pictures, (g_picture_count + 1) * sizeof(*g_pictures));
        uint8_t *data = malloc(head[2]);
        if (fread(data, 1, head[2], file) != head[2])
            return -1;
        g_pictures[g_picture_count].key = head[1];
        g_pictures[g_picture_count].size = head[2];
        g_pictures[g_picture_count++].data = data;
    }
    fclose(file);
    return g_picture_count ? 0 : -1;
}
int venc_open(int depth) { (void)depth; g_plane = g_plane ? g_plane : calloc(1, 4096 * 2304 * 4); return 0; }
int venc_depth(void) { return 8; }
void venc_close(void) { g_submitted = g_collected = 0; }
int venc_lost(void) { return 0; }
int venc_weak(void) { return 0; }
uint32_t venc_inputs(void) { return VENC_INPUTS; }
void venc_input(uint32_t index, uint8_t **luma, uint8_t **chroma, uint32_t *pitch) { (void)index; *luma = *chroma = g_plane, *pitch = 4096; }
void venc_size(uint32_t *width, uint32_t *height, uint32_t *codec) { *width = (uint32_t)g_config.width, *height = (uint32_t)g_config.height, *codec = 1; }
void venc_key(void) { __atomic_store_n(&g_want_key, 1, __ATOMIC_RELEASE); }
void venc_bitrate(uint32_t kbits, uint32_t fps) { (void)kbits, (void)fps; }
int venc_submit(uint32_t index) { (void)index; g_submit_at[g_submitted++ % 16] = vr_time_us(); return 0; }
int venc_collect(const uint8_t **data, uint32_t *size, int *key)
{
    if (g_collected == g_submitted || vr_time_us() - g_submit_at[g_collected % 16] < ENCODE_US)
        return 0;
    g_collected++;
    if (__atomic_exchange_n(&g_want_key, 0, __ATOMIC_ACQ_REL))
        for (uint32_t i = 0; i < g_picture_count && !g_pictures[g_picture].key; i++)
            g_picture = (g_picture + 1) % g_picture_count;
    *data = g_pictures[g_picture].data, *size = g_pictures[g_picture].size, *key = (int)g_pictures[g_picture].key;
    g_picture = (g_picture + 1) % g_picture_count;
    return 1;
}
void venc_stuck(void) {}

/* ---- the TV is not here ---- */

int tv_draw(void *dcb, const stream_image *image, int64_t flip_arg, uint64_t target, uint32_t width)
{
    (void)dcb, (void)image, (void)flip_arg, (void)target, (void)width;
    return 0;
}
uint64_t tv_images(uint32_t *width) { return *width = 0, 0; }
void tv_find_images(uint64_t now) { (void)now; }
void tv_update(uint64_t now, uint32_t fps, uint32_t kbits) { (void)now, (void)fps, (void)kbits; }
int tv_busy(void) { return 0; }
void tv_release(void) {}
int sceVideoOutOpen(int a, int b, int c, const void *d) { return (void)a, (void)b, (void)c, (void)d, -1; }
int sceVideoOutRegisterBuffers2(int a, int b, int c, const void *d, int e, const void *f, int g, void *h) { return (void)a, (void)b, (void)c, (void)d, (void)e, (void)f, (void)g, (void)h, -1; }
int sceVideoOutIsFlipPending(int a) { return (void)a, 0; }
int sceVideoOutUnregisterBuffers(int a, int b) { return (void)a, (void)b, -1; }
int sceVideoOutSubmitFlip(int a, int b, uint32_t c, int64_t d) { return (void)a, (void)b, (void)c, (void)d, -1; }

/* ---- playing ---- */

static uint8_t *g_calls;
static size_t g_calls_size;
static uint32_t g_count[CALLS];
/* The head this run gave for each moment asked: the game drew with the one of its own run. */
static struct { uint64_t time; float pose[8]; } g_given[256];
static uint32_t g_given_count;

static void see(uint64_t time, const uint8_t *result)
{
    g_given[g_given_count % 256].time = time;
    memcpy(g_given[g_given_count++ % 256].pose, result + 0x60, 32);
}
static void redraw(game_layer *layer)
{
    for (uint32_t i = 0; i < 256; i++)
        if (layer->time && g_given[i].time == layer->time) {
            memcpy(layer->position, g_given[i].pose, 12);
            memcpy(layer->orientation, g_given[i].pose + 4, 16);
        }
}

static void one(uint32_t kind, const uint8_t *data, size_t size, int64_t moved)
{
    uint32_t w[4] = {0};
    int64_t facts[2] = {0};
    memcpy(w, data, size < sizeof(w) ? size : sizeof(w));
    memcpy(facts, data, size < sizeof(facts) ? size : sizeof(facts));
    static float silence[2048 * 2];
    static uint32_t list[4];
    switch (kind) {
    case CALL_FLIP: {
        stream_image image;
        if (size < 16 + sizeof(image))
            return;
        memcpy(&image, data + 16, sizeof(image));
        image.layer[LENS_ON] = 0; /* its tables were not written down */
        g_table.flip(facts[1] ? list : 0, &image, facts[0]);
        break;
    }
    case CALL_LAYER: {
        static _Alignas(8) uint8_t layers[(OVERS + 1) * PICTURE_LAYER_STEP * 4];
        uint32_t count = (uint32_t)facts[1];
        if (size - 16 > sizeof(layers) || !count || count > OVERS + 1)
            return;
        memcpy(layers, data + 16, size - 16);
        for (uint32_t i = 0; i < count; i++) {
            game_layer *layer = (game_layer *)(layers + i * PICTURE_LAYER_STEP * 4);
            if (layer->type == LAYER_STEREO && layer->time) {
                layer->time += (uint64_t)moved;
                redraw(layer);
            }
        }
        g_table.layer((uint32_t)(facts[1] >> 32), facts[0], layers, count);
        break;
    }
    case CALL_TRACKER: {
        _Alignas(8) uint8_t result[0x1A8] = {0};
        memcpy(result, data + 8, 0x60);
        *(uint64_t *)(result + 0x10) += (uint64_t)moved;
        if (g_table.tracker((int)w[0], w[1], result) && !w[0])
            see(*(uint64_t *)(result + 0x10), result);
        break;
    }
    case CALL_LOCATE: {
        float pose[8];
        g_table.locate(w[0], w[1], pose);
        break;
    }
    case CALL_HAND: {
        stream_hand hand;
        memset(&hand, 0, sizeof(hand));
        g_table.hand((int)w[0], &hand);
        break;
    }
    case CALL_RUMBLE:
        g_table.rumble((int)w[0], (uint8_t)w[1]);
        break;
    case CALL_SOUND:
        g_table.sound(w[0], silence, w[1] > 2048 ? 2048 : w[1]);
        break;
    case CALL_LEND:
        g_table.lend((void *)facts[0], (size_t)facts[1]);
        break;
    case CALL_GIVE_BACK:
        g_table.give_back();
        break;
    case CALL_QUIET:
        g_table.quiet();
        break;
    case CALL_LEFT:
        g_table.left();
        break;
    case CALL_LOST:
        g_count[CALL_LOST] = w[0];
        return;
    default:
        break;
    }
    g_count[kind]++;
}

/* Every call at its time. Late, the next ones go at once, as in a game that was held up. */
static void play(size_t from, uint64_t start)
{
    uint64_t begin = vr_time_us();
    int64_t moved = (int64_t)(begin - start);
    for (size_t at = from; at + 8 <= g_calls_size && !g_end;) {
        uint32_t size = *(uint32_t *)(g_calls + at), kind = *(uint32_t *)(g_calls + at + 4);
        if (size < 8 || (size & 7) || at + size > g_calls_size) {
            printf("player: the file is cut or damaged at %zu\n", at);
            break;
        }
        if (kind != CALL_SKIP && kind < CALLS && size >= 16) {
            uint64_t due = *(uint64_t *)(g_calls + at + 8) + (uint64_t)moved, now = vr_time_us();
            if (due > now)
                usleep((useconds_t)(due - now));
            one(kind, g_calls + at + 16, size - 16, moved);
        }
        at += size;
    }
}

static int play_file(const char *path, int once)
{
    struct {
        char magic[8];
        uint32_t version, config_size;
        uint64_t start;
        char title[16];
    } head;
    FILE *file = fopen(path, "rb");
    if (!file || fread(&head, sizeof(head), 1, file) != 1 || memcmp(head.magic, "AVRCALL", 8)) {
        printf("player: %s is not a recording of calls\n", path);
        return 2;
    }
    int width = g_config.width, height = g_config.height;
    if (head.version != STREAM_API_VERSION) {
        printf("player: recorded with version %u of the streaming, and this is %d: record it again\n", head.version, STREAM_API_VERSION);
        return 2;
    }
    if (head.config_size == sizeof(g_config) && fread(&g_config, sizeof(g_config), 1, file) != 1)
        return 2;
    long from = (long)(sizeof(head) + head.config_size);
    fseek(file, 0, SEEK_END);
    g_calls_size = (size_t)(ftell(file) - from);
    fseek(file, from, SEEK_SET);
    g_calls = malloc(g_calls_size + 8);
    g_calls_size = fread(g_calls, 1, g_calls_size, file) & ~(size_t)7;
    fclose(file);
    /* The size of the video there is; and nothing of the network of who recorded. */
    g_config.width = width, g_config.height = height;
    g_config.codec = CODEC_H264, g_config.depth = 8, g_config.center = 0, g_config.calls = 0, g_config.record = 0;
    g_config.daemon = 0, g_config.headset = 0, g_config.gpu = 1;
    static char title[17];
    memcpy(title, head.title, 16);
    g_table.title = title;
    printf("player: %s, %zu KiB of calls\n", title, g_calls_size >> 10);
    return -once;
}

/* ---- a game to record ---- */

static void sample_game(double seconds)
{
    static uint32_t list[4];
    game_layer layer = {.type = LAYER_STEREO, .image_width = 4000, .image_height = 2040,
                        .eye = {{2000, 2040, 0, 0}, {2000, 2040, 2000, 0}},
                        .tangents = {{1.84f, 0.95f, 1.33f, 1.33f}, {0.95f, 1.84f, 1.33f, 1.33f}}, .orientation = {0, 0, 0, 1}};
    stream_image image = {.base = 0x10000000, .width = 4000, .height = 2040, .columns = 32, .rows = 16, .slices = 1,
                          .words = {0x100000, 0x32u << 20, 0, 0x1Bu << 20 | 6 | 5 << 3 | 4 << 6}, .layer = {LAYER_STEREO}};
    uint64_t start = vr_time_us(), end = start + (uint64_t)(seconds * 1e6);
    for (int64_t frame = 1; vr_time_us() < end && !g_end; frame++) {
        layer.time = vr_time_us() + 20000;
        for (int device = 0; device < 3; device++) {
            _Alignas(8) uint8_t result[0x1A8] = {0};
            *(uint32_t *)(result + 8) = 1;
            *(uint64_t *)(result + 0x10) = layer.time;
            if (g_table.tracker(device, 0, result) && !device) {
                memcpy(layer.position, result + 0x60, 12);
                memcpy(layer.orientation, result + 0x70, 16);
            }
        }
        for (int hand = 0; hand < 2; hand++) {
            stream_hand out;
            memset(&out, 0, sizeof(out));
            g_table.hand(hand, &out);
        }
        float quiet[256 * 2] = {0};
        g_table.sound(0, quiet, 256);
        layer.flip_arg = frame;
        g_table.layer(0, frame, &layer, 1);
        g_table.flip(list, &image, frame);
        uint64_t next = start + (uint64_t)frame * 16667, now = vr_time_us();
        if (next > now)
            usleep((useconds_t)(next - now));
    }
}

int main(int count, char **words)
{
    setvbuf(stdout, 0, _IOLBF, 0);
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    if (count < 4 || load_pictures(words[3])) {
        printf("player: play CALLS PICTURES [once], or sample SECONDS PICTURES\n");
        return 2;
    }
    int sample = !strcmp(words[1], "sample"), once = count > 4;
    stream_config_defaults(&g_config);
    g_config.video = g_config.head = g_config.hands = 1;
    g_config.sound = SOUND_HEADSET;
    sscanf(getenv("PLAYER_SIZE") ? getenv("PLAYER_SIZE") : "2560x1280", "%dx%d", &g_config.width, &g_config.height);
    if (sample)
        g_config.calls = 600;
    else if (play_file(words[2], once) > 0)
        return 2;
    const stream_api *argument = &g_table;
    module_start(sizeof(argument), &argument);
    if (!g_table.flip) {
        printf("player: the network is taken\n");
        return 2;
    }
    if (sample) {
        sample_game(atof(words[2]));
    } else {
        uint64_t first = 0;
        for (size_t at = 0; at + 16 <= g_calls_size && !first; at += *(uint32_t *)(g_calls + at) ? *(uint32_t *)(g_calls + at) : 8)
            if (*(uint32_t *)(g_calls + at + 4) != CALL_SKIP)
                first = *(uint64_t *)(g_calls + at + 8);
        do
            play(0, first);
        while (!once && !g_end);
        for (uint32_t i = 1; i < CALLS; i++)
            if (g_count[i])
                printf("player: %u %s\n", g_count[i], g_names[i]);
    }
    char status[4096];
    status[stream_status(status, sizeof(status) - 1)] = '\0';
    printf("%s", status);
    module_stop(0, 0);
    return 0;
}
