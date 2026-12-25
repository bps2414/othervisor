/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The TV picture: tables, shader (on the CPU) and panels.
 *   tv FOLDER          writes each picture of the greeting there
 *   tv [photo.bin width height slices out.ppm info]   with a photo of the console, also writes the picture */
#include <string.h>
#include "../ps5/libraries/stream_tv.c"

#include "../ps5/libraries/stream_lens.h"
#include "case.h"

stream_api *g_api;
static stream_config g_config;
static stream_api g_table_ = {.config = &g_config, .title = "TEST"};

/* What stream_tv.c takes from the parts that are not here. */
static int g_gpu_runs = 1, g_gpu_pending;
static const tv_args *g_given;
static int g_none, g_alone;
static size_t g_left = (size_t)8 << 30;
static uint32_t g_across = TV_WIDTH;
size_t gpu_code_size(int shader) { return (void)shader, 256; }
gpu_program gpu_place(int shader, void *address) { return (void)shader, (gpu_program){.code = (uint64_t)address}; }
int gpu_run(void *dcb, gpu_marks *marks, uint32_t sequence, const gpu_work *work, uint32_t count)
{
    (void)dcb;
    CHECK(count == 1 && work->groups_x == g_across / 8 && work->groups_y == g_across / 128 * 9);
    g_given = work->args;
    if (g_gpu_runs && !g_gpu_pending)
        marks->done = sequence;
    return g_gpu_runs;
}
int os_memory_get(os_memory *memory, size_t size)
{
    *memory = (os_memory){.address = aligned_alloc(0x10000, (size + 0xFFFF) & ~0xFFFFull), .size = size};
    memset(memory->address, 0, (size + 0xFFFF) & ~0xFFFFull);
    return 0;
}
int os_memory_borrow(os_memory *memory, size_t size) { return g_none ? -1 : os_memory_get(memory, size); }
size_t os_memory_left(void) { return g_left; }
int gpu_run_alone(gpu_submit submit, uint32_t *list, uint32_t capacity, gpu_marks *marks, uint32_t sequence,
                  const gpu_work *work, uint32_t count)
{
    (void)submit, (void)capacity;
    g_alone++;
    return gpu_run(list, marks, sequence, work, count);
}
void os_memory_free(os_memory *memory) { free(memory->address), memory->address = 0; }
static avr_device g_device = {.battery = 78};
int net_headset(avr_device *device, uint32_t *latency_us) { return *device = g_device, *latency_us = 82000, 1; }
int net_losing(void) { return 0; }
int net_connected(void) { return 1; }

static uint32_t g_width = 4000, g_height = 2040, g_slices = 1;
static float g_aspect;
static int g_layout_kind = AVR_STEREO;
void stream_layout(image_layout *out, int64_t flip_arg, const stream_image *image)
{
    (void)flip_arg;
    uint32_t eye = image->slices == 2 ? image->width : image->width / 2;
    memset(out, 0, sizeof(*out));
    out->layout = g_layout_kind, out->columns = image->columns, out->rows = image->rows;
    out->slices = image->slices;
    out->aspect = g_aspect ? g_aspect : (float)eye / (float)image->height;
    out->view[0] = (image_view){0, 0, eye, image->height, 0.55f, 0.5f, 0, {{0}}, {0}, {0}};
}

/* A layer of the game over it: which part of the eye it covers, 0 to 1. */
static float g_over_from[2], g_over_size[2] = {1, 1};
int stream_over_layout(image_layout *out, const image_layout *under, int64_t flip_arg, const stream_image *image, int n)
{
    (void)under, (void)flip_arg;
    const layer_over *over = &image->over[n];
    if (!over->type)
        return 0;
    memset(out, 0, sizeof(*out));
    out->layout = AVR_STEREO, out->columns = (over->width + 127) / 128, out->rows = (over->height + 127) / 128, out->slices = 1;
    out->view[0] = (image_view){0, 0, over->width, over->height, 0.5f, 0.5f, 0, {{0}}, {0}, {0}};
    for (int down = 0; down < 2; down++) {
        out->view[0].from[down] = -g_over_from[down] / g_over_size[down];
        out->view[0].part[down] = 1 / g_over_size[down];
    }
    return 1;
}

static stream_image picture(uint8_t *data)
{
    stream_image image = {(uint64_t)data, g_width, g_height, (g_width + 127) / 128, (g_height + 127) / 128,
                          g_slices, {0}, {0}, {0}};
    image.words[1] = (g_slices == 2 ? 0x82u : 0x32u) << 20;
    image.words[3] = 0x1Bu << 20 | (g_slices == 2 ? 4u | 5u << 3 | 6u << 6 : 6u | 5u << 3 | 4u << 6);
    return image;
}

/* Runs the shader for what tv_draw asked and undoes the shuffle: x + y * TV_WIDTH, 0xRRGGBB. */
static void show(uint32_t *out)
{
    static uint32_t columns[TV_WIDTH * TV_STEP], rows[TV_HEIGHT * TV_STEP];
    image_layout straight = {.columns = TV_COLUMNS, .slices = 1, .aspect = 1,
                             .view = {{0, 0, 128, 128, 0.5f, 0.5f, 0, {{0}}, {0}, {0}}}};
    image_tv_tables(&straight, TV_WIDTH, TV_HEIGHT, TV_COLUMNS, columns, rows);
    const tv_args *a = g_given;
    uint8_t *target = (uint8_t *)a->target;
    for (uint32_t y = 0; y < TV_HEIGHT; y++)
        for (uint32_t x = 0; x < TV_WIDTH; x++)
            tv_pixel(a, (const uint32_t *)a->columns, (const uint32_t *)a->rows, (const uint8_t *)a->source,
                     target, x, y);
    uint32_t down = a->mask == 1023 ? 2 : 0;
    for (uint32_t y = 0; y < TV_HEIGHT; y++)
        for (uint32_t x = 0; x < TV_WIDTH; x++) {
            uint32_t v = *(uint32_t *)(target + tv_address(columns[x * TV_STEP + 3], rows[y * TV_STEP + 3]));
            out[y * TV_WIDTH + x] = (v >> a->red & a->mask) >> down << 16 |
                                    (v >> a->green & a->mask) >> down << 8 | (v >> a->blue & a->mask) >> down;
        }
}

/* A source whose red grows to the right and green downwards: each place of the TV says where it came from. */
static void straight(void)
{
    stream_image image = picture(0);
    size_t bytes = (size_t)image.columns * image.rows << 16;
    uint8_t *data = malloc(bytes), *target = malloc((size_t)TV_COLUMNS * 17 << 16);
    uint32_t *columns = malloc(g_width * 16), *rows = malloc(g_height * 16), *out = malloc(TV_WIDTH * TV_HEIGHT * 4);
    /* the place of each source pixel, from the fourth word of the same tables */
    image_layout own = {.columns = image.columns, .slices = 1, .aspect = 1,
                        .view = {{0, 0, 128, 128, 0.5f, 0.5f, 0, {{0}}, {0}, {0}}}};
    image_tv_tables(&own, g_width, g_height, image.columns, columns, rows);
    for (uint32_t y = 0; y < g_height; y++)
        for (uint32_t x = 0; x < g_width; x++)
            *(uint32_t *)(data + tv_address(columns[x * 4 + 3], rows[y * 4 + 3])) =
                (x < 2000 ? x * 1023 / 1999 : 0) << 20 | (y * 1023 / 2039) << 10;
    image.base = (uint64_t)data;
    g_config.tv = 1;
    CHECK(tv_draw(&image, &image, 0, (uint64_t)target, TV_WIDTH) == 0, "drew before it was ready");
    tv_update(2000000, 60, 30000);
    CHECK(tv_draw(&image, &image, 0, (uint64_t)target, TV_WIDTH) == 1);
    show(out);
    /* 86% of the width, around 0.55 as far as the border allows; as high as 16:9 asks. */
    double part = 0.86 * (2000.0 / 2040) * 9 / 16;
    for (int i = 0; i < 25; i++) {
        uint32_t x = 100 + (uint32_t)(i % 5) * 900, y = 100 + (uint32_t)(i / 5) * 480, v = out[y * TV_WIDTH + x];
        NEAR(v >> 16, (0.12 + 0.86 * (x + 0.5) / TV_WIDTH) * 255, 1.5);
        NEAR(v >> 8 & 255, (0.5 - part / 2 + part * (y + 0.5) / TV_HEIGHT) * 255, 1.5);
        CHECK(!(v & 255), "%x", v);
    }
    free(data), free(target), free(columns), free(rows), free(out);
}

/* The second layer of the game: white on its left half, half dark on the right, nothing on its lower half. */
static void layers(void)
{
    enum { SIDE = 1000, BLOCKS = 8 };
    stream_image image = picture(0);
    size_t bytes = (size_t)image.columns * image.rows << 16;
    uint8_t *data = malloc(bytes), *target = malloc((size_t)TV_COLUMNS * 17 << 16), *layer = calloc(BLOCKS * BLOCKS, 1 << 16);
    uint32_t *out = malloc(TV_WIDTH * TV_HEIGHT * 4);
    for (size_t i = 0; i < bytes / 4; i++)
        ((uint32_t *)data)[i] = 512u << 20 | 512u << 10 | 512u;
    for (uint32_t y = 0; y < SIDE / 2; y++)
        for (uint32_t x = 0; x < SIDE; x++)
            *(uint32_t *)(layer + tv_address(lens_place(LENS_COLUMNS, BLOCKS, 0, 1, x), lens_place(LENS_LINES, BLOCKS, 0, 1, y))) =
                x < SIDE / 2 ? 0xFFFFFFFF : 0x80000000;
    image.base = (uint64_t)data;
    image.over[1] = (layer_over){.type = LAYER_PANEL, .width = SIDE, .height = SIDE, .base = {(uint64_t)layer, (uint64_t)layer},
                                 .words = {0, 0x38u << 20, 0, 0x1Bu << 20 | 4u | 5u << 3 | 6u << 6 | 7u << 9}};
    for (int i = 0; i < 2; i++)
        g_over_from[i] = 0.25f, g_over_size[i] = 0.5f;
    g_config.tv = 1, g_device.tv = AVR_TV_CLEAN;
    tv_update(3000000, 60, 30000);
    CHECK(tv_draw(&image, &image, 0, (uint64_t)target, TV_WIDTH) == 1 && g_given->overs == 1);
    show(out);
    double part = 0.86 * (2000.0 / 2040) * 9 / 16;
    for (uint32_t y = 60; y < TV_HEIGHT; y += 200)
        for (uint32_t x = 70; x < TV_WIDTH; x += 90) {
            double u = (0.55 + 0.86 * 1.55 * ((x + 0.5) / TV_WIDTH - 0.5) - 0.25) * 2, v = (0.5 + part * 1.55 * ((y + 0.5) / TV_HEIGHT - 0.5) - 0.25) * 2;
            if (fabs(u) < 0.01 || fabs(u - 0.5) < 0.01 || fabs(u - 1) < 0.01 || fabs(v) < 0.01 || fabs(v - 0.5) < 0.01)
                continue;
            int there = u > 0 && u < 1 && v > 0 && v < 0.5;
            NEAR(out[y * TV_WIDTH + x] & 255, !there ? 128 : u < 0.5 ? 255 : 64, 1.5);
        }
    const tv_shared *shared = g_memory.address;
    CHECK(shared->seen[g_sequence % IN_FLIGHT][1] == 1 && !shared->seen[g_sequence % IN_FLIGHT][0]);
    /* Empty from now on: looked at only once in a while, until it has something again. */
    memset(layer, 0, (size_t)BLOCKS * BLOCKS << 16);
    int looked = 0;
    for (uint32_t i = 0; i < OVER_RESTS + IN_FLIGHT + 60; i++) {
        CHECK(tv_draw(&image, &image, 0, (uint64_t)target, TV_WIDTH) == 1);
        looked += i >= OVER_RESTS + IN_FLIGHT && g_given->overs;
    }
    CHECK(looked == 60 / OVER_LOOKS, "%d", looked);
    ((tv_shared *)g_memory.address)->seen[g_sequence % IN_FLIGHT][1] = 1;
    for (int i = 0; i < 10; i++)
        CHECK(tv_draw(&image, &image, 0, (uint64_t)target, TV_WIDTH) == 1 && g_given->overs == 1);
    tv_release();
    free(data), free(target), free(layer), free(out);
}

static void life(void)
{
    stream_image image = picture((uint8_t *)0x100000);
    g_config.tv = 0, g_config.own_gpu = 0;
    tv_update(2000000, 60, 30000);
    CHECK(!g_memory.address && tv_draw(&image, &image, 0, 0x10000, TV_WIDTH) == 0);
    g_device.tv = AVR_TV_DOCK; /* chosen in the headset, whatever the file says */
    tv_update(2100000, 60, 30000);
    CHECK(tv_draw(&image, &image, 0, 0x10000, TV_WIDTH) == 1 && g_given->panel[0].width && !g_given->panel[1].width);
    CHECK(tv_draw(0, &image, 0, 0x10000, TV_WIDTH) == 0); /* flip from the CPU, without own_gpu */
    g_layout_kind = AVR_FLAT;
    CHECK(tv_draw(&image, &image, 0, 0x10000, TV_WIDTH) == 0);
    g_layout_kind = AVR_STEREO;
    g_device.tv = AVR_TV_CORNERS;
    tv_update(2200000, 60, 30000);
    CHECK(tv_draw(&image, &image, 0, 0x10000, TV_WIDTH) == 1 && g_given->panel[0].width && g_given->panel[1].width);
    /* A GPU that is behind: nothing it may be reading changes, and the picture on the TV stays. */
    g_gpu_pending = 1;
    int drawn = 0;
    for (int i = 0; i < 10; i++)
        drawn += tv_draw(&image, &image, 0, 0x10000, TV_WIDTH) == 1;
    CHECK(drawn == (int)IN_FLIGHT, "%d", drawn);
    CHECK(tv_busy());
    tv_update(9000000, 60, 30000), tv_update(19000000, 60, 30000);
    CHECK(!done(g_sheet_used[!g_sheet]) || !g_sheet_used[!g_sheet] || g_sheet_used[g_sheet] == 0);
    ((tv_shared *)g_memory.address)->marks.done = g_sequence;
    g_gpu_pending = 0;
    g_gpu_runs = 0; /* no room in the game's list */
    CHECK(tv_draw(&image, &image, 0, 0x10000, TV_WIDTH) == -1 && !tv_busy());
    g_gpu_runs = 1;
    tv_release();
    CHECK(!g_memory.address && tv_draw(&image, &image, 0, 0x10000, TV_WIDTH) == 0);
    tv_update(30000000, 60, 30000); /* and back, with new memory */
    CHECK(tv_draw(&image, &image, 0, 0x10000, TV_WIDTH) == 1);
}

static void *find(const char *name) { return (void)name, (void *)find; }

/* A game that gave no images and flips from the CPU. */
static void ours(void)
{
    uint32_t width = 9;
    stream_image image = picture((uint8_t *)0x100000);
    tv_release();
    g_config.tv = 1, g_config.own_gpu = 1, g_device.tv = AVR_TV_DOCK, g_table_.find = find;
    tv_find_images(40000000);
    CHECK(!g_images.address, "nobody asked");
    CHECK(!tv_images(&width));
    tv_find_images(40000000);
    CHECK(!g_images.address, "before the TV is on");
    tv_update(40000000, 60, 30000);
    g_left = 100 << 20, g_none = 1;
    tv_find_images(41000000);
    CHECK(!tv_images(&width), "took from a game with little left");
    g_none = 0;
    tv_find_images(42000000);
    CHECK(!tv_images(&width), "asked again too soon");
    tv_find_images(52000000);
    CHECK(tv_images(&width) && width == TV_SMALL && g_images.size == 3 * 15 * 9 << 16);
    g_across = TV_SMALL, g_alone = 0;
    CHECK(tv_draw(0, &image, 0, 0x10000, TV_SMALL) == 1);
    tv_update(52000000, 60, 30000), g_alone = 0;
    CHECK(tv_draw(0, &image, 0, 0x10000, TV_SMALL) == 1 && g_alone == 1 && g_given->width == 1920 && g_given->height == 1080);
    CHECK(g_given->panel[0].height == SHEET_HEIGHT / 2 && g_given->panel[0].x + g_given->panel[0].width <= TV_SMALL &&
          g_given->panel[0].y + g_given->panel[0].height <= 1080);
    tv_release();
    CHECK(!g_images.address && !tv_images(&width));
    g_left = (size_t)8 << 30, g_across = TV_WIDTH;
    tv_update(70000000, 60, 30000), tv_find_images(70000000);
    CHECK(tv_images(&width) && width == TV_WIDTH);
    tv_release();
}

static void panels(void)
{
    static uint32_t pixels[SHEET_PIXELS];
    static const tv_facts all[] = {
        {0}, {.fps = 60}, {.connected = 1, .battery = 255, .fps = 60, .kbits = 30000, .delay_us = 82000},
        {1, 1, 1, 1, 9999, 9999999, 9999999, 100}, {.connected = 1, .fps = 120, .kbits = 29700, .battery = 0},
    };
    for (size_t i = 0; i < sizeof(all) / sizeof(*all); i++)
        for (int info = 1; info <= 2; info++) {
            tv_panel p[TV_PANELS];
            uint32_t used = tv_panels(info, &all[i], pixels, SHEET_PIXELS, p);
            CHECK(used && used <= SHEET_PIXELS, "%zu %d: %u", i, info, used);
            for (int k = 0; k < TV_PANELS; k++)
                CHECK(p[k].x + p[k].width <= TV_WIDTH && p[k].y + p[k].height <= TV_HEIGHT);
            for (uint32_t n = 0; n < used; n++) /* colours never above their opacity */
                CHECK((pixels[n] >> 16 & 255) <= (pixels[n] >> 24) + 1 && (pixels[n] & 255) <= (pixels[n] >> 24) + 1);
        }
}

/* The greeting, whole: once, only while there are pictures, and then the panels. */
static void greeting(void)
{
    stream_image image = picture((uint8_t *)0x100000);
    uint64_t now = 80000000;
    uint32_t shown = 0;
    g_config.tv = 1, g_device.tv = AVR_TV_DOCK, g_greeting_us = 0;
    for (int i = 0; i < 10; i++)
        tv_update(now += 40000, 60, 30000);
    CHECK(!g_greeting_us && !g_panels[g_sheet][0].width, "before any picture");
    for (int i = 0; i < 100; i++) {
        CHECK(tv_draw(&image, &image, 0, 0x10000, TV_WIDTH) == 1);
        const tv_panel *p = &g_given->panel[0];
        CHECK(p->x + p->width <= TV_WIDTH && p->y + p->height <= TV_HEIGHT);
        shown += p->height == GREETING_HEIGHT;
        const uint32_t *pixels = (const uint32_t *)p->pixels;
        for (uint32_t n = 0; n < p->width * p->height; n++)
            for (uint32_t shift = 0; shift < 24; shift += 8)
                CHECK((pixels[n] >> shift & 255) <= (pixels[n] >> 24) + 1);
        tv_update(now += 40000, 60, 30000);
    }
    CHECK(shown >= 80 && shown <= 90, "%u", shown);
    CHECK(g_given->panel[0].height == SHEET_HEIGHT);
    tv_release();
}

/* What says that the console did not stop: there while the headset asks, in every mode, and never over the facts. */
static void notices(void)
{
    stream_image image = picture((uint8_t *)0x100000);
    uint64_t now = 200000000;
    g_config.tv = 1, g_greeting_us = GREETING_MS * 1000;
    for (int mode = AVR_TV_CLEAN; mode <= AVR_TV_DOCK; mode++)
        for (int what = AVR_NOW_LOADING; what <= (AVR_NOW_LOADING | AVR_NOW_PANEL); what++) {
            g_device.tv = (uint8_t)mode, g_device.now = (uint16_t)what;
            tv_update(now += 1000, 60, 30000); /* at once, not after a second */
            CHECK(tv_draw(&image, &image, 0, 0x10000, TV_WIDTH) == 1);
            const tv_panel *p = &g_given->panel[mode == AVR_TV_DOCK];
            CHECK(p->x == NOTICE_PLACE && p->y == NOTICE_PLACE && p->width == NOTICE_WIDTH, "mode %d", mode);
            CHECK(!g_given->panel[mode != AVR_TV_DOCK].width == (mode == AVR_TV_CLEAN), "mode %d: the other panel", mode);
            const uint32_t *pixels = (const uint32_t *)p->pixels, *sheet = ((tv_shared *)g_memory.address)->sheet[g_sheet];
            CHECK(pixels >= sheet && pixels + p->width * p->height <= sheet + SHEET_PIXELS);
            for (uint32_t n = 0; n < p->width * p->height; n++)
                for (uint32_t shift = 0; shift < 24; shift += 8)
                    CHECK((pixels[n] >> shift & 255) <= (pixels[n] >> 24) + 1);
            uint32_t sheet_before = g_sheet;
            tv_update(now += NOTICE_STEP_US, 60, 30000);
            CHECK((g_sheet != sheet_before) == (what == AVR_NOW_LOADING), "only the dots move: %d", what);
        }
    g_device.tv = AVR_TV_CLEAN, g_device.now = 0;
    tv_update(now += 1000, 60, 30000);
    CHECK(tv_draw(&image, &image, 0, 0x10000, TV_WIDTH) == 1 && !g_given->panel[0].width && !g_given->panel[1].width);
    uint32_t few[16];
    tv_panel untouched = {0};
    CHECK(!tv_notice(AVR_NOW_PANEL, 0, few, 16, &untouched) && !untouched.width);
    tv_release();
}

/* tv FOLDER: each picture of the greeting, and one of each notice, to look at (pixels 0xAARRGGBB, multiplied by their opacity). */
static int greeting_pictures(const char *folder)
{
    static uint32_t pixels[SHEET_PIXELS];
    char path[256];
    for (uint32_t i = 0; i * 1000 / 30 < GREETING_MS; i++) {
        tv_panel panel;
        tv_greeting(i * 1000 / 30, pixels, &panel);
        snprintf(path, sizeof(path), "%s/%03u-%ux%u.bin", folder, i, panel.width, panel.height);
        FILE *f = fopen(path, "wb");
        if (!f)
            return 2;
        fwrite(pixels, 4, panel.width * panel.height, f);
        fclose(f);
    }
    for (int what = AVR_NOW_LOADING; what <= AVR_NOW_PANEL; what++) {
        tv_panel panel;
        tv_notice(what, 500, pixels, SHEET_PIXELS, &panel);
        snprintf(path, sizeof(path), "%s/notice%d-%ux%u.bin", folder, what, panel.width, panel.height);
        FILE *f = fopen(path, "wb");
        if (!f)
            return 2;
        fwrite(pixels, 4, panel.width * panel.height, f);
        fclose(f);
    }
    return 0;
}

/* ---- the tables the GPU makes (stream_lens.h) against the ones of the CPU ---- */

static uint32_t g_out[2][2][4096 * IMAGE_STEP]; /* CPU or GPU, columns or lines */

static void fill(const void *args)
{
    uint32_t total;
    image_lens_check(args, &total); /* counts them */
    const lens_args *job = args;
    for (uint32_t n = 0; n < job->axes; n++)
        for (uint32_t i = 0; i < job->axis[n].count; i++)
            lens_entry(&job->axis[n], i);
    CHECK(image_lens_check(args, &total) == 0 && total);
}

/* The two tables ask for the same place, in source pixels, whatever the weights. */
static void compare(const image_layout *layout, int line, uint32_t first, uint32_t entries, uint32_t step, double margin)
{
    static uint32_t where[16384];
    for (uint32_t i = 0; i < 16384; i++)
        where[i] = lens_place(line ? LENS_LINES : LENS_COLUMNS, layout->columns, layout->rows, layout->slices, i);
    double worst = 0;
    for (uint32_t i = first; i < first + entries; i++) {
        double at[2] = {0, 0};
        for (int k = 0; k < 2; k++) {
            const uint32_t *e = g_out[k][line] + i * step;
            for (uint32_t s = 0; s < (step == 4 ? 2 : 4); s++) {
                uint32_t p = 0, weight = step == 4 ? s ? e[2] : 64 - e[2] : e[4] >> s * 8 & 255;
                while (p < 16384 && where[p] != e[s])
                    p++;
                CHECK(p < 16384, "place %x is not in the picture", e[s]);
                at[k] += p * weight / 64.0;
            }
        }
        /* The CPU table has 129 points and rounds the end of the lens: there the GPU is the exact one. */
        double off = fabs(at[0] - at[1]);
        if (i % 1280 < entries / 64 || i % 1280 > 1280 - entries / 64 || i > first + entries - entries / 64)
            CHECK(off <= margin * 4, "%d: %g pixels at %u", line, off, i);
        else
            worst = fmax(worst, off);
    }
    CHECK(worst <= margin, "%d: %g pixels", line, worst);
}

static void lens(void)
{
    static float points[2][256];
    for (int k = 0; k < 256; k++) { /* the middle larger, as the games draw */
        double t = (k + 0.5) / 128 - 1;
        points[0][k] = (float)(0.5 + 0.5 * t * (1.4 - 0.4 * t * t));
        points[1][k] = (float)(0.5 + 0.5 * t * (1.2 - 0.2 * t * t));
    }
    for (int slices = 1; slices <= 2; slices++)
        for (int curved = 0; curved < 2; curved++) {
            uint32_t eye = 2000, columns = slices == 2 ? 16 : 32;
            image_layout layout = {.layout = AVR_STEREO, .center = 40, .columns = columns, .rows = 16,
                                   .slices = (uint32_t)slices, .aspect = 1,
                                   .view = {{0, 0, eye, 2040, 0.55f, 0.5f, curved, {{0}}, {0}, {0}},
                                            {slices == 2 ? 2048 : eye, 0, eye, 2040, 0.45f, 0.5f, curved, {{0}}, {0}, {0}}}};
            for (int i = 0; i < 4; i++) {
                float *out = layout.view[i >> 1].lens[i & 1];
                const float *from = points[i & 1];
                layout.table[i >> 1][i & 1].base = (uint64_t)from;
                layout.table[i >> 1][i & 1].count = 256;
                for (int k = 0; k <= LENS; k++) { /* as in ps5/libraries/stream_main.c */
                    float at = fminf(fmaxf((float)k / LENS * 256 - 0.5f, 0), 255);
                    int n = (int)at < 255 ? (int)at : 254;
                    out[k] = from[n] + (from[n + 1] - from[n]) * (at - (float)n);
                }
            }
            _Alignas(8) uint8_t args[LENS_ARGS];
            double margin = curved ? 0.5 : 0.05;
            image_tables(&layout, 2560, 1440, g_out[0][0], g_out[0][1]);
            CHECK(image_lens_args(&layout, 2560, 1440, (uint64_t)g_out[1][0], (uint64_t)g_out[1][1], args) == 1);
            fill(args);
            compare(&layout, 0, 0, 2560, IMAGE_STEP, margin);
            compare(&layout, 1, 0, 1440, IMAGE_STEP, margin);
            image_tv_tables(&layout, TV_WIDTH, TV_HEIGHT, TV_COLUMNS, g_out[0][0], g_out[0][1]);
            CHECK(image_tv_lens_args(&layout, TV_WIDTH, TV_HEIGHT, TV_COLUMNS, (uint64_t)g_out[1][0],
                                     (uint64_t)g_out[1][1], args) == 2);
            fill(args);
            compare(&layout, 0, 0, TV_WIDTH, 4, margin);
            compare(&layout, 1, 0, TV_HEIGHT, 4, margin);
            for (uint32_t i = 0; i < TV_WIDTH; i++)
                CHECK(g_out[0][0][i * 4 + 3] == g_out[1][0][i * 4 + 3]);
        }
}

static int photo(char **args)
{
    g_width = (uint32_t)atoi(args[2]), g_height = (uint32_t)atoi(args[3]), g_slices = (uint32_t)atoi(args[4]);
    stream_image image = picture(0);
    size_t bytes = (size_t)image.columns * image.rows * image.slices << 16;
    uint8_t *data = malloc(bytes), *target = malloc((size_t)TV_COLUMNS * 17 << 16);
    uint32_t *out = malloc(TV_WIDTH * TV_HEIGHT * 4);
    FILE *f = fopen(args[1], "rb");
    if (!f || fread(data, 1, bytes, f) != bytes)
        return puts("short photo"), 2;
    fclose(f);
    image.base = (uint64_t)data;
    g_device.tv = (uint8_t)(AVR_TV_CLEAN + atoi(args[6]));
    tv_update(2000000, 60, 30000);
    if (tv_draw(&image, &image, 0, (uint64_t)target, TV_WIDTH) != 1)
        return puts("not drawn"), 1;
    show(out);
    f = fopen(args[5], "wb");
    if (!f)
        return 2;
    fprintf(f, "P6 %u %u 255\n", TV_WIDTH, TV_HEIGHT);
    for (uint32_t i = 0; i < TV_WIDTH * TV_HEIGHT; i++) {
        const uint8_t rgb[3] = {(uint8_t)(out[i] >> 16), (uint8_t)(out[i] >> 8), (uint8_t)out[i]};
        fwrite(rgb, 1, 3, f);
    }
    tv_release();
    free(data), free(target), free(out);
    return fclose(f);
}

int main(int count, char **args)
{
    stream_config_defaults(&g_config);
    g_config.tv_fps = 0; /* every picture */
    g_api = &g_table_;
    if (count == 2)
        return greeting_pictures(args[1]);
    g_greeting_us = GREETING_MS * 1000; /* the other cases are after it */
    if (count == 7)
        return photo(args);
    run_case("straight picture, cut to 16:9", straight);
    run_case("layers of the game over it", layers);
    run_case("memory, options and a slow GPU", life);
    run_case("images for a game that gave none", ours);
    run_case("panels", panels);
    run_case("greeting", greeting);
    run_case("notices", notices);
    run_case("lens tables by the GPU", lens);
    return finish("tv");
}
