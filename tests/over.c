/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The layer a game puts over the picture (subtitles, notices): the conversion shader, on the CPU, mixing the two. */
#include "../ps5/libraries/stream.h"

#include "case.h"

typedef uint32_t uint;
typedef uint64_t ulong;
typedef uint8_t uchar;
#define GLOBAL
#include "stream_nv12.h"

enum { SIDE = 256, WIDTH = 256, HEIGHT = 128, PITCH = 512 }; /* of each eye, and of the video */
static uint32_t g_under[4 * 2 * 16384], g_over[2][4 * 16384];
static uint32_t g_columns[2][WIDTH * NV12_STEP], g_rows[2][HEIGHT * NV12_STEP];
static uint32_t g_luma[PITCH * HEIGHT / 4], g_chroma[PITCH * HEIGHT / 8];
static stream_image g_image;
static layer_over g_layer = {.type = LAYER_STEREO, .width = SIDE, .height = SIDE};
static image_over g_mix[2];
static uint32_t g_seen[2];

static image_layout layout_of(uint32_t columns, uint32_t second)
{
    image_layout out = {.layout = AVR_STEREO, .columns = columns, .rows = 2, .slices = 1};
    for (uint32_t i = 0; i < 2; i++)
        out.view[i] = (image_view){.x = i * second, .width = SIDE, .height = SIDE, .middle_x = 0.5f, .middle_y = 0.5f};
    return out;
}

/* image_pixel reads; in a picture where each pixel holds its own place, it tells the place. */
static void put(uint32_t *image, const image_layout *layout, uint32_t x, uint32_t y, uint32_t value)
{
    static uint32_t places[4 * 2 * 16384];
    for (uint32_t i = 0; !places[1] && i < sizeof(places) / 4; i++)
        places[sizeof(places) / 4 - 1 - i] = (uint32_t)(sizeof(places) / 4) - 1 - i;
    image[image_pixel(layout, (uint64_t)places, x, y)] = value;
}

static void convert(image_job *job)
{
    for (uint32_t y = 0; y < HEIGHT; y += 2)
        for (uint32_t x = 0; x < WIDTH; x += 4)
            nv12_block((nv12_args *)job, g_columns[0], g_rows[0], (uint8_t *)job->source, g_luma, g_chroma, x, y);
}

static int luma_at(uint32_t x, uint32_t y) { return ((uint8_t *)g_luma)[y * PITCH + x]; }

/* The picture in grey, with 10 bits as the games have it; the layer over it has 8, and opacity. */
static void prepare(image_job *job)
{
    image_layout under = layout_of(4, SIDE);
    g_image.words[1] = 0x32 << 20, g_image.words[3] = 0x1Bu << 20 | 0xFAC;
    g_layer.words[1] = 0x38 << 20, g_layer.words[3] = 0x1Bu << 20 | 0xFAC;
    CHECK(image_format(&g_image, job));
    CHECK(!image_over_format(&g_layer, &g_mix[0]), "a layer that is not there");
    g_layer.base[0] = (uint64_t)g_over[0], g_layer.base[1] = (uint64_t)g_over[1];
    CHECK(image_over_format(&g_layer, &g_mix[0]) && g_mix[0].alpha == 24 && g_mix[0].blue == 16);
    g_mix[0].columns = (uint64_t)g_columns[1], g_mix[0].rows = (uint64_t)g_rows[1];
    for (uint32_t y = 0; y < SIDE; y++)
        for (uint32_t x = 0; x < 2 * SIDE; x++)
            put(g_under, &under, x, y, 512u << 20 | 512u << 10 | 512u);
    image_tables(&under, WIDTH, HEIGHT, g_columns[0], g_rows[0]);
    job->source = (uint64_t)g_under, job->pitch = PITCH, job->width = WIDTH, job->height = HEIGHT;
    job->over = (uint64_t)g_mix, job->seen = (uint64_t)g_seen;
}

/* Left eye: a white square on the left half and half see-through black under it. Right eye: nothing. */
static void mixes(void)
{
    image_layout over = layout_of(2, 0);
    image_job job = {0};
    prepare(&job);
    for (uint32_t y = 0; y < SIDE; y++)
        for (uint32_t x = 0; x < SIDE; x++)
            put(g_over[0], &over, x, y, x >= SIDE / 2 ? 0 : y < SIDE / 2 ? 0xFFFFFFFF : 0x80000000);
    image_over_tables(&over, WIDTH, HEIGHT, g_columns[1], g_rows[1]);
    convert(&job);
    int plain = luma_at(20, 20);
    CHECK(plain > 120 && plain < 130, "%d", plain);
    job.overs = 1;
    convert(&job);
    CHECK(g_seen[0] == 1 && !g_seen[1]);
    CHECK(luma_at(20, 20) >= 234 && luma_at(20, 20) <= 235, "white: %d", luma_at(20, 20));
    CHECK(luma_at(20, 100) > 68 && luma_at(20, 100) < 74, "half dark: %d", luma_at(20, 100));
    CHECK(luma_at(100, 20) == plain && luma_at(200, 20) == plain && luma_at(140, 100) == plain,
          "touched where there is nothing over it: %d %d %d", luma_at(100, 20), luma_at(200, 20), luma_at(140, 100));
}

/* A layer that takes only the middle half of the view, twice: nothing of it goes to the sides, not even its border. */
static void smaller(void)
{
    image_layout over = layout_of(2, 0);
    image_job job = {.overs = 2};
    prepare(&job);
    for (int i = 0; i < 2; i++)
        for (int down = 0; down < 2; down++)
            over.view[i].from[down] = -0.5f, over.view[i].part[down] = 2;
    for (uint32_t y = 0; y < SIDE; y++)
        for (uint32_t x = 0; x < SIDE; x++)
            put(g_over[0], &over, x, y, 0x80000000);
    image_over_tables(&over, WIDTH, HEIGHT, g_columns[1], g_rows[1]);
    g_mix[1] = g_mix[0];
    convert(&job);
    int plain = luma_at(4, 4), inside = luma_at(64, 64);
    CHECK(plain > 120 && plain < 130 && luma_at(30, 64) == plain && luma_at(97, 64) == plain && luma_at(64, 30) == plain &&
          luma_at(64, 97) == plain, "%d %d %d %d", plain, luma_at(30, 64), luma_at(97, 64), luma_at(64, 97));
    CHECK(inside > 40 && inside < 47, "half dark twice: %d", inside);
    CHECK(luma_at(34, 64) == inside && luma_at(93, 93) == inside, "%d %d", luma_at(34, 64), luma_at(93, 93));
}

/* Nothing in it: the picture stays as it was, and whoever looks knows. */
static void empty(void)
{
    image_layout over = layout_of(2, 0);
    image_job job = {.overs = 1};
    prepare(&job);
    image_over_tables(&over, WIDTH, HEIGHT, g_columns[1], g_rows[1]);
    convert(&job);
    CHECK(!g_seen[0] && luma_at(64, 64) > 120 && luma_at(64, 64) < 130);
}

/* Formats that cannot be mixed: without opacity, or with too little of it. */
static void refuses(void)
{
    g_layer.words[3] = 0x1Bu << 20 | 0x3AC;
    CHECK(!image_over_format(&g_layer, &g_mix[0]), "no opacity");
    g_layer.words[1] = 0x32 << 20, g_layer.words[3] = 0x1Bu << 20 | 0xFAC;
    CHECK(!image_over_format(&g_layer, &g_mix[0]), "two bits of it");
}

int main(void)
{
    run_case("white, half dark and nothing over the picture", mixes);
    run_case("a layer smaller than the view", smaller);
    run_case("an empty layer", empty);
    run_case("formats it leaves alone", refuses);
    return finish("over");
}
