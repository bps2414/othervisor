/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The video output of the headset (bus 32) and the Sense controllers do not go through libSceHmd2: the
 * game talks straight to libSceVideoOut, libSceAgc and libScePad, which refuse everything without a
 * PS VR2 connected. Here the import pointers of the game's executable are replaced with ours, and the ones
 * of its plugins (.prx) too: in Unity, VR lives in a plugin. The tables come from the game's own files and
 * the search is by NID, so no address depends on the game. */
#include "common.h"
#include "stream_api.h"

int sceKernelOpen(const char *path, int flags, int mode);
int sceKernelClose(int fd);
long sceKernelWrite(int fd, const void *data, size_t size);
long sceKernelPread(int fd, void *data, size_t size, int64_t offset);
int sceKernelGetdents(int fd, char *data, int size);
void *sceKernelGetProcParam(void);
int sceKernelMprotect(const void *address, size_t size, int protection);
int sceKernelGetEventFilter(const void *event);
int sceKernelGetModuleInfo(int module, void *info);
int sceKernelGetModuleList(int *list, size_t capacity, size_t *count);
int sceKernelDlsym(int module, const char *name, void **address);
int sceKernelAddUserEventEdge(uint64_t queue, int id);
int sceKernelDeleteUserEvent(uint64_t queue, int id);
int sceKernelTriggerUserEvent(uint64_t queue, int id, void *data);
int sceKernelUsleep(uint32_t microseconds);
int scePthreadCreate(void **thread, const void *attributes, void *(*entry)(void *), void *arg,
                     const char *name);
int scePthreadJoin(void *thread, void **result);

#define VR_BUS 0x20
#define VR_VIDEO_HANDLE 0x0E020000
#define VR_PAD_HANDLE 0x0E030000 /* + hand */
#define PAD_TYPE_VR_LEFT 3

#define NOTE(...)                      \
    do {                               \
        static uint32_t logged_;       \
        if (vr_should_log(&logged_))   \
            vr_log("  " __VA_ARGS__);  \
    } while (0)

/* ---- virtual vblank and flip ---- */

enum { KIND_VBLANK, KIND_FLIP, KINDS };
#define EVENT_ID(kind) (0x56520001 + (kind))
#define MAX_QUEUES 4

static uint64_t g_queues[KINDS][MAX_QUEUES];
static uint32_t g_period_us = 8333;
static int32_t g_slower; /* millionths of the period */
static void *g_thread;
static int g_thread_state; /* 0 stopped, 1 running, 2 ending */
static uint64_t g_flips, g_flips_told, g_flip_time;
static int64_t g_flip_arg;
static int32_t g_flip_buffer = -1;

/* A game that asks for the vblank status pairs each vblank with the flip it showed, and frees an image only when
 * another one takes its place (the pacing thread of Unreal Engine does). For it a flip ends at a vblank, one for each
 * and in order, as on a real output. The others see each flip done as soon as it is asked for. */
#define MAX_PENDING 16u
static int g_paced;
static uint64_t g_vblanks, g_vblank_time;
static uint64_t g_flip_asked; /* when the flip on the screen was asked for: always before its vblank */
static struct {
    int64_t arg;
    uint64_t asked;
    int32_t buffer;
} g_pending[MAX_PENDING];
static uint32_t g_pending_in, g_pending_out;

static uint32_t flips_pending(void)
{
    return __atomic_load_n(&g_pending_in, __ATOMIC_ACQUIRE) - __atomic_load_n(&g_pending_out, __ATOMIC_ACQUIRE);
}

static int is_our_event(const void *event)
{
    enum { FILTER_USER = -11 };
    uint64_t id = event ? *(const uint64_t *)event : 0;
    return (id == EVENT_ID(KIND_VBLANK) || id == EVENT_ID(KIND_FLIP)) &&
           sceKernelGetEventFilter(event) == FILTER_USER;
}

static void trigger(int kind)
{
    for (int i = 0; i < MAX_QUEUES; i++) {
        uint64_t queue = __atomic_load_n(&g_queues[kind][i], __ATOMIC_ACQUIRE);
        if (queue)
            sceKernelTriggerUserEvent(queue, EVENT_ID(kind), 0);
    }
}

static void show_next_flip(uint64_t now)
{
    if (!flips_pending())
        return;
    uint32_t at = g_pending_out % MAX_PENDING;
    g_flip_buffer = g_pending[at].buffer;
    g_flip_arg = g_pending[at].arg;
    g_flip_asked = g_pending[at].asked;
    g_flip_time = now;
    __atomic_fetch_add(&g_flips, 1, __ATOMIC_RELEASE);
    __atomic_fetch_add(&g_pending_out, 1, __ATOMIC_RELEASE);
}

static void patch_late(void);
static uint64_t g_next_vblank; /* 0 = the thread has not started */

static void *vblank_thread(void *arg)
{
    (void)arg;
    uint64_t next = vr_time_us(), late_at = next;
    int late_tries = 120; /* one per second */
    int64_t rest = 0; /* billionths of a second not counted yet */
    while (__atomic_load_n(&g_thread_state, __ATOMIC_ACQUIRE) == 1) {
        int64_t period = __atomic_load_n(&g_period_us, __ATOMIC_RELAXED);
        rest += period * __atomic_load_n(&g_slower, __ATOMIC_RELAXED) / 1000;
        next += (uint64_t)(period + rest / 1000);
        rest %= 1000;
        uint64_t now = vr_time_us();
        if (late_tries && now - late_at >= 1000000) {
            late_at = now;
            late_tries--;
            patch_late();
        }
        __atomic_store_n(&g_next_vblank, next > now ? next : now, __ATOMIC_RELEASE);
        if (next > now)
            sceKernelUsleep((uint32_t)(next - now));
        else
            next = now;
        now = vr_time_us();
        show_next_flip(now);
        __atomic_store_n(&g_vblank_time, now, __ATOMIC_RELEASE);
        __atomic_fetch_add(&g_vblanks, 1, __ATOMIC_RELEASE);
        int paced = __atomic_load_n(&g_paced, __ATOMIC_ACQUIRE);
        if (!paced)
            trigger(KIND_VBLANK);
        uint64_t flips = __atomic_load_n(&g_flips, __ATOMIC_ACQUIRE);
        if (flips != g_flips_told) {
            g_flips_told = flips;
            trigger(KIND_FLIP);
        }
        if (paced) /* after its flip, so that the game finds the two together */
            trigger(KIND_VBLANK);
    }
    return 0;
}

static void start_vblank(void)
{
    int stopped = 0;
    if (!__atomic_compare_exchange_n(&g_thread_state, &stopped, 1, 0, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE))
        return;
    int result = scePthreadCreate(&g_thread, 0, vblank_thread, 0, "othervisor-vblank");
    vr_log("  virtual vblank: thread 0x%x, period %u us\n", (uint32_t)result, g_period_us);
    if (result)
        g_thread_state = 0;
}

static int add_event(int kind, uint64_t queue)
{
    for (int i = 0; i < MAX_QUEUES; i++)
        if (g_queues[kind][i] == queue)
            return 0;
    int result = sceKernelAddUserEventEdge(queue, EVENT_ID(kind));
    if (result)
        return result;
    for (int i = 0; i < MAX_QUEUES; i++) {
        uint64_t empty = 0;
        if (__atomic_compare_exchange_n(&g_queues[kind][i], &empty, queue, 0, __ATOMIC_ACQ_REL,
                                        __ATOMIC_ACQUIRE)) {
            start_vblank();
            return 0;
        }
    }
    vr_log("  no room for more event queues\n");
    return -1;
}

static int delete_event(int kind, uint64_t queue)
{
    for (int i = 0; i < MAX_QUEUES; i++) {
        uint64_t expected = queue;
        if (__atomic_compare_exchange_n(&g_queues[kind][i], &expected, 0, 0, __ATOMIC_ACQ_REL,
                                        __ATOMIC_ACQUIRE))
            return sceKernelDeleteUserEvent(queue, EVENT_ID(kind));
    }
    return 0;
}

static void flipped(int buffer, int64_t arg)
{
    uint64_t now = vr_time_us();
    if (__atomic_load_n(&g_paced, __ATOMIC_ACQUIRE) && __atomic_load_n(&g_thread_state, __ATOMIC_ACQUIRE) == 1) {
        if (flips_pending() >= MAX_PENDING) {
            NOTE("VR video: too many flips waiting for a vblank\n");
            return;
        }
        uint32_t at = g_pending_in % MAX_PENDING;
        g_pending[at].buffer = buffer;
        g_pending[at].arg = arg;
        g_pending[at].asked = now;
        __atomic_fetch_add(&g_pending_in, 1, __ATOMIC_RELEASE);
        return;
    }
    g_flip_buffer = buffer;
    g_flip_arg = arg;
    g_flip_asked = g_flip_time = now;
    __atomic_fetch_add(&g_flips, 1, __ATOMIC_RELEASE);
}

void vr_set_period(uint32_t microseconds)
{
    __atomic_store_n(&g_period_us, microseconds, __ATOMIC_RELAXED);
}

void vr_set_pace(uint32_t microseconds, int32_t slower)
{
    if (microseconds >= 8000 && microseconds <= 40000)
        vr_set_period(microseconds);
    slower = slower < -5000 ? -5000 : slower > 5000 ? 5000 : slower;
    __atomic_store_n(&g_slower, slower, __ATOMIC_RELAXED);
}

/* ---- libSceVideoOut ---- */

typedef struct {
    void *data, *metadata, *reserved[2];
} video_buffer;

typedef struct {
    uint32_t reserved0, tiling, aspect, width, height, pitch;
    uint64_t option, format, clear_color;
    uint32_t dcc_control, reserved1;
    uint64_t reserved2[3];
} video_attribute;
_Static_assert(offsetof(video_attribute, format) == 32, "format");
_Static_assert(sizeof(video_attribute) == 0x50, "video_attribute");

static int (*orig_sceVideoOutRegisterBuffers2)(int, int, int, const video_buffer *, int,
                                               const void *, int, void *);
static int (*orig_sceVideoOutUnregisterBuffers)(int, int);
static int (*orig_sceVideoOutSubmitFlip)(int, int, uint32_t, int64_t);
static int (*orig_sceVideoOutIsFlipPending)(int);

static uint32_t *(*orig_sceAgcDcbDmaData)(void *, uint8_t, uint8_t, uint8_t, uint64_t, uint8_t,
                                          uint8_t, uint64_t, uint32_t, uint8_t, uint8_t,
                                          uint8_t);

/* ---- VR on the TV ----
 * The game leaves the TV black in VR, because the compositor of the system is the one that draws it. The
 * headset image has both eyes side by side in 4000x2040 and the TV only takes up to 3840x2160, so the GPU
 * copies the blocks of the left eye of each frame to the middle of three 4K images, in the memory the game
 * already reserved for the PS VR2 mirror. A game that reserved none, or that never opens the TV because it counts on
 * the compositor, gets images of ours and we do the flips. Source and target use the same swizzle in blocks of 64 KiB, which
 * does not depend on where the block is, so copying whole blocks is enough. */

#define TILE_SIDE 128u /* pixels, with 4 bytes each */
#define TILE_BYTES 0x10000u
#define TV_ROWS ((TV_HEIGHT + TILE_SIDE - 1) / TILE_SIDE)
#define TV_FIRST_IMAGE 8 /* the game uses the first images and set 0 */
#define TV_SET 1

static int g_tv = -1;
static uint64_t g_tv_memory;
static int g_tv_ready;
static uint32_t g_tv_next;
static uint32_t g_tv_width = TV_WIDTH;
static uint64_t g_tv_format;
static uint64_t g_vr_format; /* of the VR images, for a game that leaves it at zero when it registers them */
static uint64_t g_tv_flipped; /* when the game last changed the picture of the TV */
static uint64_t g_tv_images;  /* ours, for a game that gave none */
static void *g_tv_thread;     /* opens the TV: that may take longer than a picture */
static int g_tv_current = -1;
static struct {
    uint64_t base;
    uint32_t columns, rows;
    uint32_t slices; /* 1 = eyes side by side; 2 = one eye per slice */
    layer_over over[OVERS];
} g_vr_images[16];

static void *find_original(const char *name);
static int (*orig_sceVideoOutOpen)(int, int, int, const void *);
static uint32_t *(*orig_sceAgcDcbSetFlip)(void *, uint32_t, int, uint32_t, int64_t);

void vr_tv_memory(uint64_t address, uint32_t width)
{
    if (g_tv_ready || g_tv_thread)
        return;
    g_tv_memory = address;
    g_tv_width = width;
}

/* The image the TV should show in place of the one the game asked for. */
static int tv_image(int handle, int image)
{
    int current = __atomic_load_n(&g_tv_current, __ATOMIC_ACQUIRE);
    g_tv = handle;
    g_tv_flipped = vr_time_us();
    return current >= 0 && image >= 0 ? current : image;
}

static void tv_start(uint64_t format)
{
    g_tv_format = format;
    if (g_tv_ready || g_tv < 0 || !g_tv_memory || (g_tv_memory & (TILE_BYTES - 1))) {
        vr_log("  TV: ready=%d output=0x%x memory=%X\n", g_tv_ready, (uint32_t)g_tv, g_tv_memory);
        return;
    }
    if (!orig_sceAgcDcbDmaData)
        orig_sceAgcDcbDmaData = find_original("sceAgcDcbDmaData");
    video_buffer images[TV_IMAGES];
    for (uint32_t i = 0; i < TV_IMAGES; i++)
        images[i] = (video_buffer){(void *)(g_tv_memory + i * TV_BYTES(g_tv_width)), 0, {0, 0}};
    video_attribute attribute = {.width = g_tv_width, .height = g_tv_width / 16 * 9, .format = format};
    int result = orig_sceVideoOutRegisterBuffers2(g_tv, TV_SET, TV_FIRST_IMAGE, images, TV_IMAGES,
                                                  &attribute, 0, 0);
    vr_log("  TV: three images, %u across, at %X -> 0x%x, copy=%d\n", g_tv_width, g_tv_memory, (uint32_t)result,
           orig_sceAgcDcbDmaData != 0);
    g_tv_ready = result >= 0 && orig_sceAgcDcbDmaData;
}

#define TV_HANDLE 0x4E100100
static void *tv_thread(void *arg)
{
    (void)arg;
    if (!orig_sceVideoOutOpen)
        orig_sceVideoOutOpen = vr_link_video_out(TV_OPEN);
    if (!orig_sceVideoOutRegisterBuffers2)
        orig_sceVideoOutRegisterBuffers2 = vr_link_video_out(TV_REGISTER);
    if (!orig_sceVideoOutSubmitFlip)
        orig_sceVideoOutSubmitFlip = vr_link_video_out(TV_SUBMIT);
    if (!orig_sceVideoOutUnregisterBuffers)
        orig_sceVideoOutUnregisterBuffers = vr_link_video_out(TV_UNREGISTER);
    if (!orig_sceVideoOutIsFlipPending)
        orig_sceVideoOutIsFlipPending = vr_link_video_out(TV_PENDING);
    if (!orig_sceAgcDcbSetFlip)
        orig_sceAgcDcbSetFlip = find_original("sceAgcDcbSetFlip");
    if (!orig_sceVideoOutOpen || !orig_sceVideoOutRegisterBuffers2 || !orig_sceVideoOutSubmitFlip ||
        !orig_sceVideoOutUnregisterBuffers) {
        vr_log("  TV: a function of the system was not found\n");
        return 0;
    }
    if (g_tv < 0) {
        int handle = orig_sceVideoOutOpen(0xFF, 0, 0, 0);
        vr_log("  TV: the game changes nothing on it; opened -> 0x%x\n", (uint32_t)handle);
        /* Taken: the game opened it before we were here. The handle was the same in every game. */
        if (handle < 0 && orig_sceVideoOutIsFlipPending) {
            int pending = orig_sceVideoOutIsFlipPending(TV_HANDLE);
            vr_log("  TV: 0x%x answers 0x%x\n", TV_HANDLE, (uint32_t)pending);
            handle = pending >= 0 ? TV_HANDLE : -1;
        }
        if (handle < 0)
            return 0;
        g_tv = handle;
    }
    tv_start(g_tv_format);
    return 0;
}

#define TV_IDLE_US 500000u
/* On the drawing thread, at each picture until there is something to draw on. */
static void tv_look(void)
{
    enum { PATIENCE = 120 }; /* pictures a game that gave the memory has to open the TV by itself */
    static uint32_t looked;
    if (g_tv_thread)
        return;
    if (!g_tv_memory) {
        uint32_t width = 0;
        if (vr_time_us() - g_tv_flipped < TV_IDLE_US)
            return; /* it shows something of its own there */
        g_tv_images = vr_link_tv_images(&width);
        if (!g_tv_images)
            return;
        g_tv_width = width;
        g_tv_memory = g_tv_images;
    } else if (++looked < PATIENCE) {
        return;
    }
    if (scePthreadCreate(&g_tv_thread, 0, tv_thread, 0, "othervisor-tv"))
        g_tv_thread = 0;
}

/* The game does not change the picture of the TV: we do, with ours. */
static void tv_flip(void *dcb, int image, int64_t arg)
{
    enum { AT_VBLANK = 1 };
    if (vr_time_us() - g_tv_flipped < TV_IDLE_US)
        return;
    if (!dcb)
        orig_sceVideoOutSubmitFlip(g_tv, image, AT_VBLANK, arg);
    else if (orig_sceAgcDcbSetFlip)
        orig_sceAgcDcbSetFlip(dcb, (uint32_t)g_tv, image, AT_VBLANK, arg);
}

static void tv_unregister(void);
void vr_tv_stop(void)
{
    if (g_tv_thread)
        scePthreadJoin(g_tv_thread, 0);
    g_tv_thread = 0;
    tv_unregister();
    if (g_tv_images) {
        g_tv_images = g_tv_memory = 0;
        g_tv_width = TV_WIDTH;
    }
}

static void tv_unregister(void)
{
    if (!g_tv_ready)
        return;
    g_tv_ready = 0;
    __atomic_store_n(&g_tv_current, -1, __ATOMIC_RELEASE);
    /* The TV may be showing one of them: blank the screen before letting the memory go. */
    if (orig_sceVideoOutSubmitFlip)
        orig_sceVideoOutSubmitFlip(g_tv, -1, 1, 0);
    for (int i = 0; orig_sceVideoOutIsFlipPending && orig_sceVideoOutIsFlipPending(g_tv) > 0 &&
                    i < 100; i++)
        sceKernelUsleep(1000);
    int result = orig_sceVideoOutUnregisterBuffers
                     ? orig_sceVideoOutUnregisterBuffers(g_tv, TV_SET) : -1;
    vr_log("  TV: images released -> 0x%x\n", (uint32_t)result);
}

/* Keeps where each VR image is: registration -> list of layers -> type and descriptor (T#). */
/* A list may go on, with what the game puts over the picture. */
static void remember_overs(int index, const uint32_t *const *list)
{
    uint32_t count = ((const uint32_t *)list)[2];
    layer_over *over = g_vr_images[index].over;
    for (int n = 0; n < OVERS; n++)
        over[n].type = 0;
    for (uint32_t n = 0; count <= LISTED && n + 1 < count && n < OVERS; n++) {
        const uint32_t *layer = *list + (n + 1) * LAYER_STEP, *eye = layer + 1;
        if (layer[0] != LAYER_STEREO && layer[0] != LAYER_PANEL)
            continue;
        over[n].type = layer[0];
        over[n].width = ((eye[1] >> 30) | (eye[2] & 0xFFF) << 2) + 1;
        over[n].height = (eye[2] >> 14 & 0x3FFF) + 1;
        for (int i = 0; i < 4; i++)
            over[n].words[i] = eye[i];
        for (int i = 0; i < 2; i++) {
            const uint32_t *from = eye + (layer[0] == LAYER_STEREO ? i * 8 : 0);
            over[n].base[i] = ((uint64_t)from[0] | (uint64_t)(from[1] & 0xFF) << 32) << 8;
        }
        vr_log("    image %d, over it: type=0x%x %X and %X %ux%u T#=%x %x %x %x\n", index, over[n].type, over[n].base[0],
               over[n].base[1], over[n].width, over[n].height, eye[0], eye[1], eye[2], eye[3]);
    }
    vr_link_overs(index, over);
}

/* The format of the video output for an image, from its descriptor. It gives what the games that do say it say. */
static uint64_t output_format(const uint32_t *eye)
{
    enum { FORMAT_2_10_10_10 = 0x32, RED_FIRST = 4 };
    uint64_t depth = (eye[1] >> 20 & 0x1FF) == FORMAT_2_10_10_10 ? 0x81 : 0x80;
    return depth << 56 | ((eye[3] & 7) == RED_FIRST ? 0x22000000 : 0);
}

static void remember_images(int start, const video_buffer *buffers, int count)
{
    for (int i = 0; buffers && i < count && start + i < 16; i++) {
        const uint32_t *layer = buffers[i].data ? *(const uint32_t *const *)buffers[i].data : 0;
        if (start < 0 || !layer)
            return;
        vr_link_layers(buffers[i].data, 1);
        const uint32_t *eye = layer + 1;
        uint32_t width = ((eye[1] >> 30) | (eye[2] & 0xFFF) << 2) + 1;
        uint32_t height = (eye[2] >> 14 & 0x3FFF) + 1;
        uint64_t base = ((uint64_t)eye[0] | (uint64_t)(eye[1] & 0xFF) << 32) << 8;
        vr_log("    image %d: type=0x%x base=%X %ux%u T#=%x %x %x %x %x %x %x %x\n", start + i,
               layer[0], base, width, height, eye[0], eye[1], eye[2], eye[3], eye[4], eye[5],
               eye[6], eye[7]);
        g_vr_images[start + i].base = base;
        g_vr_format = output_format(eye);
        g_vr_images[start + i].columns = (width + TILE_SIDE - 1) / TILE_SIDE;
        g_vr_images[start + i].rows = (height + TILE_SIDE - 1) / TILE_SIDE;
        g_vr_images[start + i].slices = (eye[8 + 4] & 0x1FFF) == 1 && eye[8] == eye[0] ? 2 : 1;
        vr_link_image(start + i, base, width, height, g_vr_images[start + i].slices, eye);
        remember_overs(start + i, (const uint32_t *const *)buffers[i].data);
    }
}

/* from = 0 paints it black. */
static int gpu_copy(void *dcb, uint64_t to, uint64_t from, uint32_t tiles, int last)
{
    enum { ENGINE_ME, IMMEDIATE = 2, THROUGH_L2 = 3 };
    return !tiles || orig_sceAgcDcbDmaData(dcb, ENGINE_ME, THROUGH_L2, 0, to,
                                           from ? THROUGH_L2 : IMMEDIATE, 0, from,
                                           tiles * TILE_BYTES, 0, 0, last);
}

static void copy_to_tv(void *dcb, int image, int64_t arg)
{
    static int waiting = -1; /* drawn in a list of ours: shown when the next one is asked for */
    if (!g_tv_ready || image < 0 || image >= 16 || !g_vr_images[image].base) {
        __atomic_store_n(&g_tv_current, -1, __ATOMIC_RELEASE);
        waiting = -1;
        if (!g_tv_ready)
            tv_look();
        return;
    }
    uint32_t next = g_tv_next % TV_IMAGES;
    int drawn = vr_link_tv(dcb, image, arg, g_tv_memory + next * TV_BYTES(g_tv_width), g_tv_width);
    if (drawn < 0 || (!drawn && (!dcb || g_tv_width != TV_WIDTH)))
        return;
    g_tv_next++;
    if (drawn) { /* the transmission library drew it, already in 16:9 */
        int ready = dcb ? TV_FIRST_IMAGE + (int)next : waiting;
        waiting = dcb ? -1 : TV_FIRST_IMAGE + (int)next;
        if (ready < 0)
            return;
        __atomic_store_n(&g_tv_current, ready, __ATOMIC_RELEASE);
        tv_flip(dcb, ready, arg);
        return;
    }
    uint32_t stride = g_vr_images[image].columns, rows = g_vr_images[image].rows;
    /* Wider than the TV = two eyes: only the whole blocks of the left one. */
    uint32_t columns = stride > TV_COLUMNS ? (stride - 1) / 2 : stride;
    uint32_t margin = (TV_COLUMNS - columns) / 2;
    if (rows > TV_ROWS)
        rows = TV_ROWS;
    uint64_t to = g_tv_memory + next * TV_BYTES(TV_WIDTH);
    uint32_t done = 0; /* TV blocks already filled, in order */
    int ok = 1;
    for (uint32_t row = 0; row < rows; row++) {
        uint32_t start = row * TV_COLUMNS + margin;
        ok &= gpu_copy(dcb, to + (uint64_t)done * TILE_BYTES, 0, start - done, 0);
        done = start + columns;
        ok &= gpu_copy(dcb, to + (uint64_t)start * TILE_BYTES,
                       g_vr_images[image].base + (uint64_t)row * stride * TILE_BYTES, columns,
                       done == TV_COLUMNS * TV_ROWS);
    }
    ok &= gpu_copy(dcb, to + (uint64_t)done * TILE_BYTES, 0, TV_COLUMNS * TV_ROWS - done, 1);
    if (!ok) {
        NOTE("TV: no room in the GPU list\n");
        return;
    }
    __atomic_store_n(&g_tv_current, TV_FIRST_IMAGE + (int)next, __ATOMIC_RELEASE);
}

/* Photos of what the game drew, to look at on the PC (tools/console/photo.py), with photos=1 in config.ini.
 * If the CPU cannot read the memory, write() returns an error instead of taking the game down. */
static int g_photo_image;
static int g_photo_busy;

static long save(const char *path, uint64_t from, uint64_t size, int more)
{
    int fd = sceKernelOpen(path, more ? 0x0209 : 0x0601, 0666); /* WRONLY | CREAT, and APPEND or TRUNC */
    long result = fd;
    for (uint64_t at = 0; fd >= 0 && at < size; at += TILE_BYTES * 16) {
        uint64_t left = size - at;
        result = sceKernelWrite(fd, (const void *)(from + at), left < TILE_BYTES * 16 ? left : TILE_BYTES * 16);
        if (result < 0)
            break;
    }
    if (fd >= 0)
        sceKernelClose(fd);
    return result;
}

static void *photo_thread(void *arg)
{
    const char *path = arg;
    int image = g_photo_image;
    long result = save(path, g_vr_images[image].base, (uint64_t)g_vr_images[image].columns * g_vr_images[image].rows *
                                                          g_vr_images[image].slices * TILE_BYTES, 0);
    vr_log("  photo %s: image=%d blocks=%ux%u slices=%u -> 0x%x\n", path, image,
           g_vr_images[image].columns, g_vr_images[image].rows, g_vr_images[image].slices,
           (uint32_t)result);
    static const char *const names[OVERS] = {STREAM_FOLDER "/over1.bin", STREAM_FOLDER "/over2.bin",
                                             STREAM_FOLDER "/over3.bin", STREAM_FOLDER "/over4.bin"};
    for (int n = 0; n < OVERS; n++) {
        const layer_over *over = &g_vr_images[image].over[n];
        uint64_t size = (uint64_t)((over->width + TILE_SIDE - 1) / TILE_SIDE) * ((over->height + TILE_SIDE - 1) / TILE_SIDE) * TILE_BYTES;
        if (!over->type)
            continue;
        result = save(names[n], over->base[0], size, 0);
        if (result >= 0 && over->base[1] != over->base[0])
            result = save(names[n], over->base[1], size, 1);
        vr_log("  photo of a layer over it, %s: %ux%u -> 0x%x\n", names[n], over->width, over->height, (uint32_t)result);
    }
    __atomic_store_n(&g_photo_busy, 0, __ATOMIC_RELEASE);
    return 0;
}

static void take_photo(int image)
{
    static const char *const marks[] = {STREAM_FOLDER "/mark1.bin", STREAM_FOLDER "/mark2.bin",
                                        STREAM_FOLDER "/mark3.bin"};
    static uint32_t frames, marked;
    const char *path = 0;
    if (vr_link_photos()) {
        uint32_t frame = ++frames;
        path = frame == 600 ? STREAM_FOLDER "/photo1.bin"
             : frame == 2400 ? STREAM_FOLDER "/photo2.bin"
             : frame == 7200 ? STREAM_FOLDER "/photo3.bin" : 0;
    }
    if (vr_link_marked()) /* the oldest of three makes room */
        path = marks[marked++ % 3];
    void *thread;
    if (!path || image < 0 || image >= 16 || !g_vr_images[image].base ||
        __atomic_exchange_n(&g_photo_busy, 1, __ATOMIC_ACQ_REL))
        return;
    g_photo_image = image;
    int result = scePthreadCreate(&thread, 0, photo_thread, (void *)path, "othervisor-photo");
    if (result) {
        __atomic_store_n(&g_photo_busy, 0, __ATOMIC_RELEASE);
        vr_log("  photo: thread 0x%x\n", (uint32_t)result);
    }
}

/* Changes nothing: it is in the table so that we get the address of the original. */
static uint32_t *hook_sceAgcDcbDmaData(void *dcb, uint8_t engine, uint8_t dst, uint8_t dst_policy,
                                       uint64_t to, uint8_t src, uint8_t src_policy, uint64_t from,
                                       uint32_t bytes, uint8_t wait, uint8_t confirm,
                                       uint8_t block)
{
    return orig_sceAgcDcbDmaData(dcb, engine, dst, dst_policy, to, src, src_policy, from, bytes,
                                 wait, confirm, block);
}

static int hook_sceVideoOutOpen(int user, int bus, int index, const void *param)
{
    int handle = bus == VR_BUS ? VR_VIDEO_HANDLE : !bus && g_tv >= 0 ? g_tv : orig_sceVideoOutOpen(user, bus, index, param);
    vr_log("  sceVideoOutOpen(user=0x%x bus=%d) -> 0x%x\n", (uint32_t)user, bus,
           (uint32_t)handle);
    return handle;
}

static int (*orig_sceVideoOutClose)(int);
static int hook_sceVideoOutClose(int handle)
{
    vr_log("  sceVideoOutClose(0x%x)\n", (uint32_t)handle);
    if (handle == VR_VIDEO_HANDLE) {
        vr_link_left();
        vr_link_quiet();
        vr_tv_stop();
    } else if (handle == g_tv) {
        vr_tv_stop();
        g_tv = -1;
    }
    return handle == VR_VIDEO_HANDLE ? 0 : orig_sceVideoOutClose(handle);
}

static int (*orig_sceVideoOutConfigureOutput)(int, uint64_t, const void *, void *, uint64_t);
static int hook_sceVideoOutConfigureOutput(int handle, uint64_t mode, const void *option,
                                           void *a, uint64_t b)
{
    if (handle != VR_VIDEO_HANDLE)
        return orig_sceVideoOutConfigureOutput(handle, mode, option, a, b);
    NOTE("VR video: mode 0x%X\n", mode);
    return 0;
}

static int (*orig_sceVideoOutSetFlipRate)(int, int);
static int hook_sceVideoOutSetFlipRate(int handle, int rate)
{
    if (handle != VR_VIDEO_HANDLE)
        return orig_sceVideoOutSetFlipRate(handle, rate);
    NOTE("VR video: flip rate %d\n", rate);
    return 0;
}

static int hook_sceVideoOutRegisterBuffers2(int handle, int set, int start,
                                            const video_buffer *buffers, int count,
                                            const void *attribute, int category, void *option)
{
    if (handle != VR_VIDEO_HANDLE)
        return orig_sceVideoOutRegisterBuffers2(handle, set, start, buffers, count, attribute,
                                                category, option);
    vr_log("  VR video: set=%d start=%d count=%d category=0x%x\n", set, start, count,
           (uint32_t)category);
    for (int i = 0; attribute && i < 8; i += 4) {
        const uint64_t *q = attribute;
        vr_log("    format: %X %X %X %X\n", q[i], q[i + 1], q[i + 2], q[i + 3]);
    }
    remember_images(start, buffers, count);
    if (attribute) {
        uint64_t format = ((const video_attribute *)attribute)->format;
        tv_start(format ? format : g_vr_format);
    }
    return 0;
}

static int hook_sceVideoOutUnregisterBuffers(int handle, int set)
{
    if (handle != VR_VIDEO_HANDLE)
        return orig_sceVideoOutUnregisterBuffers(handle, set);
    vr_link_quiet();
    return 0;
}

static int (*orig_sceVideoOutAddVblankEvent)(uint64_t, int, void *);
static int hook_sceVideoOutAddVblankEvent(uint64_t queue, int handle, void *data)
{
    if (handle != VR_VIDEO_HANDLE)
        return orig_sceVideoOutAddVblankEvent(queue, handle, data);
    int result = add_event(KIND_VBLANK, queue);
    vr_log("  VR vblank in queue %X -> 0x%x\n", queue, (uint32_t)result);
    return result;
}

static int (*orig_sceVideoOutDeleteVblankEvent)(uint64_t, int);
static int hook_sceVideoOutDeleteVblankEvent(uint64_t queue, int handle)
{
    return handle == VR_VIDEO_HANDLE ? delete_event(KIND_VBLANK, queue)
                                     : orig_sceVideoOutDeleteVblankEvent(queue, handle);
}

static int (*orig_sceVideoOutAddFlipEvent)(uint64_t, int, void *);
static int hook_sceVideoOutAddFlipEvent(uint64_t queue, int handle, void *data)
{
    if (handle != VR_VIDEO_HANDLE)
        return orig_sceVideoOutAddFlipEvent(queue, handle, data);
    int result = add_event(KIND_FLIP, queue);
    vr_log("  VR flip in queue %X -> 0x%x\n", queue, (uint32_t)result);
    return result;
}

static int (*orig_sceVideoOutDeleteFlipEvent)(uint64_t, int);
static int hook_sceVideoOutDeleteFlipEvent(uint64_t queue, int handle)
{
    return handle == VR_VIDEO_HANDLE ? delete_event(KIND_FLIP, queue)
                                     : orig_sceVideoOutDeleteFlipEvent(queue, handle);
}

static int hook_sceVideoOutSubmitFlip(int handle, int buffer, uint32_t mode, int64_t arg)
{
    if (handle != VR_VIDEO_HANDLE)
        return orig_sceVideoOutSubmitFlip(handle, tv_image(handle, buffer), mode, arg);
    NOTE("VR video: direct flip image=%d frame=%X\n", buffer, (uint64_t)arg);
    if (buffer >= 0)
        take_photo(buffer);
    vr_link_flip(0, buffer, arg);
    copy_to_tv(0, buffer, arg);
    flipped(buffer, arg);
    return 0;
}

static int hook_sceVideoOutIsFlipPending(int handle)
{
    if (handle != VR_VIDEO_HANDLE)
        return orig_sceVideoOutIsFlipPending(handle);
    NOTE("VR video: asked whether a flip is pending\n");
    return (int)flips_pending();
}

static int (*orig_sceVideoOutGetFlipStatus)(int, void *);
static int hook_sceVideoOutGetFlipStatus(int handle, void *status)
{
    if (handle != VR_VIDEO_HANDLE)
        return orig_sceVideoOutGetFlipStatus(handle, status);
    NOTE("VR video: asked for the flip status\n");
    vr_zero(status, 0x80);
    ((uint64_t *)status)[0] = g_flips;
    ((uint64_t *)status)[1] = g_flip_time;
    ((int64_t *)status)[3] = g_flip_arg;
    ((int32_t *)status)[13] = (int32_t)flips_pending();
    ((int32_t *)status)[14] = g_flip_buffer;
    ((uint64_t *)status)[8] = g_flip_asked;
    return 0;
}

/* Without an answer the game drops the vblank, and waits forever for an image to be free. */
static int (*orig_sceVideoOutGetVblankStatus)(int, void *);
static int hook_sceVideoOutGetVblankStatus(int handle, void *status)
{
    if (handle != VR_VIDEO_HANDLE)
        return orig_sceVideoOutGetVblankStatus(handle, status);
    NOTE("VR video: asked for the vblank status\n");
    if (!__atomic_load_n(&g_next_vblank, __ATOMIC_ACQUIRE))
        start_vblank(); /* a game that only asks would wait forever for the count to move */
    __atomic_store_n(&g_paced, 1, __ATOMIC_RELEASE);
    uint64_t time = __atomic_load_n(&g_vblank_time, __ATOMIC_ACQUIRE);
    vr_zero(status, 0x28);
    ((uint64_t *)status)[0] = __atomic_load_n(&g_vblanks, __ATOMIC_ACQUIRE);
    ((uint64_t *)status)[1] = time;
    ((uint64_t *)status)[3] = time; /* the same clock as [8] of the flip status: the game compares them */
    return 0;
}

static int (*orig_sceVideoOutWaitVblank)(int);
static int hook_sceVideoOutWaitVblank(int handle)
{
    if (handle != VR_VIDEO_HANDLE)
        return orig_sceVideoOutWaitVblank(handle);
    NOTE("VR video: waited for the vblank\n");
    /* Until the next one, not for a whole period: the time the game took to draw would come on top of it. */
    uint64_t next = __atomic_load_n(&g_next_vblank, __ATOMIC_ACQUIRE), now = vr_time_us();
    uint32_t period = __atomic_load_n(&g_period_us, __ATOMIC_RELAXED);
    if (!next)
        start_vblank();
    if (next <= now)
        next += period; /* that one just passed */
    sceKernelUsleep(next > now && next - now < period ? (uint32_t)(next - now) : period);
    return 0;
}

/* Ours are user events; engines such as Unity only take video ones. */
static int (*orig_sceKernelGetEventFilter)(const void *);
static int hook_sceKernelGetEventFilter(const void *event)
{
    enum { FILTER_VIDEO_OUT = -13 };
    return is_our_event(event) ? FILTER_VIDEO_OUT : orig_sceKernelGetEventFilter(event);
}

static int (*orig_sceVideoOutGetEventId)(const void *);
static int hook_sceVideoOutGetEventId(const void *event)
{
    enum { FLIP, VBLANK };
    if (!is_our_event(event))
        return orig_sceVideoOutGetEventId(event);
    return *(const uint64_t *)event == EVENT_ID(KIND_FLIP) ? FLIP : VBLANK;
}

/* ---- libSceAgc: the flip usually goes inside the command list of the GPU ---- */

/* With no command written, the return value is the current position of the list (never null). */
#define DCB_CURSOR(dcb) (((uint32_t **)(dcb))[2])

static uint32_t *hook_sceAgcDcbSetFlip(void *dcb, uint32_t handle, int buffer, uint32_t mode,
                                       int64_t arg)
{
    if (handle != VR_VIDEO_HANDLE) {
        int image = tv_image((int)handle, buffer);
        if (image != buffer)
            NOTE("TV: showing VR %d in place of %d\n", image, buffer);
        return orig_sceAgcDcbSetFlip(dcb, handle, image, mode, arg);
    }
    NOTE("VR video: GPU flip image=%d frame=%X\n", buffer, (uint64_t)arg);
    vr_link_flip(dcb, buffer, arg); /* the headset first: the TV can wait */
    copy_to_tv(dcb, buffer, arg);
    if (buffer >= 0)
        take_photo(buffer);
    flipped(buffer, arg);
    return DCB_CURSOR(dcb);
}

static uint32_t *(*orig_sceAgcDcbWaitUntilSafeForRendering)(void *, uint32_t, int);
static uint32_t *hook_sceAgcDcbWaitUntilSafeForRendering(void *dcb, uint32_t handle, int buffer)
{
    if (handle != VR_VIDEO_HANDLE)
        return orig_sceAgcDcbWaitUntilSafeForRendering(dcb, handle, buffer);
    NOTE("VR video: GPU waits for image %d\n", buffer);
    return DCB_CURSOR(dcb);
}

/* ---- libScePad: the headset controllers and the DualSense in the role of the two Sense ---- */

typedef struct {
    uint32_t buttons;
    uint8_t stick[4]; /* left x, y; right x, y */
    uint8_t trigger[2];
    uint8_t reserved0[2];
    float orientation[4];
    float acceleration[3];
    float angular_velocity[3];
    uint8_t touch[24];
    uint8_t connected;
    uint8_t reserved1[3];
    uint64_t timestamp;
    uint8_t extension[16];
    uint8_t connected_count;
    uint8_t reserved2[15];
} pad_data;
_Static_assert(offsetof(pad_data, connected) == 0x4C, "connected");
_Static_assert(offsetof(pad_data, timestamp) == 0x50, "timestamp");
_Static_assert(offsetof(pad_data, connected_count) == 0x68, "connected_count");
_Static_assert(sizeof(pad_data) == 120, "pad_data");

typedef struct {
    uint32_t buttons;
    uint8_t stick[2];
    uint8_t reserved0[2];
    uint8_t trigger[2];
    uint8_t reserved1[2];
    uint32_t touched;
    uint8_t touch_level[4]; /* see put_touch() */
    float acceleration[3];
    float angular_velocity[3];
    float orientation[4];
    uint8_t reserved2[4];
    uint8_t connected;
    uint8_t connected_count;
    uint8_t reserved3[6];
    uint64_t timestamp;
    uint8_t reserved4[24];
} hand_data;
_Static_assert(offsetof(hand_data, connected) == 64, "connected");
_Static_assert(sizeof(hand_data) == 104, "hand_data");

typedef struct {
    uint32_t buttons;
    struct {
        uint8_t x, y, reserved[2];
    } stick[2];
    uint8_t trigger[2];
    uint8_t reserved0[2];
    uint32_t touched; /* finger resting: same bits as buttons */
    uint8_t touch_level[4];
    float acceleration[2][3];
    float angular_velocity[2][3];
    float orientation[2][4];
    uint64_t timestamp;
    uint8_t connected[2];
    uint8_t connected_count[2];
    uint8_t reserved1[12];
} hands_data;
_Static_assert(offsetof(hands_data, trigger) == 0x0C, "trigger");
_Static_assert(offsetof(hands_data, touched) == 0x10, "touched");
_Static_assert(offsetof(hands_data, acceleration) == 0x18, "acceleration");
_Static_assert(offsetof(hands_data, orientation) == 0x48, "orientation");
_Static_assert(offsetof(hands_data, timestamp) == 0x68, "timestamp");
_Static_assert(offsetof(hands_data, connected) == 0x70, "connected");
_Static_assert(sizeof(hands_data) == 0x80, "hands_data");

/* L3 L2 L1 triangle square / R3 R2 R1 circle cross options */
static const uint32_t g_hand_buttons[2] = {0x9502, 0x6A0C};
static int g_pad = -1;
static int g_pad_user = -1;
static int g_hands[2] = {-1, -1};

static int (*orig_scePadOpen)(int, int, int, const void *);
static int (*orig_scePadClose)(int);
static int (*orig_scePadReadState)(int, pad_data *);
static int (*orig_scePadGetControllerInformation)(int, void *);
static int (*orig_scePadVrControllerGetDeviceInformation)(int, void *);
static int (*orig_scePadVrControllerReadState)(int, hand_data *);
static int (*orig_scePadVrControllerReadCombinedState)(int, int, hands_data *);
static int (*orig_scePadVrControllerSetTriggerEffects)(int, int, const void *);

/* The game opens the DualSense before loading this library, and does not always read it through a hooked
 * function. */
static void find_pad(void)
{
    if (g_pad >= 0 || g_pad_user < 0)
        return;
    static int (*get_handle)(int, int, int);
    static int (*set_motion)(int, uint8_t);
    static int searched; /* once: this runs on every read of a hand */
    if (!get_handle) {
        if (searched)
            return;
        searched = 1;
        get_handle = find_original("scePadGetHandle");
        if (!get_handle)
            vr_log("  scePadGetHandle not found: no DualSense in the role of the Sense\n");
        set_motion = find_original("scePadSetMotionSensorState");
        if (!orig_scePadReadState)
            orig_scePadReadState = find_original("scePadReadState");
        if (!get_handle)
            return;
    }
    int handle = get_handle(g_pad_user, 0, 0);
    NOTE("DualSense of user 0x%x: handle 0x%x\n", (uint32_t)g_pad_user, (uint32_t)handle);
    if (handle < 0)
        return;
    if (set_motion)
        set_motion(handle, 1);
    g_pad = handle;
}

/* Aim: rotation of the DualSense since its resting position. Pressing the touchpad recenters it. */
#define BUTTON_TOUCHPAD 0x100000u
#define BUTTON_CREATE 0x1u
#define BUTTON_L2 0x100u
#define BUTTON_R2 0x200u
#define BUTTON_L1 0x400u
#define BUTTON_R1 0x800u
static float g_rest[4], g_aim[4] = {0.0f, 0.0f, 0.0f, 1.0f};
static int g_rest_known;

static void update_aim(const pad_data *pad)
{
    const float *q = pad->orientation;
    float length = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    if (length < 0.9f || length > 1.1f)
        return; /* the gyroscope gave nothing */
    if (!g_rest_known || (pad->buttons & BUTTON_TOUCHPAD)) {
        for (int i = 0; i < 4; i++)
            g_rest[i] = q[i];
        if (!g_rest_known)
            vr_log("  aim: DualSense gyroscope is on\n");
        g_rest_known = 1;
    }
    /* conjugate(rest) * current */
    float x = -g_rest[0], y = -g_rest[1], z = -g_rest[2], w = g_rest[3];
    g_aim[0] = w * q[0] + x * q[3] + y * q[2] - z * q[1];
    g_aim[1] = w * q[1] - x * q[2] + y * q[3] + z * q[0];
    g_aim[2] = w * q[2] + x * q[1] - y * q[0] + z * q[3];
    g_aim[3] = w * q[3] - x * q[0] - y * q[1] - z * q[2];
}

static void log_buttons(const pad_data *pad)
{
    uint32_t buttons = pad->buttons;
    static uint32_t last, lines;
    if (buttons == last || lines >= 400)
        return;
    last = buttons;
    lines++;
    vr_log("  controller: buttons=0x%x triggers=%d %d aim=%d %d (thousandths)\n", buttons,
           pad->trigger[0], pad->trigger[1], (int)(g_aim[0] * 1000.0f), (int)(g_aim[1] * 1000.0f));
}

/* Holding Options for a second puts the view back in the middle in every VR game. The console does it, not
 * the game: that one gets a system event and sees the count of the tracker go up, and may wait for both. */
#define BUTTON_OPTIONS 0x8u
#define RECENTER_US 1000000u
static uint32_t g_recenters;
static int g_recenter_event; /* 1 = the game was not told yet */
static uint64_t g_options_since;

static void watch_options(uint32_t buttons)
{
    if (!(buttons & BUTTON_OPTIONS)) {
        __atomic_store_n(&g_options_since, 0, __ATOMIC_RELAXED);
        return;
    }
    uint64_t now = vr_time_us(), since = 0;
    if (__atomic_compare_exchange_n(&g_options_since, &since, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED) ||
        since == UINT64_MAX || now < since + RECENTER_US)
        return;
    /* UINT64_MAX = done: once for each time it is held, even with several threads reading */
    if (__atomic_compare_exchange_n(&g_options_since, &since, UINT64_MAX, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
        __atomic_fetch_add(&g_recenters, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&g_recenter_event, 1, __ATOMIC_RELEASE);
        NOTE("Options held: view recentered\n");
    }
}

static int hand_of(int handle)
{
    return handle < 0 ? -1 : handle == g_hands[0] ? 0 : handle == g_hands[1] ? 1 : -1;
}

/* For functions that only exist for the Sense: a handle opened before the hook comes in here. */
static int learn_hand(int handle)
{
    int hand = hand_of(handle);
    if (hand >= 0 || handle < 0)
        return hand;
    hand = g_hands[0] < 0 ? 0 : g_hands[1] < 0 ? 1 : -1;
    if (hand >= 0) {
        g_hands[hand] = handle;
        vr_log("  %s controller: handle 0x%x was already open\n", hand ? "right" : "left",
               (uint32_t)handle);
    }
    return hand;
}

static void read_pad(pad_data *pad)
{
    vr_zero(pad, sizeof(*pad));
    find_pad();
    if (g_pad < 0 || !orig_scePadReadState || orig_scePadReadState(g_pad, pad) ||
        !pad->connected) {
        vr_zero(pad, sizeof(*pad));
        pad->stick[0] = pad->stick[1] = pad->stick[2] = pad->stick[3] = 128;
        pad->timestamp = vr_time_us();
    }
    vr_link_sticks(pad->stick);
    update_aim(pad);
    log_buttons(pad);
    pad->connected = 1;
    pad->connected_count = 1;
    for (int i = 0; i < 4; i++)
        pad->orientation[i] = g_aim[i];
}

/* ---- the Sense triggers: how near the finger is and what the motor in them is doing ----
 * Games may read both. The meaning of the effect states was not checked against a real Sense. */

/* Trigger left and right, then grip left and right: 0 = no finger near, 255 = on it. */
static void put_touch(uint8_t level[4], int hand, uint32_t touched, uint8_t trigger, uint8_t grip)
{
    level[hand] = trigger || touched & (hand ? BUTTON_R2 : BUTTON_L2) ? 255 : 0;
    level[2 + hand] = grip > 127 ? 255 : (uint8_t)(grip * 2); /* no sensor in most grips: the first half */
}

enum { EFFECT_OFF, EFFECT_FEEDBACK, EFFECT_WEAPON, EFFECT_VIBRATION, EFFECT_FEEDBACKS, EFFECT_SLOPE,
       EFFECT_VIBRATIONS };
enum { EFFECT_COMMANDS = 8, EFFECT_COMMAND_SIZE = 56, EFFECT_VALUES = 8 };

static struct {
    uint32_t mode;
    uint8_t start, end; /* tenths of the way, 0 to 9 */
} g_effects[2];
static uint8_t g_pulled[2]; /* the triggers in the last reading */

/* param: which triggers change (1 left, 2 right), then one command for each: mode and up to 48 bytes. */
static void keep_effects(const uint8_t *param)
{
    for (int hand = 0; hand < 2; hand++) {
        if (!(param[0] >> hand & 1))
            continue;
        const uint8_t *command = param + EFFECT_COMMANDS + hand * EFFECT_COMMAND_SIZE;
        const uint8_t *values = command + EFFECT_VALUES;
        uint32_t mode = *(const uint32_t *)command;
        uint8_t start = values[0], end = values[1];
        if (mode == EFFECT_FEEDBACKS || mode == EFFECT_VIBRATIONS) { /* one strength for each tenth */
            values += mode == EFFECT_VIBRATIONS;
            for (start = 0; start < 9 && !values[start];)
                start++;
        }
        g_effects[hand].mode = mode;
        g_effects[hand].start = start;
        g_effects[hand].end = end;
        NOTE("Sense: trigger effect of hand %d: mode %u, %u to %u\n", hand, mode, start, end);
    }
}

/* What the controller would answer: 0 no effect, 1-2 resistance, 3-5 weapon, 6-7 vibration. */
static uint32_t effect_state(int hand)
{
    uint32_t at = g_pulled[hand] * 10u / 256;
    int reached = g_pulled[hand] && at >= g_effects[hand].start;
    switch (g_effects[hand].mode) {
    case EFFECT_FEEDBACK:
    case EFFECT_FEEDBACKS:
    case EFFECT_SLOPE:
        return reached ? 2 : 1;
    case EFFECT_WEAPON:
        return !reached ? 3 : at < g_effects[hand].end ? 4 : 5;
    case EFFECT_VIBRATION:
    case EFFECT_VIBRATIONS:
        return reached ? 7 : 6;
    default:
        return 0;
    }
}

/* The headset controller on top of the DualSense: buttons are added up, and each stick or trigger goes to
 * the one farther from rest. With no headset, 0 and nothing changes. */
static int merge_hand(int hand, pad_data *pad, uint32_t *touched, uint8_t *grip, float orientation[4])
{
    stream_hand from;
    *grip = pad->buttons & (hand ? BUTTON_R1 : BUTTON_L1) ? 255 : 0;
    if (!vr_link_hand(hand, &from))
        return 0;
    if (from.grip > *grip)
        *grip = from.grip;
    pad->buttons |= from.buttons;
    *touched |= from.touched;
    for (int i = 0; i < 2; i++) {
        int ours = from.stick[i] - 128, its = pad->stick[hand * 2 + i] - 128;
        if (ours * ours > its * its)
            pad->stick[hand * 2 + i] = from.stick[i];
    }
    if (from.trigger > pad->trigger[hand])
        pad->trigger[hand] = from.trigger;
    for (int i = 0; i < 3; i++) {
        pad->acceleration[i] = from.acceleration[i];
        pad->angular_velocity[i] = from.angular_velocity[i];
    }
    for (int i = 0; i < 4; i++)
        orientation[i] = from.orientation[i];
    return 1;
}

/* Until the game reads the Sense (title screen, notices), the headset controllers stand in for the DualSense. */
static uint64_t g_hands_read;

static void merge_pad(pad_data *pad)
{
    if (vr_time_us() - __atomic_load_n(&g_hands_read, __ATOMIC_RELAXED) < 1000000)
        return;
    for (int hand = 0; hand < 2; hand++) {
        pad_data ours = *pad;
        uint32_t touched = 0;
        uint8_t grip;
        if (!merge_hand(hand, &ours, &touched, &grip, ours.orientation))
            continue;
        pad->buttons |= ours.buttons;
        pad->trigger[hand] = ours.trigger[hand];
        pad->stick[hand * 2] = ours.stick[hand * 2];
        pad->stick[hand * 2 + 1] = ours.stick[hand * 2 + 1];
    }
}

static int hook_scePadOpen(int user, int type, int index, const void *param)
{
    int handle = orig_scePadOpen(user, type, index, param);
    int hand = type - PAD_TYPE_VR_LEFT;
    vr_log("  scePadOpen(user=0x%x type=%d) -> 0x%x\n", (uint32_t)user, type,
           (uint32_t)handle);
    if (hand == 0 || hand == 1) {
        patch_late();
        if (handle < 0)
            handle = VR_PAD_HANDLE + hand;
        g_pad_user = user;
        g_hands[hand] = handle;
    } else if (type == 0 && handle >= 0) {
        g_pad = handle;
    }
    return handle;
}

static int hook_scePadClose(int handle)
{
    int hand = hand_of(handle);
    if (hand >= 0)
        g_hands[hand] = -1;
    if (handle == g_pad)
        g_pad = -1;
    return handle == VR_PAD_HANDLE || handle == VR_PAD_HANDLE + 1 ? 0 : orig_scePadClose(handle);
}

static int hook_scePadReadState(int handle, pad_data *out)
{
    int hand = hand_of(handle);
    if (hand < 0) {
        int result = orig_scePadReadState(handle, out);
        if (g_pad < 0 && result == 0)
            g_pad = handle;
        if (result == 0 && out && handle == g_pad)
            merge_pad(out);
        return result;
    }
    __atomic_store_n(&g_hands_read, vr_time_us(), __ATOMIC_RELAXED);
    read_pad(out);
    uint32_t touched = 0;
    uint8_t grip;
    int merged = merge_hand(hand, out, &touched, &grip, out->orientation);
    g_pulled[hand] = out->trigger[hand];
    out->buttons &= g_hand_buttons[hand] | (merged ? BUTTON_CREATE : 0);
    if (hand)
        watch_options(out->buttons);
    return 0;
}

typedef struct {
    float touch_density;
    uint16_t touch_width, touch_height;
    uint8_t stick_dead_zone[2];
    uint8_t connection_type; /* 0 = this console */
    uint8_t connected_count;
    uint8_t connected;
    uint8_t reserved0[3];
    int32_t device_class; /* 0 = standard */
    uint8_t reserved1[8];
} pad_information;
_Static_assert(offsetof(pad_information, connected) == 12, "connected");
_Static_assert(offsetof(pad_information, device_class) == 16, "device_class");
_Static_assert(sizeof(pad_information) == 28, "pad_information");

/* Engines such as Unity ask this before anything else and never read a hand that is not
 * connected, so the answer cannot depend on having found the DualSense. */
static int hook_scePadGetControllerInformation(int handle, void *info)
{
    int hand = hand_of(handle);
    if (hand < 0 || !info)
        return orig_scePadGetControllerInformation(handle, info);
    pad_information *out = info;
    vr_zero(out, sizeof(*out));
    out->stick_dead_zone[0] = out->stick_dead_zone[1] = 13;
    out->connected_count = 1;
    out->connected = 1;
    NOTE("Sense: hand %d reported as connected\n", hand);
    return 0;
}

static int hook_scePadVrControllerGetDeviceInformation(int handle, void *info)
{
    int hand = learn_hand(handle);
    if (hand < 0 || !info)
        return orig_scePadVrControllerGetDeviceInformation(handle, info);
    vr_zero(info, 32);
    *(uint32_t *)info = (uint32_t)hand + 1;
    ((uint8_t *)info)[4] = 13; /* dead zone of the stick */
    ((uint8_t *)info)[6] = 1;
    ((uint8_t *)info)[7] = 1;
    return 0;
}

static int hook_scePadVrControllerReadState(int handle, hand_data *out)
{
    int hand = learn_hand(handle);
    if (hand < 0 || !out)
        return orig_scePadVrControllerReadState(handle, out);
    __atomic_store_n(&g_hands_read, vr_time_us(), __ATOMIC_RELAXED);
    pad_data pad;
    read_pad(&pad);
    vr_zero(out, sizeof(*out));
    uint8_t grip;
    int merged = merge_hand(hand, &pad, &out->touched, &grip, pad.orientation);
    NOTE("Sense: hand %d read, from the headset=%d DualSense=0x%x buttons=0x%x\n", hand, merged,
         (uint32_t)g_pad, pad.buttons);
    out->buttons = pad.buttons & (g_hand_buttons[hand] | (merged ? BUTTON_CREATE : 0));
    if (hand)
        watch_options(out->buttons);
    out->stick[0] = pad.stick[hand * 2];
    out->stick[1] = pad.stick[hand * 2 + 1];
    out->touched |= out->buttons;
    out->trigger[hand] = g_pulled[hand] = pad.trigger[hand];
    put_touch(out->touch_level, hand, out->touched, pad.trigger[hand], grip);
    for (int i = 0; i < 3; i++) {
        out->acceleration[i] = pad.acceleration[i];
        out->angular_velocity[i] = pad.angular_velocity[i];
    }
    for (int i = 0; i < 4; i++)
        out->orientation[i] = pad.orientation[i];
    out->connected = 1;
    out->connected_count = 1;
    out->timestamp = pad.timestamp;
    return 0;
}

static int hook_scePadVrControllerReadCombinedState(int left, int right, hands_data *out)
{
    if (learn_hand(left) < 0 || learn_hand(right) < 0 || !out)
        return orig_scePadVrControllerReadCombinedState(left, right, out);
    __atomic_store_n(&g_hands_read, vr_time_us(), __ATOMIC_RELAXED);
    pad_data both, pad;
    read_pad(&both);
    vr_zero(out, sizeof(*out));
    for (int hand = 0; hand < 2; hand++) {
        pad = both;
        uint8_t grip;
        int merged = merge_hand(hand, &pad, &out->touched, &grip, pad.orientation);
        out->buttons |= pad.buttons & (g_hand_buttons[hand] | (merged ? BUTTON_CREATE : 0));
        out->stick[hand].x = pad.stick[hand * 2];
        out->stick[hand].y = pad.stick[hand * 2 + 1];
        out->trigger[hand] = g_pulled[hand] = pad.trigger[hand];
        put_touch(out->touch_level, hand, out->touched, pad.trigger[hand], grip);
        for (int i = 0; i < 3; i++) {
            out->acceleration[hand][i] = pad.acceleration[i];
            out->angular_velocity[hand][i] = pad.angular_velocity[i];
        }
        for (int i = 0; i < 4; i++)
            out->orientation[hand][i] = pad.orientation[i];
        out->connected[hand] = 1;
        out->connected_count[hand] = 1;
    }
    watch_options(out->buttons);
    out->touched |= out->buttons;
    out->timestamp = both.timestamp;
    return 0;
}

static int hook_scePadVrControllerSetTriggerEffects(int left, int right, const void *param)
{
    if (hand_of(left) >= 0 || hand_of(right) >= 0) {
        if (param)
            keep_effects(param);
        return 0;
    }
    return orig_scePadVrControllerSetTriggerEffects(left, right, param);
}

/* Sense vibration: goes to the headset controller or, without one, to the DualSense. */
static int (*orig_scePadSetVibration)(int, const uint8_t *);
static int hook_scePadSetVibration(int handle, const uint8_t *motors)
{
    int hand = hand_of(handle);
    if (hand < 0)
        return orig_scePadSetVibration(handle, motors);
    if (!vr_link_rumble(hand, motors) && g_pad >= 0)
        orig_scePadSetVibration(g_pad, motors);
    return 0;
}

static int (*orig_scePadVrControllerSetTriggerEffect)(int, const void *);
static int hook_scePadVrControllerSetTriggerEffect(int handle, const void *param)
{
    return hand_of(handle) >= 0 ? 0 : orig_scePadVrControllerSetTriggerEffect(handle, param);
}

static int (*orig_scePadVrControllerGetTriggerEffectStates)(int, int, uint32_t *);
static void effect_states(uint32_t *state)
{
    static uint32_t last[2];
    for (int hand = 0; state && hand < 2; hand++) {
        state[hand] = effect_state(hand);
        if (state[hand] != last[hand])
            NOTE("Sense: trigger of hand %d: state %u -> %u\n", hand, last[hand], state[hand]);
        last[hand] = state[hand];
    }
}
static int hook_scePadVrControllerGetTriggerEffectStates(int left, int right, uint32_t *state)
{
    if (hand_of(left) < 0 && hand_of(right) < 0)
        return orig_scePadVrControllerGetTriggerEffectStates(left, right, state);
    effect_states(state);
    return 0;
}

/* The same question by its other name: some games import this one. */
static int (*orig_scePadVrControllerGetTriggerEffectState)(int, int, uint32_t *);
static int hook_scePadVrControllerGetTriggerEffectState(int left, int right, uint32_t *state)
{
    if (hand_of(left) < 0 && hand_of(right) < 0)
        return orig_scePadVrControllerGetTriggerEffectState(left, right, state);
    effect_states(state);
    return 0;
}

static int (*orig_scePadSetTriggerEffect)(int, const void *);
static int hook_scePadSetTriggerEffect(int handle, const void *param)
{
    return hand_of(handle) >= 0 ? 0 : orig_scePadSetTriggerEffect(handle, param);
}

static int (*orig_scePadVrControllerSetVibrationMode)(int, int);
static int hook_scePadVrControllerSetVibrationMode(int handle, int mode)
{
    return hand_of(handle) >= 0 ? 0 : orig_scePadVrControllerSetVibrationMode(handle, mode);
}

static int (*orig_scePadVrControllerSetVibration)(int, int);
static int hook_scePadVrControllerSetVibration(int handle, int level)
{
    int hand = hand_of(handle);
    if (hand < 0)
        return orig_scePadVrControllerSetVibration(handle, level);
    /* libScePad only uses the low byte, as the strength. */
    const uint8_t motors[2] = {(uint8_t)level, (uint8_t)level};
    vr_link_rumble(hand, motors);
    return 0;
}

/* ---- libSceVrTracker2: the fake library gives the position of the hands and the aim comes in here ---- */

static int (*orig_sceVrTracker2GetResult)(const int32_t *, uint8_t *);
static int hook_sceVrTracker2GetResult(const int32_t *param, uint8_t *result)
{
    int error = orig_sceVrTracker2GetResult(param, result);
    if (!error && result && *(uint32_t *)(result + 0x04)) /* connected: 0x08 = times recentered */
        *(uint32_t *)(result + 0x08) += __atomic_load_n(&g_recenters, __ATOMIC_RELAXED);
    if (param && hand_of(param[1]) >= 0)
        NOTE("Sense: pose of hand %d asked -> 0x%x\n", hand_of(param[1]), (uint32_t)error);
    if (!error && param && vr_link_tracker(hand_of(param[1]), param, result))
        return 0;
    if (!error && param && hand_of(param[1]) >= 0)
        for (int i = 0; i < 4; i++)
            ((float *)(result + 0x70))[i] = g_aim[i]; /* rotation of the pose of the device */
    return error;
}

/* ---- libSceSystemService: the event of a view put back in the middle ---- */

#define EVENT_RESET_VR_POSITION 0x1000000A

static int (*orig_sceSystemServiceGetStatus)(int32_t *);
static int hook_sceSystemServiceGetStatus(int32_t *status)
{
    int error = orig_sceSystemServiceGetStatus(status);
    if (!error && status && __atomic_load_n(&g_recenter_event, __ATOMIC_ACQUIRE))
        status[0]++; /* events waiting: the game only asks for them when there are some */
    return error;
}

static int (*orig_sceSystemServiceReceiveEvent)(int32_t *);
static int hook_sceSystemServiceReceiveEvent(int32_t *event)
{
    if (!event || !__atomic_exchange_n(&g_recenter_event, 0, __ATOMIC_ACQ_REL))
        return orig_sceSystemServiceReceiveEvent(event);
    event[0] = EVENT_RESET_VR_POSITION; /* this one has no data after the type */
    NOTE("recenter event given to the game\n");
    return 0;
}

/* ---- replacing the pointers ---- */

/* The build makes the NID_* from the names used in HOOK(). */
#include "nids.h"
#define HOOK(name) {#name, NID_##name, (void *)hook_##name, (void **)&orig_##name, 0}
/* These only go in when config.ini turns some part of the streaming on. */
#define OPTIONAL(name) {#name, NID_##name, (void *)hook_##name, (void **)&orig_##name, 1}
/* Not replaced: only the address the game has is kept, for vr_find_original. */
#define KNOWN(name) {#name, NID_##name, 0, &known_##name, 1}
static void *known_sceAgcDriverSubmitDcb;

static const struct {
    const char *name;
    const char *nid;
    void *hook;
    void **original;
    int optional;
} g_table[] = {
    HOOK(sceVideoOutOpen),
    HOOK(sceVideoOutClose),
    HOOK(sceVideoOutConfigureOutput),
    HOOK(sceVideoOutSetFlipRate),
    HOOK(sceVideoOutRegisterBuffers2),
    HOOK(sceVideoOutUnregisterBuffers),
    HOOK(sceVideoOutAddVblankEvent),
    HOOK(sceVideoOutDeleteVblankEvent),
    HOOK(sceVideoOutAddFlipEvent),
    HOOK(sceVideoOutDeleteFlipEvent),
    HOOK(sceVideoOutSubmitFlip),
    HOOK(sceVideoOutIsFlipPending),
    HOOK(sceVideoOutGetFlipStatus),
    HOOK(sceVideoOutGetVblankStatus),
    HOOK(sceVideoOutWaitVblank),
    HOOK(sceVideoOutGetEventId),
    HOOK(sceKernelGetEventFilter),
    HOOK(sceAgcDcbSetFlip),
    HOOK(sceAgcDcbWaitUntilSafeForRendering),
    HOOK(sceAgcDcbDmaData),
    HOOK(sceVrTracker2GetResult),
    HOOK(scePadOpen),
    HOOK(scePadClose),
    HOOK(scePadReadState),
    HOOK(scePadGetControllerInformation),
    HOOK(scePadVrControllerGetDeviceInformation),
    HOOK(scePadVrControllerReadState),
    HOOK(scePadVrControllerReadCombinedState),
    HOOK(scePadVrControllerSetTriggerEffects),
    HOOK(scePadVrControllerSetTriggerEffect),
    HOOK(scePadVrControllerGetTriggerEffectStates),
    HOOK(scePadVrControllerGetTriggerEffectState),
    HOOK(scePadSetTriggerEffect),
    HOOK(scePadVrControllerSetVibrationMode),
    HOOK(scePadVrControllerSetVibration),
    KNOWN(sceAgcDriverSubmitDcb),
    OPTIONAL(sceSystemServiceGetStatus),
    OPTIONAL(sceSystemServiceReceiveEvent),
    OPTIONAL(scePadSetVibration),
    OPTIONAL(sceVrTracker2LocateCoordinateSystem),
    OPTIONAL(sceAudioOut2ContextCreate),
    OPTIONAL(sceAudioOut2ContextDestroy),
    OPTIONAL(sceAudioOut2PortCreate),
    OPTIONAL(sceAudioOut2PortDestroy),
    OPTIONAL(sceAudioOut2PortSetAttributes),
    OPTIONAL(sceAudioOut2ContextAdvance),
    OPTIONAL(sceAudioOutOpen),
    OPTIONAL(sceAudioOutOutput),
    OPTIONAL(sceAudioOutOutputs),
};
#define HOOKS (sizeof(g_table) / sizeof(*g_table))

/* Where each module of the game keeps the pointer of each hooked function. */
static struct {
    uint64_t *slot;
    uint64_t base, text_end; /* code of the module that owns it */
    size_t hook;
} g_slots[256];
static size_t g_slot_count;
static int g_late; /* hooks whose library was not loaded yet */

#define PAGE 0x4000ull
#define PT_LOAD 1
#define PT_DYNAMIC 2
#define PT_SCE_PROCPARAM 0x61000001
#define DT_PLTRELSZ 2
#define DT_STRTAB 5
#define DT_SYMTAB 6
#define DT_RELA 7
#define DT_RELASZ 8
#define DT_STRSZ 10
#define DT_JMPREL 23
#define DT_SCE_SYMTABSZ 0x6100003F
#define R_X86_64_GLOB_DAT 6
#define R_X86_64_JUMP_SLOT 7

typedef struct {
    uint32_t type, flags;
    uint64_t offset, vaddr, paddr, filesz, memsz, align;
} elf_phdr;

typedef struct {
    int fd;
    const uint8_t *header;
    const elf_phdr *phdrs;
    int phdr_count;
    int segment_count; /* 0 = plain ELF */
} image;

static int read_at(const image *file, uint64_t offset, void *out, size_t size)
{
    return sceKernelPread(file->fd, out, size, (int64_t)offset) == (long)size;
}

/* A piece of a table that may be of any size: those of a large game do not fit in memory of ours. */
typedef struct {
    uint64_t from;
    size_t size;
    uint8_t data[0x8000];
} window;

static const void *look(const image *file, window *piece, uint64_t offset, size_t size)
{
    if (offset < piece->from || offset + size > piece->from + piece->size) {
        piece->from = offset > sizeof(piece->data) / 2 ? offset - sizeof(piece->data) / 2 : 0;
        long got = sceKernelPread(file->fd, piece->data, sizeof(piece->data), (int64_t)piece->from);
        piece->size = got > 0 ? (size_t)got : 0;
        if (offset + size > piece->from + piece->size)
            return 0;
    }
    return piece->data + (offset - piece->from);
}

/* Virtual address -> position in the file. 0 = not in the file, or encrypted. */
static uint64_t file_offset(const image *file, uint64_t vaddr)
{
    for (int i = 0; i < file->phdr_count; i++) {
        const elf_phdr *ph = &file->phdrs[i];
        if (ph->type != PT_LOAD || vaddr < ph->vaddr || vaddr >= ph->vaddr + ph->filesz)
            continue;
        if (!file->segment_count)
            return ph->offset + (vaddr - ph->vaddr);
        for (int s = 0; s < file->segment_count; s++) {
            const uint64_t *entry = (const uint64_t *)(file->header + 0x20 + s * 0x20);
            int is_data = (entry[0] & 0x800) != 0, is_protected = (entry[0] & 0xA) != 0;
            if (is_data && !is_protected && (int)(entry[0] >> 20 & 0xFFF) == i)
                return entry[1] + (vaddr - ph->vaddr);
        }
    }
    return 0;
}

static int same_nid(const char *symbol, const char *nid)
{
    for (int i = 0; i < 11; i++)
        if (symbol[i] != nid[i])
            return 0;
    return symbol[11] == '#';
}

static void *find_original(const char *name)
{
    int modules[256];
    size_t count = 0;
    void *address = 0;
    if (sceKernelGetModuleList(modules, 256, &count))
        return 0;
    for (size_t i = 0; i < count && i < 256; i++)
        if (sceKernelDlsym(modules[i], name, &address) == 0 && address)
            return address;
    return 0;
}

/* The search by name does not see every library (libSceAgc, in Village): the address the game itself had
 * comes first. */
void *vr_find_original(const char *name)
{
    for (size_t h = 0; h < HOOKS; h++) {
        size_t c = 0;
        while (name[c] && name[c] == g_table[h].name[c])
            c++;
        if (name[c] == g_table[h].name[c] && *g_table[h].original)
            return *g_table[h].original;
    }
    return find_original(name);
}

static int patch(size_t place)
{
    size_t index = g_slots[place].hook;
    uint64_t *slot = g_slots[place].slot;
    uint64_t base = g_slots[place].base;
    void *original = (void *)*slot;
    if (original && original == g_table[index].hook)
        return 1;
    /* A pointer still inside the game = an import not resolved yet. */
    if (*slot >= base && *slot < base + g_slots[place].text_end)
        original = find_original(g_table[index].name);
    if (!original) {
        vr_log("hook %s: library not loaded yet\n", g_table[index].name);
        return 0;
    }
    if (!g_table[index].hook) {
        *g_table[index].original = original;
        return 1;
    }
    int result = sceKernelMprotect((void *)((uint64_t)slot & ~(PAGE - 1)), PAGE, 3);
    if (result) {
        vr_log("hook %s: no permission to write at %X (0x%x)\n", g_table[index].name,
               (uint64_t)slot, (uint32_t)result);
        return 0;
    }
    *g_table[index].original = original;
    __atomic_store_n(slot, (uint64_t)g_table[index].hook, __ATOMIC_RELEASE);
    return 1;
}

/* Some copies of a game were changed to run on an older system: the short jump through which the game calls a
 * function that system does not have goes to a piece of code that only answers with an error, or answers right
 * there, and no import pointer is ever read. For the functions replaced here, the jump goes back to what the
 * linker wrote. Before it is resolved, the pointer holds the address of the second instruction of its jump,
 * which pushes the number of the import: when that is still there, whatever is in front of it was put there by
 * someone else. */
static void straighten(const image *file, uint64_t base, uint64_t slot, uint32_t number, const char *name)
{
    enum { FIRST = 6, PUSH = 0x68 };
    uint64_t second = 0, code_at, slot_at = file_offset(file, slot);
    union {
        uint8_t bytes[16];
        uint64_t whole;
    } code;
    uint32_t pushed = 0;
    if (!slot_at || !read_at(file, slot_at, &second, 8) || second < FIRST || (second - FIRST) & 15)
        return;
    uint64_t jump = second - FIRST;
    code_at = file_offset(file, jump);
    int64_t distance = (int64_t)(slot - second);
    if (!code_at || !read_at(file, code_at, &code, sizeof(code)) || code.bytes[FIRST] != PUSH ||
        distance != (int32_t)distance)
        return;
    uint8_t right[FIRST] = {0xFF, 0x25};
    int same = 1;
    for (int i = 0; i < 4; i++) {
        right[2 + i] = (uint8_t)((uint64_t)distance >> 8 * i);
        pushed |= (uint32_t)code.bytes[FIRST + 1 + i] << 8 * i;
    }
    for (int i = 0; i < FIRST; i++) {
        same &= code.bytes[i] == right[i];
        code.bytes[i] = right[i];
    }
    if (same || pushed != number)
        return;
    void *page = (void *)((base + jump) & ~(PAGE - 1));
    int result = sceKernelMprotect(page, PAGE, 7);
    if (!result) {
        __atomic_store_n((uint64_t *)(base + jump), code.whole, __ATOMIC_RELEASE);
        sceKernelMprotect(page, PAGE, 5);
    }
    vr_log("hook %s: this copy of the game skips it, put back -> 0x%x\n", name, (uint32_t)result);
}

/* base = 0: the executable, whose address comes from its own header. */
static int install(const image *file, const char *path, uint64_t base)
{
    static window strings, symbols;
    static struct { uint64_t tag, value; } dynamic[1024];
    static struct { uint64_t offset, info, addend; } relocs[1024];
    uint64_t tags[24] = {0}, symbol_size = 0, text_end = 0;

    vr_zero(dynamic, sizeof(dynamic));
    strings.size = symbols.size = 0; /* of another file */

    for (int i = 0; i < file->phdr_count; i++) {
        const elf_phdr *ph = &file->phdrs[i];
        if (ph->type == PT_SCE_PROCPARAM && !base) {
            base = (uint64_t)sceKernelGetProcParam() - ph->vaddr;
        } else if (ph->type == PT_LOAD && (ph->flags & 1)) {
            text_end = ph->vaddr + ph->memsz;
        } else if (ph->type == PT_DYNAMIC) {
            uint64_t at = file_offset(file, ph->vaddr);
            if (!at || ph->filesz > sizeof(dynamic) || !read_at(file, at, dynamic, ph->filesz)) {
                vr_log("hooks: unreadable dynamic table at=%X size=%X\n", at, ph->filesz);
                return 0;
            }
        }
    }
    for (size_t i = 0; i < sizeof(dynamic) / sizeof(*dynamic) && dynamic[i].tag; i++) {
        if (dynamic[i].tag < 24)
            tags[dynamic[i].tag] = dynamic[i].value;
        else if (dynamic[i].tag == DT_SCE_SYMTABSZ)
            symbol_size = dynamic[i].value;
    }
    uint64_t strings_at = file_offset(file, tags[DT_STRTAB]);
    uint64_t symbols_at = file_offset(file, tags[DT_SYMTAB]);
    uint64_t relocs_at = file_offset(file, tags[DT_JMPREL]);
    if (!base || !symbol_size || !strings_at || !symbols_at || !relocs_at) {
        vr_log("hooks: unreadable tables base=%X str=%X sym=%X rel=%X\n", base, strings_at,
               symbols_at, relocs_at);
        return 0;
    }

    /* First what the game calls through a jump, then the addresses it keeps by themselves. */
    int found = 0, patched = 0, jumps = 1;
    uint64_t total = tags[DT_PLTRELSZ];
    for (uint64_t done = 0;;) {
        if (done >= total) {
            relocs_at = jumps && tags[DT_RELASZ] ? file_offset(file, tags[DT_RELA]) : 0;
            if (!relocs_at)
                break;
            jumps = 0;
            done = 0;
            total = tags[DT_RELASZ];
        }
        uint64_t left = total - done;
        size_t size = left < sizeof(relocs) ? left : sizeof(relocs);
        if (!read_at(file, relocs_at + done, relocs, size))
            break;
        done += size;
        for (size_t r = 0; r < size / sizeof(relocs[0]); r++) {
            uint64_t symbol = (relocs[r].info >> 32) * 24;
            if ((uint32_t)relocs[r].info != (jumps ? R_X86_64_JUMP_SLOT : R_X86_64_GLOB_DAT) ||
                symbol + 24 > symbol_size)
                continue;
            const uint32_t *name = look(file, &symbols, symbols_at + symbol, 24);
            if (!name || *name + 12ull > tags[DT_STRSZ])
                continue;
            const char *nid = look(file, &strings, strings_at + *name, 12);
            if (!nid)
                continue;
            for (size_t h = 0; h < HOOKS; h++)
                if (same_nid(nid, g_table[h].nid) &&
                    (!g_table[h].optional || vr_link_active())) {
                    if (g_slot_count == sizeof(g_slots) / sizeof(*g_slots))
                        break;
                    found++;
                    g_slots[g_slot_count].slot = (uint64_t *)(base + relocs[r].offset);
                    g_slots[g_slot_count].base = base;
                    g_slots[g_slot_count].text_end = text_end;
                    g_slots[g_slot_count].hook = h;
                    patched += patch(g_slot_count++);
                    if (g_table[h].hook && jumps)
                        straighten(file, base, relocs[r].offset,
                                   (uint32_t)((done - size) / sizeof(relocs[0]) + r), g_table[h].name);
                }
        }
    }
    vr_log("hooks: %s base=%X, %d of %d functions replaced\n", path, base, patched, found);
    return patched;
}

/* 0 = the file does not exist. */
static int install_file(const char *path, uint64_t base)
{
    static uint8_t header[0x2000] __attribute__((aligned(16)));

    image file = {.fd = sceKernelOpen(path, 0, 0), .header = header};
    if (file.fd < 0)
        return 0;
    long size = sceKernelPread(file.fd, header, sizeof(header), 0);
    uint32_t elf = 0;
    uint32_t magic = *(uint32_t *)header; /* a signed one has that of the PS5 or, in some copies, of the PS4 */
    if (size > 0x400 && (magic == 0xEEF51454 || magic == 0x1D3D154F)) {
        file.segment_count = *(uint16_t *)(header + 0x18);
        elf = 0x20 + (uint32_t)file.segment_count * 0x20;
    }
    if (size > 0x400 && elf + 0x40 < sizeof(header) &&
        *(uint32_t *)(header + elf) == 0x464C457F) {
        uint64_t phoff = *(uint64_t *)(header + elf + 0x20);
        file.phdr_count = *(uint16_t *)(header + elf + 0x38);
        file.phdrs = (const elf_phdr *)(header + elf + phoff);
        if (elf + phoff + (uint64_t)file.phdr_count * sizeof(elf_phdr) <= sizeof(header))
            install(&file, path, base);
        else
            vr_log("hooks: the header of %s is too large\n", path);
    } else {
        vr_log("hooks: %s is in an unknown format (%d bytes, 0x%x)\n", path, (int)size,
               *(uint32_t *)header);
    }
    sceKernelClose(file.fd);
    return 1;
}

typedef struct {
    uint64_t size;
    char name[256];
    struct {
        uint64_t address;
        uint32_t size;
        int32_t protection;
    } segments[4];
    uint32_t segment_count;
    uint8_t fingerprint[20];
} module_info;
_Static_assert(sizeof(module_info) == 0x160, "module_info");

/* Looks for a file in a folder and those inside it, nearest first. Games have many thousands of files: it stops
 * after LOOKED entries in the whole run. Returns 1 with the whole path. */
#define FOLDERS 96
#define PATH 192
#define LOOKED 8000
static int find_file(const char *root, const char *name, char *path)
{
    enum { NUMBER = 4, KIND = 6, NAME = 8, FOLDER = 4, REGULAR = 8 }; /* of an entry: number, size, kind, length, name */
    static char folders[FOLDERS][PATH], data[8192] __attribute__((aligned(8)));
    static int looked;
    int count = 1, found = 0;
    vr_text(folders[0], PATH, "%s", root);
    for (int f = 0; f < count && !found && looked < LOOKED; f++) {
        int fd = sceKernelOpen(folders[f], 0, 0), size;
        if (fd < 0)
            continue;
        while (!found && looked < LOOKED && (size = sceKernelGetdents(fd, data, sizeof(data))) > 0) {
            for (int at = 0, length; at + NAME < size && !found; at += length) {
                const char *entry = data + at, *here = entry + NAME;
                length = *(const uint16_t *)(entry + NUMBER);
                if (length <= NAME || at + length > size)
                    break;
                looked++;
                if (here[0] == '.')
                    continue;
                size_t same = 0;
                while (name[same] && here[same] == name[same])
                    same++;
                if (!name[same] && !here[same] && entry[KIND] != FOLDER) {
                    vr_text(path, PATH, "%s%s", folders[f], here);
                    found = 1;
                } else if (entry[KIND] != REGULAR && count < FOLDERS) {
                    vr_text(folders[count++], PATH, "%s%s/", folders[f], here);
                }
            }
        }
        sceKernelClose(fd);
    }
    return found;
}

/* The system only gives the name of the module, so look in the folders where engines keep them, and then in
 * all the others. */
static void install_plugins(void)
{
    static const char *const folders[] = {"/app0/Media/Plugins/", "/app0/Media/Modules/",
                                          "/app0/prx/", "/app0/"};
    static int seen[256];
    static size_t seen_count;
    int modules[256];
    size_t count = 0;
    int result = sceKernelGetModuleList(modules, 256, &count);
    if (result)
        vr_log("hooks: list of modules -> 0x%x\n", (uint32_t)result);
    for (size_t i = 0; !result && i < count && i < 256; i++) {
        size_t known = 0;
        while (known < seen_count && seen[known] != modules[i])
            known++;
        if (known < seen_count || seen_count == 256)
            continue;
        seen[seen_count++] = modules[i];

        static module_info info;
        vr_zero(&info, sizeof(info));
        info.size = sizeof(info);
        int error = sceKernelGetModuleInfo(modules[i], &info);
        size_t length = 0;
        while (length < sizeof(info.name) && info.name[length])
            length++;
        if (error || length < 5 || length >= 128 || !info.segments[0].address) {
            NOTE("module 0x%x gave no data -> 0x%x\n", (uint32_t)modules[i], (uint32_t)error);
            continue;
        }
        if (info.name[length - 4] != '.' || info.name[length - 3] != 'p')
            continue; /* .sprx is from the system; the executable is already done */
        for (size_t f = 0; f < sizeof(folders) / sizeof(*folders); f++) {
            char path[192];
            size_t at = 0;
            for (const char *c = folders[f]; *c; c++)
                path[at++] = *c;
            for (size_t c = 0; c <= length; c++)
                path[at++] = info.name[c];
            if (install_file(path, info.segments[0].address))
                goto next;
        }
        char path[PATH];
        if (!find_file("/app0/", info.name, path) || !install_file(path, info.segments[0].address))
            vr_log("hooks: no file for the module %s\n", info.name);
    next:;
    }
}

void vr_hooks_install(void)
{
    if (!install_file("/app0/eboot.bin", 0))
        vr_log("hooks: /app0/eboot.bin did not open\n");
    install_plugins();
}

/* The game loads libSceVrTracker2 after this library, and the loader of the system writes its pointer at
 * that moment. Called when all of them are in memory. */
void vr_hooks_finish(void)
{
    install_plugins();
    int patched = 0;
    for (size_t i = 0; i < g_slot_count; i++)
        patched += patch(i);
    vr_log("hooks: checked, %d of %d functions replaced\n", patched, (int)g_slot_count);
    __atomic_store_n(&g_late, (int)g_slot_count - patched, __ATOMIC_RELEASE);
}

/* Unity loads the libSceVrTracker2 only after opening the headset. */
static void patch_late(void)
{
    if (__atomic_load_n(&g_late, __ATOMIC_ACQUIRE) <= 0)
        return;
    int missing = 0;
    for (size_t i = 0; i < g_slot_count; i++) {
        size_t hook = g_slots[i].hook;
        if (g_table[hook].hook ? *g_slots[i].slot == (uint64_t)g_table[hook].hook : *g_table[hook].original != 0)
            continue;
        if (patch(i))
            vr_log("hook %s: installed after its library loaded\n", g_table[g_slots[i].hook].name);
        else
            missing++;
    }
    __atomic_store_n(&g_late, missing, __ATOMIC_RELEASE);
}

/* If the game unloads the library, no pointer may keep coming here. */
void vr_hooks_remove(void)
{
    /* First the thread, which could install a hook again. */
    if (__atomic_exchange_n(&g_thread_state, 2, __ATOMIC_ACQ_REL) == 1)
        scePthreadJoin(g_thread, 0);
    __atomic_store_n(&g_late, 0, __ATOMIC_RELEASE);
    for (size_t i = 0; i < g_slot_count; i++) {
        size_t hook = g_slots[i].hook;
        if (*g_slots[i].slot == (uint64_t)g_table[hook].hook)
            __atomic_store_n(g_slots[i].slot, (uint64_t)*g_table[hook].original, __ATOMIC_RELEASE);
    }
}
