/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The converter of the processor against the sum of the graphics chip, with made-up pictures in the two shapes
 * that games have: one surface with 10 bits a colour, and one slice per eye with 8. */
#include "stream.h"

#include "case.h"

#include <string.h>

typedef uint32_t uint;
typedef uint64_t ulong;
typedef uint8_t uchar;
#define GLOBAL
#include "stream_nv12.h"

stream_api *g_api;

/* A smooth picture in the order the console keeps it. image_pixel only reads: in a picture where each pixel holds
 * its own place, it tells the place. The size is exact, so that ASan catches reads outside. */
static uint8_t *make(const image_layout *layout, uint32_t width, uint32_t height, uint32_t slices, size_t size)
{
    uint32_t *places = malloc(size), *photo = calloc(1, size);
    int shift = slices == 2 ? 8 : 10;
    float most = slices == 2 ? 255.0f : 1023.0f;
    for (uint32_t i = 0; i < size / 4; i++)
        places[i] = i;
    for (uint32_t slice = 0; slice < slices; slice++)
        for (uint32_t y = 0; y < height; y++)
            for (uint32_t x = 0; x < width; x++) {
                float u = (float)x / (float)width, v = (float)y / (float)height;
                uint32_t red = (uint32_t)(most * u), green = (uint32_t)(most * v);
                uint32_t blue = (uint32_t)(most * (0.5f + 0.4f * sinf(9 * u + 7 * v + (float)slice)));
                photo[image_pixel(layout, (uint64_t)places, slice * layout->columns * 128 + x, y)] =
                    red | green << shift | blue << 2 * shift;
            }
    free(places);
    return (uint8_t *)photo;
}

static void compare(uint32_t width, uint32_t height, uint32_t slices, int kind, uint32_t w, uint32_t h, int center)
{
    static image_scratch scratch;
    uint32_t columns_ = (width + 127) / 128, rows_ = (height + 127) / 128;
    uint32_t eye = slices == 2 ? width : width / 2, second = slices == 2 ? columns_ * 128 : eye;
    image_layout layout = {.layout = kind, .center = center, .columns = columns_, .rows = rows_, .slices = slices,
                           .view = {{.width = eye, .height = height, .middle_x = 0.66f, .middle_y = 0.5f},
                                    {.x = second, .width = eye, .height = height, .middle_x = 0.34f, .middle_y = 0.5f}}};
    if (kind == AVR_FLAT)
        layout.view[0] = (image_view){.width = width, .height = height, .middle_x = 0.5f, .middle_y = 0.5f};
    uint8_t *photo = make(&layout, width, height, slices, (size_t)columns_ * rows_ * slices << 16);
    stream_image image = {(uint64_t)photo, width, height, columns_, rows_, slices, {0}, {0}, {0}};
    image.words[1] = (slices == 2 ? 0x82u : 0x32u) << 20;
    image.words[3] = 0x1Bu << 20 | (slices == 2 ? 4u | 5u << 3 | 6u << 6 : 6u | 5u << 3 | 4u << 6);
    image_job job = {0};
    CHECK(image_format(&image, &job), "format refused");
    uint32_t pitch = (w + 255) & ~255u, line = image_line(&layout, width);
    uint32_t *c = malloc(w * 20), *r = malloc(h * 20);
    image_cpu *cpu = malloc(sizeof(*cpu));
    uint8_t *a = calloc(pitch * 3 / 2, h), *b = calloc(pitch * 3 / 2, h);
    image_tables(&layout, w, h, c, r);
    image_cpu_tables(&layout, w, cpu);
    image_cpu_rows(&layout, h, cpu->rows);
    job.columns = (uint64_t)c, job.rows = (uint64_t)r, job.source = image.base;
    job.pitch = pitch, job.width = w, job.height = h;
    job.luma = (uint64_t)a, job.chroma = (uint64_t)(a + pitch * h);
    image_convert(&job, cpu, line, 0, h / 4 * 2, &scratch); /* two threads share it like this */
    image_convert(&job, cpu, line, h / 4 * 2, h, &scratch);
    for (uint32_t y = 0; y < h; y += 2)
        for (uint32_t x = 0; x < w; x += 4)
            nv12_block((nv12_args *)&job, c, r, photo, (uint32_t *)b, (uint32_t *)(b + pitch * h), x, y);
    double error = 0;
    int low = 255, high = 0;
    for (uint32_t y = 0; y < h * 3 / 2; y++)
        for (uint32_t x = 0; x < w; x++) {
            double d = (double)a[y * pitch + x] - b[y * pitch + x];
            error += d * d;
            if (y < h)
                low = a[y * pitch + x] < low ? a[y * pitch + x] : low, high = a[y * pitch + x] > high ? a[y * pitch + x] : high;
        }
    double psnr = 10 * log10(65025.0 * w * h * 1.5 / (error + 1e-9));
    CHECK(psnr > 40, "%.1f dB apart", psnr);
    CHECK(high - low > 120, "a picture of one colour: %d to %d", low, high);
    free(a), free(b), free(c), free(r), free(cpu), free(photo);
}

static void one_surface(void) { compare(1000, 510, 1, AVR_STEREO, 640, 360, 0); }
static void center(void) { compare(1000, 510, 1, AVR_STEREO, 640, 360, 40); }
static void flat(void) { compare(1000, 510, 1, AVR_FLAT, 640, 360, 0); }
static void two_slices(void) { compare(500, 510, 2, AVR_STEREO, 640, 360, 0); }

int main(void)
{
    run_case("one surface for both eyes", one_surface);
    run_case("with more detail in the middle", center);
    run_case("a flat picture", flat);
    run_case("one slice per eye", two_slices);
    return finish("image");
}
