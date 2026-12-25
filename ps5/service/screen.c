/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Three threads: the network (libraries/stream_net.c, the same code that runs inside the games), the capture,
 * and the virtual controller, which takes long to appear and cannot hold the picture back. */
#include "screen.h"

#include "../libraries/stream.h"
#include "capture/gv_avcap_api.h"
#include "controller.h"
#include "settings.h"

#include <stdio.h>
#include <stdlib.h>

#define GAME_US 2000000u  /* no notice from the game for longer than this: it is not in VR */
#define HUB_US 1000000u
#define PAD_US 500000u    /* nothing new: let go of everything */
#define PAGE_US 5000000u
#define LEAVE_US 30000000u /* the virtual controller stays a little after the headset leaves */

static stream_config g_config;
static stream_api g_shared = {.version = STREAM_API_VERSION, .config = &g_config, .title = "PS5"};
stream_api *g_api = &g_shared;

static uint64_t g_game_seen, g_page_seen;
static uint64_t g_game_linked; /* the headset is in the session of the game */
static uint64_t g_hub_seen, g_screen_asked; /* any notice from the app; one that asks for the screen */
static uint32_t g_hub_buttons, g_hub_sequence;
static int g_reload = 1, g_stopping;
static int g_screen_on, g_screen_height = 1440;

static int g_capturing, g_capture_done, g_open_result;
static uint32_t g_width, g_height;
static uint32_t g_fps, g_age_us, g_failures;
static void *g_capture_thread, *g_pad_thread;
static int g_capture_joinable, g_pad_joinable;

static uint64_t g_pad_seen;
static avr_pad g_pad;
static int g_pad_lock, g_pad_ready, g_pad_done;

static int recent(const uint64_t *when, uint64_t limit)
{
    uint64_t at = __atomic_load_n(when, __ATOMIC_ACQUIRE);
    return at && (int64_t)(vr_time_us() - at) < (int64_t)limit;
}

/* ---- what the other modules ask for ---- */

int net_may_call(void)
{
    return __atomic_load_n(&g_screen_on, __ATOMIC_RELAXED) &&
           (!recent(&g_game_seen, GAME_US) || recent(&g_screen_asked, HUB_US));
}

uint32_t stream_fps(void)
{
    return 60;
}

void venc_size(uint32_t *width, uint32_t *height, uint32_t *codec)
{
    uint32_t w, h;
    int sh = __atomic_load_n(&g_screen_height, __ATOMIC_RELAXED);
    gv_avcap_res_size(sh <= 720 ? 3 : sh <= 1080 ? 4 : sh <= 1440 ? 5 : 6, &w, &h);
    uint32_t cw = __atomic_load_n(&g_width, __ATOMIC_RELAXED);
    uint32_t ch = __atomic_load_n(&g_height, __ATOMIC_RELAXED);
    *width = cw ? cw : w;
    *height = ch ? ch : h;
    *codec = CODEC_H264;
}

void stream_mark(void) {} /* only the numbers: the picture is of the PS5 */

size_t stream_status(char *out, size_t size)
{
    return vr_text(out, size, "fps=%u\nwidth=%u\nheight=%u\n",
                   __atomic_load_n(&g_fps, __ATOMIC_RELAXED),
                   __atomic_load_n(&g_width, __ATOMIC_RELAXED),
                   __atomic_load_n(&g_height, __ATOMIC_RELAXED));
}

void pose_receive(const avr_state *state, uint64_t now)
{
    (void)state, (void)now;
}
void pose_forget(void) {}
void pad_receive(const avr_state *state, uint64_t now)
{
    (void)state, (void)now;
}

static void lock_pad(void)
{
    while (__atomic_exchange_n(&g_pad_lock, 1, __ATOMIC_ACQUIRE))
        sceKernelUsleep(50);
}

static void unlock_pad(void)
{
    __atomic_store_n(&g_pad_lock, 0, __ATOMIC_RELEASE);
}

void pad_direct(const avr_pad *pad)
{
    lock_pad();
    if (!recent(&g_pad_seen, PAD_US) || (int32_t)(pad->sequence - g_pad.sequence) > 0)
        g_pad = *pad;
    unlock_pad();
    __atomic_store_n(&g_pad_seen, vr_time_us(), __ATOMIC_RELEASE);
}

void pad_forget(void)
{
    __atomic_store_n(&g_pad_seen, 0, __ATOMIC_RELEASE);
}

/* ---- messages at the port of the service ---- */

void screen_game(const avr_game *game)
{
    uint64_t now = vr_time_us();
    __atomic_store_n(&g_game_seen, game->vr ? now : 0, __ATOMIC_RELEASE);
    if (game->linked)
        __atomic_store_n(&g_game_linked, now, __ATOMIC_RELEASE);
}

/* Only a headset already in the paired list sends buttons or asks for the network test. */
static int paired_device(uint64_t device)
{
    char text[4096];
    if (!device || os_read_file(STREAM_FOLDER "/paired.txt", text, sizeof(text)) <= 0)
        return 0;
    for (char *at = text; *at;) {
        char *end;
        if (strtoull(at, &end, 16) == device && end != at &&
            (*end == ' ' || *end == '\n' || *end == '\r' || *end == '\0'))
            return 1;
        while (*at && *at++ != '\n')
            ;
    }
    return 0;
}

void screen_hub(const avr_hub *hub)
{
    if (!paired_device(hub->device))
        return;
    if (recent(&g_hub_seen, HUB_US) && (int32_t)(hub->sequence - g_hub_sequence) <= 0)
        return;
    g_hub_sequence = hub->sequence;
    uint64_t now = vr_time_us();
    __atomic_store_n(&g_hub_buttons, hub->buttons, __ATOMIC_RELAXED);
    __atomic_store_n(&g_hub_seen, now, __ATOMIC_RELEASE);
    __atomic_store_n(&g_screen_asked, hub->screen ? now : 0, __ATOMIC_RELEASE);
}

typedef struct {
    uint32_t address, id, kbits, milliseconds;
} probe_job;

static probe_job g_probe;
static int g_probing;
static void *g_probe_thread;
static int g_probe_joinable;

static void *probe_thread(void *arg)
{
    static avr_probe packet;
    probe_job job = g_probe;
    (void)arg;
    int fd = socket(2, 2, 0);
    if (fd >= 0) {
        uint32_t count = (uint32_t)((uint64_t)job.kbits * job.milliseconds / 8 / AVR_PROBE_SIZE);
        os_address to = {OS_INET_SIZE, OS_INET,
                         (uint16_t)(AVR_PORT_HEADSET << 8 | AVR_PORT_HEADSET >> 8), job.address, {0}};
        packet.header = (avr_header){AVR_MAGIC, AVR_VERSION, AVR_PROBE, sizeof(packet), 0};
        packet.id = job.id;
        packet.count = count;
        uint64_t start = vr_time_us();
        uint64_t limit_us = (uint64_t)job.milliseconds * 2000ull + 2000000ull;
        uint32_t errors = 0;
        /* Like the real video: one burst per picture, 60 a second. */
        for (uint32_t i = 0; i < count && !__atomic_load_n(&g_stopping, __ATOMIC_ACQUIRE);) {
            uint64_t elapsed = vr_time_us() - start;
            if (elapsed > limit_us)
                break;
            uint64_t due = elapsed / 16667 + 1;
            uint64_t target = (uint64_t)count * due * 16667 / ((uint64_t)job.milliseconds * 1000ull);
            uint32_t until = target >= count ? count : (uint32_t)target;
            for (uint32_t burst = 0; i < until && i < count && !__atomic_load_n(&g_stopping, __ATOMIC_ACQUIRE);
                 i++, burst++) {
                packet.index = i;
                packet.sent = vr_time_us();
                if (sendto(fd, &packet, sizeof(packet), OS_NO_WAIT, &to, sizeof(to)) < 0) {
                    if (++errors >= 32)
                        break;
                } else {
                    errors = 0;
                }
                if (burst % 12 == 11)
                    sceKernelUsleep(200);
            }
            if (errors >= 32)
                break;
            sceKernelUsleep(1000);
        }
        close(fd);
    }
    __atomic_store_n(&g_probing, 0, __ATOMIC_RELEASE);
    return 0;
}

void screen_probe(const avr_ask_probe *ask, uint32_t address)
{
    if (!ask->kbits || ask->kbits > 200000 || ask->milliseconds < 100 || ask->milliseconds > 2000 ||
        !paired_device(ask->device) || __atomic_exchange_n(&g_probing, 1, __ATOMIC_ACQ_REL))
        return;
    if (g_probe_joinable) {
        scePthreadJoin(g_probe_thread, 0);
        g_probe_joinable = 0;
    }
    g_probe = (probe_job){address, ask->id, ask->kbits, ask->milliseconds};
    if (os_thread(&g_probe_thread, probe_thread, "othervisor-probe")) {
        __atomic_store_n(&g_probing, 0, __ATOMIC_RELEASE);
    } else {
        g_probe_joinable = 1;
    }
}

void screen_page_open(void)
{
    __atomic_store_n(&g_page_seen, vr_time_us(), __ATOMIC_RELEASE);
}

void screen_reload(void)
{
    __atomic_store_n(&g_reload, 1, __ATOMIC_RELEASE);
}

static void load_config(int initial)
{
    static char text[16384];
    stream_config next;
    stream_config_defaults(&next);
    long size = os_read_file(STREAM_FOLDER "/config.ini", text, sizeof(text));
    if (size > 0)
        stream_config_text(&next, text, (size_t)size);
    stream_config_finish(&next);
    next.daemon = 1;
    next.sound = SOUND_BOTH;
    next.fps = 60;
    next.hz = 0;
    next.adaptive = 0;
    next.bitrate = next.screen_bitrate;
    if (initial) {
        g_config = next;
    } else {
        __atomic_store_n(&g_config.screen, next.screen, __ATOMIC_RELAXED);
        __atomic_store_n(&g_config.screen_height, next.screen_height, __ATOMIC_RELAXED);
        __atomic_store_n(&g_config.screen_bitrate, next.screen_bitrate, __ATOMIC_RELAXED);
        __atomic_store_n(&g_config.bitrate, next.bitrate, __ATOMIC_RELAXED);
        __atomic_store_n(&g_config.headset, next.headset, __ATOMIC_RELAXED);
        __atomic_store_n(&g_config.auto_detect, next.auto_detect, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&g_screen_on, next.screen, __ATOMIC_RELAXED);
    __atomic_store_n(&g_screen_height, next.screen_height, __ATOMIC_RELAXED);
}

/* ---- capture ---- */

static void log_line(const char *line)
{
    vr_log("  %s\n", line);
}

static int open_capture(void)
{
    uint32_t height = (uint32_t)__atomic_load_n(&g_config.screen_height, __ATOMIC_RELAXED);
    gv_avcap_config wanted = {
        .res = height <= 720 ? 3 : height <= 1080 ? 4 : height <= 1440 ? 5 : 6,
        .fps = 60, .kbps = (unsigned)__atomic_load_n(&g_config.screen_bitrate, __ATOMIC_RELAXED),
        .audio = 1,
    };
    int result = gv_avcap_open(&wanted, log_line);
    uint32_t width = 0, lines = 0;
    if (!result) {
        gv_avcap_opened(&width, &lines);
        __atomic_store_n(&g_width, width, __ATOMIC_RELAXED);
        __atomic_store_n(&g_height, lines, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&g_open_result, result, __ATOMIC_RELAXED);
    vr_log("  screen: capture %s 0x%x, %ux%u\n", result ? "refused" : "open", (uint32_t)result,
           __atomic_load_n(&g_width, __ATOMIC_RELAXED), __atomic_load_n(&g_height, __ATOMIC_RELAXED));
    return result;
}

static void close_capture(void)
{
    gv_avcap_close();
    __atomic_store_n(&g_fps, 0, __ATOMIC_RELAXED);
    vr_log("  screen: capture closed\n");
}

static void *capture_thread(void *arg)
{
    (void)arg;
    static uint8_t data[(AVR_MAX_CHUNKS * AVR_CHUNK)];
    static float sound[4096];
    uint32_t frame_number = 0, frames = 0, height = 0, bitrate = 0;
    int greeted = 0;
    uint64_t retry = 0, counted = vr_time_us(), age_sum = 0;
    while (!__atomic_load_n(&g_stopping, __ATOMIC_ACQUIRE)) {
        uint64_t now = vr_time_us();
        if (__atomic_exchange_n(&g_reload, 0, __ATOMIC_ACQ_REL))
            load_config(0);
        if (!greeted && net_connected()) { /* the first headset ever: start from good settings */
            greeted = 1;
            if (settings_first_time()) {
                vr_log("  screen: recommended config.ini written\n");
                load_config(0);
            }
        }
        int wanted = net_connected() && net_may_call() && !__atomic_load_n(&g_stopping, __ATOMIC_ACQUIRE);
        uint32_t cfg_height = (uint32_t)__atomic_load_n(&g_config.screen_height, __ATOMIC_RELAXED);
        uint32_t cfg_bitrate = (uint32_t)__atomic_load_n(&g_config.screen_bitrate, __ATOMIC_RELAXED);
        int changed = height != cfg_height || bitrate != cfg_bitrate;
        if (__atomic_load_n(&g_capturing, __ATOMIC_RELAXED) && (!wanted || changed)) {
            close_capture();
            __atomic_store_n(&g_capturing, 0, __ATOMIC_RELEASE);
        }
        if (!wanted || (!__atomic_load_n(&g_capturing, __ATOMIC_RELAXED) && now < retry)) {
            sceKernelUsleep(10000);
            continue;
        }
        if (!__atomic_load_n(&g_capturing, __ATOMIC_RELAXED)) {
            height = cfg_height;
            bitrate = cfg_bitrate;
            if (open_capture()) {
                g_failures++;
                retry = vr_time_us() + 1000000; /* a game leaving takes about 2 s to give the encoder back */
                continue;
            }
            __atomic_store_n(&g_capturing, 1, __ATOMIC_RELEASE);
            frames = 0, age_sum = 0, counted = vr_time_us();
        }
        if (net_take_key())
            gv_avcap_request_key();
        size_t head_size = 0;
        const uint8_t *head = gv_avcap_params(&head_size);
        int key = 0;
        uint64_t age = 0;
        uint32_t width = 0, lines = 0;
        /* The parameters go in front of each whole picture. */
        int size = gv_avcap_read_video(data + head_size, sizeof(data) - head_size - sizeof(avr_frame),
                                       &key, &age, &width, &lines);
        if (size < 0) {
            vr_log("  screen: the capture ended, 0x%x\n", (uint32_t)size);
            close_capture();
            __atomic_store_n(&g_capturing, 0, __ATOMIC_RELEASE);
            retry = now + 500000;
            continue;
        }
        if (size > 0) {
            if (key)
                memcpy(data, head, head_size);
            avr_frame frame = {
                .frame = ++frame_number, .key = (uint8_t)key, .layout = AVR_FLAT,
                .codec = CODEC_H264, .width = (uint16_t)width, .height = (uint16_t)lines,
                .render_time = vr_time_us() - age, .orientation = {0, 0, 0, 1},
            };
            net_video(&frame, key ? data : data + head_size,
                      (uint32_t)size + (key ? (uint32_t)head_size : 0));
            frames++;
            age_sum += age;
        }
        int got = gv_avcap_read_pcm(sound, 2048);
        if (got > 0)
            sound_mix(0, sound, (uint32_t)got);
        if (now - counted > 2000000) {
            __atomic_store_n(&g_fps, (uint32_t)((uint64_t)frames * 1000000 / (now - counted)),
                             __ATOMIC_RELAXED);
            __atomic_store_n(&g_age_us, frames ? (uint32_t)(age_sum / frames) : 0, __ATOMIC_RELAXED);
            frames = 0, age_sum = 0, counted = now;
        }
        if (size <= 0 && got <= 0)
            sceKernelUsleep(500);
    }
    if (__atomic_load_n(&g_capturing, __ATOMIC_RELAXED)) {
        close_capture();
        __atomic_store_n(&g_capturing, 0, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&g_capture_done, 1, __ATOMIC_RELEASE);
    return 0;
}

/* ---- virtual controller ---- */

static void *pad_thread(void *arg)
{
    (void)arg;
    uint64_t needed = 0, retry = 0, home = 0;
    int failures = 0, was_connected = 0, used = 0;
    uint32_t refused = 0;
    for (int result;
         (result = control_clean(log_line)) == CONTROL_WAIT && !__atomic_load_n(&g_stopping, __ATOMIC_ACQUIRE);)
        sceKernelUsleep(500000);
    if (!__atomic_load_n(&g_stopping, __ATOMIC_ACQUIRE) && control_asking())
        needed = vr_time_us(); /* only a controller closes that window: one of ours, for a while */
    while (!__atomic_load_n(&g_stopping, __ATOMIC_ACQUIRE) ||
           __atomic_load_n(&g_pad_ready, __ATOMIC_RELAXED)) {
        uint64_t now = vr_time_us();
        int connected = net_connected();
        if (connected || recent(&g_hub_seen, HUB_US) || recent(&g_game_linked, GAME_US))
            needed = now;
        int wanted = needed && now - needed < LEAVE_US && !__atomic_load_n(&g_stopping, __ATOMIC_ACQUIRE);
        int ready = __atomic_load_n(&g_pad_ready, __ATOMIC_RELAXED);
        if (ready && !wanted) {
            control_close();
            __atomic_store_n(&g_pad_ready, 0, __ATOMIC_RELEASE);
            refused = 0;
            vr_log("  screen: virtual controller off\n");
            ready = 0;
        }
        if (!ready && wanted && now > retry && failures < 5) {
            int result = control_open(log_line);
            ready = !result;
            __atomic_store_n(&g_pad_ready, ready, __ATOMIC_RELEASE);
            failures = ready ? 0 : failures + (result != CONTROL_WAIT);
            refused = 0;
            retry = vr_time_us() + (result == CONTROL_WAIT ? 500000 : 3000000);
            continue;
        }
        if (!ready) {
            sceKernelUsleep(20000);
            continue;
        }
        if (control_follow() < 0) {
            control_close();
            __atomic_store_n(&g_pad_ready, 0, __ATOMIC_RELEASE);
            refused = 0;
            retry = 0;
            continue;
        }
        /* Whoever opened the page on the PS5 only wanted to connect: holding PS goes back to the home screen. */
        if (connected && !was_connected && recent(&g_page_seen, PAGE_US))
            home = now + 500000;
        was_connected = connected;
        control_state state = {.stick = {128, 128, 128, 128}};
        lock_pad();
        if (recent(&g_pad_seen, PAD_US)) {
            state.buttons = g_pad.buttons;
            memcpy(state.stick, g_pad.stick, sizeof(state.stick));
            memcpy(state.trigger, g_pad.trigger, sizeof(state.trigger));
        }
        unlock_pad();
        if (recent(&g_hub_seen, HUB_US))
            state.buttons |= __atomic_load_n(&g_hub_buttons, __ATOMIC_RELAXED);
        if (home && now > home) {
            state.buttons |= CONTROL_PS;
            if (now > home + 1200000) {
                home = 0;
                __atomic_store_n(&g_page_seen, 0, __ATOMIC_RELEASE);
            }
        }
        /* Whoever uses the headset controllers wants them in charge, even with the DualSense on. */
        if (state.buttons || state.trigger[0] > 60 || state.trigger[1] > 60 ||
            abs(state.stick[0] - 128) > 60 || abs(state.stick[1] - 128) > 60) {
            if (!used)
                control_alone();
            used = 1;
        } else {
            used = 0;
        }
        if (control_send(&state)) {
            if (++refused >= 250) { /* refusing for a second: the system took the device away */
                refused = 0;
                control_close();
                __atomic_store_n(&g_pad_ready, 0, __ATOMIC_RELEASE);
            }
        } else {
            refused = 0;
        }
        sceKernelUsleep(4000);
    }
    control_close(); /* one still without its number, too */
    __atomic_store_n(&g_pad_done, 1, __ATOMIC_RELEASE);
    return 0;
}

/* ---- */

int screen_vr(void)
{
    return recent(&g_game_seen, GAME_US);
}

size_t screen_status(char *out, size_t size)
{
    return (size_t)snprintf(out, size,
                            "{\"on\":%s,\"connected\":%s,\"capture\":%s,\"error\":%u,\"fps\":%u,"
                            "\"width\":%u,\"height\":%u,\"delay_us\":%u,\"controller\":%s,\"vr\":%s}",
                            __atomic_load_n(&g_screen_on, __ATOMIC_RELAXED) ? "true" : "false",
                            net_connected() ? "true" : "false",
                            __atomic_load_n(&g_capturing, __ATOMIC_ACQUIRE) ? "true" : "false",
                            (unsigned)__atomic_load_n(&g_open_result, __ATOMIC_RELAXED),
                            __atomic_load_n(&g_fps, __ATOMIC_RELAXED),
                            __atomic_load_n(&g_width, __ATOMIC_RELAXED),
                            __atomic_load_n(&g_height, __ATOMIC_RELAXED),
                            __atomic_load_n(&g_age_us, __ATOMIC_RELAXED),
                            __atomic_load_n(&g_pad_ready, __ATOMIC_ACQUIRE) ? "true" : "false",
                            recent(&g_game_seen, GAME_US) ? "true" : "false");
}

/* Gives the recorder and the controller back to the system before the process leaves. */
void screen_stop(void)
{
    __atomic_store_n(&g_stopping, 1, __ATOMIC_RELEASE);
    net_stop();
    for (int i = 0;
         i < 1200 && (!__atomic_load_n(&g_capture_done, __ATOMIC_ACQUIRE) ||
                      !__atomic_load_n(&g_pad_done, __ATOMIC_ACQUIRE) ||
                      __atomic_load_n(&g_probing, __ATOMIC_ACQUIRE));
         i++)
        sceKernelUsleep(10000);
    if (g_capture_joinable && __atomic_load_n(&g_capture_done, __ATOMIC_ACQUIRE)) {
        scePthreadJoin(g_capture_thread, 0);
        g_capture_joinable = 0;
    }
    if (g_pad_joinable && __atomic_load_n(&g_pad_done, __ATOMIC_ACQUIRE)) {
        scePthreadJoin(g_pad_thread, 0);
        g_pad_joinable = 0;
    }
    if (g_probe_joinable && !__atomic_load_n(&g_probing, __ATOMIC_ACQUIRE)) {
        scePthreadJoin(g_probe_thread, 0);
        g_probe_joinable = 0;
    }
}

int screen_start(void)
{
    vr_log_start("othervisor");
    vr_log("=== service, build=%s\n", othervisor_build);
    load_config(1);
    net_source = AVR_FROM_SCREEN;
    if (net_start())
        return -1;
    int pad_failed = os_thread(&g_pad_thread, pad_thread, "othervisor-pad") != 0;
    g_pad_joinable = !pad_failed;
    __atomic_store_n(&g_pad_done, pad_failed, __ATOMIC_RELEASE);
    int cap_failed = os_thread(&g_capture_thread, capture_thread, "othervisor-tv") != 0;
    g_capture_joinable = !cap_failed;
    __atomic_store_n(&g_capture_done, cap_failed, __ATOMIC_RELEASE);
    return cap_failed | pad_failed;
}
