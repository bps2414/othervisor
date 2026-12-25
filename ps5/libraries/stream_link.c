/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Connects libSceHmd2 to the streaming: reads config.ini, loads libOthervisorStream only when some part is
 * on, and passes the calls along. Without the file, nothing here changes the game. */
#include "stream_api.h"
#include "common.h"

int sceKernelOpen(const char *path, int flags, int mode);
int sceKernelClose(int fd);
long sceKernelRead(int fd, void *data, size_t size);
size_t sceKernelGetDirectMemorySize(void);
int sceKernelAvailableDirectMemorySize(int64_t start, int64_t end, size_t align, int64_t *physical, size_t *size);
int sceKernelGettimeofday(int64_t now[2]);
int sceKernelLoadStartModule(const char *path, size_t args, const void *argp, uint32_t flags,
                             void *option, int *result);
const char *sceKernelGetFsSandboxRandomWord(void);

#define HMD_HANDLE 0x0E010000

static stream_config g_config;
static int g_active;
static stream_api g_api = {.version = STREAM_API_VERSION, .config = &g_config};
static stream_image g_images[16];

/* ---- settings and loading ---- */

static long read_text(const char *path, char *out, size_t size)
{
    int fd = sceKernelOpen(path, 0, 0);
    if (fd < 0)
        return -1;
    long result = sceKernelRead(fd, out, size - 1);
    sceKernelClose(fd);
    while (result == (long)size - 1 && size > 1 && out[size - 2] != '\n')
        size--, result--; /* a file larger than the space: no half lines */
    out[result > 0 ? result : 0] = '\0';
    return result;
}

void vr_link_start(void)
{
    static char text[16384];
    char path[96];
    stream_config_defaults(&g_config);
    long size = read_text(STREAM_FOLDER "/config.ini", text, sizeof(text));
    if (size < 0)
        return;
    stream_config_text(&g_config, text, (size_t)size);
    vr_text(path, sizeof(path), STREAM_FOLDER "/profiles/%s.ini", vr_title());
    long profile = read_text(path, text, sizeof(text));
    if (profile > 0)
        stream_config_text(&g_config, text, (size_t)profile);
    stream_config_finish(&g_config);
    const stream_config *c = &g_config;
    g_active = c->record || c->video || c->head || c->hands || c->sound != SOUND_TV;
    vr_log("config.ini: record=%d video=%d head=%d controllers=%d audio=%d quality=%d app=%d "
           "profile=%d\n", c->record, c->video, c->head, c->hands, c->sound, c->quality, c->daemon,
           profile > 0);
    vr_log("  %dx%d at %d fps, %d kbit/s, conversion=%d codec=%d hz=%d center=%d adaptive=%d "
           "extra_memory=%d\n",
           c->width, c->height, c->fps, c->bitrate, c->gpu, c->codec, c->hz, c->center,
           c->adaptive, c->extra_memory);
    vr_log("  view=%d depth=%d follow=%d\n", c->view, c->depth, c->follow);
}

int vr_link_active(void)
{
    return g_active;
}

int vr_link_photos(void)
{
    return g_config.photos;
}

static int load(const char *folder, const char *name, size_t args, const void *argp)
{
    char path[160];
    int result = 0;
    vr_text(path, sizeof(path), "%s/%s", folder, name);
    int module = sceKernelLoadStartModule(path, args, argp, 0, 0, &result);
    vr_log("  %s: 0x%x\n", path, (uint32_t)module);
    return module;
}

void vr_link_load(void)
{
    static int done;
    if (!g_active || __atomic_exchange_n(&done, 1, __ATOMIC_ACQ_REL))
        return;
    char system[96];
    const char *word = sceKernelGetFsSandboxRandomWord();
    vr_text(system, sizeof(system), "/%s/common/lib", word ? word : "system");
    /* The two libOthervisorStream imports from: the game does not load them by itself. */
    static const char *const needed[] = {"libSceResourceArbitrator.sprx", "libSceVenc.sprx"};
    for (int i = 0; i < 2; i++)
        if (load(system, needed[i], 0, 0) < 0 &&
            load("/system/common/lib", needed[i], 0, 0) < 0) {
            vr_log("streaming off: a system library is missing\n");
            vr_text(system, sizeof(system), "Othervisor: %s?", needed[i]);
            vr_notice(system);
            return;
        }
    g_api.title = vr_title();
    g_api.find = vr_find_original;
    g_api.pace = vr_set_pace;
    stream_api *api = &g_api;
    if (load(system, "libOthervisorStream.sprx", sizeof(api), &api) < 0 &&
        load(STREAM_FOLDER, "libOthervisorStream.sprx", sizeof(api), &api) < 0)
        vr_log("streaming off: libOthervisorStream did not load\n");
    /* One notice for all the libraries, in no language: the game asked for the headset and everything is there. */
    vr_notice(__atomic_load_n(&g_api.stop, __ATOMIC_ACQUIRE) ? "Othervisor: OK" : "Othervisor: libOthervisorStream?");
}

void vr_link_stop(void)
{
    if (g_api.stop)
        g_api.stop();
}

/* ---- headset and picture ---- */

/* The service rewrites headsets.txt on each announcement: "ip id time name". */
static int seen_recently(void)
{
    char text[1024];
    int64_t now[2] = {0, 0};
    if (!g_config.daemon || read_text(STREAM_FOLDER "/headsets.txt", text, sizeof(text)) <= 0)
        return 0;
    sceKernelGettimeofday(now);
    for (const char *at = text; *at;) {
        uint64_t time = 0;
        int digits = 0;
        for (int field = 0; field < 2; at++)
            if (!*at || *at == '\n')
                break;
            else
                field += *at == ' ';
        while (*at >= '0' && *at <= '9') {
            uint64_t digit = (uint64_t)(*at++ - '0');
            time = time > (UINT64_MAX - digit) / 10 ? UINT64_MAX : time * 10 + digit;
            digits = 1;
        }
        if (digits && (now[0] <= 0 || time >= (uint64_t)now[0] || (uint64_t)now[0] - time <= 30))
            return 1;
        while (*at && *at++ != '\n')
            ;
    }
    return 0;
}

int vr_link_headset(void)
{
    static int present;
    static uint64_t checked;
    if (!g_active || !g_config.auto_detect)
        return 1;
    if (g_api.connected && g_api.connected())
        return present = 1;
    uint64_t now = vr_time_us();
    if (!checked || now - checked > 1000000) {
        checked = now;
        present = seen_recently();
    }
    return present;
}

/* Without "hz", the pace of the video: a game that draws more than we send (Village makes 67 a second when
 * asked for 120) would have pictures dropped here and there, and the movement would judder. */
uint32_t vr_link_period(uint32_t asked)
{
    uint32_t rate = !g_active ? 0 : g_config.hz ? (uint32_t)g_config.hz : g_config.video ? (uint32_t)g_config.fps : 0;
    if (!rate)
        return asked;
    uint32_t period = 1000000u / (rate < 60 ? 60 : rate);
    return g_config.hz || period > asked ? period : asked;
}

/* 1 = seen before painting its picture to the corners (watch_corners in stream_main.c). */
static int paints_all(void)
{
    char path[96], text[4];
    vr_text(path, sizeof(path), STREAM_PAINTS, vr_title());
    return read_text(path, text, sizeof(text)) > 0 && *text == '1';
}

/* The service writes in view.txt what the last headset shows: "outer nose up down", in thousandths. Read once:
 * a game asks when it starts and does not expect another answer. Never more than a PS VR2 shows, and the same
 * up and down, as there: a game may count on both. */
void vr_link_view(float tangents[4])
{
    static float wanted[4];
    static int state; /* 1 = read, 2 = and there is something */
    if (!g_active || !g_config.video || g_config.view != 2)
        return;
    if (!state) {
        char text[64];
        int values[4] = {0}, count = 0;
        state = 1;
        if (!paints_all()) {
            vr_log("  view of a PS VR2: the game was not seen painting to the corners yet\n");
            return;
        }
        if (read_text(STREAM_FOLDER "/view.txt", text, sizeof(text)) > 0)
            for (const char *at = text; count < 4 && *at >= '0' && *at <= '9'; count++) {
                while (*at >= '0' && *at <= '9' && values[count] < 100000)
                    values[count] = values[count] * 10 + *at++ - '0';
                at += *at == ' ';
            }
        if (count == 4 && values[2] < values[3])
            values[2] = values[3];
        values[3] = values[2];
        state = count == 4 ? 2 : 1;
        for (int i = 0; i < 4 && state == 2; i++) {
            wanted[i] = (float)values[i] / 1000.0f;
            if (values[i] < 500)
                state = 1; /* not a headset anybody made */
        }
        vr_log("  view of the headset: %d %d %d %d (thousandths)%s\n", values[0], values[1], values[2],
               values[3], state == 2 ? "" : ", not used");
    }
    for (int i = 0; i < 4 && state == 2; i++)
        if (wanted[i] < tangents[i])
            tangents[i] = wanted[i];
}

void vr_link_image(int index, uint64_t base, uint32_t width, uint32_t height, uint32_t slices,
                   const uint32_t *words)
{
    if (index < 0 || index >= 16)
        return;
    g_images[index] = (stream_image){.base = base, .width = width, .height = height,
                                     .columns = (width + 127) / 128,
                                     .rows = (height + 127) / 128, .slices = slices,
                                     .words = {words[0], words[1], words[2], words[3]}};
    for (int i = 0; i < LAYER_WORDS; i++)
        g_images[index].layer[i] = words[i - 1];
}

void vr_link_flip(void *dcb, int index, int64_t flip_arg)
{
    if (g_api.flip && index >= 0 && index < 16 && g_images[index].base)
        g_api.flip(dcb, &g_images[index], flip_arg);
}

int vr_link_tv(void *dcb, int index, int64_t flip_arg, uint64_t target, uint32_t width)
{
    if (!g_api.tv || index < 0 || index >= 16 || !g_images[index].base)
        return 0;
    return g_api.tv(dcb, &g_images[index], flip_arg, target, width);
}

uint64_t vr_link_tv_images(uint32_t *width)
{
    return g_api.tv_images ? g_api.tv_images(width) : 0;
}

void *vr_link_video_out(int function)
{
    return g_api.video_out ? g_api.video_out[function] : 0;
}

/* After vr_link_image of the same index. */
void vr_link_overs(int index, const layer_over over[OVERS])
{
    for (int i = 0; index >= 0 && index < 16 && i < OVERS; i++)
        g_images[index].over[i] = over[i];
}

void vr_link_layer(uint32_t index, int64_t flip_arg, const void *layer, uint32_t count)
{
    if (g_api.layer)
        g_api.layer(index, flip_arg, layer, count);
}

/* Some games take all the memory when they start and leave a counted piece for the headset, from which everything
 * asked in its name comes, and close when it ends. How much is left tells them from the others, which give it from
 * memory of their own (then nothing, or next to nothing, is left) or have plenty. */
#define TIGHT_FROM ((size_t)32 << 20)
#define TIGHT_TO ((size_t)512 << 20)
int vr_link_tight(const char *what)
{
    int64_t where = 0;
    size_t left = 0;
    int result = sceKernelAvailableDirectMemorySize(0, (int64_t)sceKernelGetDirectMemorySize(), 0x10000, &where, &left);
    int tight = !result && left >= TIGHT_FROM && left < TIGHT_TO;
    vr_log("  %s: the system has %u MB left (0x%x)%s\n", what, (uint32_t)(left >> 20), (uint32_t)result,
           tight ? ", asking for little" : "");
    return tight;
}

size_t vr_link_extra_memory(void)
{
    if (g_active && g_config.video && vr_link_tight("picture memory")) {
        g_config.extra_memory = 0; /* and what needs it */
        g_config.depth = 8;
        if (g_config.width > 2560)
            g_config.width = 2560, g_config.height = 1440;
    }
    return g_active && (g_config.record || g_config.video) ? (size_t)g_config.extra_memory << 20 : 0;
}

void vr_link_lend(void *address, size_t size)
{
    if (g_api.lend)
        g_api.lend(address, size);
}

void vr_link_give_back(void)
{
    if (g_api.give_back)
        g_api.give_back();
}

void vr_link_quiet(void)
{
    if (g_api.quiet)
        g_api.quiet();
}

void vr_link_left(void)
{
    if (g_api.left)
        g_api.left();
}

void vr_link_layers(const void *list, int registered)
{
    if (g_api.layers)
        g_api.layers(list, registered);
}

int vr_link_marked(void)
{
    return g_api.marked && g_api.marked();
}

/* ---- head, hands and vibration ---- */

static uint32_t take_system(void *field)
{
    uint32_t system;
    __builtin_memcpy(&system, field, 4);
    __builtin_memset(field, 0, 4);
    return system;
}

int vr_link_tracker(int hand, const int32_t *param, uint8_t *result)
{
    int device = hand == 1 ? 1 : hand == 0 ? 2 : 0;
    uint32_t system = take_system(result + TRACKER_SYSTEM_RESULT);
    if (!g_api.tracker || !param || (hand < 0 && param[1] != HMD_HANDLE))
        return 0;
    return g_api.tracker(device, system, result);
}

int vr_link_hand(int hand, stream_hand *out)
{
    return g_api.hand && g_api.hand(hand, out);
}

/* The sticks of the DualSense, 0 to 255 with 128 in the middle. */
void vr_link_sticks(uint8_t stick[4])
{
    for (int i = 0; i < 4; i += 2) {
        float x = (float)(stick[i] - 128) / 127.0f, y = (float)(stick[i + 1] - 128) / 127.0f;
        stream_dead_zone(&x, &y, g_config.stick_dead);
        for (int j = 0; j < 2; j++) {
            float at = 128.5f + (j ? y : x) * 127.0f;
            stick[i + j] = at <= 0.0f ? 0 : at >= 255.0f ? 255 : (uint8_t)at;
        }
    }
}

int vr_link_rumble(int hand, const uint8_t motors[2])
{
    if (!g_api.rumble || !g_config.hands || !g_api.connected() || !motors)
        return 0;
    g_api.rumble(hand, motors[0] > motors[1] ? motors[0] : motors[1]);
    return 1;
}

int (*orig_sceVrTracker2LocateCoordinateSystem)(uint32_t, float *);
int hook_sceVrTracker2LocateCoordinateSystem(uint32_t system, float *pose)
{
    int result = orig_sceVrTracker2LocateCoordinateSystem(system, pose);
    if (result)
        return result;
    uint32_t current = take_system((uint8_t *)pose + TRACKER_SYSTEM_LOCATE);
    if (g_api.locate)
        g_api.locate(system, current, pose);
    return result;
}

/* ---- audio: libSceAudioOut2 ----
 * Each port gets a pointer to the samples (attribute 0) and the context advances one grain at a time. Each port
 * is mixed when it gets them, and the mix goes out on the advance, when all ports of the grain have been filled. */

enum { PORT_VIBRATION = 6, PORT_OBJECT = 0x100 };
#define PORTS 256
#define CONTEXTS 8
#define MAX_GRAIN 2048
#define MIDDLE 0.707f /* of one channel, to each ear */

/* 0 is a valid handle (the main port and context of Village): used tells whether it counts. */
enum { FREE, FILLING, USED };
static struct {
    int used;
    uint64_t handle, context;
    uint32_t type, channels;
    const float *samples;
    float gain[8];
    float left, right; /* where a port of one channel sounds */
    int fresh, stale, fills; /* mixed in this grain; grains since then; times, up to 2 */
} g_ports[PORTS];
static struct {
    int used;
    uint64_t handle;
    uint32_t grain;
    int busy, filling; /* which of the two is being filled: the other one is going out */
    float mixed[2][MAX_GRAIN * 2];
} g_contexts[CONTEXTS];
static const float g_silence[MAX_GRAIN * 8];

static int context_index(uint64_t context)
{
    for (int i = 0; i < CONTEXTS; i++)
        if (__atomic_load_n(&g_contexts[i].used, __ATOMIC_ACQUIRE) && g_contexts[i].handle == context)
            return i;
    return -1;
}

static int port_index(uint64_t port)
{
    for (int i = 0; i < PORTS; i++)
        if (__atomic_load_n(&g_ports[i].used, __ATOMIC_ACQUIRE) == USED && g_ports[i].handle == port)
            return i;
    return -1;
}

int (*orig_sceAudioOut2ContextCreate)(const uint32_t *, void *, uint64_t, uint64_t *);
int hook_sceAudioOut2ContextCreate(const uint32_t *param, void *memory, uint64_t size,
                                   uint64_t *context)
{
    int result = orig_sceAudioOut2ContextCreate(param, memory, size, context);
    if (result || !param || !context)
        return result;
    vr_log("  sound: context %X, %u samples at a time\n", *context, param[4]);
    for (int i = 0; i < CONTEXTS; i++)
        if (!g_contexts[i].used || g_contexts[i].handle == *context) {
            g_contexts[i].grain = param[4];
            g_contexts[i].handle = *context;
            __atomic_store_n(&g_contexts[i].used, 1, __ATOMIC_RELEASE);
            break;
        }
    return result;
}

/* Its ports go with it, asked for or not. */
int (*orig_sceAudioOut2ContextDestroy)(uint64_t);
int hook_sceAudioOut2ContextDestroy(uint64_t context)
{
    for (int i = 0; i < PORTS; i++)
        if (__atomic_load_n(&g_ports[i].used, __ATOMIC_ACQUIRE) == USED && g_ports[i].context == context)
            __atomic_store_n(&g_ports[i].used, FREE, __ATOMIC_RELEASE);
    for (int i = 0; i < CONTEXTS; i++)
        if (g_contexts[i].used && g_contexts[i].handle == context)
            __atomic_store_n(&g_contexts[i].used, 0, __ATOMIC_RELEASE);
    return orig_sceAudioOut2ContextDestroy(context);
}

int (*orig_sceAudioOut2PortCreate)(uint64_t, const uint32_t *, uint64_t *);
int hook_sceAudioOut2PortCreate(uint64_t context, const uint32_t *param, uint64_t *port)
{
    int result = orig_sceAudioOut2PortCreate(context, param, port);
    if (result || !param || !port)
        return result;
    uint32_t type = param[0] & 0xFFFF, format = param[1], channels = format >> 8 & 15;
    static uint32_t logged;
    if (vr_should_log(&logged))
        vr_log("  sound: port %X type=0x%x format=0x%x rate=%u options=0x%x\n", *port, type, format,
               param[2], param[3]);
    if ((format & 15) || !channels || channels > 8 || param[2] != 48000)
        return result; /* only float samples at 48 kHz */
    int before = port_index(*port); /* one that left without notice had this handle */
    if (before >= 0)
        __atomic_store_n(&g_ports[before].used, FREE, __ATOMIC_RELEASE);
    for (int i = 0; i < PORTS; i++) {
        int empty = FREE;
        if (!__atomic_compare_exchange_n(&g_ports[i].used, &empty, FILLING, 0, __ATOMIC_ACQ_REL,
                                         __ATOMIC_ACQUIRE))
            continue;
        g_ports[i].context = context;
        g_ports[i].type = type;
        g_ports[i].channels = channels;
        g_ports[i].samples = 0;
        g_ports[i].fresh = g_ports[i].stale = g_ports[i].fills = 0;
        g_ports[i].left = g_ports[i].right = MIDDLE;
        for (int c = 0; c < 8; c++)
            g_ports[i].gain[c] = 1.0f;
        g_ports[i].handle = *port;
        __atomic_store_n(&g_ports[i].used, USED, __ATOMIC_RELEASE);
        break;
    }
    return result;
}

int (*orig_sceAudioOut2PortDestroy)(uint64_t);
int hook_sceAudioOut2PortDestroy(uint64_t port)
{
    int index = port_index(port);
    if (index >= 0)
        __atomic_store_n(&g_ports[index].used, FREE, __ATOMIC_RELEASE);
    return orig_sceAudioOut2PortDestroy(port);
}

/* What else a port of one channel may say about itself. A sound that comes from everywhere (ambisonics, up to
 * 36 channels) has one port for each channel: the first holds all of it and the others only tell the directions
 * apart, some of them upside down. Added up as if they were sounds, they cancel out what comes from some sides. */
enum { SOUND_POSITION = 3, SOUND_EAR = 5, SOUND_FIELD = 8 };
enum { FIELD_ALL = 64, FIELD_LEFT = 65 }; /* the second channel: + on the left, - on the right */
#define FIELD_SIDES 0.45f

static float root(float value)
{
    return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(value)));
}

static void place_sound(uint32_t id, const void *value, uint64_t size, float *left, float *right)
{
    if (id == SOUND_FIELD && size == 4) {
        uint32_t channel = *(const uint32_t *)value;
        *left = channel == FIELD_ALL ? MIDDLE : channel == FIELD_LEFT ? FIELD_SIDES : 0;
        *right = channel == FIELD_LEFT ? -*left : *left;
    } else if (id == SOUND_EAR && size == 4) {
        uint32_t ear = *(const uint32_t *)value;
        *left = ear == 1 ? 1 : ear == 2 ? 0 : MIDDLE;
        *right = ear == 2 ? 1 : ear == 1 ? 0 : MIDDLE;
    } else if (id == SOUND_POSITION && size == 12) {
        const float *at = value; /* x to the right */
        float far = root(at[0] * at[0] + at[1] * at[1] + at[2] * at[2]);
        float side = far > 0.0001f && far < 1e9f ? at[0] / far * 0.8f : 0; /* never in one ear only */
        *left = root((1 - side) / 2);
        *right = root((1 + side) / 2);
    }
}

/* L R C LFE Ls Rs Lb Rb -> two channels */
static const float g_left[8] = {1, 0, 0.707f, 0.5f, 0.707f, 0, 0.707f, 0};
static const float g_right[8] = {0, 1, 0.707f, 0.5f, 0, 0.707f, 0, 0.707f};

static void mix_one(float *out, const float *in, uint32_t frames, float left, float right)
{
    for (uint32_t i = 0; i < frames; i++) {
        out[i * 2] += in[i] * left;
        out[i * 2 + 1] += in[i] * right;
    }
}

static void mix(float *out, const float *in, uint32_t frames, uint32_t channels,
                const float *gain)
{
    float left[8], right[8];
    for (uint32_t c = 0; c < channels; c++) {
        left[c] = (channels == 1 ? MIDDLE : g_left[c]) * gain[c];
        right[c] = (channels == 1 ? MIDDLE : g_right[c]) * gain[c];
    }
    for (uint32_t i = 0; i < frames; i++, in += channels)
        for (uint32_t c = 0; c < channels; c++) {
            out[i * 2] += in[c] * left[c];
            out[i * 2 + 1] += in[c] * right[c];
        }
}

/* Vibration that comes as sound, one channel per hand: the peak of some 16 ms counts. */
static void feel(const float *in, uint32_t frames, uint32_t channels)
{
    static float peak[2];
    static uint32_t total;
    static uint8_t last[2];
    for (uint32_t i = 0; i < frames; i++)
        for (uint32_t c = 0; c < 2; c++) {
            float v = in[i * channels + (c < channels ? c : 0)];
            v = v < 0 ? -v : v;
            if (v > peak[c])
                peak[c] = v;
        }
    total += frames;
    if (total < 768)
        return;
    total = 0;
    for (int hand = 0; hand < 2; hand++) {
        uint8_t strength = peak[hand] >= 1 ? 255 : (uint8_t)(peak[hand] * 255);
        if (strength > 2 || last[hand] > 2)
            g_api.rumble(hand, strength);
        last[hand] = strength;
        peak[hand] = 0;
    }
}

/* One at a time in the sound of a context. The threads of the game never wait long: 0 = lose this grain. */
static int take_context(int c)
{
    for (int tries = 0; __atomic_exchange_n(&g_contexts[c].busy, 1, __ATOMIC_ACQUIRE); tries++) {
        if (tries >= 1000)
            return 0;
        __builtin_ia32_pause();
    }
    return 1;
}

static void leave_context(int c)
{
    __atomic_store_n(&g_contexts[c].busy, 0, __ATOMIC_RELEASE);
}

/* Adds what a port has to the grain its context is filling. */
static void add_port(int i, float *out, uint32_t grain)
{
    if (g_ports[i].type == PORT_VIBRATION) {
        if (g_config.hands)
            feel(g_ports[i].samples, grain, g_ports[i].channels);
    } else if (g_ports[i].channels == 1) {
        mix_one(out, g_ports[i].samples, grain, g_ports[i].left * g_ports[i].gain[0], g_ports[i].right * g_ports[i].gain[0]);
    } else {
        mix(out, g_ports[i].samples, grain, g_ports[i].channels, g_ports[i].gain);
    }
}

/* The system copies the samples when the port says where they are, and Village cleans them right after: on the
 * advance there is only silence there. A gain or a place told in a later call counts from the next grain on. */
static void hear_port(int i)
{
    int c = context_index(g_ports[i].context);
    if (c < 0 || !g_contexts[c].grain || g_contexts[c].grain > MAX_GRAIN || !g_api.connected || !g_api.connected() ||
        !take_context(c))
        return;
    /* Told twice in the same grain: the first one stays. */
    if (!__atomic_exchange_n(&g_ports[i].fresh, 1, __ATOMIC_ACQ_REL))
        add_port(i, g_contexts[c].mixed[g_contexts[c].filling], g_contexts[c].grain);
    leave_context(c);
}

int (*orig_sceAudioOut2PortSetAttributes)(uint64_t, const audio_attribute *, uint32_t);
int hook_sceAudioOut2PortSetAttributes(uint64_t port, const audio_attribute *attributes,
                                       uint32_t count)
{
    audio_attribute copy[16];
    const void *silence = g_silence;
    int index = port_index(port);
    if (index < 0 || !attributes)
        return orig_sceAudioOut2PortSetAttributes(port, attributes, count);
    int mute = 0, filled = 0;
    for (uint32_t i = 0; i < count; i++) {
        const audio_attribute *a = &attributes[i];
        if (count <= 16)
            copy[i] = *a;
        /* Where the samples are. The size is the one of that pointer or, in the main port of Village, the one of
         * the samples: the system does not mind. */
        if (a->id == 0 && a->value && a->size >= 8) {
            g_ports[index].samples = *(const float *const *)a->value;
            filled = g_ports[index].samples != 0;
            if (count <= 16 && g_config.sound == SOUND_HEADSET && g_api.connected &&
                g_api.connected() && g_ports[index].type != PORT_VIBRATION) {
                copy[i].value = &silence;
                mute = 1;
            }
        } else if (a->id == 1 && a->value) {
            for (uint32_t c = 0; c < 8 && c < a->size / 4; c++)
                g_ports[index].gain[c] = ((const float *)a->value)[c];
        } else if (a->value && g_ports[index].channels == 1) {
            place_sound(a->id, a->value, a->size, &g_ports[index].left, &g_ports[index].right);
        }
    }
    if (filled) /* after its gain and its place, wherever they are in the list */
        hear_port(index);
    return orig_sceAudioOut2PortSetAttributes(port, mute ? copy : attributes, count);
}

int (*orig_sceAudioOut2ContextAdvance)(uint64_t);
int hook_sceAudioOut2ContextAdvance(uint64_t context)
{
    int c = context_index(context);
    uint32_t grain = c < 0 ? 0 : g_contexts[c].grain;
    if (!grain || grain > MAX_GRAIN || !take_context(c))
        return orig_sceAudioOut2ContextAdvance(context);
    int on = g_api.connected && g_api.connected(), sounds = 0;
    float *out = g_contexts[c].mixed[g_contexts[c].filling];
    for (int i = 0; i < PORTS; i++) {
        if (__atomic_load_n(&g_ports[i].used, __ATOMIC_ACQUIRE) != USED ||
            g_ports[i].context != context || !g_ports[i].samples)
            continue;
        int is_object = (g_ports[i].type & PORT_OBJECT) != 0;
        int fresh = __atomic_exchange_n(&g_ports[i].fresh, 0, __ATOMIC_ACQ_REL);
        sounds |= g_ports[i].type != PORT_VIBRATION && (fresh || !is_object);
        g_ports[i].stale = fresh ? 0 : g_ports[i].stale + 1;
        g_ports[i].fills += fresh && g_ports[i].fills < 2;
        /* An object nobody filled in this grain is over. The others may be filled on another thread, a little early
         * or late, or once for all. One that was being filled and stopped is silent: its last grain would buzz. */
        if (on && !fresh && !is_object && (g_ports[i].stale <= 2 || g_ports[i].fills <= 1))
            add_port(i, out, grain);
    }
    g_contexts[c].filling = !g_contexts[c].filling;
    vr_zero(g_contexts[c].mixed[g_contexts[c].filling], grain * 8);
    leave_context(c);
    if (on && g_config.sound != SOUND_TV && sounds)
        g_api.sound((uint32_t)c, out, grain);
    return orig_sceAudioOut2ContextAdvance(context);
}

/* ---- audio: libSceAudioOut ---- */

enum { OUT_MAIN, OUT_MUSIC };
#define OUTPUTS 16
static struct {
    int handle; /* + 1, so that 0 is free */
    uint32_t type, frames, format;
} g_outputs[OUTPUTS];

int (*orig_sceAudioOutOpen)(int, int, int, uint32_t, uint32_t, uint32_t);
int hook_sceAudioOutOpen(int user, int type, int index, uint32_t frames, uint32_t rate,
                         uint32_t format)
{
    int handle = orig_sceAudioOutOpen(user, type, index, frames, rate, format);
    vr_log("  sound: output 0x%x type=%d samples=%u rate=%u format=0x%x\n", (uint32_t)handle, type,
           frames, rate, format);
    if (handle < 0 || (type != OUT_MAIN && type != OUT_MUSIC) || rate != 48000 ||
        frames > MAX_GRAIN || (format & 0xFF) > 7)
        return handle;
    int slot = 0;
    while (slot < OUTPUTS - 1 && g_outputs[slot].handle && g_outputs[slot].handle != handle + 1)
        slot++;
    g_outputs[slot].type = (uint32_t)type;
    g_outputs[slot].frames = frames;
    g_outputs[slot].format = format & 0xFF;
    g_outputs[slot].handle = handle + 1;
    return handle;
}

/* Adds one output; returns how many samples it has, 0 when it is not wanted. */
static uint32_t mix_output(float *out, int handle, const void *samples)
{
    static const uint8_t channels[8] = {1, 2, 8, 1, 2, 8, 8, 8};
    static const float unity[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    static float converted[MAX_GRAIN * 8];
    for (int i = 0; i < OUTPUTS; i++) {
        if (g_outputs[i].handle != handle + 1)
            continue;
        uint32_t format = g_outputs[i].format, frames = g_outputs[i].frames;
        if (!samples)
            return 0;
        if (format <= 2 || format == 6) {
            for (uint32_t s = 0; s < frames * channels[format]; s++)
                converted[s] = (float)((const int16_t *)samples)[s] / 32768.0f;
            samples = converted;
        }
        mix(out, samples, frames, channels[format], unity);
        return frames;
    }
    return 0;
}

static int muted(uint32_t frames)
{
    return frames && g_config.sound == SOUND_HEADSET;
}

int (*orig_sceAudioOutOutput)(int, const void *);
int hook_sceAudioOutOutput(int handle, const void *samples)
{
    static float out[MAX_GRAIN * 2];
    if (g_config.sound == SOUND_TV || !g_api.connected || !g_api.connected())
        return orig_sceAudioOutOutput(handle, samples);
    /* Music in a separate call would come on another thread, out of step: only the main one. */
    int main_output = 0;
    for (int i = 0; i < OUTPUTS; i++)
        main_output |= g_outputs[i].handle == handle + 1 && g_outputs[i].type == OUT_MAIN;
    if (!main_output)
        return orig_sceAudioOutOutput(handle, samples);
    vr_zero(out, sizeof(out));
    uint32_t frames = mix_output(out, handle, samples);
    if (frames)
        g_api.sound(CONTEXTS, out, frames);
    return orig_sceAudioOutOutput(handle, muted(frames) ? g_silence : samples);
}

int (*orig_sceAudioOutOutputs)(const audio_output *, uint32_t);
int hook_sceAudioOutOutputs(const audio_output *outputs, uint32_t count)
{
    static float out[MAX_GRAIN * 2];
    audio_output copy[OUTPUTS];
    if (g_config.sound == SOUND_TV || !g_api.connected || !g_api.connected() || !outputs ||
        count > OUTPUTS)
        return orig_sceAudioOutOutputs(outputs, count);
    uint32_t longest = 0;
    vr_zero(out, sizeof(out));
    for (uint32_t i = 0; i < count; i++) {
        uint32_t frames = mix_output(out, outputs[i].handle, outputs[i].samples);
        copy[i] = outputs[i];
        if (muted(frames))
            copy[i].samples = g_silence;
        longest = frames > longest ? frames : longest;
    }
    if (longest)
        g_api.sound(CONTEXTS, out, longest);
    return orig_sceAudioOutOutputs(copy, count);
}
