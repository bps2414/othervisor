/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Automatic bitrate: adapt() from stream_net.c against a simulated link. What does not fit waits in a
 * queue, the queue shows up as delay (smoothed, as the headset does) and, when it is full, as loss. */
#include <string.h>
#include "../ps5/libraries/stream_net.c"

#include "case.h"

#define HALF_MS 500
static stream_config g_config;
static stream_api g_table = {.config = &g_config, .title = "TEST"};
stream_api *g_api = &g_table;

static struct {
    double capacity;       /* kbit/s */
    double queue, smooth;  /* kbit, us */
    double background;     /* loss that has nothing to do with the rate, 0 to 1 */
    uint32_t decode;
    double decode_limit;   /* kbit/s the headset can decode; 0 = any */
    double game;           /* us the game itself adds, whatever the rate */
} g_link;
static uint32_t g_low, g_high, g_changes, g_cuts;

static void begin(uint32_t bitrate, double capacity)
{
    stream_config_defaults(&g_config);
    g_config.bitrate = (int)bitrate, g_config.quality = g_config.adaptive = 1;
    g_kbits = bitrate;
    memset(&g_link, 0, sizeof(g_link));
    g_link.capacity = capacity;
    g_link.decode = 12000;
    adapt_reset();
    srand(1);
}

static void count_from_here(void)
{
    g_low = 0xFFFFFFFF, g_high = g_changes = g_cuts = 0;
}

static void seconds(double time)
{
    for (int i = 0; i < time * 1000 / HALF_MS; i++) {
        double sent = net_bitrate() * HALF_MS / 1000.0, lost = 0, room = 0.25 * g_link.capacity;
        g_link.queue += sent - g_link.capacity * HALF_MS / 1000.0;
        if (g_link.queue < 0)
            g_link.queue = 0;
        if (g_link.queue > room) {
            lost = (g_link.queue - room) / sent;
            g_link.queue = room;
        }
        double late = g_link.decode_limit && net_bitrate() > g_link.decode_limit ? 40000 : 0;
        double delay = 65000 + rand() % 6000 + g_link.queue / g_link.capacity * 1e6 + late + g_link.game;
        g_link.smooth = g_link.smooth ? g_link.smooth + (delay - g_link.smooth) * 0.6 : delay;
        double packets = sent * 125 / AVR_CHUNK;
        lost += g_link.background;
        avr_stats stats = {.frames = 30, .packets = (uint32_t)(packets * (1 - lost)),
                           .lost_packets = (uint32_t)(packets * lost), .lost_frames = lost > 0.05 ? 3 : 0,
                           .latency_us = (uint32_t)g_link.smooth, .decode_us = g_link.decode + (uint32_t)late};
        uint32_t before = net_bitrate();
        adapt(&stats);
        uint32_t now = net_bitrate();
        CHECK(now <= (uint32_t)g_config.bitrate, "%u", now);
        g_changes += now != before;
        g_cuts += now < before;
        g_low = now < g_low ? now : g_low;
        g_high = now > g_high ? now : g_high;
    }
}

static void good_network(void)
{
    begin(30000, 200000);
    g_link.background = 0.01; /* sent again, nobody notices */
    count_from_here();
    seconds(600);
    CHECK(!g_changes, "%u changes", g_changes);
}

/* 60 Mbit/s asked, about 40 fit: it must find a rate that fits quickly and stay near it. */
static void narrow_network(void)
{
    begin(60000, 40000);
    seconds(6);
    CHECK(net_bitrate() <= 40000, "%u after 6 s", net_bitrate());
    seconds(120);
    count_from_here();
    seconds(600);
    CHECK(g_low >= 28000 && g_high <= 44000, "%u to %u", g_low, g_high);
    CHECK(g_cuts <= 6, "%u cuts in ten minutes", g_cuts);
}

/* Someone used the microwave for five seconds. */
static void short_trouble(void)
{
    begin(30000, 200000);
    seconds(30);
    g_link.capacity = 15000;
    seconds(5);
    uint32_t worst = net_bitrate();
    CHECK(worst <= 17000, "%u", worst);
    g_link.capacity = 200000;
    seconds(3);
    CHECK(net_bitrate() <= worst + 3000, "came back too fast: %u", net_bitrate());
    seconds(90);
    CHECK(net_bitrate() == 30000, "%u", net_bitrate());
}

static void only_delay(void)
{
    begin(60000, 200000);
    seconds(10);
    g_link.decode_limit = 45000; /* the decoder is behind, not the network */
    seconds(3);
    CHECK(net_bitrate() <= 45000, "%u", net_bitrate());
    seconds(60);
    count_from_here();
    seconds(600);
    CHECK(g_low >= 34000 && g_cuts <= 6, "%u, %u cuts", g_low, g_cuts);
}

/* The decoder only takes a third of the rate: one cut is not enough, and the rate must not come back. */
/* The image froze and the delay went up a little: no waiting for the 25 ms. Frozen by itself says nothing. */
static void seen_late(void)
{
    for (int slower = 0; slower < 2; slower++) {
        begin(60000, 200000);
        seconds(10);
        avr_stats stats = {.frames = 30, .packets = 2700, .latency_us = slower ? 86000 : 69000, .decode_us = 12000};
        for (int i = 0; i < 4; i++) {
            g_late = 3;
            adapt(&stats);
        }
        CHECK((net_bitrate() < 60000) == slower, "%u", net_bitrate());
    }
}

static void far_too_much(void)
{
    begin(60000, 200000);
    seconds(10);
    g_link.decode_limit = 26000;
    seconds(15);
    CHECK(net_bitrate() <= 26000, "%u", net_bitrate());
}

/* A heavier scene takes longer to draw. No rate changes that, so the picture must not stay worse. */
static void slower_game(void)
{
    begin(60000, 200000);
    seconds(10);
    g_link.game = 35000;
    seconds(20);
    CHECK(net_bitrate() == 60000, "%u", net_bitrate());
    count_from_here();
    seconds(300);
    CHECK(!g_changes, "%u changes", g_changes);
}

/* Black loading screens arrive faster than any picture; the first real one is not a problem. */
static void after_black(void)
{
    begin(60000, 200000);
    avr_stats black = {.frames = 30, .packets = 30, .latency_us = 45000, .decode_us = 2000};
    for (int i = 0; i < 40; i++)
        adapt(&black);
    g_link.game = 15000;
    count_from_here();
    seconds(60);
    CHECK(!g_changes, "%u changes", g_changes);
}

static void limits(void)
{
    begin(30000, 200000);
    g_link.background = 0.3; /* no rate would solve it */
    seconds(60);
    CHECK(net_bitrate() == 12000, "%u", net_bitrate());
    begin(90000, 200000);
    g_link.background = 0.3;
    seconds(60);
    CHECK(net_bitrate() == 30000, "%u", net_bitrate());
    begin(8000, 200000); /* configured below the floor */
    g_link.background = 0.3;
    count_from_here();
    seconds(60);
    CHECK(!g_changes && net_bitrate() == 8000, "%u", net_bitrate());
    begin(30000, 200000);
    g_config.adaptive = 0;
    g_link.background = 0.3;
    seconds(60);
    CHECK(net_bitrate() == 30000);
}

/* Reports with no video, or with nothing measured yet, say nothing about the network. */
static void empty_reports(void)
{
    begin(30000, 200000);
    avr_stats none = {0}, unmeasured = {.frames = 30, .packets = 1300};
    for (int i = 0; i < 50; i++)
        adapt(&none), adapt(&unmeasured);
    for (uint32_t i = 0; i < SIZES; i++)
        CHECK(!g_adapt.usual[i].delay, "size %u", i);
    CHECK(net_bitrate() == 30000);
    seconds(20);
    CHECK(net_bitrate() == 30000);
}

/* Measured in a game: light screens at 54 ms, then the normal scene at 82, nothing lost. */
static void heavier_pictures(void)
{
    begin(60000, 200000);
    avr_stats light = {.frames = 30, .packets = 1000, .latency_us = 54000, .decode_us = 8000};
    avr_stats normal = {.frames = 30, .packets = 2700, .latency_us = 82000, .decode_us = 13000};
    for (int turn = 0; turn < 20; turn++) {
        for (int i = 0; i < 20; i++)
            adapt(&light);
        for (int i = 0; i < 60; i++)
            adapt(&normal);
        CHECK(net_bitrate() == 60000, "%u at turn %d", net_bitrate(), turn);
    }
    normal.latency_us += 60000; /* and a real queue is still noticed */
    for (int i = 0; i < 6; i++)
        adapt(&normal);
    CHECK(net_bitrate() < 60000, "%u", net_bitrate());
}

int main(void)
{
    run_case("good network", good_network);
    run_case("network that takes part of the rate", narrow_network);
    run_case("short trouble", short_trouble);
    run_case("only the delay grows", only_delay);
    run_case("pictures seen late", seen_late);
    run_case("decoder far behind", far_too_much);
    run_case("slower game", slower_game);
    run_case("after a black screen", after_black);
    run_case("heavier pictures", heavier_pictures);
    run_case("floor and ceiling", limits);
    run_case("empty reports", empty_reports);
    return finish("bitrate");
}
