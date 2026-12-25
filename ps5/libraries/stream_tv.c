/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The VR picture on the TV, for who is watching: 16:9, straight, with the layers of the game and an optional
 * panel over it.
 *
 * The game's drawing thread only adds a dispatch to its own list (tv_draw). Memory and panels are the
 * video thread's (tv_update), which never touches what the GPU may still be reading. Without memory,
 * or with tv=0, hooks.c copies the blocks of the left eye as it always did. */
#include "stream.h"
#include "stream_font.h"

typedef uint32_t uint;
typedef uint64_t ulong;
typedef uint8_t uchar;
#define GLOBAL
#include "stream_tv.h"

#define IN_FLIGHT 4u  /* pictures the GPU may have pending */
#define TABLES (IN_FLIGHT + 1) /* the GPU makes one for each picture */
#define SHEETS 2u     /* one on the TV, one being drawn */
#define SHEET_PIXELS (1700u * 112u)
#define REFRESH_US 1000000u
#define PLENTY ((size_t)1 << 30)

typedef struct {
    gpu_marks marks;
    uint8_t reserved[256 - sizeof(gpu_marks)];
    uint32_t list[IN_FLIGHT][256] __attribute__((aligned(256))); /* commands of our own, when the CPU flips */
    struct {
        tv_args args;
        uint8_t reserved[256 - sizeof(tv_args)];
        uint8_t lens[LENS_ARGS];
    } job[IN_FLIGHT];
    uint32_t columns[TABLES][TV_WIDTH * TV_STEP], rows[TABLES][TV_HEIGHT * TV_STEP];
    uint32_t sheet[SHEETS][SHEET_PIXELS];
    tv_over over[IN_FLIGHT][OVERS]; /* the layers of the game over each picture */
    volatile uint32_t seen[IN_FLIGHT][OVERS]; /* written by the GPU: the layer had something */
} tv_shared;
_Static_assert(sizeof(tv_args) <= 256, "tv_args");

static os_memory g_memory;
static gpu_program g_program, g_lens;
static int g_on;             /* the drawing thread may use the memory */
static uint32_t g_sequence;  /* of the last picture given to the GPU */
static image_layout g_layout; /* what g_table was made for */
static uint32_t g_table, g_table_used[TABLES], g_sheet_used[SHEETS];
static tv_panel g_panels[SHEETS][TV_PANELS];
static uint32_t g_sheet;
static uint32_t g_over_seen[OVERS]; /* g_sequence when each layer of the game last had something */
static int g_lost; /* the GPU never gave it back: the memory stays */
static os_memory g_images;   /* TV_IMAGES of them, for a game that gave none */
static uint32_t g_images_width;
static uint32_t g_across; /* of the pictures being drawn */
static uint64_t g_images_at; /* 0 = none yet */
static int g_images_wanted;

/* ---- panels ---- */

enum { INK = 0x0B1A20, CORAL = 0xFF946A, WHITE = 0xF4F7F8, SOFT = 0x9DB2BA, LOW = 0xFF6B5E, GOOD = 0x5FD39B };
#define SHEET_HEIGHT 96
#define EDGE 44
#define GAP 40
#define SLANT 64 /* the cut corner */

typedef struct {
    uint32_t *pixels;
    int width, height;
} sheet;

/* colour over what is there, both already multiplied by their opacity */
static void blend(sheet *s, int x, int y, uint32_t colour, uint32_t opacity)
{
    if (x < 0 || y < 0 || x >= s->width || y >= s->height || !opacity)
        return;
    uint32_t *to = &s->pixels[y * s->width + x], old = *to, out = 0, left = 255 - opacity;
    for (uint32_t shift = 0; shift < 32; shift += 8) {
        uint32_t part = shift == 24 ? 255 : colour >> shift & 255;
        out |= ((old >> shift & 255) * left + part * opacity + 127) / 255 << shift;
    }
    *to = out;
}

static uint32_t cover(const uint8_t *data, uint32_t at)
{
    return (data[at >> 1] >> (at & 1) * 4 & 15) * 17;
}

static const font_letter *letter_of(char c)
{
    for (size_t i = 0; i < sizeof(font_letters) / sizeof(*font_letters); i++)
        if (font_letters[i].letter == c)
            return &font_letters[i];
    return 0;
}

/* Returns where the pen stops; without pixels it only measures. */
static int write_text(sheet *s, int x, int base, const char *text, uint32_t colour)
{
    for (; *text; text++) {
        const font_letter *l = letter_of(*text);
        if (!l)
            continue;
        for (uint32_t i = 0; s->pixels && i < (uint32_t)l->width * l->height; i++)
            blend(s, x + l->left + (int)(i % l->width), base + l->top + (int)(i / l->width), colour,
                  cover(font_data + l->at, i));
        x += l->advance;
    }
    return x;
}

static void box(sheet *s, int x, int y, int width, int height, uint32_t colour)
{
    for (int row = 0; s->pixels && row < height; row++)
        for (int column = 0; column < width; column++)
            blend(s, x + column, y + row, colour, 255);
}

static int write_mark(sheet *s, int x)
{
    int top = (SHEET_HEIGHT - FONT_MARK) / 2;
    for (uint32_t i = 0; s->pixels && i < FONT_MARK * FONT_MARK; i++) {
        int column = x + (int)(i % FONT_MARK), row = top + (int)(i / FONT_MARK);
        blend(s, column, row, INK, cover(font_mark_square, i));
        blend(s, column, row, WHITE, cover(font_mark_visor, i));
        blend(s, column, row, CORAL, cover(font_mark_sun, i));
    }
    return write_text(s, x + FONT_MARK + 18, 62, "Othervisor", WHITE);
}

static int write_value(sheet *s, int x, uint32_t value, const char *unit, uint32_t colour)
{
    char text[16];
    vr_text(text, sizeof(text), "%u", value);
    return write_text(s, write_text(s, x, 62, text, colour) + 10, 62, unit, SOFT);
}

static int write_facts(sheet *s, int x, const tv_facts *f)
{
    /* Connection: a dot, green when nothing is getting lost. */
    for (int i = 0; s->pixels && i < 24 * 24; i++) {
        int dx = i % 24 * 2 - 23, dy = i / 24 * 2 - 23, far = 23 * 23 - dx * dx - dy * dy;
        blend(s, x + i % 24, 36 + i / 24, !f->connected ? SOFT : f->losing ? LOW : GOOD,
              far <= 0 ? 0 : far > 92 ? 255 : (uint32_t)far * 255 / 92);
    }
    x = write_value(s, x + 24 + 20, f->fps, "fps", WHITE);
    if (!f->connected)
        return x;
    if (f->delay_us)
        x = write_value(s, x + GAP, (f->delay_us + 500) / 1000, "ms", WHITE);
    x = write_value(s, x + GAP, (f->kbits + 500) / 1000, "Mbit/s", WHITE);
    if (f->battery > 100)
        return x;
    uint32_t colour = f->hot ? LOW : f->charging ? GOOD : f->battery < 20 ? LOW : WHITE;
    x += GAP;
    box(s, x, 34, 48, 28, SOFT);
    box(s, x + 3, 37, 42, 22, INK);
    box(s, x + 6, 40, (int)(36 * f->battery / 100), 16, colour);
    box(s, x + 48, 42, 5, 12, SOFT);
    return write_value(s, x + 53 + 14, f->battery, "%", colour);
}

/* Smooth edge: how much of a pixel is inside, from its distance to the edge in half pixels. */
static uint32_t inside(int distance)
{
    return distance >= 2 ? 255 : distance <= 0 ? 0 : (uint32_t)distance * 127;
}

static void background(sheet *s, int shape, uint32_t opacity)
{
    enum { TOP_LEFT, BOTTOM_RIGHT, BAR };
    int w = s->width, h = s->height, radius = h / 2;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t part = 255;
            if (shape == TOP_LEFT) {
                part = inside((w - x + h - y - SLANT) * 2);
            } else if (shape == BOTTOM_RIGHT) {
                part = inside((x + y + 1 - SLANT) * 2);
            } else if (x < radius || x >= w - radius) {
                int dx = x < radius ? radius * 2 - 1 - x * 2 : x * 2 + 1 - (w - radius) * 2;
                int dy = y * 2 + 1 - radius * 2, r = radius * 2, far = r * r - dx * dx - dy * dy;
                part = far <= 0 ? 0 : far >= r * 4 ? 255 : (uint32_t)far * 255 / (uint32_t)(r * 4);
            }
            blend(s, x, y, INK, part * opacity / 255);
        }
}

/* Fills the panels of one of the options and returns how many pixels they took, 0 when they do not fit. */
uint32_t tv_panels(int info, const tv_facts *facts, uint32_t *pixels, uint32_t capacity,
                   tv_panel panel[TV_PANELS])
{
    sheet nothing = {0, 0, SHEET_HEIGHT};
    int mark = write_mark(&nothing, 0), values = write_facts(&nothing, 0, facts);
    memset(panel, 0, sizeof(*panel) * TV_PANELS);
    if (info == AVR_TV_DOCK - AVR_TV_CLEAN) {
        sheet bar = {pixels, EDGE + mark + GAP + 3 + GAP + values + EDGE, SHEET_HEIGHT};
        if ((uint32_t)(bar.width * bar.height) > capacity)
            return 0;
        memset(pixels, 0, (size_t)(bar.width * bar.height) * 4);
        background(&bar, 2, 166);
        int x = write_mark(&bar, EDGE) + GAP;
        box(&bar, x, 30, 3, 36, SOFT);
        write_facts(&bar, x + 3 + GAP, facts);
        panel[0] = (tv_panel){(TV_WIDTH - (uint32_t)bar.width) / 2, TV_HEIGHT - SHEET_HEIGHT - 80,
                              (uint32_t)bar.width, SHEET_HEIGHT, (uint64_t)pixels};
        return (uint32_t)(bar.width * bar.height);
    }
    sheet left = {pixels, EDGE + mark + SLANT + 24, SHEET_HEIGHT};
    sheet right = {pixels + left.width * left.height, SLANT + 24 + values + EDGE, SHEET_HEIGHT};
    uint32_t total = (uint32_t)((left.width + right.width) * SHEET_HEIGHT);
    if (total > capacity)
        return 0;
    memset(pixels, 0, (size_t)total * 4);
    background(&left, 0, 235);
    write_mark(&left, EDGE);
    background(&right, 1, 235);
    write_facts(&right, SLANT + 24, facts);
    panel[0] = (tv_panel){0, 0, (uint32_t)left.width, SHEET_HEIGHT, (uint64_t)left.pixels};
    panel[1] = (tv_panel){TV_WIDTH - (uint32_t)right.width, TV_HEIGHT - SHEET_HEIGHT,
                          (uint32_t)right.width, SHEET_HEIGHT, (uint64_t)right.pixels};
    return total;
}

/* The same panels for a picture of half the size. */
static void halve(tv_panel *panel)
{
    uint32_t *pixels = (uint32_t *)panel->pixels, width = panel->width / 2, height = panel->height / 2;
    for (uint32_t y = 0; y < height; y++)
        for (uint32_t x = 0; x < width; x++) {
            const uint32_t *from = pixels + (y * panel->width + x) * 2;
            uint32_t out = 0;
            for (uint32_t shift = 0; shift < 32; shift += 8)
                out |= ((from[0] >> shift & 255) + (from[1] >> shift & 255) + (from[panel->width] >> shift & 255) +
                        (from[panel->width + 1] >> shift & 255) + 2) / 4 << shift;
            pixels[y * width + x] = out;
        }
    *panel = (tv_panel){panel->x / 2, panel->y / 2, width, height, panel->pixels};
}

/* ---- greeting ---- */

/* Once per game, over its first pictures on the TV: the sun rises into the visor, the name opens beside it and a
 * check says that everything loaded. No words, so no language. */
#define GREETING_MS 3400u
#define GREETING_STEP_US 33000u
#define GREETING_HEIGHT 176
#define GREETING_EDGE 48
#define GREETING_GAP 32
#define CHECK_RADIUS 36
#define GREETING_WIDTH (GREETING_EDGE * 2 + FONT_GREETING_MARK + GREETING_GAP * 2 + FONT_NAME_WIDTH + CHECK_RADIUS * 2)
_Static_assert(GREETING_WIDTH * GREETING_HEIGHT <= SHEET_PIXELS, "greeting");
static uint32_t g_greeting_us; /* how much of it was shown */

static float root(float value)
{
    return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(value)));
}

static float limit(float value, float low, float high)
{
    return value < low ? low : value > high ? high : value;
}

/* 0 to 1 while ms goes through "lasts" from "from", quick at first and gentle at the end. */
static float ease(uint32_t ms, uint32_t from, uint32_t lasts)
{
    float left = 1 - limit(((float)ms - (float)from) / (float)lasts, 0, 1);
    return 1 - left * left * left;
}

static void stamp(sheet *s, int x, int y, const uint8_t *data, int width, int height, uint32_t colour, float opacity)
{
    for (int i = 0; i < width * height; i++)
        blend(s, x + i % width, y + i / width, colour, (uint32_t)((float)cover(data, (uint32_t)i) * opacity));
}

/* From one radius to another; inner < 0 = a full disc. */
static void ring(sheet *s, float x, float y, float inner, float outer, uint32_t colour, float opacity)
{
    for (int row = (int)(y - outer) - 1; row <= (int)(y + outer) + 1; row++)
        for (int column = (int)(x - outer) - 1; column <= (int)(x + outer) + 1; column++) {
            float dx = (float)column + 0.5f - x, dy = (float)row + 0.5f - y, far = root(dx * dx + dy * dy);
            float part = limit(outer - far + 0.5f, 0, 1) * (inner < 0 ? 1 : limit(far - inner + 0.5f, 0, 1));
            blend(s, column, row, colour, (uint32_t)(part * opacity * 255));
        }
}

/* The first "part" of a line, with round ends. */
static void stroke(sheet *s, float x, float y, float across, float down, float part, float radius, uint32_t colour)
{
    if (part <= 0)
        return;
    across *= part, down *= part;
    int left = (int)(x - radius) - 1, right = (int)(x + across + radius) + 1;
    int top = (int)((down < 0 ? y + down : y) - radius) - 1, bottom = (int)((down < 0 ? y : y + down) + radius) + 1;
    for (int row = top; row <= bottom; row++)
        for (int column = left; column <= right; column++) {
            float dx = (float)column + 0.5f - x, dy = (float)row + 0.5f - y;
            float at = limit((dx * across + dy * down) / (across * across + down * down), 0, 1);
            dx -= at * across, dy -= at * down;
            blend(s, column, row, colour, (uint32_t)(limit(radius - root(dx * dx + dy * dy) + 0.5f, 0, 1) * 255));
        }
}

void tv_greeting(uint32_t ms, uint32_t *pixels, tv_panel *panel)
{
    sheet s = {pixels, GREETING_WIDTH, GREETING_HEIGHT};
    const float radius = GREETING_HEIGHT / 2.0f, middle = GREETING_WIDTH / 2.0f;
    float open = ease(ms, 600, 650), rise = ease(ms, 150, 800), leave = ease(ms, GREETING_MS - 400, 400);
    float shown = ease(ms, 0, 300) * (1 - leave), half = (middle - radius) * open; /* of the straight part */
    int mark = (int)(middle - FONT_GREETING_MARK / 2.0f - half + (GREETING_EDGE + FONT_GREETING_MARK / 2.0f - radius) * open);
    int top = (GREETING_HEIGHT - FONT_GREETING_MARK) / 2 - 4;
    float sun_x = (float)mark + FONT_GREETING_MARK / 2.0f, sun_y = (float)top + FONT_GREETING_MARK * 48.5f / 64 + 44 * (1 - rise);
    float glow = rise * (0.75f - 0.4f * open), reach = 150;

    *panel = (tv_panel){(TV_WIDTH - GREETING_WIDTH) / 2, TV_HEIGHT - GREETING_HEIGHT - 80,
                        GREETING_WIDTH, GREETING_HEIGHT, (uint64_t)pixels};
    memset(pixels, 0, GREETING_WIDTH * GREETING_HEIGHT * 4);
    for (int y = 0; y < s.height; y++)
        for (int x = 0; x < s.width; x++) {
            float dx = (float)x + 0.5f - middle, dy = (float)y + 0.5f - radius;
            dx = dx < -half ? dx + half : dx > half ? dx - half : 0;
            float part = dx * dx + dy * dy < (radius - 1) * (radius - 1) ? 1 : limit(radius - root(dx * dx + dy * dy) + 0.5f, 0, 1);
            if (part <= 0)
                continue;
            blend(&s, x, y, INK, (uint32_t)(part * 225));
            dx = (float)x + 0.5f - sun_x, dy = (float)y + 0.5f - sun_y;
            float near = 1 - (dx * dx + dy * dy) / (reach * reach);
            if (near > 0)
                blend(&s, x, y, CORAL, (uint32_t)(near * near * near * glow * part * 130));
        }
    stamp(&s, mark, top, font_greeting_visor, FONT_GREETING_MARK, FONT_GREETING_MARK, WHITE, 1);
    stamp(&s, mark, top + (int)(44 * (1 - rise)), font_greeting_sun, FONT_GREETING_MARK, FONT_GREETING_MARK, CORAL, rise);

    float name = ease(ms, 850, 500);
    stamp(&s, mark + FONT_GREETING_MARK + GREETING_GAP - (int)(20 * (1 - name)),
          (GREETING_HEIGHT - FONT_NAME_HEIGHT) / 2, font_name, FONT_NAME_WIDTH, FONT_NAME_HEIGHT, WHITE, name);

    float x = GREETING_WIDTH - GREETING_EDGE - CHECK_RADIUS, y = radius, grow = ease(ms, 1300, 350);
    float wave = ease(ms, 1450, 700), tick = ease(ms, 1500, 400) * 3; /* one part down, two up */
    if (grow > 0)
        ring(&s, x, y, -1, CHECK_RADIUS * grow, GOOD, grow);
    if (wave > 0 && wave < 1)
        ring(&s, x, y, CHECK_RADIUS + 18 * wave - 1, CHECK_RADIUS + 18 * wave + 2, GOOD, 0.7f * (1 - wave));
    stroke(&s, x - 15, y + 1, 10, 11, limit(tick, 0, 1), 4, INK);
    stroke(&s, x - 5, y + 12, 21, -23, limit((tick - 1) / 2, 0, 1), 4, INK);

    uint32_t opacity = (uint32_t)(shown * 255);
    for (uint32_t i = 0; opacity < 255 && i < GREETING_WIDTH * GREETING_HEIGHT; i++) {
        uint32_t out = 0;
        for (uint32_t shift = 0; pixels[i] && shift < 32; shift += 8)
            out |= (pixels[i] >> shift & 255) * opacity / 255 << shift;
        pixels[i] = out;
    }
}

/* ---- notice ---- */

/* While who plays sees something else: the game loads in the dark, or the panel of the app is open. For who sits in the
 * room and could think that the console stopped. No words either: three dots that go round, or the knobs of a panel. */
#define NOTICE_STEP_US 66000u
#define NOTICE_EDGE 20
#define NOTICE_SIGN 72
#define NOTICE_WIDTH (NOTICE_EDGE + FONT_MARK + NOTICE_EDGE + NOTICE_SIGN + NOTICE_EDGE + 8)
#define NOTICE_PLACE 60 /* from the edges of the TV */

/* Returns how many pixels it took, 0 when they do not fit. */
uint32_t tv_notice(int now, uint32_t ms, uint32_t *pixels, uint32_t capacity, tv_panel *panel)
{
    sheet s = {pixels, NOTICE_WIDTH, SHEET_HEIGHT};
    if (NOTICE_WIDTH * SHEET_HEIGHT > capacity)
        return 0;
    memset(pixels, 0, NOTICE_WIDTH * SHEET_HEIGHT * 4);
    background(&s, 2, 190);
    int top = (SHEET_HEIGHT - FONT_MARK) / 2;
    stamp(&s, NOTICE_EDGE, top, font_mark_visor, FONT_MARK, FONT_MARK, WHITE, 1);
    stamp(&s, NOTICE_EDGE, top, font_mark_sun, FONT_MARK, FONT_MARK, CORAL, 1);
    const float left = NOTICE_EDGE * 2 + FONT_MARK, middle = SHEET_HEIGHT / 2.0f;
    for (int i = 0; i < 3; i++) {
        if (now & AVR_NOW_PANEL) {
            float y = middle + (float)(i - 1) * 18, knob = left + (i == 0 ? 46 : i == 1 ? 20 : 54);
            stroke(&s, left + 4, y, NOTICE_SIGN - 8, 0, 1, 2, SOFT);
            ring(&s, knob, y, -1, 7, CORAL, 1);
        } else {
            uint32_t at = (ms + 1500 - (uint32_t)i * 220) % 1500; /* each a little after the one before it */
            float part = at < 750 ? (float)at / 750 : 2 - (float)at / 750;
            part = part * part * (3 - 2 * part);
            ring(&s, left + 12 + (float)i * 24, middle, -1, 5 + 3 * part, WHITE, 0.35f + 0.65f * part);
        }
    }
    *panel = (tv_panel){NOTICE_PLACE, NOTICE_PLACE, NOTICE_WIDTH, SHEET_HEIGHT, (uint64_t)pixels};
    return NOTICE_WIDTH * SHEET_HEIGHT;
}

/* ---- video thread ---- */

/* 0 = the blocks as the game drew them; otherwise 1 + what goes over the picture. */
static int mode_of(const avr_device *headset)
{
    if (headset->tv >= AVR_TV_CLEAN && headset->tv <= AVR_TV_DOCK)
        return headset->tv - AVR_TV_CLEAN + 1;
    return CONFIG->tv ? CONFIG->tv_info + 1 : 0;
}

static int done(uint32_t sequence)
{
    const tv_shared *shared = g_memory.address;
    return (int32_t)(shared->marks.done - sequence) >= 0;
}

void tv_update(uint64_t now, uint32_t fps, uint32_t kbits)
{
    static uint64_t last, refused;
    static int shown, greeted; /* greeted = its last picture already gave way to the panels */
    static uint32_t pictures;
    static int noticed;
    int greeting = g_greeting_us < GREETING_MS * 1000;
    avr_device headset;
    tv_facts facts = {.fps = fps, .kbits = kbits};
    facts.connected = net_headset(&headset, &facts.delay_us);
    int mode = g_lost ? 0 : mode_of(&headset);
    int notice = greeting ? 0 : headset.now & (AVR_NOW_LOADING | AVR_NOW_PANEL);
    /* Only the dots move. */
    uint32_t step = !greeted ? GREETING_STEP_US : notice == AVR_NOW_LOADING ? NOTICE_STEP_US : REFRESH_US;
    if (mode == shown && notice == noticed && now - last < step)
        return;
    if (!mode) {
        __atomic_store_n(&g_on, 0, __ATOMIC_RELEASE);
        shown = 0;
        last = now;
        return;
    }
    if (!g_memory.address) {
        if (refused && now - refused < 10000000)
            return;
        size_t code = (gpu_code_size(GPU_TV) + 255) & ~255ull;
        if (os_memory_get(&g_memory, sizeof(tv_shared) + code + gpu_code_size(GPU_LENS) + 512)) {
            refused = now;
            return;
        }
        uint64_t end = ((uint64_t)g_memory.address + sizeof(tv_shared) + 255) & ~255ull;
        g_program = gpu_place(GPU_TV, (void *)end);
        g_lens = gpu_place(GPU_LENS, (void *)(end + code));
        g_sequence = 0;
        g_layout.columns = 0;
        memset(g_over_seen, 0, sizeof(g_over_seen));
        memset(g_table_used, 0, sizeof(g_table_used));
        memset(g_sheet_used, 0, sizeof(g_sheet_used));
        memset(g_panels, 0, sizeof(g_panels));
        vr_log("  TV: 16:9 ready, %u KiB\n", (uint32_t)(g_memory.size >> 10));
    }
    uint32_t next = !g_sheet;
    if (!done(__atomic_load_n(&g_sheet_used[next], __ATOMIC_ACQUIRE)))
        return;
    tv_shared *shared = g_memory.address;
    facts.battery = headset.battery;
    facts.charging = headset.charging;
    facts.hot = headset.thermal >= 2 && headset.thermal < 8;
    facts.losing = net_losing();
    memset(g_panels[next], 0, sizeof(g_panels[next]));
    uint32_t used = 0;
    /* It only goes on while the TV gets pictures: a game that stops to load does not hide the end of it. */
    uint32_t sequence = __atomic_load_n(&g_sequence, __ATOMIC_ACQUIRE);
    if (greeting && sequence != pictures)
        g_greeting_us += now - last < 100000 ? (uint32_t)(now - last) : 100000;
    pictures = sequence;
    greeted = !greeting;
    if (greeting && g_greeting_us)
        tv_greeting(g_greeting_us / 1000, shared->sheet[next], &g_panels[next][0]);
    else if (!greeting && mode > 1)
        used = tv_panels(mode - 1, &facts, shared->sheet[next], SHEET_PIXELS, g_panels[next]);
    if (notice) { /* where the name is, in the corners; the bar has the other place free */
        tv_panel *place = &g_panels[next][mode - 1 == AVR_TV_DOCK - AVR_TV_CLEAN];
        tv_panel before = *place;
        if (!tv_notice(notice, (uint32_t)(now / 1000), shared->sheet[next] + used, SHEET_PIXELS - used, place))
            *place = before;
    }
    for (int i = 0; i < TV_PANELS && __atomic_load_n(&g_across, __ATOMIC_RELAXED) == TV_SMALL; i++)
        halve(&g_panels[next][i]);
    __atomic_store_n(&g_sheet, next, __ATOMIC_RELEASE);
    __atomic_store_n(&g_on, 1, __ATOMIC_RELEASE);
    shown = mode;
    noticed = notice;
    last = now;
}

void tv_find_images(uint64_t now)
{
    static uint64_t refused;
    if (g_images.address || g_lost || !__atomic_load_n(&g_on, __ATOMIC_ACQUIRE) ||
        !__atomic_load_n(&g_images_wanted, __ATOMIC_ACQUIRE) || (refused && now - refused < 10000000))
        return;
    size_t left = os_memory_left();
    uint32_t width = left >= PLENTY ? TV_WIDTH : TV_SMALL;
    /* With little left, only what the game already gave the headset: it may need the rest itself. */
    int result = width == TV_WIDTH ? os_memory_get(&g_images, TV_BYTES(TV_WIDTH) * TV_IMAGES)
                                   : os_memory_borrow(&g_images, TV_BYTES(TV_SMALL) * TV_IMAGES);
    vr_log("  TV: the game gave no images; ours, %u across, with %u MB left -> 0x%x\n", width, (uint32_t)(left >> 20),
           (uint32_t)result);
    refused = now;
    if (result)
        return;
    g_images_width = width;
    __atomic_store_n(&g_images_at, (uint64_t)g_images.address, __ATOMIC_RELEASE);
}

int tv_ready(void)
{
    return g_memory.address != 0;
}

int tv_busy(void)
{
    return g_memory.address && !done(__atomic_load_n(&g_sequence, __ATOMIC_ACQUIRE));
}

void tv_release(void)
{
    if (!g_memory.address || g_lost)
        return;
    __atomic_store_n(&g_on, 0, __ATOMIC_RELEASE);
    sceKernelUsleep(50000); /* a tv_draw that had already looked finishes */
    for (int i = 0; i < 300 && tv_busy(); i++)
        sceKernelUsleep(10000);
    if (tv_busy()) {
        vr_log("  TV: the GPU still uses the memory; off until the game closes\n");
        g_lost = 1;
        return;
    }
    os_memory_free(&g_memory);
    __atomic_store_n(&g_images_at, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_images_wanted, 0, __ATOMIC_RELEASE);
    g_images_width = 0;
    os_memory_free(&g_images); /* hooks.c already took them off the TV */
}

/* ---- the game's drawing thread ---- */

uint64_t tv_images(uint32_t *width)
{
    __atomic_store_n(&g_images_wanted, 1, __ATOMIC_RELEASE);
    uint64_t at = __atomic_load_n(&g_images_at, __ATOMIC_ACQUIRE);
    *width = g_images_width;
    return at;
}

/* The layers of the game that go over this picture; how many. */
static uint32_t find_overs(tv_shared *shared, uint32_t sequence, const image_layout *layout, int64_t flip_arg,
                           const stream_image *image, uint32_t width, uint32_t height)
{
    uint32_t now = sequence % IN_FLIGHT, count = 0;
    for (int n = 0; n < OVERS; n++) {
        for (uint32_t i = 0; i < IN_FLIGHT; i++)
            if (shared->seen[i][n])
                g_over_seen[n] = sequence;
        shared->seen[now][n] = 0;
        if (sequence - g_over_seen[n] > OVER_RESTS && (sequence + (uint32_t)n) % OVER_LOOKS)
            continue;
        image_layout over;
        image_over format;
        float place[4];
        if (!stream_over_layout(&over, layout, flip_arg, image, n) || !image_over_format(&image->over[n], &format))
            continue;
        image_tv_place(layout, &over, width, height, place);
        const image_view *view = &over.view[0];
        shared->over[now][count++] = (tv_over){
            .source = format.source[0], .left = place[0], .across = place[1], .top = place[2], .down = place[3],
            .x = view->x, .y = view->y, .width = view->width, .height = view->height, .columns = over.columns,
            .red = format.red, .green = format.green, .blue = format.blue, .alpha = format.alpha, .number = (uint32_t)n,
        };
    }
    return count;
}

int tv_draw(void *dcb, const stream_image *image, int64_t flip_arg, uint64_t target, uint32_t width)
{
    static gpu_submit submit;
    if (!__atomic_load_n(&g_on, __ATOMIC_ACQUIRE))
        return 0;
    if (!dcb && !submit && !(submit = CONFIG->own_gpu ? (gpu_submit)g_api->find("sceAgcDriverSubmitDcb") : 0))
        return 0;
    uint32_t height = width / 16 * 9, across = width / 128;
    __atomic_store_n(&g_across, width, __ATOMIC_RELAXED);
    /* Who plays sees the headset: the TV may miss pictures, and the GPU of the game gets that time back. */
    static uint64_t drawn;
    uint64_t now = vr_time_us();
    if (CONFIG->tv_fps && net_connected() && now - drawn < 875000u / (uint32_t)CONFIG->tv_fps)
        return -1;
    image_job format;
    image_layout layout;
    if (!image_format(image, &format))
        return 0;
    stream_layout(&layout, flip_arg, image);
    if (layout.layout != AVR_STEREO)
        return 0;
    tv_shared *shared = g_memory.address;
    if (g_sequence - shared->marks.done >= IN_FLIGHT)
        return -1;
    uint32_t sequence = g_sequence + 1, sheet = __atomic_load_n(&g_sheet, __ATOMIC_ACQUIRE), count = 0;
    gpu_work work[2];
    int by_gpu = CONFIG->gpu_lens && layout.view[0].curved;
    if (by_gpu || memcmp(&layout, &g_layout, LAYOUT_BYTES)) {
        uint32_t next = (g_table + 1) % TABLES;
        if (!done(g_table_used[next]))
            return -1;
        if (by_gpu) {
            void *lens = shared->job[sequence % IN_FLIGHT].lens;
            uint32_t groups = image_tv_lens_args(&layout, width, height, across,
                                                 (uint64_t)shared->columns[next], (uint64_t)shared->rows[next], lens);
            work[count++] = (gpu_work){&g_lens, lens, 64, groups};
        } else {
            image_tv_tables(&layout, width, height, across, shared->columns[next], shared->rows[next]);
        }
        g_table = next;
        g_layout = layout;
        g_layout.columns = by_gpu ? 0 : layout.columns; /* 0 = only for this picture */
    }
    tv_args *args = &shared->job[sequence % IN_FLIGHT].args;
    *args = (tv_args){
        .columns = (uint64_t)shared->columns[g_table], .rows = (uint64_t)shared->rows[g_table],
        .source = image->base, .target = target, .red = format.red, .green = format.green,
        .blue = format.blue, .mask = format.mask, .width = width, .height = height,
        .overs = find_overs(shared, sequence, &layout, flip_arg, image, width, height),
        .over = (uint64_t)shared->over[sequence % IN_FLIGHT], .seen = (uint64_t)shared->seen[sequence % IN_FLIGHT],
    };
    memcpy(args->panel, g_panels[sheet], sizeof(args->panel));
    work[count++] = (gpu_work){&g_program, args, width / 8, height / 8};
    if (!(dcb ? gpu_run(dcb, &shared->marks, sequence, work, count)
              : gpu_run_alone(submit, shared->list[sequence % IN_FLIGHT], 256, &shared->marks, sequence, work, count)))
        return -1;
    drawn = now;
    g_table_used[g_table] = sequence;
    __atomic_store_n(&g_sheet_used[sheet], sequence, __ATOMIC_RELEASE);
    __atomic_store_n(&g_sequence, sequence, __ATOMIC_RELEASE);
    return 1;
}
