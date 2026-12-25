/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Crooked packets on the PS5 side. stream_net.c comes in whole so that receive() can be called directly,
 * with each packet in a block of the exact size: ASan reports one byte read too many. */
#include <string.h>

static long fake_sendto(int fd, const void *data, unsigned long size, int flags, const void *to,
                        unsigned length);
#define sendto unused_sendto
#include "../ps5/libraries/stream_os.h"
#undef sendto
#define sendto fake_sendto
#include "../ps5/libraries/stream_net.c"
#undef sendto

#include "case.h"

stream_api *g_api;
static stream_config g_config;
static stream_api g_table = {.config = &g_config, .title = "TEST"};
static uint32_t g_sent, g_empty, g_sum;
static uint8_t g_last[2048];

static long fake_sendto(int fd, const void *data, unsigned long size, int flags, const void *to,
                        unsigned length)
{
    (void)fd, (void)flags, (void)to, (void)length;
    CHECK(size <= sizeof(g_last), "packet of %lu bytes", size);
    for (unsigned long i = 0; i < size; i++) /* reads all of it, as the system would */
        g_sum += g_last[i] = ((const uint8_t *)data)[i];
    g_sent++;
    if (size < sizeof(avr_header) || ((const avr_header *)data)->size != size)
        g_empty++;
    return (long)size;
}

static os_address g_from;
static void deliver(const void *data, size_t size)
{
    uint8_t *exact = malloc(size ? size : 1);
    memcpy(exact, data, size);
    receive(exact, (int64_t)size, &g_from, vr_time_us());
    free(exact);
}
#define DELIVER(packet) deliver(&(packet), sizeof(packet))
#define PACKET(type_, kind) {.header = {AVR_MAGIC, AVR_VERSION, kind, sizeof(type_), g_session}}

static void enter(uint64_t device)
{
    avr_join join = PACKET(avr_join, AVR_JOIN);
    join.header.session = 0;
    join.device = device;
    memset(join.name, 'Q', sizeof(join.name)); /* no zero at the end */
    DELIVER(join);
    CHECK(net_connected());
}

/* ---- cases ---- */

static void sizes(void)
{
    static const uint8_t kinds[] = {AVR_JOIN, AVR_STATE, AVR_LOST, AVR_KEY, AVR_ASK_CLOCK, AVR_STATS,
                                    AVR_BYE, AVR_ANNOUNCE, AVR_VIDEO, AVR_STALL, AVR_MARK, 0, 255};
    uint8_t data[2048] = {0};
    enter(1);
    CHECK(strlen(g_name) == 32, "name of %zu", strlen(g_name));
    for (size_t k = 0; k < sizeof(kinds); k++)
        for (size_t size = 0; size <= sizeof(data); size += size < sizeof(avr_mark) + 8 ? 1 : 31) /* past the largest structure */
            for (int honest = 0; honest < 2; honest++) { /* declared size right or lying */
                avr_header head = {AVR_MAGIC, AVR_VERSION, kinds[k],
                                   (uint16_t)(honest ? size : sizeof(avr_state)), g_session};
                memcpy(data, &head, sizeof(head));
                deliver(data, size);
                if (!net_connected())
                    enter(1);
            }
    CHECK(!g_empty, "%u packets without a header", g_empty);
}

static void lost_requests(void)
{
    avr_lost lost = PACKET(avr_lost, AVR_LOST);
    enter(1);
    /* Before any video there is nothing to send again. */
    g_sent = g_empty = 0;
    lost.header.session = g_session;
    lost.count = 64;
    DELIVER(lost);
    CHECK(!g_sent, "sent %u packets again (%u empty) without having sent video", g_sent, g_empty);

    uint8_t *video = malloc(200000);
    memset(video, 7, 200000);
    for (uint32_t n = 1; n <= 70; n++) {
        avr_frame frame = {.frame = n};
        net_video(&frame, video, 100000 + n * 997);
    }
    g_sent = 0;
    lost.frame = 70, lost.count = 2, lost.index[0] = 0, lost.index[1] = 100;
    DELIVER(lost);
    const avr_video *last = (const avr_video *)g_last;
    CHECK(g_sent == 2 && last->frame == 70 && last->index == 100, "%u: %u %u", g_sent, last->frame,
          last->index);
    static const uint16_t counts[] = {0, 65, 1000, 65535};
    for (int i = 0; i < 4; i++) { /* a count larger than the list */
        g_sent = 0, lost.count = counts[i];
        DELIVER(lost);
        CHECK(!g_sent, "count %u", counts[i]);
    }
    g_sent = 0, lost.count = 64;
    for (int i = 0; i < 64; i++) /* fragments the picture does not have */
        lost.index[i] = (uint16_t)(65535 - i);
    DELIVER(lost);
    CHECK(!g_sent);
    static const uint32_t frames[] = {0, 1, 6, 71, 134, 0xFFFFFFFF}; /* too old or in the future */
    for (int i = 0; i < 6; i++) {
        lost.frame = frames[i], lost.index[0] = 0;
        DELIVER(lost);
        CHECK(!g_sent, "picture %u", frames[i]);
    }
    free(video);
}

static void frame_sizes(void) /* from empty to the largest the protocol takes */
{
    enter(1);
    const uint32_t most = AVR_MAX_CHUNKS * AVR_CHUNK - sizeof(avr_frame);
    const uint32_t list[] = {0, 1, AVR_CHUNK - sizeof(avr_frame), AVR_CHUNK - sizeof(avr_frame) + 1,
                             AVR_CHUNK, most, most + 1};
    for (uint32_t i = 0; i < 7; i++) {
        uint8_t *exact = malloc(list[i] ? list[i] : 1);
        memset(exact, 1, list[i] ? list[i] : 1);
        avr_frame frame = {.frame = i + 1};
        g_sent = 0;
        net_take_key();
        net_video(&frame, exact, list[i]);
        uint32_t wanted = list[i] > most ? 0 : (list[i] + (uint32_t)sizeof(frame) + AVR_CHUNK - 1) / AVR_CHUNK;
        CHECK(g_sent == wanted, "%u bytes: %u packets, expected %u", list[i], g_sent, wanted);
        CHECK(net_take_key() == (list[i] > most));
        free(exact);
    }
}

static void strangers(void)
{
    enter(1);
    uint32_t session = g_session;
    avr_header bye = {AVR_MAGIC, AVR_VERSION, AVR_BYE, sizeof(bye), session + 2};
    DELIVER(bye);
    CHECK(net_connected(), "left with the wrong session");
    bye.session = session;
    g_from.address ^= 1;
    DELIVER(bye);
    CHECK(net_connected(), "left on a request from another address");
    avr_join join = PACKET(avr_join, AVR_JOIN);
    join.device = 2;
    DELIVER(join);
    CHECK(g_session == session && g_device == 1, "another headset took the session");
    g_from.address ^= 1;
    bye.magic++;
    DELIVER(bye);
    bye.magic--, bye.version++;
    DELIVER(bye);
    CHECK(net_connected());
    bye.version--;
    DELIVER(bye);
    CHECK(!net_connected());
}

extern int host_marks;
static void marks(void)
{
    avr_mark mark = PACKET(avr_mark, AVR_MARK);
    enter(1);
    mark.header.session = g_session;
    mark.number = 7, mark.count = AVR_MOMENTS;
    for (int i = 0; i < 3; i++)
        DELIVER(mark);
    CHECK(host_marks == 1, "%d marks out of one sent three times", host_marks);
    write_mark();
    mark.number = 8, mark.count = AVR_MOMENTS + 1;
    DELIVER(mark);
    CHECK(host_marks == 1, "took more moments than there are");
    mark.count = 0;
    DELIVER(mark);
    CHECK(host_marks == 2);
}

static void edge_cases(void)
{
    enter(1);
    uint32_t session = g_session;

    /* Overflowing net_video sizes must be rejected cleanly without wrapping size + sizeof(frame). */
    avr_frame frame = {.frame = 1};
    uint8_t tiny[4] = {0};
    g_sent = 0;
    net_video(&frame, tiny, 0xFFFFFFF0u);
    net_video(&frame, tiny, 0xFFFFFFFFu);
    CHECK(!g_sent, "overflowing video size sent %u packets", g_sent);

    /* AVR_STATS with huge packet/loss counts must not overflow bitrate adaptation or loss checks. */
    avr_stats stats = PACKET(avr_stats, AVR_STATS);
    stats.packets = 0xFFFFFFFFu;
    stats.lost_packets = 0xFFFFFFFFu;
    stats.lost_frames = 0xFFFFFFFFu;
    stats.frames = 0xFFFFFFFFu;
    DELIVER(stats);
    CHECK(net_bitrate() >= 4000 && net_bitrate() <= 30000);
    (void)net_losing();

    /* AVR_VIEW with NaN/Inf/out-of-range must be ignored; valid tangents accepted. */
    float view[4] = {0};
    avr_view bad_view = PACKET(avr_view, AVR_VIEW);
    bad_view.tangents[0] = 0.0f / 0.0f;
    bad_view.tangents[1] = 1.0f / 0.0f;
    bad_view.tangents[2] = -1.0f;
    bad_view.tangents[3] = 10.0f;
    DELIVER(bad_view);
    CHECK(!net_view(view), "accepted NaN/Inf view");
    avr_view good_view = PACKET(avr_view, AVR_VIEW);
    good_view.tangents[0] = 1.1f;
    good_view.tangents[1] = 0.95f;
    good_view.tangents[2] = 1.05f;
    good_view.tangents[3] = 1.0f;
    DELIVER(good_view);
    CHECK(net_view(view) && view[0] > 1.0f);

    /* AVR_PACE extreme values, AVR_DEVICE, AVR_STALL, AVR_PAD. */
    avr_pace pace = PACKET(avr_pace, AVR_PACE);
    pace.later_us = INT32_MIN;
    DELIVER(pace);
    pace.later_us = INT32_MAX;
    DELIVER(pace);
    avr_device dev = PACKET(avr_device, AVR_DEVICE);
    dev.battery = 255;
    dev.charging = 1;
    DELIVER(dev);
    avr_device out_dev = {0};
    uint32_t out_lat = 0;
    CHECK(net_headset(&out_dev, &out_lat) && out_dev.battery == 255);
    avr_stall stall = PACKET(avr_stall, AVR_STALL);
    stall.late = 0xFFFF;
    stall.game = 0xFFFF;
    stall.longest_us = 0xFFFFFFFFu;
    DELIVER(stall);
    avr_pad pad = PACKET(avr_pad, AVR_PAD);
    pad.sequence = 1;
    pad.buttons = 0xFFFFFFFFu;
    DELIVER(pad);

    /* AVR_STATE sequence wrap-around across UINT32_MAX -> 0 -> 1. */
    g_last_state = 0xFFFFFFFEu;
    avr_state st = PACKET(avr_state, AVR_STATE);
    st.sequence = 0xFFFFFFFDu; /* stale: ignored */
    DELIVER(st);
    CHECK(g_last_state == 0xFFFFFFFEu);
    st.sequence = 0xFFFFFFFFu;
    DELIVER(st);
    CHECK(g_last_state == 0xFFFFFFFFu);
    st.sequence = 0; /* wrapped newer */
    DELIVER(st);
    CHECK(g_last_state == 0);
    st.sequence = 1;
    DELIVER(st);
    CHECK(g_last_state == 1);
    CHECK(g_session == session);
}

static void random_packets(void)
{
    static const struct { uint8_t type; uint16_t size; } kinds[] = {
        {AVR_JOIN, sizeof(avr_join)}, {AVR_STATE, sizeof(avr_state)}, {AVR_LOST, sizeof(avr_lost)},
        {AVR_KEY, sizeof(avr_key)}, {AVR_ASK_CLOCK, sizeof(avr_clock)}, {AVR_STATS, sizeof(avr_stats)},
        {AVR_BYE, sizeof(avr_header)}, {AVR_PAD, sizeof(avr_pad)}, {AVR_DEVICE, sizeof(avr_device)},
        {AVR_VIEW, sizeof(avr_view)}, {AVR_PACE, sizeof(avr_pace)}, {AVR_STALL, sizeof(avr_stall)},
        {AVR_MARK, sizeof(avr_mark)}};
    static uint8_t video[60000];
    uint8_t data[2048], result[0x1A8] = {0};
    stream_hand hand;
    uint32_t frame_number = 0;
    const char *seed = getenv("OTHERVISOR_RANDOM"); /* run.py --long */
    const int count = seed ? 200000 : 20000;
    srand(seed ? (unsigned)atoi(seed) : 4u);
    enter(1);
    for (int n = 0; n < count; n++) {
        if (!net_connected())
            enter(1);
        if (n % 500 == 0) {
            avr_frame frame = {.frame = ++frame_number};
            net_video(&frame, video, (uint32_t)rand() % sizeof(video));
        }
        size_t kind = (size_t)rand() % (sizeof(kinds) / sizeof(*kinds));
        size_t size = rand() % 8 ? kinds[kind].size : (size_t)rand() % sizeof(data);
        for (size_t i = 0; i < size; i++)
            data[i] = rand() % 3 ? (uint8_t)rand() : (uint8_t)(rand() % 2 * 255);
        avr_header head = {AVR_MAGIC, AVR_VERSION, kinds[kind].type, (uint16_t)size, g_session};
        if (size >= sizeof(head) && rand() % 16)
            memcpy(data, &head, sizeof(head));
        if (kinds[kind].type == AVR_STATE && size == sizeof(avr_state))
            ((avr_state *)data)->sequence = rand() % 50 ? g_last_state + 1 : (uint32_t)rand();
        if (kinds[kind].type == AVR_LOST && size == sizeof(avr_lost) && rand() % 2)
            ((avr_lost *)data)->frame = frame_number, ((avr_lost *)data)->count %= 80;
        deliver(data, size);
        g_last_state %= 1000000; /* a large random number would silence the rest of the test */
        pose_tracker(rand() % 3, (uint32_t)rand() % 4, result);
        pad_hand(rand() % 2, &hand);
        CHECK(net_bitrate() >= 4000 && net_bitrate() <= 30000, "%u kbit/s", net_bitrate());
    }
    CHECK(!g_empty, "%u packets without a header", g_empty);
}

/* Lists written by the service and by the user, crooked. */
static void lists(void)
{
    static const char *const texts[] = {
        "", "\n\n", "1", "1.2.3.4", "1.2.3.4 ", "999999999999.1.1.1 AB 99999999999999999999 x\n",
        "....", "1.2.3.4 ZZ zz\n5.6.7.8", "192.168.0.9 1234 99999999999 Quest 2\n",
        "256.1.1.1 1234 99999999999 bad\n", "1.2.3.4.5 1234 99999999999 bad\n",
        "10.0.0.5 1234 999999999999999999999999999 huge\n"};
    uint32_t out[8];
    for (size_t i = 0; i < sizeof(texts) / sizeof(*texts); i++) {
        os_write_file(SEEN, texts[i], strlen(texts[i]));
        uint32_t count = seen_headsets(out, 8, 30);
        CHECK(count <= 1, "%u", count);
        if (i == 8)
            CHECK(count == 1 && out[0] == 0x0900A8C0, "%u %x", count, out[0]);
        if (i == 9 || i == 10)
            CHECK(count == 0, "accepted invalid IP at %zu", i);
    }
    char many[4096] = "";
    for (int i = 0; i < 90; i++)
        strcat(many, "10.0.0.1 1 99999999999 a\n");
    os_write_file(SEEN, many, strlen(many));
    CHECK(seen_headsets(out, 8, 30) == 8);
    os_write_file(PAIRED, "ffffffffffffffffffffffffffff Older\nabc", 38);
    CHECK(paired(0xABC, "x") == 1);
    CHECK(paired(0xABD, "12345678901234567890123456789012") == 0);
    unlink(SEEN), unlink(PAIRED), unlink(ASKED);
}

int main(void)
{
    stream_config_defaults(&g_config);
    g_config.video = g_config.head = g_config.hands = g_config.quality = g_config.adaptive = 1;
    g_api = &g_table;
    g_from = address_of(0x0100007F, 9777);
    g_socket = 99; /* the sending is the one here */
    g_kbits = 30000;
    run_case("sizes from 0 to 2048", sizes);
    run_case("crooked resend requests", lost_requests);
    run_case("picture sizes", frame_sizes);
    run_case("another session, address and version", strangers);
    run_case("crooked headset lists", lists);
    run_case("marked moments", marks);
    run_case("overflow, NaN and wrap edge cases", edge_cases);
    run_case("random packets", random_packets);
    return finish("packets on the PS5");
}
