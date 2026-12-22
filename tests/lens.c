/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * One entry of the sampling tables (ps5/libraries/stream_lens.h), the code the CPU and the GPU share:
 * the address inside a block, the lens curve, the foveation and the weights. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint32_t uint;
typedef uint64_t ulong;
#define GLOBAL
#include "stream_lens.h"

#include "case.h"

#define BLOCK_PIXELS 16384u

/* Every pixel of a 128x128 block has its own place, inside the 64 KiB of the block. */
static void swizzle(void)
{
    static uint8_t used[BLOCK_PIXELS];
    for (uint y = 0; y < 128; y++)
        for (uint x = 0; x < 128; x++) {
            uint column = lens_swizzle_column(x), line = lens_swizzle_line(y);
            uint at = column ^ line;
            CHECK(!(at & 3) && at < 4 * BLOCK_PIXELS, "%u,%u: %x", x, y, at);
            CHECK(!used[at / 4 % BLOCK_PIXELS]++, "%u,%u shares a place", x, y);
        }
}

/* No two pixels of a picture of two slices share an address, and all of them stay inside it. */
static void places(void)
{
    enum { COLUMNS = 3, ROWS = 2 };
    static uint8_t used[2 * COLUMNS * ROWS * BLOCK_PIXELS];
    for (uint slices = 1; slices <= 2; slices++) {
        memset(used, 0, sizeof(used));
        for (uint y = 0; y < ROWS * 128; y++)
            for (uint x = 0; x < slices * COLUMNS * 128; x++) {
                uint column = lens_place(LENS_COLUMNS, COLUMNS, ROWS, slices, x);
                uint line = lens_place(LENS_LINES, COLUMNS, ROWS, slices, y);
                uint tile = (column >> 16) + (line >> 16);
                uint inside = (column ^ line) & 0xFFFF;
                CHECK(tile < slices * COLUMNS * ROWS && !(inside & 3), "%u,%u: block %u", x, y, tile);
                if (tile < slices * COLUMNS * ROWS)
                    CHECK(!used[tile * BLOCK_PIXELS + inside / 4]++, "%u,%u shares a place", x, y);
            }
    }
}

static void warp(void)
{
    static const float middles[] = {0.3f, 0.5f, 0.66f}, centers[] = {0, 0.2f, 0.4f, 0.6f};
    for (int m = 0; m < 3; m++)
        for (int c = 0; c < 4; c++) {
            float middle = middles[m], center = centers[c];
            NEAR(lens_warp(0, middle, center), 0, 1e-6);
            NEAR(lens_warp(middle, middle, center), middle, 1e-6);
            NEAR(lens_warp(1, middle, center), 1, 1e-6);
            float last = 0;
            for (int i = 1; i <= 1000; i++) {
                float at = lens_warp((float)i / 1000, middle, center);
                CHECK(at > last, "middle %g center %g: not growing at %d", middle, center, i);
                if (!center)
                    NEAR(at, i / 1000.0, 1e-6);
                last = at;
            }
        }
}

static void bend(void)
{
    static const float lens[] = {0.1f, 0.2f, 0.6f, 0.9f};
    lens_axis a = {.scale = 3, .last = 3};
    NEAR(lens_bend(&a, 0.37f), 0.37, 1e-6); /* no lens: already straight */
    a.lens = (ulong)(uintptr_t)lens;
    NEAR(lens_bend(&a, 0), 0.1, 1e-6);
    NEAR(lens_bend(&a, 0.5f), 0.4, 1e-6);
    NEAR(lens_bend(&a, 1), 0.9, 1e-6);
    NEAR(lens_bend(&a, -2), 0.1, 1e-6);
    NEAR(lens_bend(&a, 2), 0.9, 1e-6);
}

/* Video entries: four places of the eye, in order, with weights that add up to one. */
static void video(void)
{
    static const uint counts[] = {160, 640, 1000, 2000, 2560};
    static uint32_t out[2560 * 5 + 1];
    for (int c = 0; c < 5; c++)
        for (int center = 0; center <= 1; center++) {
            lens_axis a = {.out = (ulong)(uintptr_t)out, .count = counts[c], .start = 128, .size = 640,
                           .middle = 0.6f, .part = 1, .center = center * 0.4f, .columns = 8, .rows = 4, .slices = 1,
                           .kind = LENS_COLUMNS, .use = LENS_VIDEO};
            out[a.count * 5] = 0xABCD;
            for (uint i = 0; i < a.count; i++)
                lens_entry(&a, i);
            CHECK(out[a.count * 5] == 0xABCD, "wrote past the table");
            uint pixel = a.start;
            for (uint i = 0; i < a.count; i++) {
                const uint32_t *e = out + i * 5;
                uint sum = 0;
                for (int s = 0; s < 4; s++) {
                    sum += e[4] >> s * 8 & 255;
                    uint found = a.start;
                    while (found < a.start + a.size &&
                           lens_place(a.kind, a.columns, a.rows, a.slices, found) != e[s])
                        found++;
                    CHECK(found < a.start + a.size, "entry %u: a place outside the eye", i);
                    if (!s) {
                        CHECK(found >= pixel, "entry %u goes back", i);
                        pixel = found;
                    }
                }
                CHECK(sum == 64, "count %u entry %u: weights add up to %u", a.count, i, sum);
            }
        }
}

static void tv(void)
{
    static uint32_t out[1920 * 4];
    lens_axis a = {.out = (ulong)(uintptr_t)out, .count = 1920, .start = 64, .size = 1000, .from = 0,
                   .part = 1, .columns = 16, .rows = 8, .slices = 1, .target_columns = 15,
                   .kind = LENS_COLUMNS, .use = LENS_TV};
    for (uint i = 0; i < a.count; i++)
        lens_entry(&a, i);
    for (uint i = 0; i < a.count; i++) {
        const uint32_t *e = out + i * 4;
        CHECK(e[2] <= 64, "weight %u", e[2]);
        CHECK(e[3] == lens_place(a.kind, a.target_columns, 0, 1, i), "entry %u: target", i);
    }
    CHECK(out[0] == lens_place(a.kind, a.columns, a.rows, 1, a.start));
    CHECK(out[1919 * 4 + 1] == lens_place(a.kind, a.columns, a.rows, 1, a.start + a.size - 1));
}

int main(void)
{
    run_case("address inside a block", swizzle);
    run_case("addresses of the whole picture", places);
    run_case("foveation curve", warp);
    run_case("lens curve", bend);
    run_case("video entries", video);
    run_case("TV entries", tv);
    return finish("lens");
}
