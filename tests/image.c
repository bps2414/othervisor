/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Image converter with real photos from the console: the CPU version against the GPU's sum.
 *   image photo.bin width height slices out.nv12 */
#include "stream.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

typedef uint32_t uint;
typedef uint64_t ulong;
typedef uint8_t uchar;
#define GLOBAL
#include "stream_nv12.h"

stream_api *g_api;

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static int run(const uint8_t *photo, uint32_t width, uint32_t height, uint32_t slices, int kind,
               uint32_t w, uint32_t h, int center, const char *out)
{
    static image_scratch scratch;
    uint32_t columns_ = (width + 127) / 128, rows_ = (height + 127) / 128;
    stream_image image = {(uint64_t)photo, width, height, columns_, rows_, slices, {0}};
    image.words[1] = (slices == 2 ? 0x82u : 0x32u) << 20;
    image.words[3] = 0x1Bu << 20 | (slices == 2 ? 4u | 5u << 3 | 6u << 6 : 6u | 5u << 3 | 4u << 6);
    image_job job = {0};
    if (!image_format(&image, &job))
        return puts("format refused"), 1;
    uint32_t eye = slices == 2 ? width : width / 2, second = slices == 2 ? columns_ * 128 : eye;
    image_layout layout = {.layout = kind, .center = center, .columns = columns_, .rows = rows_,
                           .slices = slices,
                           .view = {{0, 0, eye, height, 0.66f, 0.5f},
                                    {second, 0, eye, height, 0.34f, 0.5f}}};
    if (kind == AVR_FLAT)
        layout.view[0] = (image_view){0, 0, width, height, 0.5f, 0.5f, 0, {{0}}, {0}, {0}};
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
    double start = now();
    image_convert(&job, cpu, line, 0, h / 4 * 2, &scratch);
    image_convert(&job, cpu, line, h / 4 * 2, h, &scratch);
    double took = now() - start;
    image_job gpu = job;
    gpu.luma = (uint64_t)b, gpu.chroma = (uint64_t)(b + pitch * h);
    for (uint32_t y = 0; y < h; y += 2)
        for (uint32_t x = 0; x < w; x += 4)
            nv12_block((nv12_args *)&gpu, c, r, photo, (uint32_t *)b, (uint32_t *)(b + pitch * h),
                       x, y);
    double error = 0;
    for (uint32_t y = 0; y < h * 3 / 2; y++)
        for (uint32_t x = 0; x < w; x++) {
            double d = (double)a[y * pitch + x] - b[y * pitch + x];
            error += d * d;
        }
    double psnr = 10 * __builtin_log10(65025.0 * w * h * 1.5 / (error + 1e-9));
    printf("%ux%u %u slice(s) -> %ux%u kind %d center %d: %.1f ms, CPU x GPU %.1f dB\n", width,
           height, slices, w, h, kind, center, took, psnr);
    FILE *f = out ? fopen(out, "wb") : 0;
    for (uint32_t y = 0; f && y < h * 3 / 2; y++)
        fwrite(a + y * pitch, 1, w, f);
    if (f)
        fclose(f);
    free(a), free(b), free(c), free(r), free(cpu);
    return psnr < 28;
}

int main(int count, char **args)
{
    if (count < 6)
        return 2;
    uint32_t width = (uint32_t)atoi(args[2]), height = (uint32_t)atoi(args[3]);
    uint32_t slices = (uint32_t)atoi(args[4]);
    size_t size = (size_t)((width + 127) / 128) * ((height + 127) / 128) * slices << 16;
    uint8_t *photo = malloc(size); /* exact: ASan catches reads outside the picture */
    FILE *f = fopen(args[1], "rb");
    if (!f || fread(photo, 1, size, f) != size)
        return puts("short photo"), 2;
    fclose(f);
    int bad = run(photo, width, height, slices, AVR_STEREO, 2560, 1440, 0, args[5]);
    bad |= run(photo, width, height, slices, AVR_STEREO, 1920, 1080, 40, 0);
    if (slices == 1)
        bad |= run(photo, width, height, slices, AVR_FLAT, 1280, 720, 0, 0);
    free(photo);
    return bad;
}
