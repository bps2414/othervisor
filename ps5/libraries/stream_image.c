/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * From the game's swizzled image to NV12: sampling tables (the GPU uses them too) and the CPU
 * version. Nothing PS5 here: it builds and tests on any machine with AVX2. */
#include "stream.h"

#include <immintrin.h>

typedef uint32_t uint;
typedef uint64_t ulong;
typedef uint8_t uchar;
#define GLOBAL
#include "stream_nv12.h"
#include "stream_lens.h"
_Static_assert(sizeof(lens_args) <= LENS_ARGS, "lens_args");
_Static_assert(sizeof(nv12_args) == sizeof(image_job), "image_job");
_Static_assert(offsetof(nv12_args, pitch) == offsetof(image_job, pitch), "pitch");
_Static_assert(offsetof(nv12_args, deep) == offsetof(image_job, deep), "deep");
_Static_assert(offsetof(nv12_args, over) == offsetof(image_job, over), "over");
_Static_assert(sizeof(nv12_layer) == sizeof(image_over), "image_over");
_Static_assert(offsetof(nv12_layer, red) == offsetof(image_over, red), "red");

enum { FORMAT_2_10_10_10 = 0x32, FORMAT_8_8_8_8 = 0x38, FORMAT_8_8_8_8_SRGB = 0x82 };
enum { SWIZZLE_64KB_R_X = 0x1B };

int image_format(const stream_image *image, image_job *job)
{
    uint32_t format = image->words[1] >> 20 & 0x1FF, order = image->words[3];
    uint32_t bits;
    if ((order >> 20 & 0x1F) != SWIZZLE_64KB_R_X)
        return 0;
    if (format == FORMAT_2_10_10_10)
        bits = 10;
    else if (format == FORMAT_8_8_8_8 || format == FORMAT_8_8_8_8_SRGB)
        bits = 8;
    else
        return 0;
    /* Each color says which memory component it comes from (4 = the low bits one). */
    uint32_t red = order & 7, green = order >> 3 & 7, blue = order >> 6 & 7;
    if (red < 4 || red > 6 || green < 4 || green > 6 || blue < 4 || blue > 6)
        return 0;
    job->red = (red - 4) * bits;
    job->green = (green - 4) * bits;
    job->blue = (blue - 4) * bits;
    job->mask = (1u << bits) - 1;
    job->scale = bits == 10 ? 1 : 4;
    return 1;
}

int image_over_format(const layer_over *over, image_over *out)
{
    stream_image image = {.words = {over->words[0], over->words[1], over->words[2], over->words[3]}};
    image_job format;
    uint32_t alpha = over->words[3] >> 9 & 7;
    if (!over->type || !over->base[0] || !over->base[1] || !image_format(&image, &format) || format.mask != 255 || alpha < 4)
        return 0;
    out->source[0] = over->base[0];
    out->source[1] = over->base[1];
    out->red = format.red;
    out->green = format.green;
    out->blue = format.blue;
    out->alpha = (alpha - 4) * 8;
    return 1;
}

/* Position inside the 128x128 block: the same math as tools/console/photo.py. */
static uint32_t swizzle_column(uint32_t x)
{
    return (x << 2 & 0x0C) ^ (x << 5 & 0x380) ^ (x << 4 & 0x400) ^ (x << 6 & 0x800) ^
           (x << 9 & 0xA000);
}

static uint32_t swizzle_line(uint32_t y)
{
    return (y << 4 & 0x70) ^ (y << 5 & 0xF00) ^ (y << 9 & 0x1000) ^ (y << 8 & 0x4000);
}

/* In the second slice the address inside the block flips this bit (measured on photos of a
 * game: the slice enters the memory channel math). */
#define SECOND_SLICE 0x800u

/* Image column -> block in the high bits and position inside it in the low ones. */
static uint32_t place_column(const image_layout *layout, uint32_t x)
{
    uint32_t tile = x >> 7, inside = swizzle_column(x & 127);
    if (layout->slices != 2 || tile < layout->columns)
        return tile << 16 | inside;
    return (tile - layout->columns + layout->columns * layout->rows) << 16 | (inside ^ SECOND_SLICE);
}

static uint32_t place_line(const image_layout *layout, uint32_t y)
{
    return (y >> 7) * layout->columns << 16 | swizzle_line(y & 127);
}

uint32_t image_pixel(const image_layout *layout, uint64_t base, uint32_t x, uint32_t y)
{
    uint32_t column = place_column(layout, x), line = place_line(layout, y);
    uint64_t block = (uint64_t)(column >> 16) + (line >> 16);
    return *(const uint32_t *)(base + (block << 16) + ((column ^ line) & 0xFFFFu));
}

static float image_lens(const float *lens, float at)
{
    if (!lens)
        return at;
    float x = at <= 0.0f ? 0.0f : at >= 1.0f ? (float)LENS : at * (float)LENS;
    uint32_t i = (uint32_t)x < LENS ? (uint32_t)x : LENS - 1;
    return lens[i] + (lens[i + 1] - lens[i]) * (x - (float)i);
}

/* The part of the eye that goes in the video, along one axis, and where its optical axis is in it. */
typedef struct {
    float from, part, middle;
} view_cut;

static view_cut cut_of(const image_view *view, int down)
{
    float part = view->part[down] > 0.0f ? view->part[down] : 1.0f, from = view->part[down] > 0.0f ? view->from[down] : 0.0f;
    float middle = ((down ? view->middle_y : view->middle_x) - from) / part;
    return (view_cut){from, part, middle < 0.05f ? 0.05f : middle > 0.95f ? 0.95f : middle};
}

/* Point of the video, 0 to 1 -> point of the eye in the game's image. */
static float source_of(const view_cut *cut, const float *lens, float at, float center)
{
    return image_lens(lens, cut->from + cut->part * avr_warp(at, cut->middle, center));
}

/* Each output pixel averages the stretch of the source it covers, never less than one pixel wide:
 * that is an area average when shrinking and linear interpolation when enlarging. */
static void sample_axis(const image_layout *layout, uint32_t *out, uint32_t count, uint32_t start,
                        uint32_t size, view_cut cut, const float *lens,
                        uint32_t (*place)(const image_layout *, uint32_t))
{
    float center = (float)layout->center / 100.0f;
    for (uint32_t i = 0; i < count; i++, out += NV12_STEP) {
        float a = source_of(&cut, lens, (float)i / (float)count, center);
        float b = source_of(&cut, lens, (float)(i + 1) / (float)count, center);
        float at = (a + b) * 0.5f * (float)size, half = (b - a) * 0.5f * (float)size;
        half = half < 0.5f ? 0.5f : half > 1.5f ? 1.5f : half;
        float low = at - half, high = at + half;
        low = low < 0.0f ? 0.0f : low;
        high = high > (float)size ? (float)size : high;
        if (low > (float)size - 1.0f)
            low = (float)size - 1.0f;
        if (high < low + 0.5f)
            high = low + 0.5f;
        uint32_t first = (uint32_t)low, sum = 0, weights[4], best = 0;
        for (uint32_t s = 0; s < 4; s++) {
            float from = (float)(first + s), to = from + 1.0f;
            from = from < low ? low : from;
            to = to > high ? high : to;
            weights[s] = to > from ? (uint32_t)((to - from) / (high - low) * 64.0f + 0.5f) : 0;
            sum += weights[s];
            best = weights[s] > weights[best] ? s : best;
            uint32_t p = first + s < size ? first + s : size - 1;
            out[s] = place(layout, start + p);
        }
        weights[best] += 64 - sum;
        out[4] = weights[0] | weights[1] << 8 | weights[2] << 16 | weights[3] << 24;
    }
}

void image_tables(const image_layout *layout, uint32_t width, uint32_t height, uint32_t *columns,
                  uint32_t *rows)
{
    uint32_t views = layout->layout == AVR_STEREO ? 2 : 1, each = width / views;
    for (uint32_t i = 0; i < views; i++) {
        const image_view *view = &layout->view[i];
        sample_axis(layout, columns + i * each * NV12_STEP, each, view->x, view->width, cut_of(view, 0),
                    view->curved ? view->lens[0] : 0, place_column);
    }
    /* The lines serve both eyes: they have the same height and the same axis. */
    sample_axis(layout, rows, height, layout->view[0].y, layout->view[0].height,
                cut_of(&layout->view[0], 1), layout->view[0].curved ? layout->view[0].lens[1] : 0,
                place_line);
}

static void leave_out(uint32_t *out, uint32_t count, view_cut cut, float center)
{
    for (uint32_t i = 0; i < count; i++, out += NV12_STEP) {
        float at = source_of(&cut, 0, ((float)i + 0.5f) / (float)count, center);
        if (at < 0.0f || at > 1.0f)
            out[4] = 0;
    }
}

void image_over_tables(const image_layout *layout, uint32_t width, uint32_t height, uint32_t *columns, uint32_t *rows)
{
    float center = (float)layout->center / 100.0f;
    image_tables(layout, width, height, columns, rows);
    for (uint32_t i = 0; i < 2; i++)
        leave_out(columns + i * (width / 2) * NV12_STEP, width / 2, cut_of(&layout->view[i], 0), center);
    leave_out(rows, height, cut_of(&layout->view[0], 1), center);
}

/* One axis of the TV picture (stream_tv.h): the part of the eye that starts at "start" and takes "part"
 * of it, both from 0 to 1, enlarged to count pixels. */
static void tv_axis(const image_layout *layout, const image_layout *tv, uint32_t *out, uint32_t count,
                    uint32_t first, uint32_t size, float start, float part, const float *lens,
                    uint32_t (*place)(const image_layout *, uint32_t))
{
    for (uint32_t i = 0; i < count; i++, out += 4) {
        float at = image_lens(lens, start + part * ((float)i + 0.5f) / (float)count) * (float)size - 0.5f;
        at = at < 0.0f ? 0.0f : at > (float)(size - 1) ? (float)(size - 1) : at;
        uint32_t p = (uint32_t)at;
        out[0] = place(layout, first + p);
        out[1] = place(layout, first + (p + 1 < size ? p + 1 : p));
        out[2] = (uint32_t)((at - (float)p) * 64.0f + 0.5f);
        out[3] = place(tv, i);
    }
}

/* What the left eye sees around the middle of its lens. The far corners stay out: the game leaves them
 * black, because no headset shows them, and so does what goes past the view of the headset in use. */
typedef struct {
    float left, top, across, down;
} tv_part;

static tv_part tv_part_of(const image_layout *layout, uint32_t width, uint32_t height)
{
    const image_view *view = &layout->view[0];
    int cut = view->part[0] > 0.0f;
    float from = cut ? view->from[0] : 0.0f, all = cut ? view->part[0] : 1.0f;
    float across = 0.86f * all, down = across * layout->aspect * (float)height / (float)width;
    if (down > 0.86f) {
        across *= 0.86f / down;
        down = 0.86f;
    }
    float left = view->middle_x - across / 2, top = view->middle_y - down / 2;
    left = left < from ? from : left > from + all - across ? from + all - across : left;
    top = top < 0.0f ? 0.0f : top > 1.0f - down ? 1.0f - down : top;
    return (tv_part){left, top, across, down};
}

void image_tv_tables(const image_layout *layout, uint32_t width, uint32_t height, uint32_t tv_columns,
                     uint32_t *columns, uint32_t *rows)
{
    const image_view *view = &layout->view[0];
    image_layout tv = {.columns = tv_columns, .slices = 1};
    tv_part part = tv_part_of(layout, width, height);
    tv_axis(layout, &tv, columns, width, view->x, view->width, part.left, part.across,
            view->curved ? view->lens[0] : 0, place_column);
    tv_axis(layout, &tv, rows, height, view->y, view->height, part.top, part.down,
            view->curved ? view->lens[1] : 0, place_line);
}

/* The TV shows less above and below than the headset, and that is where the subtitles are: the layers go on it this
 * much smaller, around the middle. */
#define TV_OVER_FIT 1.55f

void image_tv_place(const image_layout *under, const image_layout *over, uint32_t width, uint32_t height, float place[4])
{
    const image_view *below = &under->view[0], *view = &over->view[0];
    tv_part part = tv_part_of(under, width, height);
    for (int down = 0; down < 2; down++) {
        /* over is told for the part of the eye that goes in the video: first back to the whole eye */
        int cut = below->part[down] > 0.0f;
        float size = view->part[down] / (cut ? below->part[down] : 1.0f);
        float start = view->from[down] - (cut ? below->from[down] : 0.0f) * size;
        float pixels = (float)(down ? view->height : view->width);
        float seen = down ? part.down : part.across, middle = (down ? part.top : part.left) + seen / 2;
        float step = seen * TV_OVER_FIT / (float)(down ? height : width) * size * pixels;
        place[down * 2] = (start + (middle - seen * TV_OVER_FIT / 2) * size) * pixels + step / 2 - 0.5f;
        place[down * 2 + 1] = step;
    }
}

/* ---- the same tables on the GPU ---- */

static lens_axis axis_of(const image_layout *layout, uint32_t eye, uint32_t line, uint32_t use, uint64_t out,
                         uint32_t count)
{
    const image_view *view = &layout->view[eye];
    uint32_t points = layout->table[eye][line].count;
    view_cut cut = cut_of(view, (int)line);
    return (lens_axis){
        .out = out, .count = count, .use = use, .kind = line ? LENS_LINES : LENS_COLUMNS,
        .lens = view->curved && points > 1 ? layout->table[eye][line].base : 0,
        .scale = (float)points, .shift = -0.5f, .last = points - 1,
        .start = line ? view->y : view->x, .size = line ? view->height : view->width,
        .middle = cut.middle, .from = cut.from, .part = cut.part, .center = (float)layout->center / 100.0f,
        .columns = layout->columns, .rows = layout->rows, .slices = layout->slices,
    };
}

#define LENS_GROUPS 64u /* in a line of the dispatch, of 8x8 */
static uint32_t lens_groups(lens_args *args)
{
    uint32_t total = 0;
    for (uint32_t i = 0; i < args->axes; i++)
        total += args->axis[i].count;
    args->line = LENS_GROUPS * 8;
    return (total + LENS_GROUPS * 64 - 1) / (LENS_GROUPS * 64);
}

uint32_t image_lens_args(const image_layout *layout, uint32_t width, uint32_t height, uint64_t columns,
                         uint64_t rows, void *args)
{
    lens_args job = {0};
    uint32_t views = layout->layout == AVR_STEREO ? 2 : 1, each = width / views;
    for (uint32_t i = 0; i < views; i++)
        job.axis[job.axes++] = axis_of(layout, i, 0, LENS_VIDEO, columns + i * each * NV12_STEP * 4, each);
    job.axis[job.axes++] = axis_of(layout, 0, 1, LENS_VIDEO, rows, height);
    uint32_t groups = lens_groups(&job);
    memcpy(args, &job, sizeof(job));
    return groups;
}

uint32_t image_tv_lens_args(const image_layout *layout, uint32_t width, uint32_t height, uint32_t tv_columns,
                            uint64_t columns, uint64_t rows, void *args)
{
    lens_args job = {.axes = 2};
    tv_part part = tv_part_of(layout, width, height);
    job.axis[0] = axis_of(layout, 0, 0, LENS_TV, columns, width);
    job.axis[0].from = part.left, job.axis[0].part = part.across;
    job.axis[1] = axis_of(layout, 0, 1, LENS_TV, rows, height);
    job.axis[1].from = part.top, job.axis[1].part = part.down;
    job.axis[0].target_columns = job.axis[1].target_columns = tv_columns;
    uint32_t groups = lens_groups(&job);
    memcpy(args, &job, sizeof(job));
    return groups;
}

uint32_t image_lens_check(const void *args, uint32_t *total)
{
    const lens_args *job = args;
    uint32_t wrong = 0;
    *total = 0;
    for (uint32_t n = 0; n < job->axes; n++) {
        lens_axis axis = job->axis[n];
        uint32_t step = axis.use == LENS_TV ? 4 : NV12_STEP, here[NV12_STEP];
        const uint32_t *there = (const uint32_t *)axis.out;
        for (uint32_t i = 0; i < axis.count; i++, there += step) {
            axis.out = (uint64_t)here - i * step * 4; /* so that entry i lands in here */
            lens_entry(&axis, i);
            wrong += memcmp(here, there, step * 4) != 0;
        }
        *total += axis.count;
    }
    return wrong;
}

/* The same two samples the CPU version always used, for its lines only. */
void image_cpu_rows(const image_layout *layout, uint32_t height, uint32_t *rows)
{
    const image_view *view = &layout->view[0];
    const float *lens = view->curved ? view->lens[1] : 0;
    float center = (float)layout->center / 100.0f;
    view_cut cut = cut_of(view, 1);
    for (uint32_t i = 0; i < height * 2; i++) {
        uint32_t y = i >> 1;
        float a = source_of(&cut, lens, (float)y / (float)height, center);
        float b = source_of(&cut, lens, (float)(y + 1) / (float)height, center);
        float at = (a + (b - a) * (i & 1 ? 0.75f : 0.25f)) * (float)view->height;
        uint32_t p = at <= 0.0f ? 0 : (uint32_t)at;
        rows[i] = place_line(layout, view->y + (p < view->height ? p : view->height - 1));
    }
}

/* ---- CPU version ----
 * Reading the swizzled image point by point is costly: four neighbors of a line sit together
 * in memory, so each source line is built in order, already as the average of two, and the
 * horizontal reduction comes from the average of two neighbors. Almost the same as the GPU,
 * several times faster than repeating its math. */

void image_cpu_tables(const image_layout *layout, uint32_t width, image_cpu *cpu)
{
    float center = (float)layout->center / 100.0f;
    uint32_t views = layout->layout == AVR_STEREO ? 2 : 1, each = width / views;
    for (uint32_t i = 0; i < width; i++) {
        const image_view *view = &layout->view[i / each < views ? i / each : views - 1];
        view_cut cut = cut_of(view, 0);
        float at = source_of(&cut, view->curved ? view->lens[0] : 0, ((float)(i % each) + 0.5f) / (float)each, center);
        at = at * (float)view->width - 1.0f;
        uint32_t p = at <= 0.0f ? 0 : (uint32_t)(at + 0.5f);
        if (p + 2 > view->width)
            p = view->width - 2;
        cpu->pick[i] = (uint16_t)(view->x + p);
    }
    for (uint32_t i = 0; i < IMAGE_MAX_WIDTH / 4; i++)
        cpu->group[i] = place_column(layout, i * 4);
}

uint32_t image_line(const image_layout *layout, uint32_t width)
{
    return layout->slices == 2 ? layout->columns * 256 : width;
}

/* Everything but the low bit of each color. */
#define EVEN_10 0x3FEFFBFEu
#define EVEN_8 0xFEFEFEFEu

/* Average of each color without splitting the 32-bit pixel. */
__attribute__((target("avx2"))) static inline __m256i average(__m256i a, __m256i b, __m256i even)
{
    return _mm256_add_epi32(_mm256_and_si256(a, b),
                            _mm256_srli_epi32(_mm256_and_si256(_mm256_xor_si256(a, b), even), 1));
}

/* Average of two source lines, in order, and then of each pixel with the one to its right. */
__attribute__((target("avx2"))) static void load_line(const uint8_t *source, const image_cpu *cpu,
                                                      const uint32_t row[2], uint32_t width,
                                                      __m256i even, uint32_t *line)
{
    const uint8_t *up = source + (row[0] & 0xFFFF0000u), *down = source + (row[1] & 0xFFFF0000u);
    uint32_t up_line = row[0] & 0xFFFF, down_line = row[1] & 0xFFFF;
    for (uint32_t i = 0; i * 4 < width; i += 2) {
        uint32_t a = cpu->group[i], b = cpu->group[i + 1];
        __m256i above = _mm256_inserti128_si256(
            _mm256_castsi128_si256(_mm_loadu_si128((const __m128i *)(up + (a ^ up_line)))),
            _mm_loadu_si128((const __m128i *)(up + (b ^ up_line))), 1);
        __m256i below = _mm256_inserti128_si256(
            _mm256_castsi128_si256(_mm_loadu_si128((const __m128i *)(down + (a ^ down_line)))),
            _mm_loadu_si128((const __m128i *)(down + (b ^ down_line))), 1);
        _mm256_storeu_si256((__m256i *)(line + i * 4), average(above, below, even));
    }
    for (uint32_t x = 0; x < width; x += 8) {
        __m256i here = _mm256_loadu_si256((const __m256i *)(line + x));
        __m256i right = _mm256_loadu_si256((const __m256i *)(line + x + 1));
        _mm256_storeu_si256((__m256i *)(line + x), average(here, right, even));
    }
}

typedef struct {
    __m256i mask;
    __m128i red, green, blue;
    int scale; /* takes the color to 12 bits */
} color_format;

#define TIMES(v, k) _mm256_mullo_epi32(v, _mm256_set1_epi32((int)(k)))
#define COLOR(v, from) \
    _mm256_slli_epi32(_mm256_and_si256(_mm256_srl_epi32(v, (from)), format->mask), format->scale)

__attribute__((target("avx2"))) static inline __m256i luma_of(__m256i v,
                                                              const color_format *format)
{
    __m256i sum = _mm256_set1_epi32((16 << 20) + (1 << 19));
    sum = _mm256_add_epi32(sum, TIMES(COLOR(v, format->red), NV12_YR));
    sum = _mm256_add_epi32(sum, TIMES(COLOR(v, format->green), NV12_YG));
    sum = _mm256_add_epi32(sum, TIMES(COLOR(v, format->blue), NV12_YB));
    return _mm256_srli_epi32(sum, 20);
}

/* 16 integers from 0 to 255 -> 16 bytes, in order */
__attribute__((target("avx2"))) static inline __m128i narrow(__m256i a, __m256i b)
{
    __m256i words = _mm256_permute4x64_epi64(_mm256_packus_epi32(a, b), 0xD8);
    return _mm_packus_epi16(_mm256_castsi256_si128(words), _mm256_extracti128_si256(words, 1));
}

__attribute__((target("avx2"))) void image_convert(const image_job *job, const image_cpu *cpu,
                                                   uint32_t source_width, uint32_t first,
                                                   uint32_t last, image_scratch *scratch)
{
    uint32_t *line = scratch->line, *const out[2] = {scratch->out[0], scratch->out[1]};
    const uint32_t *rows = cpu->rows;
    uint8_t *luma = (uint8_t *)job->luma, *chroma = (uint8_t *)job->chroma;
    const __m256i even = _mm256_set1_epi32((int)(job->scale == 1 ? EVEN_10 : EVEN_8));
    const color_format colors = {
        _mm256_set1_epi32((int)job->mask), _mm_cvtsi32_si128((int)job->red),
        _mm_cvtsi32_si128((int)job->green), _mm_cvtsi32_si128((int)job->blue),
        job->scale == 1 ? 2 : 4};
    const color_format *format = &colors;
    const __m256i bias = _mm256_set1_epi32((128 << 20) + (1 << 19));

    if (source_width > IMAGE_MAX_WIDTH || job->width > VIDEO_MAX_WIDTH)
        return;
    for (uint32_t y = first; y < last; y += 2) {
        for (uint32_t i = 0; i < 2; i++) {
            load_line((const uint8_t *)job->source, cpu, rows + (y + i) * 2, source_width, even,
                      line);
            for (uint32_t x = 0; x < job->width; x++)
                out[i][x] = line[cpu->pick[x]];
            uint8_t *to = luma + (size_t)(y + i) * job->pitch;
            for (uint32_t x = 0; x < job->width; x += 16) {
                __m256i a = _mm256_loadu_si256((const __m256i *)(out[i] + x));
                __m256i b = _mm256_loadu_si256((const __m256i *)(out[i] + x + 8));
                _mm_storeu_si128((__m128i *)(to + x),
                                 narrow(luma_of(a, format), luma_of(b, format)));
            }
        }
        uint8_t *to = chroma + (size_t)(y >> 1) * job->pitch;
        for (uint32_t x = 0; x < job->width; x += 16) {
            __m256i half[2];
            for (uint32_t i = 0; i < 2; i++)
                half[i] = average(_mm256_loadu_si256((const __m256i *)(out[0] + x + i * 8)),
                                  _mm256_loadu_si256((const __m256i *)(out[1] + x + i * 8)), even);
#define PAIRS(c) _mm256_srli_epi32(_mm256_permute4x64_epi64( \
        _mm256_hadd_epi32(COLOR(half[0], c), COLOR(half[1], c)), 0xD8), 1)
            __m256i r = PAIRS(format->red), g = PAIRS(format->green), b = PAIRS(format->blue);
            __m256i cb = _mm256_sub_epi32(_mm256_add_epi32(bias, TIMES(b, NV12_CB_B)),
                                          _mm256_add_epi32(TIMES(r, NV12_CB_R),
                                                           TIMES(g, NV12_CB_G)));
            __m256i cr = _mm256_sub_epi32(_mm256_add_epi32(bias, TIMES(r, NV12_CR_R)),
                                          _mm256_add_epi32(TIMES(g, NV12_CR_G),
                                                           TIMES(b, NV12_CR_B)));
            __m128i both = narrow(_mm256_srai_epi32(cb, 20), _mm256_srai_epi32(cr, 20));
            _mm_storeu_si128((__m128i *)(to + x), _mm_unpacklo_epi8(both, _mm_srli_si128(both, 8)));
        }
    }
}
