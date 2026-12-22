/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The samples of the headset passing from the network thread to the game's threads: one writer that never
 * stops and several readers. Whatever a reader gets must be one sample whole, never parts of two. */
#include "stream.h"

#include "case.h"

#include <pthread.h>
#include <signal.h>
#include <time.h>

stream_api *g_api;
static stream_config g_config;
static stream_api g_table = {.config = &g_config, .title = "TEST"};

#define READERS 4
#define RUN_US 1500000u
enum { SQUARE = 0x8000, CROSS = 0x4000, L2 = 0x100, R2 = 0x200 };

static int g_stop;
static uint32_t g_torn, g_gone, g_read;

/* Two samples that differ everywhere a reader looks, with the buttons held in both. */
static avr_state sample(int which)
{
    float v = which ? 2.0f : 1.0f, stick = which ? -1.0f : 1.0f;
    avr_state s = {0};
    s.head = (avr_pose){{v, v, v}, {0, 0, 0, 1}, {0}, {0}, AVR_POSE_VALID};
    s.hand[0] = s.hand[1] = s.head;
    if (which)
        s.hand[0].flags = 0; /* the left controller is lost in the second */
    s.buttons = AVR_BUTTON_A | AVR_BUTTON_X;
    s.trigger[0] = s.trigger[1] = 1;
    s.stick[0][0] = s.stick[1][0] = stick;
    s.eye_distance = which ? 0.08f : 0.05f;
    s.time = 1000;
    return s;
}

/* In threes, so that each of the two buffers gets now one sample and now the other. */
static void *writer(void *arg)
{
    void (*receive)(const avr_state *, uint64_t) = (void (*)(const avr_state *, uint64_t))arg;
    avr_state two[2] = {sample(0), sample(1)};
    for (uint32_t i = 0; !__atomic_load_n(&g_stop, __ATOMIC_RELAXED); i++)
        receive(&two[i % 3 == 0], vr_time_us());
    return 0;
}

/* Holds a reader wherever it is, long enough for the writer to go around: otherwise the two only meet in
 * the middle of a copy now and then. */
static void held(int signal)
{
    (void)signal;
    struct timespec pause = {0, 20000};
    nanosleep(&pause, 0);
}

static void *pad_reader(void *arg)
{
    int hand = (int)(intptr_t)arg & 1;
    while (!__atomic_load_n(&g_stop, __ATOMIC_RELAXED)) {
        stream_hand out;
        if (!pad_hand(hand, &out)) {
            /* The right hand is valid in both samples; the left one only in the first. */
            if (hand)
                __atomic_fetch_add(&g_gone, 1, __ATOMIC_RELAXED);
            continue;
        }
        __atomic_fetch_add(&g_read, 1, __ATOMIC_RELAXED);
        uint32_t buttons = hand ? CROSS | R2 : SQUARE | L2;
        int first = out.stick[0] == 255, second = out.stick[0] == 0;
        if (out.buttons != buttons || out.touched != buttons || out.trigger != 255 || (!first && !second) ||
            out.orientation[3] != 1 || (!hand && !first))
            __atomic_fetch_add(&g_torn, 1, __ATOMIC_RELAXED);
    }
    return 0;
}

static void *pose_reader(void *arg)
{
    int device = (int)(intptr_t)arg & 1;
    while (!__atomic_load_n(&g_stop, __ATOMIC_RELAXED)) {
        static __thread uint8_t result[0x200];
        *(uint64_t *)(result + 0x10) = 1000;
        if (!pose_tracker(device, 2 /* the room */, result)) {
            __atomic_fetch_add(&g_gone, 1, __ATOMIC_RELAXED);
            continue;
        }
        __atomic_fetch_add(&g_read, 1, __ATOMIC_RELAXED);
        float p[3];
        memcpy(p, result + 0x60, sizeof(p));
        int bad = p[0] != p[1] || p[1] != p[2] || (p[0] != 1 && p[0] != 2);
        if (!device) { /* the eyes: their distance comes from the same sample as the position */
            float left, right;
            memcpy(&left, result + 0xA0, 4), memcpy(&right, result + 0xE0, 4);
            bad |= fabsf(right - left - (p[0] == 1 ? 0.05f : 0.08f)) > 0.001f;
        }
        if (bad)
            __atomic_fetch_add(&g_torn, 1, __ATOMIC_RELAXED);
    }
    return 0;
}

static void stress(void (*receive)(const avr_state *, uint64_t), void *(*reader)(void *))
{
    signal(SIGUSR1, held);
    avr_state first = sample(0);
    receive(&first, vr_time_us());
    pthread_t threads[READERS + 1];
    for (int i = 0; i < READERS; i++)
        pthread_create(&threads[i], 0, reader, (void *)(intptr_t)(i + 1));
    pthread_create(&threads[READERS], 0, writer, (void *)receive);
    for (uint64_t end = vr_time_us() + RUN_US; vr_time_us() < end;) {
        for (int i = 0; i < READERS; i++)
            pthread_kill(threads[i], SIGUSR1);
        usleep(50);
    }
    __atomic_store_n(&g_stop, 1, __ATOMIC_RELAXED);
    for (int i = 0; i <= READERS; i++)
        pthread_join(threads[i], 0);
    CHECK(g_read > 1000, "only %u reads", g_read);
    CHECK(!g_torn, "%u of %u reads mixed two samples", g_torn, g_read);
    CHECK(!g_gone, "%u reads found no controller or head", g_gone);
}

static void hands(void)
{
    stress(pad_receive, pad_reader);
}

static void poses(void)
{
    stress(pose_receive, pose_reader);
}

int main(void)
{
    stream_config_defaults(&g_config);
    g_config.stick_dead = 0;
    g_config.hand_steady = 0;
    g_config.prediction = 0;
    g_config.height_cm = 0;
    g_config.hands = g_config.head = 1;
    g_api = &g_table;
    run_case("hands read while they are written", hands);
    run_case("head and hand poses read while they are written", poses);
    return finish("handoff");
}
