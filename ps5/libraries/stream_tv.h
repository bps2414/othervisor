/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * One pixel of the TV picture: the left eye without the bend of the lens, cut to 16:9, with the layers of the
 * game (subtitles, notices) and our panels over it. The same code runs on the GPU (stream_tv.cl) and on the CPU, in tests/tv.c.
 *
 * columns and rows hold TV_STEP words per output pixel: the place of the two source pixels around it
 * (as in stream_nv12.h), how much of the second (0 to 64), and its own place in the TV picture. */
#include "stream_lens.h"

#define TV_STEP 4u
#define TV_PANELS 2

typedef struct {
    uint x, y, width, height; /* width = 0: not there */
    ulong pixels;             /* 0xAARRGGBB, colour already multiplied by the opacity */
} tv_panel;

typedef struct { /* a layer of the game, as nv12_layer: 8 bits a colour, already multiplied by the opacity */
    ulong source;
    float left, across, top, down; /* TV pixel x, y is at left + across * x, top + down * y of it, in its pixels */
    uint x, y, width, height;      /* the part of the left eye in its image, */
    uint columns;                  /* that has so many blocks in a line */
    uint red, green, blue, alpha;
    uint number;                   /* its word in seen */
} tv_over;

typedef struct {
    ulong columns, rows, source, target;
    uint red, green, blue, mask; /* as in nv12_args; the TV picture has the format of the source */
    uint width, height;
    uint overs, reserved;
    ulong over; /* where the tv_over are, the farthest first */
    ulong seen; /* a word for each, turned to 1 when it has something */
    tv_panel panel[TV_PANELS];
} tv_args;

static inline uint tv_address(uint column, uint row)
{
    return ((column & 0xFFFF0000u) + (row & 0xFFFF0000u)) | ((column ^ row) & 0xFFFFu);
}

#define TV_WHOLE (255u << 12) /* a colour or an opacity with the whole weight */

/* The sums of its red, green, blue and opacity go in sum, up to TV_WHOLE. 0 = nothing of it here. */
static inline uint tv_over_pixel(GLOBAL const tv_over *over, uint x, uint y, uint *sum)
{
    float across = over->left + over->across * (float)x, down = over->top + over->down * (float)y;
    if (!(across > -0.5f && down > -0.5f && across < (float)over->width - 0.5f && down < (float)over->height - 0.5f))
        return 0;
    across = across > 0.0f ? across : 0.0f, down = down > 0.0f ? down : 0.0f;
    uint column = (uint)across, row = (uint)down, any = 0;
    uint right = (uint)((across - (float)column) * 64.0f + 0.5f), low = (uint)((down - (float)row) * 64.0f + 0.5f);
    sum[0] = sum[1] = sum[2] = sum[3] = 0;
    for (uint i = 0; i < 4; i++) {
        uint weight = (i & 1 ? right : 64 - right) * (i >> 1 ? low : 64 - low);
        uint c = column + (i & 1), r = row + (i >> 1);
        c = over->x + (c < over->width ? c : over->width - 1), r = over->y + (r < over->height ? r : over->height - 1);
        uint v = *(GLOBAL const uint *)((GLOBAL const uchar *)over->source +
                                        tv_address(lens_place(LENS_COLUMNS, over->columns, 0, 1, c),
                                                   lens_place(LENS_LINES, over->columns, 0, 1, r)));
        any |= v;
        sum[0] += (v >> over->red & 255) * weight;
        sum[1] += (v >> over->green & 255) * weight;
        sum[2] += (v >> over->blue & 255) * weight;
        sum[3] += (v >> over->alpha & 255) * weight;
    }
    return any;
}

static inline uint tv_mix(uint under, uint over, uint opacity, uint mask)
{
    uint both = (under * (TV_WHOLE - opacity) + TV_WHOLE / 2) / TV_WHOLE + (over * mask + TV_WHOLE / 2) / TV_WHOLE;
    return both < mask ? both : mask;
}

static inline void tv_pixel(const tv_args *args, GLOBAL const uint *columns, GLOBAL const uint *rows,
                            GLOBAL const uchar *source, GLOBAL uchar *target, uint x, uint y)
{
    GLOBAL const uint *column = columns + x * TV_STEP, *row = rows + y * TV_STEP;
    uint r = 0, g = 0, b = 0, mask = args->mask;
    for (uint i = 0; i < 4; i++) {
        uint weight = (i & 1 ? column[2] : 64 - column[2]) * (i >> 1 ? row[2] : 64 - row[2]);
        uint v = *(GLOBAL const uint *)(source + tv_address(column[i & 1], row[i >> 1]));
        r += (v >> args->red & mask) * weight;
        g += (v >> args->green & mask) * weight;
        b += (v >> args->blue & mask) * weight;
    }
    r = (r + 2048) >> 12, g = (g + 2048) >> 12, b = (b + 2048) >> 12;
    for (uint i = 0; i < args->overs; i++) {
        GLOBAL const tv_over *over = (GLOBAL const tv_over *)args->over + i;
        uint sum[4];
        if (!tv_over_pixel(over, x, y, sum))
            continue;
        ((GLOBAL uint *)args->seen)[over->number] = 1;
        r = tv_mix(r, sum[0], sum[3], mask), g = tv_mix(g, sum[1], sum[3], mask), b = tv_mix(b, sum[2], sum[3], mask);
    }
    for (uint i = 0; i < TV_PANELS; i++) {
        uint px = x - args->panel[i].x, py = y - args->panel[i].y;
        if (px >= args->panel[i].width || py >= args->panel[i].height)
            continue;
        uint over = ((GLOBAL const uint *)args->panel[i].pixels)[py * args->panel[i].width + px];
        uint left = 255 - (over >> 24);
        r = (r * left + (over >> 16 & 255) * mask) / 255;
        g = (g * left + (over >> 8 & 255) * mask) / 255;
        b = (b * left + (over & 255) * mask) / 255;
    }
    uint opaque = ~(mask << args->red | mask << args->green | mask << args->blue);
    *(GLOBAL uint *)(target + tv_address(column[3], row[3])) =
        r << args->red | g << args->green | b << args->blue | opaque;
}
