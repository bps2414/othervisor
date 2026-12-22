/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * One pixel of the TV picture: the left eye without the bend of the lens, cut to 16:9, with the panels
 * over it. The same code runs on the GPU (stream_tv.cl) and on the CPU, in tests/tv.c.
 *
 * columns and rows hold TV_STEP words per output pixel: the place of the two source pixels around it
 * (as in stream_nv12.h), how much of the second (0 to 64), and its own place in the TV picture. */
#define TV_STEP 4u
#define TV_PANELS 2

typedef struct {
    uint x, y, width, height; /* width = 0: not there */
    ulong pixels;             /* 0xAARRGGBB, colour already multiplied by the opacity */
} tv_panel;

typedef struct {
    ulong columns, rows, source, target;
    uint red, green, blue, mask; /* as in nv12_args; the TV picture has the format of the source */
    uint width, height;
    tv_panel panel[TV_PANELS];
} tv_args;

static inline uint tv_address(uint column, uint row)
{
    return ((column & 0xFFFF0000u) + (row & 0xFFFF0000u)) | ((column ^ row) & 0xFFFFu);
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
