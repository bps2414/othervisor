/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * One 4x2 pixel block: the game's shuffled picture -> NV12, or P010 (BT.709, limited range).
 * The same code runs on the GPU (ps5/libraries/stream_nv12.cl) and on the CPU (ps5/libraries/stream_image.c).
 *
 * columns and rows hold NV12_STEP words per output pixel: the place of four neighbouring source
 * pixels, already shuffled as in tools/console/photo.py (64 KiB block in the high bits, position inside it
 * in the low 16), and their weights, one per byte, adding up to 64. */
#define NV12_STEP 5u

typedef struct {
    ulong columns, rows, luma, chroma;
    ulong source;
    uint pitch;
    uint red, green, blue; /* shift of each color in the 32-bit pixel */
    uint mask;             /* 1023 or 255 */
    uint scale;            /* 1 or 4: takes the weighted sum to 12 bits */
    uint width, height;
    uint deep;             /* 1 = P010: 10 bits a colour, in the high bits of 16 */
    uint overs;            /* layers over the picture, */
    ulong over;            /* and where their nv12_layer are, the farthest first */
    ulong seen;            /* a word for each of them, turned to 1 when it has something */
} nv12_args;

typedef struct { /* with 8 bits a colour, already multiplied by the opacity */
    ulong source[2];     /* for the left and the right half of the video */
    ulong columns, rows; /* as in nv12_args, but the weights are 0 where the layer does not reach */
    uint red, green, blue, alpha;
} nv12_layer;

/* Coefficients x 2^20 / 4092 (12 bits per color). */
#define NV12_YR 11931u
#define NV12_YG 40137u
#define NV12_YB 4052u
#define NV12_CR_R 28700
#define NV12_CR_G 26069
#define NV12_CR_B 2631
#define NV12_CB_R 6576
#define NV12_CB_G 22124
#define NV12_CB_B 28700

static inline uint nv12_address(uint column, uint row)
{
    return ((column & 0xFFFF0000u) + (row & 0xFFFF0000u)) | ((column ^ row) & 0xFFFFu);
}

static inline GLOBAL const uchar *nv12_over_source(const nv12_args *args, GLOBAL const nv12_layer *layer, uint x)
{
    return (GLOBAL const uchar *)(x * 2 >= args->width ? layer->source[1] : layer->source[0]);
}

/* 1 = the layer may have something in this block. They are empty most of the time, and one look at each pixel is
 * enough to know it: nobody draws a letter thinner than that. */
static inline uint nv12_over_there(const nv12_args *args, GLOBAL const nv12_layer *layer, uint x, uint y)
{
    GLOBAL const uchar *source = nv12_over_source(args, layer, x);
    uint any = 0;
    for (uint i = 0; i < 8; i++) {
        GLOBAL const uint *column = (GLOBAL const uint *)layer->columns + (x + (i & 3)) * NV12_STEP;
        GLOBAL const uint *row = (GLOBAL const uint *)layer->rows + (y + (i >> 2)) * NV12_STEP;
        if (column[4] && row[4])
            any |= *(GLOBAL const uint *)(source + nv12_address(column[1], row[1]));
    }
    return any != 0;
}

/* Its red, green and blue go in color, from 0 to 4080, and it returns how much it covers, from 0 to 1020. */
static inline uint nv12_over(const nv12_args *args, GLOBAL const nv12_layer *layer, uint x, uint y, uint *color)
{
    GLOBAL const uint *column = (GLOBAL const uint *)layer->columns + x * NV12_STEP;
    GLOBAL const uint *row = (GLOBAL const uint *)layer->rows + y * NV12_STEP;
    GLOBAL const uchar *source = nv12_over_source(args, layer, x);
    uint r = 0, g = 0, b = 0, a = 0;
    for (uint s = 0; s < 16; s++) {
        uint weight = (row[4] >> (s >> 2) * 8 & 255) * (column[4] >> (s & 3) * 8 & 255);
        if (!weight)
            continue;
        uint v = *(GLOBAL const uint *)(source + nv12_address(column[s & 3], row[s >> 2]));
        r += (v >> layer->red & 255) * weight;
        g += (v >> layer->green & 255) * weight;
        b += (v >> layer->blue & 255) * weight;
        a += (v >> layer->alpha & 255) * weight;
    }
    color[0] = r >> 8, color[1] = g >> 8, color[2] = b >> 8;
    return a >> 10;
}

static inline void nv12_block(const nv12_args *args, GLOBAL const uint *columns,
                              GLOBAL const uint *rows, GLOBAL const uchar *source,
                              GLOBAL uint *luma, GLOBAL uint *chroma, uint x, uint y)
{
    uint red[2] = {0, 0}, green[2] = {0, 0}, blue[2] = {0, 0};
    uint down = args->deep ? 18 : 20; /* the sums have 20 bits below the 8 of NV12 */
    uint there = 0;
    for (uint n = 0; n < args->overs; n++)
        if (nv12_over_there(args, (GLOBAL const nv12_layer *)args->over + n, x, y)) {
            there |= 1u << n;
            ((GLOBAL uint *)args->seen)[n] = 1;
        }
    for (uint line = 0; line < 2; line++) {
        GLOBAL const uint *row = rows + (y + line) * NV12_STEP;
        uint packed = 0, wide[2] = {0, 0};
        for (uint i = 0; i < 4; i++) {
            GLOBAL const uint *column = columns + (x + i) * NV12_STEP;
            uint r = 0, g = 0, b = 0;
            for (uint s = 0; s < 16; s++) {
                uint weight = (row[4] >> (s >> 2) * 8 & 255) * (column[4] >> (s & 3) * 8 & 255);
                if (!weight)
                    continue; /* most pixels need 4 to 9 of the 16 */
                uint v = *(GLOBAL const uint *)(source + nv12_address(column[s & 3], row[s >> 2]));
                r += (v >> args->red & args->mask) * weight;
                g += (v >> args->green & args->mask) * weight;
                b += (v >> args->blue & args->mask) * weight;
            }
            r >>= 10, g >>= 10, b >>= 10;
            r *= args->scale, g *= args->scale, b *= args->scale;
            for (uint n = 0; there >> n; n++) {
                if (!(there >> n & 1))
                    continue;
                uint color[3], left = 1020 - nv12_over(args, (GLOBAL const nv12_layer *)args->over + n, x + i, y + line, color);
                r = r * left / 1020 + color[0];
                g = g * left / 1020 + color[1];
                b = b * left / 1020 + color[2];
                r = r < 4092 ? r : 4092, g = g < 4092 ? g : 4092, b = b < 4092 ? b : 4092;
            }
            uint bright = ((16u << 20) + (1u << (down - 1)) + r * NV12_YR + g * NV12_YG + b * NV12_YB) >> down;
            packed |= bright << i * 8;
            wide[i >> 1] |= bright << 6 << (i & 1) * 16;
            red[i >> 1] += r, green[i >> 1] += g, blue[i >> 1] += b;
        }
        uint at = (y + line) * (args->pitch >> 2);
        if (args->deep) {
            luma[at + (x >> 1)] = wide[0];
            luma[at + (x >> 1) + 1] = wide[1];
        } else {
            luma[at + (x >> 2)] = packed;
        }
    }
    uint packed = 0, at = (y >> 1) * (args->pitch >> 2);
    for (uint i = 0; i < 2; i++) {
        int r = (int)(red[i] >> 2), g = (int)(green[i] >> 2), b = (int)(blue[i] >> 2);
        int half_way = (128 << 20) + (1 << (down - 1));
        int cb = (half_way - r * NV12_CB_R - g * NV12_CB_G + b * NV12_CB_B) >> down;
        int cr = (half_way + r * NV12_CR_R - g * NV12_CR_G - b * NV12_CR_B) >> down;
        packed |= ((uint)cb | (uint)cr << 8) << i * 16;
        if (args->deep)
            chroma[at + (x >> 1) + i] = (uint)cb << 6 | (uint)cr << 22;
    }
    if (!args->deep)
        chroma[at + (x >> 2)] = packed;
}
