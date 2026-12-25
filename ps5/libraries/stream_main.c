/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * libOthervisorStream: takes the picture the game just sent to the headset screen, compresses it and hands
 * it to the network or to a file.
 *
 * The render thread (stream_flip) only adds GPU commands to the list of the game. All the rest runs on the
 * thread "othervisor-video": if it falls behind, the picture is dropped and the game does not wait. */
#include "stream.h"

stream_api *g_api;

/* ---- layers the game described ---- */

typedef struct {
    uint32_t type, reserved0;
    uint32_t image_width, image_height;
    uint32_t reserved1[6];
    struct {
        uint32_t width, height, x, y;
    } eye[2];
    float tangents[2][4]; /* left, right, up, down */
    float position[3];
    float orientation[4];
    uint32_t reserved2;
    uint64_t time;
    int64_t flip_arg;
} game_layer;
_Static_assert(offsetof(game_layer, eye) == 0x28, "eye");
_Static_assert(offsetof(game_layer, tangents) == 0x48, "tangents");
_Static_assert(offsetof(game_layer, position) == 0x68, "position");
_Static_assert(offsetof(game_layer, orientation) == 0x74, "orientation");
_Static_assert(offsetof(game_layer, time) == 0x88, "time");
_Static_assert(sizeof(game_layer) <= PICTURE_LAYER_STEP * 4, "game_layer");
_Static_assert(sizeof(game_layer) == LAYER_KNOWN, "LAYER_KNOWN");

#define LAYERS 16
static struct {
    uint32_t lock;
    int64_t flip_arg;
    game_layer layer, over[OVERS]; /* type 0 = there is none */
} g_layers[LAYERS];
static uint32_t g_next_layer;

static void stream_layer(uint32_t index, int64_t flip_arg, const void *layer, uint32_t count)
{
    (void)index;
    uint32_t next = __atomic_load_n(&g_next_layer, __ATOMIC_RELAXED);
    uint32_t slot = next % LAYERS;
    if (__atomic_exchange_n(&g_layers[slot].lock, 1, __ATOMIC_ACQUIRE))
        return; /* never block the render thread */
    g_layers[slot].flip_arg = 0;
    memcpy(&g_layers[slot].layer, layer, sizeof(game_layer));
    for (uint32_t i = 0; i < OVERS; i++) {
        g_layers[slot].over[i].type = 0;
        if (i + 1 < count)
            memcpy(&g_layers[slot].over[i], (const uint32_t *)layer + (i + 1) * PICTURE_LAYER_STEP, sizeof(game_layer));
    }
    g_layers[slot].flip_arg = flip_arg;
    __atomic_store_n(&g_layers[slot].lock, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_next_layer, next + 1, __ATOMIC_RELEASE);
}

/* What the game lists. The first layer is the picture and the others go over it. Each new kind goes to the log once,
 * and all of them when the person marks a moment. */
enum { KINDS = 24 };
static int g_mark_layers, g_mark_photo;

void stream_mark(void)
{
    __atomic_store_n(&g_mark_layers, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&g_mark_photo, 1, __ATOMIC_RELEASE);
}

static int stream_marked(void)
{
    return __atomic_exchange_n(&g_mark_photo, 0, __ATOMIC_ACQ_REL);
}

static void write_layer(const char *from, uint32_t i, const uint64_t *layer, uint32_t bytes)
{
    vr_log("  layer %u of %s: type=0x%x\n", i, from, (uint32_t)layer[0]);
    for (uint32_t at = 0; at < bytes / 8; at += 2) {
        uint64_t next = at + 1 < bytes / 8 ? layer[at + 1] : 0;
        if (layer[at] || next)
            vr_log("    +0x%x: %X %X\n", at * 8, layer[at], next);
    }
}

/* Writing takes longer than a picture: the game leaves a copy and helper_thread writes it. */
static struct {
    int ready;
    uint32_t count, which; /* a bit for each to write */
    uint64_t layer[LISTED][PICTURE_LAYER_STEP / 2];
} g_listed;

static void write_layers(void)
{
    if (!__atomic_load_n(&g_listed.ready, __ATOMIC_ACQUIRE))
        return;
    vr_log("  layers of the picture: %u\n", g_listed.count);
    for (uint32_t i = 0; i < g_listed.count; i++)
        if (g_listed.which >> i & 1)
            write_layer("the picture", i, g_listed.layer[i], sizeof(g_listed.layer[i]));
    __atomic_store_n(&g_listed.ready, 0, __ATOMIC_RELEASE);
}

/* list: where the layers are, one after the other, and how many. registered: before there is any picture. */
static void stream_layers(const void *list, int registered)
{
    static uint32_t calls, seen[KINDS], known;
    if (__atomic_load_n(&g_listed.ready, __ATOMIC_ACQUIRE))
        return;
    int all = !registered && __atomic_exchange_n(&g_mark_layers, 0, __ATOMIC_ACQ_REL);
    if ((!registered && !all && ++calls % 16) || !os_memory_peek(list, 16))
        return;
    uint64_t first = ((const uint64_t *)list)[0], count = ((const uint32_t *)list)[2];
    uint32_t bytes = (registered ? LAYER_STEP : PICTURE_LAYER_STEP) * 4, which = 0;
    if (first & 7 || !count || count > LISTED || !os_memory_peek((const void *)first, count * bytes))
        return;
    for (uint32_t i = 0; i < count; i++) {
        const uint64_t *layer = (const uint64_t *)(first + i * bytes);
        uint32_t kind = i << 16 | (uint32_t)(layer[0] & 0xFFFF), k = 0;
        if (registered) {
            write_layer("a registered image", i, layer, bytes);
            continue;
        }
        while (k < known && seen[k] != kind)
            k++;
        if (all || (i && k == known && known < KINDS))
            which |= 1u << i;
        if (i && k == known && known < KINDS)
            seen[known++] = kind;
        memcpy(g_listed.layer[i], layer, sizeof(g_listed.layer[i]));
    }
    if (!which)
        return;
    g_listed.count = (uint32_t)count;
    g_listed.which = which;
    __atomic_store_n(&g_listed.ready, 1, __ATOMIC_RELEASE);
}

enum { LAYER_NONE, LAYER_FOUND, LAYER_OTHER /* not the one of this flip: the newest */ };
static int find_layers(int64_t flip_arg, game_layer *out, int n, game_layer *over)
{
    uint32_t next = __atomic_load_n(&g_next_layer, __ATOMIC_ACQUIRE);
    int have_other = 0;
    game_layer other_layer = {0}, other_over = {0};
    for (uint32_t i = 0; i < LAYERS && i < next; i++) {
        uint32_t slot = (next - 1 - i) % LAYERS;
        if (__atomic_exchange_n(&g_layers[slot].lock, 1, __ATOMIC_ACQUIRE))
            continue;
        int matched = g_layers[slot].flip_arg == flip_arg;
        if (matched) {
            *out = g_layers[slot].layer;
            *over = g_layers[slot].over[n];
        } else if (!have_other) {
            other_layer = g_layers[slot].layer;
            other_over = g_layers[slot].over[n];
            have_other = 1;
        }
        __atomic_store_n(&g_layers[slot].lock, 0, __ATOMIC_RELEASE);
        if (matched)
            return LAYER_FOUND;
    }
    if (!have_other)
        return LAYER_NONE;
    *out = other_layer;
    *over = other_over;
    return LAYER_OTHER;
}

static int find_layer(int64_t flip_arg, game_layer *out)
{
    game_layer over;
    return find_layers(flip_arg, out, 0, &over);
}

/* ---- pictures being worked on ---- */

enum { SLOT_FREE, SLOT_GPU, SLOT_BUSY /* being converted or encoded */ };
typedef struct {
    int state;
    uint32_t sequence;
    uint64_t taken; /* when the game handed it over */
    int64_t flip_arg;
    int by_gpu; /* the tables in memory are of this picture only */
    uint32_t drawn; /* g_drawn at that moment */
    int layout;
    image_layout tables_of; /* columns = 0: no tables yet */
    image_layout over_tables_of[OVERS];
    int over_of[OVERS]; /* which layer of the game each of the picture is */
    image_job job;
    uint32_t source_width, source_bytes;
    os_memory raw; /* only in BY_COPY */
    image_cpu cpu;
    avr_frame frame;  /* filled when it goes to the encoder */
    uint64_t encoding; /* when that was */
} slot;

/* Memory the GPU reads and writes, one for each picture being worked on. */
typedef struct {
    gpu_marks marks;
    uint8_t reserved0[256 - sizeof(gpu_marks)];
    image_job args;
    uint8_t reserved1[256 - sizeof(image_job)];
    uint8_t lens[LENS_ARGS];
    uint32_t columns[VIDEO_MAX_WIDTH * IMAGE_STEP];
    uint32_t rows[VIDEO_MAX_HEIGHT * IMAGE_STEP];
    uint32_t seen[OVERS]; /* written by the GPU: the layer had something */
    image_over over[OVERS]; /* the layers over the picture, and their tables */
    uint32_t over_columns[OVERS][VIDEO_MAX_WIDTH * IMAGE_STEP];
    uint32_t over_rows[OVERS][VIDEO_MAX_HEIGHT * IMAGE_STEP];
    uint32_t list[256] __attribute__((aligned(256))); /* commands of our own, when the CPU flips */
} gpu_slot;

#define SLOTS VENC_INPUTS
static slot g_slots[SLOTS];
static uint32_t g_slot_count;
static os_memory g_shared; /* gpu_slot[SLOTS] and, at the end, the code of the shaders */
static gpu_program g_program, g_lens;
static gpu_submit g_submit;
static gpu_dma g_dma;
static uint32_t g_width, g_height, g_codec;
static uint32_t g_image_bytes; /* of the largest image seen */
static int g_through_gpu;      /* the flip comes in the GPU list */
static void *g_offer;          /* memory the game reserved and does not use */
static size_t g_offer_size;
static int g_suspended;        /* 1 = asked, 2 = all released */
static int g_stuck;            /* the GPU did not let go of the memory: no video until the game closes */

static int g_ready;     /* the render thread may take pictures */
static int g_flipping;  /* calls of stream_flip under way: teardown waits for them */
/* Who converts: the GPU, the CPU on a copy made by the GPU, or the CPU straight from the image of the game,
 * which only draws on it again two pictures later. */
enum { BY_GPU, BY_COPY, BY_CPU };
static const char *const g_mode_names[] = {"GPU", "CPU, on a copy", "CPU, straight from the image"};
static int g_mode;
static uint32_t g_sequence;
static uint64_t g_next_take;
static uint32_t g_drawn; /* pictures the game drew, sent or not */
static uint64_t g_last_flip; /* 0 = the game has not drawn in VR yet */
static uint32_t g_over_seen[OVERS]; /* g_drawn when each layer over the picture last had something */
static int g_left;           /* the game turned VR off after that */
static int g_gave_up;        /* no video until the game closes */
static int g_asleep;         /* the headset is on, but on nobody's head: no pictures */
static uint32_t g_fps;       /* asked for in config.ini, or 60 when the game could not */
static int g_running;
static void *g_thread, *g_helper;

/* ---- measures ---- */

typedef struct {
    uint32_t count, max;
    uint64_t sum;
} measure;

static void add(measure *m, uint32_t value)
{
    m->count++;
    m->sum += value;
    if (value > m->max)
        m->max = value;
}

static uint32_t mean(const measure *m)
{
    return m->count ? (uint32_t)(m->sum / m->count) : 0;
}

static struct {
    measure convert, encode, total, submit, send;
    uint32_t frames, no_slot, late, failed, keys, other_layer;
    uint32_t stale, stale_most; /* pictures whose lens changed after we read it, and how much, 1e-6 */
    uint32_t bent, bend; /* pictures whose lens differs from the one before; largest change, 1e-6 */
    uint64_t bytes;
} g_now, g_recorded;
/* Written on the render thread, exchanged to 0 on the video thread in report(). */
static struct {
    uint32_t no_slot, failed, bent, bend;
} g_render_stats;
static uint32_t g_last_fps, g_last_drawn /* by the game */, g_last_kbits, g_last_convert, g_last_encode, g_last_dropped;


/* ---- render thread ---- */

/* In the registered layer: +0x44 = 1 turns it on, and from +0x48 each eye has two tables, the horizontal
 * and the vertical one, with one number per pixel (format described in Ghost VR, warp.h). */
#define LENS_ON 17
#define LENS_EYE 24 /* words per eye */
#define FORMAT_32_FLOAT 22

static int lens_readable(uint64_t base, uint32_t bytes)
{
    static struct { uint64_t base; uint32_t bytes; int ok; } known[16];
    static uint32_t next;
    for (uint32_t i = 0; i < 16; i++)
        if (known[i].base == base && known[i].bytes == bytes)
            return known[i].ok;
    uint32_t i = next++ % 16;
    known[i].base = base;
    known[i].bytes = bytes;
    known[i].ok = os_memory_readable((const void *)base, bytes);
    return known[i].ok;
}

static int sample_lens(uint64_t base, uint32_t count, float *out)
{
    const float *from = (const float *)base;
    for (uint32_t i = 0; i <= LENS; i++) {
        float at = (float)i / LENS * (float)count - 0.5f;
        at = at < 0.0f ? 0.0f : at > (float)(count - 1) ? (float)(count - 1) : at;
        uint32_t k = (uint32_t)at < count - 1 ? (uint32_t)at : count - 2;
        float value = from[k] + (from[k + 1] - from[k]) * (at - (float)k);
        if (!(value > -0.1f && value < 1.1f) || (i && value < out[i - 1] - 0.001f))
            return 0;
        out[i] = value;
    }
    return out[LENS] > out[0] + 0.1f;
}

static int read_lens(const uint32_t *table, image_layout *out, uint32_t eye, uint32_t line)
{
    uint64_t base = ((uint64_t)table[0] | (uint64_t)(table[1] & 0xFF) << 32) << 8;
    uint32_t count = ((table[1] >> 30) | (table[2] & 0xFFF) << 2) + 1;
    if (!base || (table[1] >> 20 & 0x1FF) != FORMAT_32_FLOAT || count < 16 ||
        !lens_readable(base, count * 4))
        return 0;
    out->table[eye][line].base = base;
    out->table[eye][line].count = count;
    return sample_lens(base, count, out->view[eye].lens[line]);
}

static void fill_lens(image_layout *out, const uint32_t *layer)
{
    static uint32_t logged, refused;
    if (layer[0] != LAYER_STEREO || !(layer[LENS_ON] & 0xFF))
        return;
    for (uint32_t eye = 0; eye < 2; eye++) {
        const uint32_t *table = layer + LENS_ON + 1 + eye * LENS_EYE;
        image_view *view = &out->view[eye];
        if (!read_lens(table, out, eye, 0) || !read_lens(table + 8, out, eye, 1)) {
            if (vr_should_log(&refused))
                vr_log("  video: lens table ignored:%x %x %x %x, %x %x %x %x\n", table[0],
                       table[1], table[2], table[3], table[8], table[9], table[10], table[11]);
            memset(out->view[0].lens, 0, sizeof(view->lens));
            memset(out->view[1].lens, 0, sizeof(view->lens));
            out->view[0].curved = 0;
            return;
        }
        view->curved = 1;
    }
    if (vr_should_log(&logged))
        for (uint32_t i = 0; i < 4; i++) {
            const float *lens = out->view[i >> 1].lens[i & 1];
            vr_log("  video: lens %u: %d %d %d %d %d %d %d %d %d (thousandths)\n", i,
                   (int)(lens[0] * 1000), (int)(lens[16] * 1000), (int)(lens[32] * 1000),
                   (int)(lens[48] * 1000), (int)(lens[64] * 1000), (int)(lens[80] * 1000),
                   (int)(lens[96] * 1000), (int)(lens[112] * 1000), (int)(lens[128] * 1000));
        }
}

/* The sides of what one eye draws, and of what the headset shows of it: the rest stays out of the video. */
static void cut_sides(image_view *view, int down, float low, float high, float low_shown, float high_shown)
{
    float all = low + high;
    low_shown = low_shown < low ? low_shown : low;
    high_shown = high_shown < high ? high_shown : high;
    view->from[down] = (low - low_shown) / all;
    view->part[down] = (low_shown + high_shown) / all;
}

void stream_layout(image_layout *out, int64_t flip_arg, const stream_image *image)
{
    game_layer layer;
    memset(out, 0, sizeof(*out)); /* it is compared whole with memcmp */
    out->columns = image->columns;
    out->rows = image->rows;
    out->slices = image->slices;
    out->layout = AVR_FLAT;
    out->view[0] = (image_view){0, 0, image->width, image->height, 0.5f, 0.5f, 0, {{0}}, {0}, {0}};
    if (!find_layer(flip_arg, &layer) || layer.type != LAYER_STEREO)
        return;
    out->layout = AVR_STEREO;
    out->center = CONFIG->center;
    for (int i = 0; i < 2; i++) {
        image_view *view = &out->view[i];
        const float *t = layer.tangents[i];
        *view = (image_view){layer.eye[i].x, layer.eye[i].y, layer.eye[i].width,
                             layer.eye[i].height, 0.5f, 0.5f, 0, {{0}}, {0}, {0}};
        if (view->width < 16 || view->height < 16 || view->x + view->width > image->width ||
            view->y + view->height > image->height)
            *view = image->slices == 2
                        ? (image_view){0, 0, image->width, image->height, 0.5f, 0.5f, 0, {{0}}, {0}, {0}}
                        : (image_view){(uint32_t)i * image->width / 2, 0, image->width / 2,
                                       image->height, 0.5f, 0.5f, 0, {{0}}, {0}, {0}};
        if (image->slices == 2)
            view->x += (uint32_t)i * image->columns * 128;
        if (t[0] > 0.1f && t[1] > 0.1f && t[2] > 0.1f && t[3] > 0.1f) {
            view->middle_x = t[0] / (t[0] + t[1]);
            view->middle_y = t[2] / (t[2] + t[3]);
            if (!i)
                out->aspect = (t[0] + t[1]) / (t[2] + t[3]);
        } else if (!i) {
            out->aspect = (float)view->width / (float)view->height;
        }
    }
    float shown[4];
    for (int i = 0; i < 2 && CONFIG->view && net_view(shown); i++) {
        const float *t = layer.tangents[i];
        if (!(t[0] > 0.1f && t[1] > 0.1f && t[2] > 0.1f && t[3] > 0.1f))
            break;
        cut_sides(&out->view[i], 0, t[0], t[1], shown[i ? 1 : 0], shown[i ? 0 : 1]);
        cut_sides(&out->view[i], 1, t[2], t[3], shown[2], shown[3]);
    }
    fill_lens(out, image->layer);
}

/* A flat layer, in front of the person. */
typedef struct {
    uint32_t type, order;
    uint32_t image_width, image_height;
    uint32_t reserved[8];
    uint32_t space;
    float width, height; /* meters */
    float position[3];
    float orientation[4];
} game_panel;
_Static_assert(offsetof(game_panel, space) == 0x30, "space");

#define HALF_EYES 0.032f /* meters from the middle of the head to each eye */
static int over_axis(const game_layer *below, const game_layer *layer, int eye, int down, float *start, float *size)
{
    const float *b = &below->tangents[eye][down * 2];
    if (!(b[0] > 0.1f && b[1] > 0.1f))
        return 0;
    float all = b[0] + b[1];
    if (layer->type == LAYER_STEREO) {
        const float *t = &layer->tangents[eye][down * 2];
        if (!(t[0] > 0.1f && t[1] > 0.1f))
            return 0;
        *start = (t[0] - b[0]) / (t[0] + t[1]);
        *size = all / (t[0] + t[1]);
        return 1;
    }
    const game_panel *panel = (const game_panel *)layer;
    float far = -panel->position[2], wide = down ? panel->height : panel->width;
    if (!(far > 0.05f) || !(wide > 0.01f))
        return 0;
    /* where the first line of the view of this eye falls on the panel, 0 to 1 */
    float middle = down ? -panel->position[1] : panel->position[0] - (eye ? HALF_EYES : -HALF_EYES);
    *start = (-b[0] * far - middle) / wide + 0.5f;
    *size = all * far / wide;
    return 1;
}

int stream_over_layout(image_layout *out, const image_layout *under, int64_t flip_arg, const stream_image *image, int n)
{
    game_layer below, layer;
    const layer_over *over = &image->over[n];
    if (!over->type || under->layout != AVR_STEREO || !find_layers(flip_arg, &below, n, &layer) || layer.type != over->type)
        return 0;
    memset(out, 0, sizeof(*out));
    out->layout = AVR_STEREO;
    out->center = under->center;
    out->columns = (over->width + 127) / 128;
    out->rows = (over->height + 127) / 128;
    out->slices = 1;
    for (int i = 0; i < 2; i++) {
        image_view *view = &out->view[i];
        *view = (image_view){0, 0, over->width, over->height, 0.5f, 0.5f, 0, {{0}}, {0}, {0}};
        if (layer.type == LAYER_STEREO && layer.eye[i].width >= 16 && layer.eye[i].height >= 16 &&
            layer.eye[i].x + layer.eye[i].width <= over->width && layer.eye[i].y + layer.eye[i].height <= over->height)
            view->x = layer.eye[i].x, view->y = layer.eye[i].y, view->width = layer.eye[i].width, view->height = layer.eye[i].height;
        for (int down = 0; down < 2; down++) {
            const image_view *main = &under->view[i];
            int cut = main->part[down] > 0.0f;
            float start, size;
            if (!over_axis(&below, &layer, i, down, &start, &size))
                return 0;
            view->from[down] = start + (cut ? main->from[down] : 0.0f) * size;
            view->part[down] = (cut ? main->part[down] : 1.0f) * size;
            *(down ? &view->middle_y : &view->middle_x) = start + (down ? main->middle_y : main->middle_x) * size;
        }
    }
    return 1;
}

/* From the tangents of what the game drew to the ones of what goes in the video. */
static void cut_tangents(const image_layout *layout, float tangents[2][4])
{
    for (int eye = 0; eye < 2; eye++)
        for (int down = 0; down < 2; down++) {
            const image_view *view = &layout->view[eye];
            float *t = &tangents[eye][down * 2], all = t[0] + t[1];
            if (!(view->part[down] > 0.0f))
                continue;
            t[0] -= view->from[down] * all;
            t[1] = view->part[down] * all - t[0];
        }
}

static void measure_lens(const image_layout *layout)
{
    static float last[4][LENS + 1];
    float most = 0;
    for (uint32_t i = 0; i < 4; i++)
        for (uint32_t k = 0; k <= LENS; k++) {
            float now = layout->view[i >> 1].lens[i & 1][k], change = now - last[i][k];
            change = change < 0 ? -change : change;
            most = change > most ? change : most;
            last[i][k] = now;
        }
    if (most > 0) {
        __atomic_fetch_add(&g_render_stats.bent, 1, __ATOMIC_RELAXED);
        uint32_t micro = (uint32_t)(most * 1e6f);
        uint32_t cur = __atomic_load_n(&g_render_stats.bend, __ATOMIC_RELAXED);
        while (micro > cur &&
               !__atomic_compare_exchange_n(&g_render_stats.bend, &cur, micro, 1, __ATOMIC_RELAXED,
                                            __ATOMIC_RELAXED))
            ;
    }
}

/* The lens is read when the game gives the picture, before the GPU draws it. If it is not the same after,
 * the game was still writing it, and a table made from the first reading is wrong (gpu_lens=0). */
static void check_lens(const slot *s, const gpu_slot *shared)
{
    float most = 0, after[LENS + 1];
    if (!s->tables_of.view[0].curved)
        return;
    for (uint32_t i = 0; i < 4; i++) {
        sample_lens(s->tables_of.table[i >> 1][i & 1].base, s->tables_of.table[i >> 1][i & 1].count, after);
        for (uint32_t k = 0; k <= LENS; k++) {
            float change = after[k] - s->tables_of.view[i >> 1].lens[i & 1][k];
            change = change < 0 ? -change : change;
            most = change > most ? change : most;
        }
    }
    static uint32_t checked;
    if (s->by_gpu && checked < 1200 && ++checked % 300 == 1) {
        uint32_t total, wrong = image_lens_check(shared->lens, &total);
        vr_log("  video: lens tables by the GPU: %u of %u differ from the CPU now\n", wrong, total);
    }
    g_now.stale += most > 0;
    if ((uint32_t)(most * 1e6f) > g_now.stale_most)
        g_now.stale_most = (uint32_t)(most * 1e6f);
}

/* More pictures than asked for: takes one per period, without piling up delay. */
static int on_time(uint64_t now)
{
    uint64_t period = 1000000 / stream_fps();
    if (now + period / 8 < g_next_take)
        return 0;
    g_next_take = g_next_take + period > now ? g_next_take + period : now + period;
    return 1;
}

static void flip_left(const int *entered)
{
    (void)entered;
    __atomic_fetch_sub(&g_flipping, 1, __ATOMIC_SEQ_CST);
}

static void stream_flip(void *dcb, const stream_image *image, int64_t flip_arg)
{
    uint32_t bytes = image->columns * image->rows * image->slices << 16;
    uint32_t drawn = __atomic_add_fetch(&g_drawn, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&g_last_flip, vr_time_us(), __ATOMIC_RELEASE);
    __atomic_store_n(&g_left, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_through_gpu, dcb != 0, __ATOMIC_RELEASE);
    if (bytes > __atomic_load_n(&g_image_bytes, __ATOMIC_RELAXED))
        __atomic_store_n(&g_image_bytes, bytes, __ATOMIC_RELEASE);
    /* Counted in before looking at g_ready, both in one order for every thread: either teardown sees this
     * call, or this call sees that there is nothing to use. Counted out at every return. */
    int entered __attribute__((cleanup(flip_left))) = __atomic_fetch_add(&g_flipping, 1, __ATOMIC_SEQ_CST);
    if (!__atomic_load_n(&g_ready, __ATOMIC_SEQ_CST) || __atomic_load_n(&g_asleep, __ATOMIC_ACQUIRE))
        return;
    uint64_t now = vr_time_us();
    if (!on_time(now))
        return;

    slot *s = 0;
    uint32_t index = 0;
    for (; index < g_slot_count && !s; index++)
        if (__atomic_load_n(&g_slots[index].state, __ATOMIC_ACQUIRE) == SLOT_FREE)
            s = &g_slots[index];
    if (!s) {
        __atomic_fetch_add(&g_render_stats.no_slot, 1, __ATOMIC_RELAXED);
        return;
    }
    index--;
    gpu_slot *shared = (gpu_slot *)g_shared.address + index;

    static uint32_t warned;
    if (!image_format(image, &s->job)) {
        if (vr_should_log(&warned))
            vr_log("  video: unknown image format %x %x %x %x\n", image->words[0],
                   image->words[1], image->words[2], image->words[3]);
        return;
    }
    image_layout layout;
    stream_layout(&layout, flip_arg, image);
    measure_lens(&layout);
    if (image_line(&layout, image->width) > IMAGE_MAX_WIDTH ||
        (g_mode == BY_COPY && bytes > s->raw.size && dcb)) {
        if (vr_should_log(&warned))
            vr_log("  video: a %ux%u image does not fit\n", image->width, image->height);
        return;
    }
    gpu_work work[2];
    uint32_t works = 0;
    if (g_mode == BY_GPU && CONFIG->gpu_lens && layout.view[0].curved) {
        uint32_t groups = image_lens_args(&layout, g_width, g_height, (uint64_t)shared->columns,
                                          (uint64_t)shared->rows, shared->lens);
        work[works++] = (gpu_work){&g_lens, shared->lens, 64, groups};
        s->by_gpu = 1;
        s->tables_of = layout;
    } else if (s->by_gpu || memcmp(&layout, &s->tables_of, LAYOUT_BYTES)) {
        s->by_gpu = 0;
        image_tables(&layout, g_width, g_height, shared->columns, shared->rows);
        if (g_mode != BY_GPU) {
            image_cpu_tables(&layout, g_width, &s->cpu);
            image_cpu_rows(&layout, g_height, s->cpu.rows);
        }
        s->tables_of = layout;
    }
    memcpy(s->tables_of.table, layout.table, sizeof(layout.table));
    for (uint32_t i = 0; i < s->job.overs; i++)
        if (shared->seen[i])
            g_over_seen[s->over_of[i]] = drawn;
    memset(shared->seen, 0, sizeof(shared->seen));
    s->job.overs = 0;
    s->job.over = (uint64_t)shared->over;
    s->job.seen = (uint64_t)shared->seen;
    for (int n = 0; g_mode == BY_GPU && n < OVERS; n++) {
        if (drawn - g_over_seen[n] > OVER_RESTS && (drawn + (uint32_t)n) % OVER_LOOKS)
            continue;
        static uint32_t refused;
        image_layout over;
        uint32_t at = s->job.overs;
        if (!stream_over_layout(&over, &layout, flip_arg, image, n))
            continue;
        if (!image_over_format(&image->over[n], &shared->over[at])) {
            if (vr_should_log(&refused))
                vr_log("  video: unknown format over the picture %x %x %x %x\n", image->over[n].words[0],
                       image->over[n].words[1], image->over[n].words[2], image->over[n].words[3]);
            continue;
        }
        if (memcmp(&over, &s->over_tables_of[at], LAYOUT_BYTES)) {
            image_over_tables(&over, g_width, g_height, shared->over_columns[at], shared->over_rows[at]);
            s->over_tables_of[at] = over;
        }
        shared->over[at].columns = (uint64_t)shared->over_columns[at];
        shared->over[at].rows = (uint64_t)shared->over_rows[at];
        s->over_of[at] = n;
        s->job.overs++;
    }
    uint8_t *luma, *chroma;
    venc_input(index, &luma, &chroma, &s->job.pitch);
    s->job.columns = (uint64_t)shared->columns;
    s->job.rows = (uint64_t)shared->rows;
    s->job.luma = (uint64_t)luma;
    s->job.chroma = (uint64_t)chroma;
    s->job.width = g_width;
    s->job.height = g_height;
    s->job.deep = venc_depth() == 10;
    s->job.source = image->base;
    s->source_width = image_line(&layout, image->width);
    s->source_bytes = bytes;
    s->layout = layout.layout;
    s->flip_arg = flip_arg;
    s->drawn = drawn;
    s->taken = now;
    s->sequence = ++g_sequence;

    int ok;
    uint32_t across = (g_width + 31) / 32, down = (g_height + 15) / 16;
    work[works++] = (gpu_work){&g_program, &shared->args, across, down};
    if (!dcb && g_mode == BY_GPU && g_submit) {
        shared->args = s->job;
        ok = gpu_run_alone(g_submit, shared->list, 256, &shared->marks, s->sequence, work, works);
    } else if (!dcb) {
        shared->marks.done = s->sequence; /* the CPU asked for the flip: the drawing is over */
        ok = g_mode != BY_GPU;
    } else if (g_mode == BY_GPU) {
        shared->args = s->job;
        ok = gpu_run(dcb, &shared->marks, s->sequence, work, works);
    } else if (g_mode == BY_CPU) {
        ok = gpu_mark(dcb, &shared->marks, s->sequence);
    } else {
        s->job.source = (uint64_t)s->raw.address;
        ok = gpu_copy_image(dcb, &shared->marks, s->sequence, g_dma, s->job.source, image->base,
                            bytes);
    }
    if (ok) {
        __atomic_store_n(&s->state, SLOT_GPU, __ATOMIC_RELEASE);
    } else {
        s->sequence = shared->marks.done; /* nothing to wait for from the GPU */
        __atomic_fetch_add(&g_render_stats.failed, 1, __ATOMIC_RELAXED);
    }
}

/* ---- conversion on the CPU: half on this thread, half on the helper ---- */

static void *g_work, *g_work_done;
static slot *g_work_slot;

static void convert_lines(const slot *s, uint32_t first, uint32_t last)
{
    static image_scratch scratch[2];
    image_convert(&s->job, &s->cpu, s->source_width, first, last, &scratch[first != 0]);
}

/* The CPU only reads the image of the game after checking the permission, once per image. */
static int readable(const slot *s)
{
    static struct { uint64_t base; uint32_t bytes; int ok; } known[16];
    static uint32_t next;
    if (s->job.source == (uint64_t)s->raw.address)
        return 1;
    for (uint32_t i = 0; i < 16; i++)
        if (known[i].base == s->job.source && known[i].bytes == s->source_bytes)
            return known[i].ok;
    uint32_t i = next++ % 16;
    known[i].base = s->job.source;
    known[i].bytes = s->source_bytes;
    return known[i].ok = os_memory_readable((const void *)s->job.source, s->source_bytes);
}

static void *helper_thread(void *arg)
{
    (void)arg;
    while (__atomic_load_n(&g_running, __ATOMIC_ACQUIRE)) {
        uint32_t timeout = 100000;
        write_layers();
        if (sceKernelWaitSema(g_work, 1, &timeout))
            continue;
        convert_lines(g_work_slot, 0, g_work_slot->job.height / 4 * 2);
        sceKernelSignalSema(g_work_done, 1);
    }
    return 0;
}

static void convert_on_cpu(slot *s)
{
    uint32_t half = s->job.height / 4 * 2;
    int shared = g_helper != 0;
    if (shared) {
        g_work_slot = s;
        shared = !sceKernelSignalSema(g_work, 1);
    }
    convert_lines(s, half, s->job.height);
    if (!shared)
        convert_lines(s, 0, half);
    else
        for (uint32_t timeout = 100000; sceKernelWaitSema(g_work_done, 1, &timeout);
             timeout = 100000)
            if (!__atomic_load_n(&g_running, __ATOMIC_ACQUIRE))
                break; /* closing: the helper may be gone */
}

/* ---- GPU clock: its frequency comes from comparing it with the one of the CPU ---- */

static uint64_t g_clock_gpu, g_clock_cpu;

static uint32_t gpu_time_us(const gpu_marks *marks, uint64_t now)
{
    uint64_t start = marks->drawn_clock, end = marks->done_clock;
    if (!g_clock_gpu) {
        g_clock_gpu = end;
        g_clock_cpu = now;
        return 0;
    }
    uint64_t gpu = end - g_clock_gpu, cpu = now - g_clock_cpu;
    if (cpu < 500000 || gpu >> 40 || end < start || end - start > 0xFFFFFFFFu)
        return 0;
    return (uint32_t)((end - start) * cpu / (gpu + 1));
}

/* ---- recording to a file ---- */

#define RECORD_US 10000000u
static int g_file = -1, g_record_done;
static uint64_t g_record_start;

static void record(const uint8_t *data, uint32_t size, int key, uint64_t now)
{
    if (g_file < 0) {
        const char *path = g_codec == CODEC_HEVC ? STREAM_FOLDER "/video.h265"
                                                 : STREAM_FOLDER "/video.h264";
        if (!key)
            return;
        g_file = sceKernelOpen(path, OS_WRITE_NEW, 0666);
        vr_log("  recording: %s -> 0x%x\n", path, (uint32_t)g_file);
        if (g_file < 0) {
            g_record_done = 1;
            return;
        }
        g_record_start = now;
        memset(&g_recorded, 0, sizeof(g_recorded));
    }
    g_recorded.frames++;
    g_recorded.bytes += size;
    long written = sceKernelWrite(g_file, data, size);
    if (written == (long)size && now - g_record_start < RECORD_US)
        return;
    sceKernelClose(g_file);
    g_record_done = 1;
    uint32_t ms = (uint32_t)((now - g_record_start) / 1000);
    vr_log("  recording done: %u pictures in %u ms, %u KiB, %ux%u, converted by the %s%s\n",
           g_recorded.frames, ms, (uint32_t)(g_recorded.bytes >> 10), g_width, g_height,
           g_mode_names[g_mode], written == (long)size ? "" : " (the disk refused)");
    vr_log("  recording: conversion %u us (max %u), encoding %u us (max %u), delay %u us "
           "(max %u)\n", mean(&g_recorded.convert), g_recorded.convert.max,
           mean(&g_recorded.encode), g_recorded.encode.max, mean(&g_recorded.total),
           g_recorded.total.max);
    vr_log("  recording: dropped %u with no room, %u too late, %u failed\n",
           g_recorded.no_slot + g_now.no_slot, g_recorded.late + g_now.late,
           g_recorded.failed + g_now.failed);
}

/* ---- video thread ---- */

/* The newest picture that is ready; the ready ones older than it are dropped. */
static int newest_done(uint64_t now)
{
    int found = -1;
    for (uint32_t i = 0; i < g_slot_count; i++) {
        slot *s = &g_slots[i];
        if (__atomic_load_n(&s->state, __ATOMIC_ACQUIRE) != SLOT_GPU)
            continue;
        const gpu_marks *marks = &((gpu_slot *)g_shared.address + i)->marks;
        if (marks->done != s->sequence) {
            if ((int64_t)(now - s->taken) < 3000000) /* it may have been taken after "now" */
                continue;
            /* Using the memory again would be dangerous: the slot stays taken for as long as it needs. */
            static uint32_t logged;
            if (vr_should_log(&logged))
                vr_log("  video: the GPU has not finished picture %u\n", s->sequence);
            continue;
        }
        if (found < 0 || g_slots[found].sequence < s->sequence) {
            if (found >= 0) {
                __atomic_store_n(&g_slots[found].state, SLOT_FREE, __ATOMIC_RELEASE);
                g_now.late++;
            }
            found = (int)i;
        } else {
            __atomic_store_n(&s->state, SLOT_FREE, __ATOMIC_RELEASE);
            g_now.late++;
        }
    }
    return found;
}

/* The encoder returns pictures in the order it got them. */
#define ENCODING_LIMIT 2 /* more would only add delay */
static uint8_t g_queue[SLOTS];
static uint32_t g_queued;
static uint32_t g_rate; /* kbit/s the open encoder was told; 0 = just opened */

static void encoder_failed(void)
{
    g_now.failed++;
    __atomic_store_n(&g_ready, 0, __ATOMIC_RELEASE); /* the thread reopens the encoder */
}

/* Some games cover what a PS VR2 does not show with a mask of a fixed shape: told of a narrower view, they squeeze
 * it, and the player sees through an egg. A game that paints its picture to the corners has no such mask, and only
 * those are told of the view of the headset (vr_link_view), from the next time they open. */
#define CORNERS_US 500000u
#define PAINTED 40  /* pictures with something in every corner */
#define COVERED 240 /* and with nothing in any, never one of the others */
static void watch_corners(const slot *s, uint64_t now)
{
    static uint64_t last;
    static uint32_t painted, covered;
    static int told;
    if (CONFIG->view != 2 || told || s->layout != AVR_STEREO || now - last < CORNERS_US || !readable(s))
        return;
    last = now;
    uint32_t lit = 0, middle = 0, first = 0, differ = 0;
    for (uint32_t i = 0; i < 10; i++) {
        const image_view *view = &s->tables_of.view[i & 1];
        uint32_t corner = i >> 1, side = view->width / 50, edge = view->height / 50;
        uint32_t x = corner == 4 ? view->width / 2 : corner & 1 ? view->width - 1 - side : side;
        uint32_t y = corner == 4 ? view->height / 2 : corner & 2 ? view->height - 1 - edge : edge;
        uint32_t v = image_pixel(&s->tables_of, s->job.source, view->x + x, view->y + y), mask = s->job.mask;
        int on = (v >> s->job.red & mask) > mask / 32 || (v >> s->job.green & mask) > mask / 32 ||
                 (v >> s->job.blue & mask) > mask / 32;
        first = i ? first : v;
        differ |= v != first; /* a fade to one color says nothing */
        if (corner == 4)
            middle += on;
        else
            lit += on;
    }
    painted += lit == 8 && differ;
    covered += !lit && middle;
    if (painted < PAINTED && (painted || covered < COVERED))
        return;
    char path[96];
    told = 1;
    vr_text(path, sizeof(path), STREAM_PAINTS, g_api->title);
    int file = sceKernelOpen(path, OS_WRITE_NEW, 0666);
    if (file >= 0) {
        sceKernelWrite(file, painted ? "1" : "0", 1);
        sceKernelClose(file);
    }
    vr_log("  video: the game %s -> 0x%x\n", painted ? "paints to the corners: next time it draws just what the headset shows"
                                                     : "covers its corners: it keeps the view of a PS VR2",
           (uint32_t)file);
}

static void start_encoding(uint32_t index)
{
    slot *s = &g_slots[index];
    __atomic_store_n(&s->state, SLOT_BUSY, __ATOMIC_RELEASE);
    if (s->layout == AVR_STEREO)
        check_lens(s, (gpu_slot *)g_shared.address + index);
    uint64_t start = vr_time_us();
    watch_corners(s, start);
    uint32_t convert_us;
    if (g_mode == BY_GPU) {
        convert_us = gpu_time_us(&((gpu_slot *)g_shared.address + index)->marks, start);
    } else {
        if (!readable(s)) {
            g_now.failed++;
            __atomic_store_n(&s->state, SLOT_FREE, __ATOMIC_RELEASE);
            return;
        }
        convert_on_cpu(s);
        convert_us = (uint32_t)(vr_time_us() - start);
        static uint32_t slow;
        slow = convert_us > 25000 ? slow + 1 : 0;
        if (slow == 30)
            vr_log("  video: the CPU reads this image slowly (%u us); try conversion=gpu\n", convert_us);
    }

    if (net_take_key())
        venc_key();
    if (net_bitrate() != g_rate && net_connected()) {
        g_rate = net_bitrate();
        venc_bitrate(g_rate, stream_fps());
    }
    s->frame = (avr_frame){
        .layout = (uint8_t)s->layout, .codec = venc_depth() == 10 ? AVR_H265_10 : (uint8_t)g_codec,
        .center = (uint8_t)s->tables_of.center, .width = (uint16_t)g_width,
        .height = (uint16_t)g_height, .render_time = s->taken, .orientation = {0, 0, 0, 1},
        .convert_us = (uint16_t)convert_us, .drawn = s->drawn,
    };
    game_layer layer;
    int found = find_layer(s->flip_arg, &layer);
    g_now.other_layer += found == LAYER_OTHER;
    if (found && s->layout == AVR_STEREO) {
        float tangents[2][4];
        memcpy(tangents, layer.tangents, sizeof(tangents));
        cut_tangents(&s->tables_of, tangents);
        memcpy(s->frame.tangents, tangents, sizeof(tangents));
        memcpy(s->frame.position, layer.position, sizeof(s->frame.position));
        memcpy(s->frame.orientation, layer.orientation, sizeof(s->frame.orientation));
        s->frame.pose_time = layer.time;
    }
    pose_of_frame(s->frame.pose_time, &s->frame);
    s->encoding = vr_time_us();
    if (venc_submit(index)) {
        encoder_failed();
        return;
    }
    g_queue[g_queued++] = (uint8_t)index;
    add(&g_now.submit, (uint32_t)(vr_time_us() - s->encoding));
}

/* 1 = a picture came out and was sent. */
static int finish_encoding(void)
{
    static uint32_t numbers;
    const uint8_t *data;
    uint32_t size;
    int key, result = venc_collect(&data, &size, &key);
    slot *s = &g_slots[g_queue[0]];
    uint64_t end = vr_time_us();
    if (!result && end - s->encoding > 500000) {
        vr_log("  encoder: no output\n");
        venc_stuck();
        result = -1;
    }
    if (result < 0)
        encoder_failed();
    if (result <= 0)
        return 0;
    uint32_t encode_us = (uint32_t)(end - s->encoding), convert_us = s->frame.convert_us;
    avr_frame frame = s->frame;
    frame.frame = ++numbers;
    frame.key = (uint8_t)key;
    frame.encode_us = (uint16_t)encode_us;
    uint64_t taken = s->taken;
    g_queued--;
    for (uint32_t i = 0; i < g_queued; i++)
        g_queue[i] = g_queue[i + 1];
    __atomic_store_n(&s->state, SLOT_FREE, __ATOMIC_RELEASE);

    __typeof__(g_now) *both[2] = {&g_now, g_file >= 0 && !g_record_done ? &g_recorded : 0};
    for (int i = 0; i < 2 && both[i]; i++) {
        if (convert_us)
            add(&both[i]->convert, convert_us);
        add(&both[i]->encode, encode_us);
        add(&both[i]->total, (uint32_t)(end - taken));
    }
    g_now.frames++;
    g_now.keys += (uint32_t)key;
    g_now.bytes += size;
    if (CONFIG->video)
        net_video(&frame, data, size);
    if (CONFIG->record && !g_record_done)
        record(data, size, key, end);
    add(&g_now.send, (uint32_t)(vr_time_us() - end));
    return 1;
}

/* Closes all that depends on the encoder. Only after the GPU let go of every slot. */
static void teardown(void)
{
    __atomic_store_n(&g_ready, 0, __ATOMIC_SEQ_CST);
    for (int wait = 0; wait < 300 && __atomic_load_n(&g_flipping, __ATOMIC_SEQ_CST); wait++)
        sceKernelUsleep(10000);
    int stuck = __atomic_load_n(&g_flipping, __ATOMIC_SEQ_CST) != 0;
    for (uint32_t i = 0; !stuck && i < g_slot_count; i++) {
        const gpu_marks *marks = &((gpu_slot *)g_shared.address + i)->marks;
        for (int wait = 0; wait < 300 && marks->done != g_slots[i].sequence; wait++)
            sceKernelUsleep(10000);
        stuck |= marks->done != g_slots[i].sequence;
    }
    if (stuck) {
        vr_log("  video: the %s still uses the memory; off until the game closes, the game goes on\n",
               __atomic_load_n(&g_flipping, __ATOMIC_SEQ_CST) ? "drawing thread" : "GPU");
        g_stuck = 1;
        g_slot_count = 0;
        return;
    }
    g_queued = 0;
    venc_close();
    for (uint32_t i = 0; i < SLOTS; i++) {
        os_memory_free(&g_slots[i].raw);
        __atomic_store_n(&g_slots[i].state, SLOT_FREE, __ATOMIC_RELEASE);
        g_slots[i].tables_of.columns = 0;
        for (int n = 0; n < OVERS; n++)
            g_slots[i].over_tables_of[n].columns = 0;
    }
    os_memory_free(&g_shared);
    g_slot_count = 0;
}

/* How many copies of the image fit in memory, up to two; fewer than that is not worth it. */
static uint32_t get_copies(void)
{
    uint32_t bytes = __atomic_load_n(&g_image_bytes, __ATOMIC_ACQUIRE), got = 0;
    while (got < 2 && !os_memory_get(&g_slots[got].raw, bytes))
        got++;
    for (uint32_t i = 0; got < 2 && i < got; i++)
        os_memory_free(&g_slots[i].raw);
    return got < 2 ? 0 : got;
}

static void take_offer(void)
{
    void *offer = __atomic_exchange_n(&g_offer, 0, __ATOMIC_ACQ_REL);
    if (offer)
        os_memory_lend(offer, __atomic_load_n(&g_offer_size, __ATOMIC_ACQUIRE));
}

static int setup(void)
{
    take_offer();
    if (!g_shared.address) {
        size_t code = (gpu_code_size(GPU_NV12) + 255) & ~255ull;
        if (os_memory_get(&g_shared, sizeof(gpu_slot) * SLOTS + code + gpu_code_size(GPU_LENS) + 1024))
            return -1;
        uint64_t end = ((uint64_t)g_shared.address + sizeof(gpu_slot) * SLOTS + 255) & ~255ull;
        g_program = gpu_place(GPU_NV12, (void *)end);
        g_lens = gpu_place(GPU_LENS, (void *)(end + code));
    }
    if (!g_dma)
        g_dma = (gpu_dma)g_api->find("sceAgcDcbDmaData");
    int through_gpu = __atomic_load_n(&g_through_gpu, __ATOMIC_ACQUIRE);
    if (!through_gpu && CONFIG->gpu && CONFIG->own_gpu && !g_submit) {
        g_submit = (gpu_submit)g_api->find("sceAgcDriverSubmitDcb");
        vr_log("  video: GPU list of our own: %s\n", g_submit ? "yes" : "function not found");
    }
    g_mode = !through_gpu ? g_submit ? BY_GPU : BY_CPU : CONFIG->gpu ? BY_GPU : g_dma ? BY_COPY : BY_CPU;
    if (CONFIG->gpu && g_mode != BY_GPU)
        vr_log("  video: the game flips from the CPU, so the conversion stays there\n");
    if (venc_open(g_mode == BY_GPU && CONFIG->depth == 10 && (!CONFIG->video || net_depth() >= 10) ? 10 : 8)) {
        os_memory_free(&g_shared);
        return -1;
    }
    uint32_t width, height, codec;
    venc_size(&width, &height, &codec);
    __atomic_store_n(&g_width, width, __ATOMIC_RELAXED);
    __atomic_store_n(&g_height, height, __ATOMIC_RELAXED);
    __atomic_store_n(&g_codec, codec, __ATOMIC_RELAXED);
    g_rate = 0;
    uint32_t count = venc_inputs();
    if (g_mode == BY_COPY) {
        uint32_t copies = count >= 2 ? get_copies() : 0;
        if (copies)
            count = copies;
        else
            g_mode = BY_CPU; /* no memory for copies */
    }
    for (uint32_t i = 0; i < count; i++) {
        g_slots[i].sequence = 0;
        ((gpu_slot *)g_shared.address + i)->marks.done = 0;
    }
    g_sequence = 0;
    g_slot_count = count;
    vr_log("  video: ready, %ux%u, %u pictures at a time, converted by the %s\n", g_width, g_height,
           count, g_mode_names[g_mode]);
    venc_key();
    __atomic_store_n(&g_ready, 1, __ATOMIC_RELEASE);
    return 0;
}

uint32_t stream_fps(void)
{
    uint32_t fps = __atomic_load_n(&g_fps, __ATOMIC_RELAXED);
    return fps ? fps : (uint32_t)CONFIG->fps;
}

/* A game that cannot draw the 90 or 120 asked for shows uneven movement: worse than an even 60. Ten seconds
 * short of it and it goes to 90, then to 60, until the game opens again. */
#define SHORT_REPORTS 5
static void watch_rate(void)
{
    static int missed;
    uint32_t fps = stream_fps();
    if (fps <= 60 || CONFIG->hz || !g_api->pace || g_asleep || !pose_active() || !g_last_drawn) {
        missed = 0;
        return;
    }
    missed = g_last_drawn * 100 < fps * 88 ? missed + 1 : 0;
    if (missed < SHORT_REPORTS)
        return;
    missed = 0;
    uint32_t less = fps > 90 ? 90 : 60;
    vr_log("  video: the game draws %u of the %u pictures a second asked for: %u from now on\n", g_last_drawn, fps, less);
    __atomic_store_n(&g_fps, less, __ATOMIC_RELAXED);
    g_api->pace(1000000 / less, 0);
}

static void report(uint64_t elapsed_us)
{
    static uint32_t lines;
    static uint32_t drawn;
    uint32_t matches[POSE_MATCHES], total = __atomic_load_n(&g_drawn, __ATOMIC_RELAXED);
    pose_matches(matches);
    uint32_t no_slot = __atomic_exchange_n(&g_render_stats.no_slot, 0, __ATOMIC_RELAXED);
    uint32_t failed = g_now.failed + __atomic_exchange_n(&g_render_stats.failed, 0, __ATOMIC_RELAXED);
    uint32_t bent = __atomic_exchange_n(&g_render_stats.bent, 0, __ATOMIC_RELAXED);
    uint32_t bend = __atomic_exchange_n(&g_render_stats.bend, 0, __ATOMIC_RELAXED);
    uint32_t last_drawn = (uint32_t)(((uint64_t)(total - drawn) * 1000000 + elapsed_us / 2) / (elapsed_us + 1));
    drawn = total;
    uint32_t last_kbits = (uint32_t)(g_now.bytes * 8000 / (elapsed_us + 1));
    uint32_t last_fps = (uint32_t)((uint64_t)g_now.frames * 1000000 / (elapsed_us + 1));
    uint32_t last_convert = mean(&g_now.convert);
    uint32_t last_encode = mean(&g_now.encode);
    uint32_t last_dropped = no_slot + g_now.late + failed;
    g_last_drawn = last_drawn;
    g_last_kbits = last_kbits;
    __atomic_store_n(&g_last_fps, last_fps, __ATOMIC_RELAXED);
    __atomic_store_n(&g_last_convert, last_convert, __ATOMIC_RELAXED);
    __atomic_store_n(&g_last_encode, last_encode, __ATOMIC_RELAXED);
    __atomic_store_n(&g_last_dropped, last_dropped, __ATOMIC_RELAXED);
    if (g_file >= 0 && !g_record_done) {
        g_recorded.no_slot += no_slot;
        g_recorded.late += g_now.late;
        g_recorded.failed += failed;
    }
    lines++;
    if ((g_now.frames || last_dropped) && (lines <= 30 || lines % 15 == 0))
        vr_log("  video: %u fps, %u kbit/s, conversion %u us (max %u), encoding %u us (max %u), "
               "delay %u us, dropped %u+%u+%u, submit %u, send %u (max %u), lens %u (max %u), "
               "read early %u (max %u), pose %u exact %u near %u by time %u none, other layer %u\n",
               last_fps, last_kbits, last_convert,
               g_now.convert.max, last_encode, g_now.encode.max, mean(&g_now.total),
               no_slot, g_now.late, failed, mean(&g_now.submit), mean(&g_now.send),
               g_now.send.max, bent, bend, g_now.stale, g_now.stale_most, matches[POSE_EXACT], matches[POSE_NEAR],
               matches[POSE_FAR], matches[POSE_LOST], g_now.other_layer);
    memset(&g_now, 0, sizeof(g_now));
}

/* With no new drawing, the service shows the PS5 screen instead: a menu, a notice. But games also stop for some
 * seconds to load, and trading places there and back takes longer than the stop: whoever is in the session stays,
 * unless the game turned VR off. Longer than HOLD_US it is probably waiting for the person on the PS5 screen. */
#define STILL_US 3000000u
#define HOLD_US 20000000u
static void stream_left(void)
{
    __atomic_store_n(&g_left, 1, __ATOMIC_RELEASE);
}

int net_may_call(void)
{
    uint64_t last = __atomic_load_n(&g_last_flip, __ATOMIC_ACQUIRE);
    if (!CONFIG->daemon || !CONFIG->video)
        return 1;
    uint32_t limit = net_connected() && !__atomic_load_n(&g_left, __ATOMIC_ACQUIRE) ? HOLD_US : STILL_US;
    return last && !__atomic_load_n(&g_gave_up, __ATOMIC_ACQUIRE) &&
           (int64_t)(vr_time_us() - last) < (int64_t)limit;
}

#define IDLE_US 1500000u
#define ASLEEP_US 3000000u /* without a pose of the head */
/* Changing encoder stops the picture for about a second: after 5, 20 and 80 s with a weak one, and no more. */
#define UPGRADES 3
#define UPGRADE_US 5000000ull
static void *video_thread(void *arg)
{
    (void)arg;
    uint64_t last_report = vr_time_us(), retry = 0, used = 0, opened = 0, awake = last_report;
    int failures = 0, upgrades = 0;
    while (__atomic_load_n(&g_running, __ATOMIC_ACQUIRE)) {
        uint64_t now = vr_time_us();
        int wanted = (CONFIG->record && !g_record_done) || (CONFIG->video && net_connected());
        pose_trace_write();
        if (pose_active() || !net_connected() || !CONFIG->head || (CONFIG->record && !g_record_done))
            awake = now;
        int asleep = now - awake > ASLEEP_US;
        if (asleep != g_asleep) {
            vr_log("  video: %s\n", asleep ? "nobody is wearing the headset, on hold" : "back");
            venc_key();
            __atomic_store_n(&g_asleep, asleep, __ATOMIC_RELEASE);
        }
        if (now - last_report > 2000000) {
            report(now - last_report);
            watch_rate();
            last_report = now;
        }
        if (g_slot_count && (!__atomic_load_n(&g_ready, __ATOMIC_ACQUIRE) || venc_lost())) {
            vr_log("  video: %s\n", venc_lost() ? "the system asked for the encoder back"
                                                : "the encoder failed");
            teardown();
            retry = now + 10000000;
            if (now - opened > 60000000) /* it was working: a long session is not a broken encoder */
                failures = 0;
            failures++;
        }
        if (__atomic_load_n(&g_suspended, __ATOMIC_ACQUIRE)) {
            if (g_slot_count)
                teardown();
            tv_release();
            if (__atomic_load_n(&g_suspended, __ATOMIC_ACQUIRE) == 1) {
                __atomic_store_n(&g_offer, 0, __ATOMIC_RELEASE);
                os_memory_unlend();
                __atomic_store_n(&g_image_bytes, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&g_suspended, 2, __ATOMIC_RELEASE);
            }
            sceKernelUsleep(5000);
            continue;
        }
        if (g_slot_count && venc_depth() == 10 && CONFIG->video && net_connected() && net_depth() < 10)
            teardown(); /* another headset, or this one could not after all */
        /* The encoder first: it needs much more memory, and in one piece. */
        if (g_slot_count || (!wanted && __atomic_load_n(&g_image_bytes, __ATOMIC_ACQUIRE))) {
            take_offer();
            tv_update(now, g_last_drawn, g_last_kbits);
            if (g_slot_count)
                tv_find_images(now);
        }
        if (!wanted || !__atomic_load_n(&g_image_bytes, __ATOMIC_ACQUIRE)) {
            /* Nobody watching: give the encoder and the memory back, the PS5 screen may need them. */
            if (g_slot_count && (!CONFIG->video || now - used > IDLE_US))
                teardown();
            sceKernelUsleep(20000);
            continue;
        }
        used = now;
        if (!g_slot_count) {
            if (g_stuck || failures >= 4)
                __atomic_store_n(&g_gave_up, 1, __ATOMIC_RELEASE);
            if (g_stuck || failures >= 4 || now < retry) { /* gave up: the game goes on */
                if (tv_ready()) /* or what is over the picture now would stay there; and no new memory: the encoder needs it */
                    tv_update(now, g_last_drawn, g_last_kbits);
                sceKernelUsleep(100000);
                continue;
            }
            if (setup()) {
                failures++;
                retry = vr_time_us() + 5000000;
                if (failures >= 4)
                    vr_log("  video: off until the game closes, the game goes on as usual\n");
                continue;
            }
            opened = vr_time_us();
        }
        if (venc_weak() && upgrades < UPGRADES && now - opened > (UPGRADE_US << 2 * upgrades)) {
            upgrades++;
            vr_log("  video: trying for the whole encoder\n");
            teardown();
            continue;
        }
        int index = g_queued < ENCODING_LIMIT ? newest_done(now) : -1;
        if (index >= 0)
            start_encoding((uint32_t)index);
        if ((!g_queued || !finish_encoding()) && index < 0)
            sceKernelUsleep(200);
    }
    if (g_slot_count)
        teardown();
    tv_release();
    return 0;
}

size_t stream_status(char *out, size_t size)
{
    return vr_text(out, size, "fps=%u\nconvert_us=%u\nencode_us=%u\ndropped=%u\n"
                   "width=%u\nheight=%u\ncodec=%u\nlog_ms=%u\n",
                   __atomic_load_n(&g_last_fps, __ATOMIC_RELAXED),
                   __atomic_load_n(&g_last_convert, __ATOMIC_RELAXED),
                   __atomic_load_n(&g_last_encode, __ATOMIC_RELAXED),
                   __atomic_load_n(&g_last_dropped, __ATOMIC_RELAXED),
                   __atomic_load_n(&g_width, __ATOMIC_RELAXED),
                   __atomic_load_n(&g_height, __ATOMIC_RELAXED),
                   __atomic_load_n(&g_codec, __ATOMIC_RELAXED),
                   (uint32_t)(vr_time_us() / 1000)); /* the time of the logs */
}

/* ---- the game starts and ends VR ---- */

static void stream_lend(void *address, size_t size)
{
    __atomic_store_n(&g_offer, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_offer_size, size, __ATOMIC_RELEASE);
    __atomic_store_n(&g_offer, address, __ATOMIC_RELEASE);
    __atomic_store_n(&g_suspended, 0, __ATOMIC_RELEASE);
}

static void stream_give_back(void)
{
    stream_left();
    __atomic_store_n(&g_suspended, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < 2000 && __atomic_load_n(&g_running, __ATOMIC_ACQUIRE); i++) {
        if (__atomic_load_n(&g_suspended, __ATOMIC_ACQUIRE) != 1)
            return;
        sceKernelUsleep(5000);
    }
    vr_log("  video: the memory of the game was not released in time\n");
}

static void stream_quiet(void)
{
    for (int i = 0; i < 100; i++) {
        int busy = tv_busy();
        for (uint32_t s = 0; s < SLOTS; s++)
            busy |= __atomic_load_n(&g_slots[s].state, __ATOMIC_ACQUIRE) != SLOT_FREE;
        if (!busy)
            return;
        sceKernelUsleep(1000);
    }
}

/* ---- start and stop ---- */

static void stream_stop(void)
{
    if (!__atomic_exchange_n(&g_running, 0, __ATOMIC_ACQ_REL))
        return;
    record_stop();
    if (g_thread)
        scePthreadJoin(g_thread, 0);
    if (g_helper)
        scePthreadJoin(g_helper, 0);
    net_stop();
}

int sceVideoOutOpen(int, int, int, const void *);
int sceVideoOutRegisterBuffers2(int, int, int, const void *, int, const void *, int, void *);
int sceVideoOutUnregisterBuffers(int, int);
int sceVideoOutSubmitFlip(int, int, uint32_t, int64_t);
int sceVideoOutIsFlipPending(int);
static void *const g_video_out[TV_FUNCTIONS] = {
    [TV_OPEN] = sceVideoOutOpen, [TV_REGISTER] = sceVideoOutRegisterBuffers2,
    [TV_UNREGISTER] = sceVideoOutUnregisterBuffers, [TV_SUBMIT] = sceVideoOutSubmitFlip,
    [TV_PENDING] = sceVideoOutIsFlipPending,
};

int module_start(size_t args, const void *argp)
{
    stream_api *api = argp && args == sizeof(void *) ? *(stream_api *const *)argp : 0;
    vr_module_start("libOthervisorStream");
    if (!api || api->version != STREAM_API_VERSION) {
        vr_log("  not the version libSceHmd2 expects, nothing turned on\n");
        return 0;
    }
    g_api = api;
    const stream_config *c = api->config;
    int uses_net = c->video || c->head || c->hands || c->sound != SOUND_TV;
    if (uses_net && net_start())
        return 0;
    g_running = 1;
    if (c->record || c->video) {
        if (sceKernelCreateSema(&g_work, "othervisor-work", 1, 0, 1, 0) ||
            sceKernelCreateSema(&g_work_done, "othervisor-done", 1, 0, 1, 0) ||
            os_thread(&g_helper, helper_thread, "othervisor-color"))
            g_helper = 0;
        if (os_thread(&g_thread, video_thread, "othervisor-video")) {
            g_running = 0;
            return 0;
        }
        api->tv = tv_draw;
        api->tv_images = tv_images;
        api->video_out = g_video_out;
        api->flip = stream_flip;
        api->layer = stream_layer;
        api->lend = stream_lend;
        api->give_back = stream_give_back;
        api->quiet = stream_quiet;
        api->left = stream_left;
        api->layers = stream_layers;
        api->marked = stream_marked;
    }
    api->connected = net_connected;
    api->tracker = pose_tracker;
    api->locate = pose_locate;
    api->hand = pad_hand;
    api->rumble = net_rumble;
    api->sound = sound_mix;
    if (c->calls)
        record_start(api);
    __atomic_store_n(&api->stop, stream_stop, __ATOMIC_RELEASE);
    return 0;
}

int module_stop(size_t args, const void *argp)
{
    (void)args;
    (void)argp;
    stream_stop();
    return 0;
}

int32_t vr_default_general(void)
{
    return -1;
}
