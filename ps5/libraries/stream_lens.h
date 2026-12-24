/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * One entry of the sampling tables of stream_nv12.h and stream_tv.h. The same code runs on the CPU
 * (stream_image.c) and on the GPU (stream_lens.cl). On the GPU because the game may finish the
 * table of its lens together with the picture: read any earlier, it is the one of an older picture, and
 * the image wobbles while the head turns. */
#pragma once
#define LENS_AXES 3
enum { LENS_COLUMNS, LENS_LINES };
enum { LENS_VIDEO, LENS_TV };

typedef struct {
    ulong out;
    ulong lens;          /* floats, from the straight picture to the game's, 0 to 1; 0 = already straight */
    float scale, shift;  /* place in the lens = at * scale + shift */
    uint last;           /* of the lens */
    uint count;          /* entries to write */
    uint start, size;    /* of the eye in the game's image, in pixels */
    float middle, center; /* LENS_VIDEO: avr_warp */
    float from, part;    /* which part of the eye, 0 to 1 */
    uint columns, rows, slices; /* blocks of the game's image */
    uint target_columns; /* LENS_TV: blocks in a line of the TV picture */
    uint kind, use;
} lens_axis;

typedef struct {
    lens_axis axis[LENS_AXES];
    uint line; /* items per line of the dispatch */
    uint axes;
} lens_args;

/* Position inside the 128x128 block: the same as in tools/console/photo.py. */
static inline uint lens_swizzle_column(uint x)
{
    return (x << 2 & 0x0C) ^ (x << 5 & 0x380) ^ (x << 4 & 0x400) ^ (x << 6 & 0x800) ^ (x << 9 & 0xA000);
}

static inline uint lens_swizzle_line(uint y)
{
    return (y << 4 & 0x70) ^ (y << 5 & 0xF00) ^ (y << 9 & 0x1000) ^ (y << 8 & 0x4000);
}

/* Block in the high bits, position inside it in the low ones. In the second slice one bit of the address
 * inside the block is the other way (measured in the photos: the slice counts for the memory channel). */
static inline uint lens_place(uint kind, uint columns, uint rows, uint slices, uint at)
{
    uint tile = at >> 7;
    if (kind == LENS_LINES)
        return tile * columns << 16 | lens_swizzle_line(at & 127);
    uint inside = lens_swizzle_column(at & 127);
    if (slices != 2 || tile < columns)
        return tile << 16 | inside;
    return (tile - columns + columns * rows) << 16 | (inside ^ 0x800u);
}

static inline float lens_bend(const lens_axis *a, float at)
{
    if (!a->lens)
        return at;
    GLOBAL const float *lens = (GLOBAL const float *)a->lens;
    float x = at * a->scale + a->shift;
    x = x > 0.0f ? x : 0.0f;
    x = x < (float)a->last ? x : (float)a->last;
    uint i = (uint)x < a->last ? (uint)x : a->last - 1;
    return lens[i] + (lens[i + 1] - lens[i]) * (x - (float)i);
}

/* avr_warp of stream_proto.h */
static inline float lens_warp(float at, float middle, float center)
{
    float side = at < middle ? middle : 1.0f - middle;
    float t = (at - middle) / side, size = t < 0.0f ? -t : t;
    return middle + side * t * (1.0f - center + center * size * size);
}

/* Each output pixel averages the stretch of the source it covers, never less than one pixel wide:
 * that is an area average when shrinking and linear interpolation when enlarging. */
static inline void lens_video(const lens_axis *a, uint i)
{
    GLOBAL uint *out = (GLOBAL uint *)a->out + i * 5;
    float size = (float)a->size, count = (float)a->count;
    float one = lens_bend(a, a->from + a->part * lens_warp((float)i / count, a->middle, a->center));
    float two = lens_bend(a, a->from + a->part * lens_warp((float)(i + 1) / count, a->middle, a->center));
    float at = (one + two) * 0.5f * size, half_ = (two - one) * 0.5f * size;
    half_ = half_ > 0.5f ? half_ : 0.5f;
    half_ = half_ < 1.5f ? half_ : 1.5f;
    float low = at - half_, high = at + half_;
    low = low > 0.0f ? low : 0.0f;
    low = low < size - 1.0f ? low : size - 1.0f;
    high = high < size ? high : size;
    high = high > low + 0.5f ? high : low + 0.5f;
    uint first = (uint)low, sum = 0, best = 0, weights[4];
    for (uint s = 0; s < 4; s++) {
        float from = (float)(first + s), to = from + 1.0f;
        from = from < low ? low : from;
        to = to > high ? high : to;
        weights[s] = to > from ? (uint)((to - from) / (high - low) * 64.0f + 0.5f) : 0;
        sum += weights[s];
        best = weights[s] > weights[best] ? s : best;
        uint p = first + s < a->size ? first + s : a->size - 1;
        out[s] = lens_place(a->kind, a->columns, a->rows, a->slices, a->start + p);
    }
    weights[best] += 64 - sum;
    out[4] = weights[0] | weights[1] << 8 | weights[2] << 16 | weights[3] << 24;
}

static inline void lens_tv(const lens_axis *a, uint i)
{
    GLOBAL uint *out = (GLOBAL uint *)a->out + i * 4;
    float last = (float)(a->size - 1);
    float at = lens_bend(a, a->from + a->part * ((float)i + 0.5f) / (float)a->count) * (float)a->size - 0.5f;
    at = at > 0.0f ? at : 0.0f;
    at = at < last ? at : last;
    uint p = (uint)at;
    out[0] = lens_place(a->kind, a->columns, a->rows, a->slices, a->start + p);
    out[1] = lens_place(a->kind, a->columns, a->rows, a->slices, a->start + (p + 1 < a->size ? p + 1 : p));
    out[2] = (uint)((at - (float)p) * 64.0f + 0.5f);
    out[3] = lens_place(a->kind, a->target_columns, 0, 1, i);
}

static inline void lens_entry(const lens_axis *a, uint i)
{
    if (a->use == LENS_TV)
        lens_tv(a, i);
    else
        lens_video(a, i);
}
