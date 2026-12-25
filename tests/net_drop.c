/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Network drop, cable swap, socket renewal and concurrent drop/reconnect stress on stream_net.c.
 * Socket syscalls are intercepted in-process so every failure mode is deterministic and verifiable on a PC. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int hook_socket(int domain, int type, int protocol);
static int hook_close(int fd);
static int hook_setsockopt(int fd, int level, int name, const void *value, uint32_t size);
static int64_t hook_sendto(int fd, const void *data, size_t size, int flags, const void *to,
                           uint32_t length);
static int64_t hook_recvfrom(int fd, void *data, size_t size, int flags, void *from,
                             uint32_t *length);

#define socket unused_socket
#define close unused_close
#define setsockopt unused_setsockopt
#define sendto unused_sendto
#define recvfrom unused_recvfrom
#include "../ps5/libraries/stream_os.h"
#undef socket
#undef close
#undef setsockopt
#undef sendto
#undef recvfrom

#define socket hook_socket
#define close hook_close
#define setsockopt hook_setsockopt
#define sendto hook_sendto
#define recvfrom hook_recvfrom
#include "../ps5/libraries/stream_net.c"
#undef socket
#undef close
#undef setsockopt
#undef sendto
#undef recvfrom

#include "case.h"

stream_api *g_api;
static stream_config g_config;
static uint32_t g_pace_period;
static int32_t g_pace_slower;
static uint32_t g_pace_calls;

static void fake_pace(uint32_t period_us, int32_t slower)
{
    __atomic_store_n(&g_pace_period, period_us, __ATOMIC_RELEASE);
    __atomic_store_n(&g_pace_slower, slower, __ATOMIC_RELEASE);
    __atomic_fetch_add(&g_pace_calls, 1, __ATOMIC_RELAXED);
}

static stream_api g_table = {.config = &g_config, .title = "TESTDROP", .pace = fake_pace};

/* ---- fake socket layer ---- */

#define MAX_FDS 64
#define FD_BASE 100
#define RX_CAP 64

enum { RECV_TIMEOUT = 0, RECV_IMMEDIATE_ERR = 1, RECV_ZERO_BYTE = 2 };

static pthread_mutex_t g_sock_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_fd_open[MAX_FDS];
static uint32_t g_fd_next;
static uint32_t g_fd_created, g_fd_open_count, g_fd_double_close;
static int g_sndtimeo_set, g_rcvtimeo_set;

static int g_link_down;
static int g_recv_mode;
static uint32_t g_loopback_sent, g_peer_sent, g_failed_sent, g_hello_sent, g_session_sent;
static uint32_t g_recv_calls;

typedef struct {
    uint8_t data[2048];
    size_t size;
    os_address from;
} rx_item;

static rx_item g_rx[RX_CAP];
static uint32_t g_rx_head, g_rx_tail;

static void reset_hooks(void)
{
    pthread_mutex_lock(&g_sock_lock);
    memset(g_fd_open, 0, sizeof(g_fd_open));
    g_fd_next = g_fd_created = g_fd_open_count = g_fd_double_close = 0;
    g_sndtimeo_set = g_rcvtimeo_set = 0;
    g_rx_head = g_rx_tail = 0;
    pthread_mutex_unlock(&g_sock_lock);
    __atomic_store_n(&g_link_down, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_recv_mode, RECV_TIMEOUT, __ATOMIC_RELEASE);
    __atomic_store_n(&g_loopback_sent, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_peer_sent, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_failed_sent, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_hello_sent, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_session_sent, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_recv_calls, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_pace_period, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_pace_slower, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_pace_calls, 0, __ATOMIC_RELAXED);
}

static void enqueue_rx(const void *data, size_t size, os_address from)
{
    pthread_mutex_lock(&g_sock_lock);
    if (g_rx_tail - g_rx_head < RX_CAP && size <= sizeof(g_rx[0].data)) {
        rx_item *slot = &g_rx[g_rx_tail++ % RX_CAP];
        memcpy(slot->data, data, size);
        slot->size = size;
        slot->from = from;
    }
    pthread_mutex_unlock(&g_sock_lock);
}

static int hook_socket(int domain, int type, int protocol)
{
    (void)domain, (void)type, (void)protocol;
    pthread_mutex_lock(&g_sock_lock);
    uint32_t idx = g_fd_next++ % MAX_FDS;
    g_fd_open[idx] = 1;
    g_fd_created++;
    g_fd_open_count++;
    pthread_mutex_unlock(&g_sock_lock);
    return (int)(FD_BASE + idx);
}

static int hook_close(int fd)
{
    pthread_mutex_lock(&g_sock_lock);
    if (fd >= FD_BASE && fd < FD_BASE + MAX_FDS) {
        int idx = fd - FD_BASE;
        if (g_fd_open[idx]) {
            g_fd_open[idx] = 0;
            g_fd_open_count--;
        } else {
            g_fd_double_close++;
        }
    } else {
        g_fd_double_close++;
    }
    pthread_mutex_unlock(&g_sock_lock);
    return 0;
}

static int hook_setsockopt(int fd, int level, int name, const void *value, uint32_t size)
{
    (void)fd, (void)value, (void)size;
    if (level == OS_SOCKET && name == OS_SEND_TIMEOUT)
        __atomic_store_n(&g_sndtimeo_set, 1, __ATOMIC_RELEASE);
    if (level == OS_SOCKET && name == OS_RECEIVE_TIMEOUT)
        __atomic_store_n(&g_rcvtimeo_set, 1, __ATOMIC_RELEASE);
    return 0;
}

static int64_t hook_sendto(int fd, const void *data, size_t size, int flags, const void *to,
                           uint32_t length)
{
    (void)fd, (void)flags, (void)length;
    const os_address *addr = (const os_address *)to;
    if (addr->address == 0x0100007Fu) {
        __atomic_fetch_add(&g_loopback_sent, 1, __ATOMIC_RELAXED);
        return (int64_t)size;
    }
    if (__atomic_load_n(&g_link_down, __ATOMIC_ACQUIRE)) {
        __atomic_fetch_add(&g_failed_sent, 1, __ATOMIC_RELAXED);
        return -1;
    }
    __atomic_fetch_add(&g_peer_sent, 1, __ATOMIC_RELAXED);
    if (size >= sizeof(avr_header)) {
        uint8_t type = ((const avr_header *)data)->type;
        if (type == AVR_HELLO)
            __atomic_fetch_add(&g_hello_sent, 1, __ATOMIC_RELAXED);
        else if (type == AVR_SESSION)
            __atomic_fetch_add(&g_session_sent, 1, __ATOMIC_RELAXED);
    }
    return (int64_t)size;
}

static int64_t hook_recvfrom(int fd, void *data, size_t size, int flags, void *from,
                             uint32_t *length)
{
    (void)fd, (void)flags;
    __atomic_fetch_add(&g_recv_calls, 1, __ATOMIC_RELAXED);
    pthread_mutex_lock(&g_sock_lock);
    if (g_rx_head != g_rx_tail) {
        rx_item item = g_rx[g_rx_head++ % RX_CAP];
        pthread_mutex_unlock(&g_sock_lock);
        size_t copy = item.size < size ? item.size : size;
        memcpy(data, item.data, copy);
        if (from)
            *(os_address *)from = item.from;
        if (length)
            *length = sizeof(os_address);
        return (int64_t)copy;
    }
    pthread_mutex_unlock(&g_sock_lock);
    int mode = __atomic_load_n(&g_recv_mode, __ATOMIC_ACQUIRE);
    if (mode == RECV_IMMEDIATE_ERR)
        return -1;
    sceKernelUsleep(2000);
    if (mode == RECV_ZERO_BYTE) {
        if (from)
            *(os_address *)from = address_of(0x3200000A, 9777);
        if (length)
            *length = sizeof(os_address);
        return 0;
    }
    return -1;
}

static uint32_t created_sockets(void)
{
    pthread_mutex_lock(&g_sock_lock);
    uint32_t n = g_fd_created;
    pthread_mutex_unlock(&g_sock_lock);
    return n;
}

static uint32_t open_sockets(void)
{
    pthread_mutex_lock(&g_sock_lock);
    uint32_t n = g_fd_open_count;
    pthread_mutex_unlock(&g_sock_lock);
    return n;
}

static int wait_cond(int (*pred)(void), int ms)
{
    for (int i = 0; i < ms / 5; i++) {
        if (pred())
            return 1;
        sceKernelUsleep(5000);
    }
    return pred();
}

static int is_connected(void) { return net_connected(); }
static int is_disconnected(void) { return !net_connected(); }
static uint32_t g_want_sockets;
static int has_sockets(void) { return created_sockets() >= g_want_sockets; }

static void send_join_packet(uint64_t device, uint32_t ip)
{
    avr_join join = {
        .header = {AVR_MAGIC, AVR_VERSION, AVR_JOIN, sizeof(join), 0},
        .device = device,
        .name = "DropQuest",
        .hz = {72, 90},
        .hevc = 1,
        .depth = 8,
    };
    enqueue_rx(&join, sizeof(join), address_of(ip, 9777));
}

/* ---- cases ---- */

static void socket_options(void)
{
    reset_hooks();
    CHECK(net_start() == 0);
    CHECK(__atomic_load_n(&g_rcvtimeo_set, __ATOMIC_ACQUIRE) == 1, "receive timeout missing");
    CHECK(__atomic_load_n(&g_sndtimeo_set, __ATOMIC_ACQUIRE) == 1, "send timeout missing");
    CHECK(open_sockets() == 1);
    net_stop();
    CHECK(open_sockets() == 0 && g_fd_double_close == 0, "open=%u double=%u", open_sockets(),
          g_fd_double_close);
}

/* Pulling the cable while a game runs: loopback send_game() still succeeds, yet g_refused must NOT
 * be wiped, net_video()/net_rumble() must stop hammering during rest, socket must renew, and the
 * session must time out cleanly and reset pace(0, 0). */
static void drop_with_loopback_alive(void)
{
    reset_hooks();
    net_source = AVR_FROM_GAME;
    g_config.daemon = 1;
    g_config.follow = 1;
    CHECK(net_start() == 0);
    os_address headset = address_of(0x3200000A, 9777); /* 10.0.0.50 */
    send_join_packet(0xBEEF, headset.address);
    CHECK(wait_cond(is_connected, 1000), "did not connect");

    uint32_t session = __atomic_load_n(&g_session, __ATOMIC_ACQUIRE);
    avr_pace pace = {.header = {AVR_MAGIC, AVR_VERSION, AVR_PACE, sizeof(pace), session},
                     .later_us = 2000};
    enqueue_rx(&pace, sizeof(pace), headset);
    for (int i = 0; i < 100 && !__atomic_load_n(&g_pace_calls, __ATOMIC_RELAXED); i++)
        sceKernelUsleep(5000);
    CHECK(__atomic_load_n(&g_pace_calls, __ATOMIC_RELAXED) >= 1, "pace was not applied");

    /* Pull the Ethernet cable while loopback 127.0.0.1 stays alive. */
    __atomic_store_n(&g_link_down, 1, __ATOMIC_RELEASE);
    uint32_t lb_before = __atomic_load_n(&g_loopback_sent, __ATOMIC_RELAXED);

    /* Send one large frame (150 chunks): once REFUSED_LIMIT (64) hits, net_video must bail mid-frame
     * instead of trying all 150 chunks. */
    uint8_t *big = malloc(150 * AVR_CHUNK);
    memset(big, 0x5A, 150 * AVR_CHUNK);
    avr_frame frame = {.frame = 1, .key = 1};
    uint32_t fail_before = __atomic_load_n(&g_failed_sent, __ATOMIC_RELAXED);
    net_video(&frame, big, 150 * AVR_CHUNK - (uint32_t)sizeof(frame));
    uint32_t fail_one = __atomic_load_n(&g_failed_sent, __ATOMIC_RELAXED) - fail_before;
    CHECK(fail_one <= REFUSED_LIMIT + 2, "net_video did not bail on rest: %u failures", fail_one);

    /* While resting, additional video and rumble calls must not hammer the dead socket. */
    fail_before = __atomic_load_n(&g_failed_sent, __ATOMIC_RELAXED);
    frame.frame = 2;
    net_video(&frame, big, 50 * AVR_CHUNK);
    net_rumble(0, 200);
    net_rumble(1, 200);
    uint32_t fail_resting = __atomic_load_n(&g_failed_sent, __ATOMIC_RELAXED) - fail_before;
    CHECK(fail_resting == 0, "sent %u packets while resting", fail_resting);

    /* Keep pushing frames across rest windows while loopback send_game() runs every 500 ms.
     * Previously send_game() reset g_refused = 0 so renew_socket() never fired! */
    g_want_sockets = 2;
    uint32_t fno = 3;
    for (int step = 0; step < 30 && created_sockets() < 2; step++) {
        sceKernelUsleep(110000); /* past REST_US = 100 ms */
        frame.frame = fno++;
        net_video(&frame, big, 80 * AVR_CHUNK);
    }
    CHECK(__atomic_load_n(&g_loopback_sent, __ATOMIC_RELAXED) > lb_before, "loopback send_game did not run");
    CHECK(created_sockets() >= 2, "socket did not renew despite dead non-loopback link (created=%u)",
          created_sockets());

    /* Session must time out cleanly after ALIVE_US (~3 s) and reset pace(0, 0). */
    CHECK(wait_cond(is_disconnected, 3500), "session stayed stuck after network drop");
    CHECK(__atomic_load_n(&g_pace_period, __ATOMIC_ACQUIRE) == 0 &&
              __atomic_load_n(&g_pace_slower, __ATOMIC_ACQUIRE) == 0,
          "pace not reset on leave: %u %d", g_pace_period, g_pace_slower);

    /* Cable back in -> headset reconnects and video flows again. */
    __atomic_store_n(&g_link_down, 0, __ATOMIC_RELEASE);
    send_join_packet(0xBEEF, headset.address);
    CHECK(wait_cond(is_connected, 1500), "did not reconnect after link returned");
    uint32_t sent_before = __atomic_load_n(&g_peer_sent, __ATOMIC_RELAXED);
    frame.frame = fno++;
    net_video(&frame, big, 4096);
    CHECK(__atomic_load_n(&g_peer_sent, __ATOMIC_RELAXED) > sent_before, "video did not resume");

    free(big);
    net_stop();
    CHECK(open_sockets() == 0 && g_fd_double_close == 0, "open=%u double=%u", open_sockets(),
          g_fd_double_close);
}

/* Swapping cable while idle (no session yet): failing HELLO broadcasts must trigger renewal promptly. */
static void idle_cable_swap(void)
{
    reset_hooks();
    net_source = AVR_FROM_GAME;
    g_config.daemon = 0;
    g_config.headset = 0x3200000A; /* sends both unicast and broadcast HELLO = 2 per 250ms */
    CHECK(net_start() == 0);
    __atomic_store_n(&g_link_down, 1, __ATOMIC_RELEASE);
    g_want_sockets = 2;
    CHECK(wait_cond(has_sockets, 3000), "idle cable swap did not renew socket promptly (created=%u)",
          created_sockets());
    __atomic_store_n(&g_link_down, 0, __ATOMIC_RELEASE);
    send_join_packet(0xCAFE, 0x3200000A);
    CHECK(wait_cond(is_connected, 1500), "did not join after idle swap recovery");
    net_stop();
    CHECK(open_sockets() == 0 && g_fd_double_close == 0);
}

/* 0-byte datagrams must not cause false renewal; immediate recvfrom errors must sleep and renew. */
static void recv_zero_and_error_storm(void)
{
    reset_hooks();
    g_config.daemon = 0;
    g_config.headset = 0;
    CHECK(net_start() == 0);
    uint32_t before = created_sockets();
    __atomic_store_n(&g_recv_mode, RECV_ZERO_BYTE, __ATOMIC_RELEASE);
    sceKernelUsleep(200000);
    CHECK(created_sockets() == before, "0-byte datagrams falsely renewed socket");

    __atomic_store_n(&g_recv_calls, 0, __ATOMIC_RELAXED);
    uint64_t t0 = vr_time_us();
    __atomic_store_n(&g_recv_mode, RECV_IMMEDIATE_ERR, __ATOMIC_RELEASE);
    g_want_sockets = before + 1;
    CHECK(wait_cond(has_sockets, 3000), "immediate recv error storm did not renew socket");
    uint64_t dt = vr_time_us() - t0;
    uint32_t calls = __atomic_load_n(&g_recv_calls, __ATOMIC_RELAXED);
    /* >200 errors with 5 ms sleep each must take at least ~0.8 s (proving no tight busy-spin). */
    CHECK(dt >= 700000 && calls < 1000, "recv storm spun: dt=%llu us calls=%u",
          (unsigned long long)dt, calls);

    __atomic_store_n(&g_recv_mode, RECV_TIMEOUT, __ATOMIC_RELEASE);
    net_stop();
    CHECK(open_sockets() == 0 && g_fd_double_close == 0);
}

/* Multi-threaded video + audio + rumble + readers + drop/reconnect chaos (ASan + TSan stress). */
static int g_stress_run;

static void *stress_video(void *arg)
{
    (void)arg;
    static uint8_t payload[20000];
    uint32_t n = 1;
    while (__atomic_load_n(&g_stress_run, __ATOMIC_ACQUIRE)) {
        avr_frame frame = {.frame = n++, .key = (uint8_t)net_take_key()};
        net_video(&frame, payload, 4000 + (n * 997u) % 12000u);
        (void)net_bitrate();
        (void)net_losing();
        sceKernelUsleep(2000);
    }
    return 0;
}

static void *stress_readers(void *arg)
{
    (void)arg;
    int16_t pcm[AVR_SOUND_FRAMES * 2] = {0};
    float view[4];
    avr_device dev;
    uint32_t lat = 0, seq = 1;
    while (__atomic_load_n(&g_stress_run, __ATOMIC_ACQUIRE)) {
        net_sound(pcm, seq++, vr_time_us());
        net_rumble(0, 128);
        net_rumble(1, 64);
        (void)net_view(view);
        (void)net_headset(&dev, &lat);
        (void)net_connected();
        sceKernelUsleep(1500);
    }
    return 0;
}

static void multithreaded_drop_and_reconnect(void)
{
    reset_hooks();
    g_config.daemon = 0;
    g_config.headset = 0;
    CHECK(net_start() == 0);
    __atomic_store_n(&g_stress_run, 1, __ATOMIC_RELEASE);

    pthread_t tv, tr;
    CHECK(pthread_create(&tv, 0, stress_video, 0) == 0);
    CHECK(pthread_create(&tr, 0, stress_readers, 0) == 0);

    os_address headset = address_of(0x3200000A, 9777);
    uint32_t seq = 1;
    for (int round = 0; round < 20; round++) {
        send_join_packet(0x1000u + (uint32_t)(round % 2), headset.address);
        sceKernelUsleep(25000);
        uint32_t session = __atomic_load_n(&g_session, __ATOMIC_ACQUIRE);
        if (session) {
            avr_view v = {.header = {AVR_MAGIC, AVR_VERSION, AVR_VIEW, sizeof(v), session},
                          .tangents = {1.1f, 0.9f, 1.0f, 1.0f}};
            avr_device d = {.header = {AVR_MAGIC, AVR_VERSION, AVR_DEVICE, sizeof(d), session},
                            .battery = 80, .charging = 1};
            avr_stats st = {.header = {AVR_MAGIC, AVR_VERSION, AVR_STATS, sizeof(st), session},
                            .packets = 100, .lost_packets = (uint32_t)(round % 5),
                            .frames = 30, .latency_us = 15000, .decode_us = 3000};
            avr_lost lost = {.header = {AVR_MAGIC, AVR_VERSION, AVR_LOST, sizeof(lost), session},
                             .frame = seq, .count = 2, .index = {0, 1}};
            enqueue_rx(&v, sizeof(v), headset);
            enqueue_rx(&d, sizeof(d), headset);
            enqueue_rx(&st, sizeof(st), headset);
            enqueue_rx(&lost, sizeof(lost), headset);
            seq++;
        }
        /* Toggle link drop and periodic BYE. */
        __atomic_store_n(&g_link_down, (round % 4) == 2, __ATOMIC_RELEASE);
        if ((round % 5) == 4 && session) {
            avr_header bye = {AVR_MAGIC, AVR_VERSION, AVR_BYE, sizeof(bye), session};
            enqueue_rx(&bye, sizeof(bye), headset);
        }
        sceKernelUsleep(35000);
    }

    __atomic_store_n(&g_stress_run, 0, __ATOMIC_RELEASE);
    pthread_join(tv, 0);
    pthread_join(tr, 0);
    net_stop();
    CHECK(open_sockets() == 0 && g_fd_double_close == 0, "open=%u double=%u", open_sockets(),
          g_fd_double_close);
}

int main(void)
{
    stream_config_defaults(&g_config);
    g_config.video = g_config.head = g_config.hands = g_config.quality = g_config.adaptive = 1;
    g_config.sound = SOUND_BOTH;
    g_api = &g_table;

    run_case("socket timeouts and clean shutdown", socket_options);
    run_case("network drop with loopback alive", drop_with_loopback_alive);
    run_case("idle cable swap socket renewal", idle_cable_swap);
    run_case("zero-byte datagrams and recv error storm", recv_zero_and_error_storm);
    run_case("multithreaded drop and reconnect", multithreaded_drop_and_reconnect);
    return finish("network drop");
}
