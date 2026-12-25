/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The talk with the headset (protocol in stream_proto.h). The game cannot open a fixed port, so the
 * connection starts here: a socket on any port calls the headset, and the whole session goes through it.
 * One thread receives and looks after the session; whoever has data sends it at once, without waiting. */
#include "stream.h"

#define ALIVE_US 2000000u
#define HELLO_US 500000u
#define SESSION_US 1000000u
#define STATUS_US 2000000u
#define BROADCAST 0xFFFFFFFFu
#define PAIRED STREAM_FOLDER "/paired.txt"
#define ASKED STREAM_FOLDER "/request.txt"
#define SEEN STREAM_FOLDER "/headsets.txt"
#ifndef STREAM_STATUS
#define STREAM_STATUS STREAM_FOLDER "/state.txt"
#endif
#define GAME_US 500000u
#define HANDOVER_US 400000u
#define MIN_KBITS 12000u /* below this the picture turns into blocks: losing one is better */

int net_source = AVR_FROM_GAME;

static int g_socket = -1;
static void *g_thread;
static int g_running;

static os_address g_peer;
static uint64_t g_peer_ep; /* atomic ip | (port << 32), read by video/sound/rumble threads */
static uint32_t g_session; /* 0 = nobody connected */
static uint64_t g_device, g_heard;
static char g_name[33];    /* network thread only */
static int g_want_key;
static uint32_t g_last_state;
static uint32_t g_kbits;
static avr_stats g_stats;  /* network thread only */
static uint64_t g_stats_pkts; /* atomic (lost_packets << 32) | packets */
static uint32_t g_stats_lost_frames, g_stats_latency, g_stats_decode;
static uint32_t g_late; /* pictures shown late, for the next STATS */
static uint64_t g_sent_bytes;
static uint8_t g_depth;      /* bits a colour it decodes */
static uint64_t g_paced;     /* when it last said how late the pictures may come; 0 = nothing to undo */
static avr_mark g_mark;      /* the last moment marked, for notes_thread to write */
static int g_mark_new;
static void *g_notes; /* thread that writes state.txt: the disk may take long, and poses cannot wait */
static uint32_t g_refused; /* sends in a row the system did not take */
static uint64_t g_rest_until; /* with the network gone, no point in trying each packet */
static uint64_t g_renewed;    /* when the socket was last replaced */

typedef struct {
    uint32_t session;
    char name[36];
} net_name_copy;
typedef struct {
    avr_device device __attribute__((aligned(4)));
} net_device_copy;
typedef struct {
    avr_view view __attribute__((aligned(4)));
} net_view_copy;
_Static_assert(sizeof(net_name_copy) % 4 == 0, "net_name_copy");
_Static_assert(sizeof(net_device_copy) % 4 == 0, "net_device_copy");
_Static_assert(sizeof(net_view_copy) % 4 == 0, "net_view_copy");

static stream_pass g_name_pass, g_headset_pass, g_view_pass;
static uint32_t g_name_copies[STREAM_COPIES(net_name_copy)];
static uint32_t g_headset_copies[STREAM_COPIES(net_device_copy)];
static uint32_t g_view_copies[STREAM_COPIES(net_view_copy)];

/* ---- sending ---- */

static os_address address_of(uint32_t ip, uint16_t port)
{
    return (os_address){OS_INET_SIZE, OS_INET, (uint16_t)(port << 8 | port >> 8), ip, {0}};
}

static os_address peer_address(void)
{
    uint64_t ep = __atomic_load_n(&g_peer_ep, __ATOMIC_ACQUIRE);
    return (os_address){OS_INET_SIZE, OS_INET, (uint16_t)(ep >> 32), (uint32_t)ep, {0}};
}

static void set_peer(const os_address *peer)
{
    g_peer = *peer;
    __atomic_store_n(&g_peer_ep, (uint64_t)peer->address | (uint64_t)peer->port << 32, __ATOMIC_RELEASE);
}

#define REFUSED_LIMIT 64u
#define REST_US 100000u

static void send_raw(const os_address *to, const void *data, size_t size, int track_errors)
{
    int fd = __atomic_load_n(&g_socket, __ATOMIC_ACQUIRE);
    if (fd < 0)
        return;
    int64_t done = sendto(fd, data, size, OS_NO_WAIT, to, sizeof(*to));
    if (!track_errors)
        return;
    if (done >= 0)
        __atomic_store_n(&g_refused, 0, __ATOMIC_RELAXED);
    else if (__atomic_add_fetch(&g_refused, 1, __ATOMIC_RELAXED) % REFUSED_LIMIT == 0)
        __atomic_store_n(&g_rest_until, vr_time_us() + REST_US, __ATOMIC_RELEASE);
}

static void send_to(const os_address *to, const void *data, size_t size)
{
    send_raw(to, data, size, 1);
}

static int resting(void)
{
    return vr_time_us() < __atomic_load_n(&g_rest_until, __ATOMIC_ACQUIRE);
}

static avr_header header_of(uint8_t type, size_t size, uint32_t session)
{
    return (avr_header){AVR_MAGIC, AVR_VERSION, type, (uint16_t)size, session};
}

static avr_header header(uint8_t type, size_t size)
{
    return header_of(type, size, __atomic_load_n(&g_session, __ATOMIC_ACQUIRE));
}

static void send_hello(uint32_t ip)
{
    avr_hello hello = {.header = header_of(AVR_HELLO, sizeof(hello), 0)};
    for (int i = 0; i < 15 && g_api->title[i]; i++)
        hello.title[i] = g_api->title[i];
    os_address to = address_of(ip, AVR_PORT_HEADSET);
    send_to(&to, &hello, sizeof(hello));
}

/* The service has to know at once: it is the one that stops showing the PS5 screen.
 * Loopback sends must not reset external send failure tracking during a network drop. */
static void send_game(void)
{
    avr_game game = {.header = header_of(AVR_GAME, sizeof(game), 0), .vr = (uint8_t)net_may_call(),
                     .linked = (uint8_t)net_connected()};
    for (int i = 0; i < 15 && g_api->title[i]; i++)
        game.title[i] = g_api->title[i];
    os_address to = address_of(0x0100007F, AVR_PORT_DAEMON);
    send_raw(&to, &game, sizeof(game), 0);
}

static void send_session(const os_address *to, int state)
{
    uint32_t width, height, codec;
    venc_size(&width, &height, &codec);
    avr_session session = {
        .header = header(AVR_SESSION, sizeof(session)), .state = (uint8_t)state,
        .codec = (uint8_t)codec, .sound = CONFIG->sound != SOUND_TV, .width = (uint16_t)width,
        .height = (uint16_t)height, .fps = (uint16_t)stream_fps(), .hz = (uint16_t)CONFIG->hz,
        .source = (uint8_t)net_source,
    };
    send_to(to, &session, sizeof(session));
}

/* ---- known headsets ---- */

static int hex_value(char c)
{
    if (c >= 'A' && c <= 'F')
        c |= 0x20;
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static const char *skip_line(const char *at)
{
    while (*at && *at != '\n')
        at++;
    return *at ? at + 1 : at;
}

/* One line per headset: "id name". Empty list = takes the first one that shows up. */
static int paired(uint64_t device, const char *name)
{
    static char text[4096];
    long size = os_read_file(PAIRED, text, sizeof(text));
    int lines = 0;
    for (const char *at = text; size > 0 && *at; at = skip_line(at)) {
        uint64_t value = 0;
        int digits = 0;
        for (; hex_value(*at) >= 0; at++, digits++)
            value = value << 4 | (uint64_t)hex_value(*at);
        if (digits && value == device)
            return 1;
        lines += digits > 0;
    }
    char line[64];
    size_t length = vr_text(line, sizeof(line), "%X %s\n", device, name);
    int result = os_write_file(lines ? ASKED : PAIRED, line, length);
    vr_log("  headset %X (%s): %s (0x%x)\n", device, name,
           lines ? "waiting to be allowed on the page" : "paired, it was the first", (uint32_t)result);
    return !lines;
}

/* The service writes "ip id time name" for each headset that announces itself. */
static uint32_t seen_headsets(uint32_t *out, uint32_t capacity, uint64_t max_age)
{
    char text[1024];
    uint32_t count = 0;
    if (os_read_file(SEEN, text, sizeof(text)) <= 0)
        return 0;
    uint64_t now = os_unix_time();
    for (const char *at = text; *at && count < capacity; at = skip_line(at)) {
        uint32_t ip = 0;
        int ok = 1;
        for (int part = 0; part < 4 && ok; part++) {
            uint32_t value = 0;
            int digits = 0;
            while (*at >= '0' && *at <= '9') {
                if (value <= 255)
                    value = value * 10 + (uint32_t)(*at - '0');
                at++;
                digits = 1;
            }
            if (!digits || value > 255 || (part < 3 && *at != '.'))
                ok = 0;
            else
                ip |= value << part * 8;
            if (part < 3 && *at == '.')
                at++;
        }
        if (!ok || *at != ' ')
            continue;
        at++;
        int hex_digits = 0;
        while (hex_value(*at) >= 0)
            at++, hex_digits = 1;
        if (!hex_digits || *at != ' ')
            continue;
        at++;
        uint64_t time = 0;
        int time_digits = 0;
        while (*at >= '0' && *at <= '9') {
            uint64_t digit = (uint64_t)(*at++ - '0');
            time = time > (UINT64_MAX - digit) / 10 ? UINT64_MAX : time * 10 + digit;
            time_digits = 1;
        }
        if (ip && time_digits && (time >= now || now - time <= max_age))
            out[count++] = ip;
    }
    return count;
}

/* ---- sending lost packets again ---- */

#define RING 2048u
#define FRAMES 64u
typedef struct {
    uint32_t lock;  /* 0 = idle, 1 = writer or reader holds this slot */
    uint32_t holds; /* the frame it is of; 0 = empty */
    avr_video video;
    uint8_t data[AVR_CHUNK];
} packet;
static packet g_ring[RING];
/* Packed atomically: bits [53:22] frame, [21:11] start % RING, [10:0] count. */
static uint64_t g_frames[FRAMES];
static uint32_t g_next;

static void resend(const avr_lost *lost)
{
    uint32_t frame = lost->frame;
    uint64_t entry = __atomic_load_n(&g_frames[frame % FRAMES], __ATOMIC_ACQUIRE);
    uint32_t f = (uint32_t)(entry >> 22), start = (uint32_t)((entry >> 11) & (RING - 1));
    uint32_t count = (uint32_t)(entry & 0x7FFu);
    if (!count || f != frame || lost->count > 64)
        return;
    static packet copy; /* network thread only */
    for (uint32_t i = 0; i < lost->count; i++) {
        uint16_t idx = lost->index[i];
        if (idx >= count)
            continue;
        packet *p = &g_ring[(start + idx) % RING];
        if (__atomic_exchange_n(&p->lock, 1, __ATOMIC_ACQUIRE))
            continue; /* writer is overwriting this slot right now */
        int hit = p->holds == frame && p->video.index == idx &&
                  p->video.header.size >= sizeof(avr_video) &&
                  p->video.header.size <= sizeof(avr_video) + AVR_CHUNK;
        if (hit)
            memcpy(&copy.video, &p->video, p->video.header.size);
        __atomic_store_n(&p->lock, 0, __ATOMIC_RELEASE);
        if (hit)
            send_to(&g_peer, &copy.video, copy.video.header.size);
    }
}

/* A picture goes out in short bursts, because Wi-Fi loses the end of a long one. How long to rest between them
 * depends on the network: one that loses packets gets them farther apart, before the picture gets worse, and
 * a clean one closer again, little by little. Never more than a third of the time until the next picture. */
#define BURST 12u
#define GAP_US 200u
#define MAX_GAP_US 800u
#define GAP_TOTAL_US 5000u
#define GAP_CLEAN 20u /* reports without loss before trying a shorter one */
static uint32_t g_gap = GAP_US;

static void spread(const avr_stats *stats)
{
    static uint32_t clean, logged;
    uint64_t lost = stats->lost_packets, total = lost + stats->packets;
    uint32_t current = __atomic_load_n(&g_gap, __ATOMIC_RELAXED), gap = current;
    if (total < 100)
        return; /* too few to say anything */
    if (stats->lost_frames || lost * 50 > total) {
        clean = 0;
        gap = gap + gap / 2 > MAX_GAP_US ? MAX_GAP_US : gap + gap / 2;
    } else if (lost * 200 > total) {
        clean = 0;
    } else if (gap > GAP_US && ++clean >= GAP_CLEAN) {
        clean = 0;
        gap = gap - gap / 8 < GAP_US ? GAP_US : gap - gap / 8;
    }
    if (gap > current && vr_should_log(&logged))
        vr_log("  net: %u of %u packets lost, bursts %u us apart\n", stats->lost_packets,
               total > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)total, gap);
    __atomic_store_n(&g_gap, gap, __ATOMIC_RELAXED);
}

static uint32_t gap_for(uint32_t packets)
{
    uint32_t gaps = (packets - 1) / BURST, gap = __atomic_load_n(&g_gap, __ATOMIC_RELAXED);
    return gaps && gap > GAP_US && gap * gaps > GAP_TOTAL_US
               ? GAP_TOTAL_US / gaps > GAP_US ? GAP_TOTAL_US / gaps : GAP_US : gap;
}

void net_video(const avr_frame *frame, const uint8_t *data, uint32_t size)
{
    uint32_t session = __atomic_load_n(&g_session, __ATOMIC_ACQUIRE);
    os_address peer = peer_address();
    if (!session || !peer.address)
        return;
    if (resting()) { /* the headset lost what comes next anyway */
        __atomic_store_n(&g_want_key, 1, __ATOMIC_RELEASE);
        return;
    }
    if (size > AVR_MAX_CHUNKS * AVR_CHUNK - sizeof(*frame)) {
        vr_log("  net: a picture of %u bytes does not fit\n", size);
        __atomic_store_n(&g_want_key, 1, __ATOMIC_RELEASE);
        return;
    }
    uint32_t total = size + (uint32_t)sizeof(*frame), count = (total + AVR_CHUNK - 1) / AVR_CHUNK;
    uint32_t start = g_next, done = 0, gap = gap_for(count);
    uint64_t packed = ((uint64_t)frame->frame << 22) | ((uint64_t)(start & (RING - 1)) << 11) | (uint64_t)count;
    __atomic_store_n(&g_frames[frame->frame % FRAMES], packed, __ATOMIC_RELEASE);
    static packet fallback; /* video thread only: used if resend() holds a wrapped slot */
    for (uint32_t i = 0; i < count; i++) {
        if (resting() || __atomic_load_n(&g_session, __ATOMIC_ACQUIRE) != session) {
            __atomic_store_n(&g_want_key, 1, __ATOMIC_RELEASE);
            break;
        }
        packet *p = &g_ring[(start + i) % RING];
        int locked = !__atomic_exchange_n(&p->lock, 1, __ATOMIC_ACQUIRE);
        packet *dst = locked ? p : &fallback;
        uint32_t chunk = total - done < AVR_CHUNK ? total - done : AVR_CHUNK, at = 0;
        if (!i) {
            memcpy(dst->data, frame, sizeof(*frame));
            at = sizeof(*frame);
        }
        memcpy(dst->data + at, data + done + at - sizeof(*frame), chunk - at);
        dst->video = (avr_video){header_of(AVR_VIDEO, sizeof(avr_video) + chunk, session), frame->frame,
                                 (uint16_t)i, (uint16_t)count, total, vr_time_us()};
        if (locked) {
            dst->holds = frame->frame;
            __atomic_store_n(&p->lock, 0, __ATOMIC_RELEASE);
        }
        send_to(&peer, &dst->video, sizeof(avr_video) + chunk);
        done += chunk;
        if (i % BURST == BURST - 1 && i + 1 < count)
            sceKernelUsleep(gap);
    }
    g_next = start + count;
    __atomic_fetch_add(&g_sent_bytes, done, __ATOMIC_RELAXED);
}

void net_sound(const int16_t *samples, uint32_t sequence, uint64_t time)
{
    uint32_t session = __atomic_load_n(&g_session, __ATOMIC_ACQUIRE);
    os_address peer = peer_address();
    if (!session || !peer.address || resting())
        return;
    avr_sound sound = {.header = header_of(AVR_SOUND, sizeof(sound), session), .sequence = sequence,
                       .time = time};
    memcpy(sound.samples, samples, sizeof(sound.samples));
    send_to(&peer, &sound, sizeof(sound));
}

void net_rumble(int hand, uint8_t strength)
{
    static uint8_t now[2];
    __atomic_store_n(&now[hand & 1], strength, __ATOMIC_RELAXED);
    uint32_t session = __atomic_load_n(&g_session, __ATOMIC_ACQUIRE);
    os_address peer = peer_address();
    if (!session || !peer.address || resting())
        return;
    avr_rumble rumble = {header_of(AVR_RUMBLE, sizeof(rumble), session),
                         {__atomic_load_n(&now[0], __ATOMIC_RELAXED),
                          __atomic_load_n(&now[1], __ATOMIC_RELAXED)}};
    send_to(&peer, &rumble, sizeof(rumble));
}

/* ---- receiving ---- */

int net_connected(void)
{
    return __atomic_load_n(&g_session, __ATOMIC_ACQUIRE) != 0;
}

int net_take_key(void)
{
    return __atomic_exchange_n(&g_want_key, 0, __ATOMIC_ACQ_REL);
}

uint32_t net_bitrate(void)
{
    return __atomic_load_n(&g_kbits, __ATOMIC_RELAXED);
}

int net_headset(avr_device *device, uint32_t *latency_us)
{
    uint32_t session = __atomic_load_n(&g_session, __ATOMIC_ACQUIRE);
    net_device_copy copy;
    *latency_us = __atomic_load_n(&g_stats_latency, __ATOMIC_RELAXED);
    if (session && stream_take(&g_headset_pass, g_headset_copies, &copy, sizeof(copy)) &&
        copy.device.header.session == session) {
        *device = copy.device;
        return 1;
    }
    memset(device, 0, sizeof(*device));
    device->battery = 255;
    return session != 0;
}

int net_depth(void)
{
    return __atomic_load_n(&g_depth, __ATOMIC_ACQUIRE);
}

int net_view(float tangents[4])
{
    uint32_t session = __atomic_load_n(&g_session, __ATOMIC_ACQUIRE);
    net_view_copy copy;
    if (!session || !stream_take(&g_view_pass, g_view_copies, &copy, sizeof(copy)) ||
        copy.view.header.session != session)
        return 0;
    for (int i = 0; i < 4; i++) {
        tangents[i] = copy.view.tangents[i];
        if (!(tangents[i] > 0.5f && tangents[i] < 4.0f))
            return 0;
    }
    return 1;
}

int net_losing(void)
{
    uint64_t pkts = __atomic_load_n(&g_stats_pkts, __ATOMIC_RELAXED);
    uint64_t packets = (uint32_t)pkts, lost = pkts >> 32;
    return __atomic_load_n(&g_stats_lost_frames, __ATOMIC_RELAXED) || lost * 25 > packets + lost;
}

/* ---- automatic bitrate ----
 * The headset reports twice a second. Loss or a growing delay cuts the rate at once; it comes back in
 * small steps, and the closer to the rate that failed, the longer it waits. Each failed try doubles
 * that wait, so a network that only takes part of the rate settles instead of going up and down.
 *
 * A picture with more in it is also slower to draw, to compress and to show, whatever the network: each
 * size of picture has its own usual delay. */

#define DELAY_MARGIN 25000u /* us above the usual */
#define DECODE_MARGIN 12000u
#define LATE_MARGIN 8000u /* the same as DELAY_MARGIN, when the headset saw the image freeze */
#define SETTLE 3u     /* reports until a cut shows in the numbers */
#define TRY 12u       /* a problem this soon after a raise was caused by it */
#define CLIMB 6u      /* clean reports per step, far from the rate that failed */
#define PATIENCE 20u  /* the same, close to it */
#define MAX_PATIENCE 240u
#define SIZES 16u
#define HEAVIER 40000u /* us a larger picture may take beyond the smaller one before it, at most */

typedef struct {
    uint32_t delay, decode; /* us; 0 = none seen */
} usual_delay;

static struct {
    uint32_t wait, bad, clean, since_raise, patience;
    uint32_t failed; /* the rate that was too much; 0 = none known */
    usual_delay usual[SIZES]; /* by size of the picture */
    uint32_t last_delay;
    uint32_t cut_from, cut_delay, cut_decode; /* before a cut made only for delay; 0 = none to judge */
} g_adapt;

static void adapt_reset(void)
{
    memset(&g_adapt, 0, sizeof(g_adapt));
    g_adapt.patience = PATIENCE;
    g_adapt.since_raise = TRY;
}

/* The usual value is the lowest seen. It creeps up, so that a lasting change that has nothing to do with
 * the rate stops counting after a few minutes. */
static int above_usual(uint32_t *usual, uint32_t value, uint32_t margin)
{
    if (!value)
        return 0; /* not measured yet */
    if (!*usual || value < *usual)
        *usual = value;
    *usual += (value - *usual) / 256;
    return value - *usual > margin;
}

/* Two steps for each doubling: 4, 6, 8, 12, 16, 24... packets. */
static uint32_t size_of(uint64_t packets, uint32_t frames)
{
    uint64_t each = packets / (frames ? frames : 1);
    uint32_t step = 0;
    for (uint64_t limit = 4; step < SIZES - 1; limit *= 2, step += 2) {
        if (each < limit)
            return step;
        if (each < limit + limit / 2)
            return step + 1;
    }
    return SIZES - 1;
}

/* The first report of a size may already be a slow one, so it is held against its neighbours: no slower
 * than a larger picture, and not much slower than a smaller one. */
static usual_delay *usual_of(uint32_t size, uint32_t delay, uint32_t decode)
{
    usual_delay *own = &g_adapt.usual[size];
    if (own->delay || !delay)
        return own;
    uint64_t most = 0xFFFFFFFFu, most_decode = 0xFFFFFFFFu;
    for (uint32_t i = size; i-- > 0;)
        if (g_adapt.usual[i].delay) {
            most = (uint64_t)g_adapt.usual[i].delay + HEAVIER;
            most_decode = (uint64_t)g_adapt.usual[i].decode + DECODE_MARGIN;
            break;
        }
    for (uint32_t i = size + 1; i < SIZES; i++)
        if (g_adapt.usual[i].delay) {
            most = g_adapt.usual[i].delay < most ? g_adapt.usual[i].delay : most;
            most_decode = g_adapt.usual[i].decode < most_decode ? g_adapt.usual[i].decode : most_decode;
            break;
        }
    own->delay = delay < most ? delay : (uint32_t)(most > 0xFFFFFFFFu ? 0xFFFFFFFFu : most);
    own->decode = decode < most_decode ? decode : (uint32_t)(most_decode > 0xFFFFFFFFu ? 0xFFFFFFFFu : most_decode);
    return own;
}

static void adapt(const avr_stats *stats)
{
    uint32_t limit = (uint32_t)CONFIG->bitrate, current = __atomic_load_n(&g_kbits, __ATOMIC_RELAXED);
    uint32_t now = current, late = g_late;
    g_late = 0;
    if (!CONFIG->adaptive || (!stats->packets && !stats->lost_packets && !stats->lost_frames))
        return; /* no video in this report */
    uint32_t low = limit / 3 > MIN_KBITS ? limit / 3 : MIN_KBITS;
    low = low > limit ? limit : low;
    uint64_t lost = stats->lost_packets, total = lost + stats->packets;
    int heavy = stats->lost_frames > 2 || lost * 10 > total;
    /* A black screen takes a few packets: how fast those arrive says nothing about a real picture. */
    int slow = 0;
    usual_delay *usual = &g_adapt.usual[size_of(total, stats->frames)];
    if (stats->frames && total * AVR_CHUNK * 16 / 1000 >= now / 3) {
        usual = usual_of((uint32_t)(usual - g_adapt.usual), stats->latency_us, stats->decode_us);
        slow = above_usual(&usual->delay, stats->latency_us, late > 1 ? LATE_MARGIN : DELAY_MARGIN) |
               above_usual(&usual->decode, stats->decode_us, DECODE_MARGIN);
    }
    /* The queue is already emptying: another cut would be too much. */
    int easing = slow && g_adapt.last_delay > stats->latency_us &&
                 g_adapt.last_delay - stats->latency_us > 3000;
    g_adapt.last_delay = stats->latency_us;
    if (g_adapt.since_raise < TRY)
        g_adapt.since_raise++;
    if (g_adapt.wait) {
        g_adapt.wait--;
        return;
    }
    if (!slow || heavy)
        g_adapt.cut_from = 0;
    if (g_adapt.cut_from && now <= low) {
        uint32_t before = g_adapt.cut_from;
        g_adapt.cut_from = 0;
        if ((uint64_t)stats->latency_us + 10000 > g_adapt.cut_delay &&
            (uint64_t)stats->decode_us + DECODE_MARGIN / 2 > g_adapt.cut_decode) {
            /* Even the lowest rate changed nothing: this is what the game takes, not the network. */
            memset(g_adapt.usual, 0, sizeof(g_adapt.usual));
            *usual = (usual_delay){stats->latency_us, stats->decode_us};
            g_adapt.failed = g_adapt.bad = 0;
            __atomic_store_n(&g_kbits, before, __ATOMIC_RELAXED);
            return;
        }
    }

    /* Every Wi-Fi loses a packet now and then, and they are sent again: one light report is no reason. */
    if (heavy || stats->lost_frames > 1 || lost * 25 > total || (slow && !easing)) {
        g_adapt.clean = 0;
        g_adapt.bad += heavy ? 2 : 1;
        if (g_adapt.bad < 2)
            return;
        int trying = g_adapt.since_raise < TRY;
        g_adapt.failed = now;
        if (trying && g_adapt.patience < MAX_PATIENCE)
            g_adapt.patience *= 2;
        now = trying ? now - now / 8 : now - now / 4;
        now = now < low ? low : now;
        g_adapt.bad = 0;
        if (!g_adapt.cut_from && !heavy && stats->lost_frames <= 1 && lost * 25 <= total && now != current) {
            g_adapt.cut_from = current;
            g_adapt.cut_delay = stats->latency_us;
            g_adapt.cut_decode = stats->decode_us;
        }
        g_adapt.wait = SETTLE;
        g_adapt.since_raise = TRY;
        static uint32_t logged;
        if (now != current && vr_should_log(&logged))
            vr_log("  net: bitrate %u -> %u (frames lost %u, packets %u of %u, delay %u us, usual %u, "
                   "decode %u us, usual %u)\n", current, now, stats->lost_frames, stats->lost_packets,
                   total > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)total, stats->latency_us, usual->delay,
                   stats->decode_us, usual->decode);
    } else {
        g_adapt.bad = 0;
        if (slow || stats->lost_frames || now >= limit)
            return;
        uint32_t step = limit / 20;
        int close = g_adapt.failed && now + step >= g_adapt.failed / 10 * 9;
        if (++g_adapt.clean < (close ? g_adapt.patience : CLIMB))
            return;
        g_adapt.clean = 0;
        g_adapt.since_raise = 0;
        if (now > g_adapt.failed)
            g_adapt.failed = 0; /* it fits now */
        now += step;
    }
    __atomic_store_n(&g_kbits, now > limit ? limit : now, __ATOMIC_RELAXED);
}

static void reset_stats_live(void)
{
    memset(&g_stats, 0, sizeof(g_stats));
    __atomic_store_n(&g_stats_pkts, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_stats_lost_frames, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_stats_latency, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_stats_decode, 0, __ATOMIC_RELAXED);
}

static void join(const avr_join *join_, const os_address *from, uint64_t now)
{
    char name[33];
    int length = 0;
    for (; length < 32 && join_->name[length]; length++)
        name[length] = join_->name[length] >= ' ' && join_->name[length] < 127
                           ? join_->name[length] : '?';
    name[length] = '\0';
    uint32_t current = __atomic_load_n(&g_session, __ATOMIC_ACQUIRE);
    int same = current && g_device == join_->device;
    if (current && !same)
        return; /* another headset is in use */
    if (same && from->address != g_peer.address && now - g_heard < ALIVE_US)
        return; /* the same headset by another way: the first one stays */
    if (!same && CONFIG->daemon && !paired(join_->device, name)) {
        send_session(from, AVR_REFUSED);
        return;
    }
    set_peer(from);
    g_heard = now;
    g_last_state = 0; /* the app may have opened again and restarted the count */
    if (!same) {
        uint32_t session = (uint32_t)(now ^ join_->device) | 1;
        memcpy(g_name, name, sizeof(name));
        net_name_copy peer_name = {.session = session};
        memcpy(peer_name.name, name, sizeof(name));
        stream_publish(&g_name_pass.fresh, g_name_copies, &peer_name, sizeof(peer_name));
        g_device = join_->device;
        reset_stats_live();
        __atomic_store_n(&g_depth, join_->depth, __ATOMIC_RELEASE);
        adapt_reset();
        __atomic_store_n(&g_gap, GAP_US, __ATOMIC_RELAXED);
        __atomic_store_n(&g_session, session, __ATOMIC_RELEASE);
        vr_log("  headset connected: %s at %d.%d.%d.%d\n", name, from->address & 255,
               from->address >> 8 & 255, from->address >> 16 & 255, from->address >> 24);
    }
    __atomic_store_n(&g_want_key, 1, __ATOMIC_RELEASE);
    send_session(from, AVR_ACCEPTED);
}

/* It comes more than once. The disk may take long: another thread writes it. */
static void keep_mark(const avr_mark *mark)
{
    static uint32_t last;
    if (mark->number == last || mark->count > AVR_MOMENTS || __atomic_load_n(&g_mark_new, __ATOMIC_ACQUIRE))
        return;
    last = mark->number;
    g_mark = *mark;
    __atomic_store_n(&g_mark_new, 1, __ATOMIC_RELEASE);
    stream_mark();
}

static void write_mark(void)
{
    if (!__atomic_load_n(&g_mark_new, __ATOMIC_ACQUIRE))
        return;
    vr_log("  MARK %u: battery %u, heat %u; each half second before it, oldest first:\n", g_mark.number,
           g_mark.battery, g_mark.thermal);
    for (int i = 0; i < g_mark.count; i++) {
        const avr_moment *m = &g_mark.moment[i];
        vr_log("    %u fps on %u Hz, %u late, %u slow, %u extra, %u ms, network %u ms, %u kbit/s, %u lost\n", m->fps,
               m->hz, m->late, m->slow, m->extra, m->delay_ms, m->trip_ms, m->kbits, m->lost);
    }
    __atomic_store_n(&g_mark_new, 0, __ATOMIC_RELEASE);
}

/* The game draws at the beat of our vblank. Shifting it until the pictures arrive just before the display
 * needs them takes out the time they would wait there. Half of the way a second, at most 0.5%: nobody sees. */
static void pace(int32_t later_us, uint64_t now)
{
    if (!CONFIG->follow || !g_api->pace || net_source != AVR_FROM_GAME)
        return;
    g_paced = now;
    g_api->pace(0, later_us < -10000 ? -5000 : later_us > 10000 ? 5000 : later_us / 2);
}

static void leave(const char *why)
{
    vr_log("  headset disconnected: %s\n", why);
    __atomic_store_n(&g_session, 0, __ATOMIC_RELEASE);
    reset_stats_live();
    if (g_paced && g_api->pace) {
        g_paced = 0;
        g_api->pace(0, 0);
    }
    pose_forget();
    pad_forget();
}

static void receive(const uint8_t *data, int64_t size, const os_address *from, uint64_t now)
{
    const avr_header *head = (const avr_header *)data;
    if (size < (int64_t)sizeof(*head) || head->magic != AVR_MAGIC ||
        head->version != AVR_VERSION || head->size != size)
        return;
#define IS(kind, type_) (head->type == (kind) && size == (int64_t)sizeof(type_))
    if (IS(AVR_JOIN, avr_join)) {
        join((const avr_join *)data, from, now);
        return;
    }
    uint32_t session = __atomic_load_n(&g_session, __ATOMIC_ACQUIRE);
    if (!session || head->session != session || from->address != g_peer.address)
        return;
    g_heard = now;
    if (from->address != g_peer.address || from->port != g_peer.port)
        set_peer(from);
    if (IS(AVR_STATE, avr_state)) {
        const avr_state *state = (const avr_state *)data;
        if (g_last_state && (int32_t)(state->sequence - g_last_state) <= 0)
            return; /* came out of order */
        g_last_state = state->sequence;
        pose_receive(state, now);
        pad_receive(state, now);
    } else if (IS(AVR_PAD, avr_pad)) {
        pad_direct((const avr_pad *)data);
    } else if (IS(AVR_LOST, avr_lost)) {
        resend((const avr_lost *)data);
    } else if (IS(AVR_KEY, avr_key)) {
        __atomic_store_n(&g_want_key, 1, __ATOMIC_RELEASE);
    } else if (IS(AVR_ASK_CLOCK, avr_clock)) {
        avr_clock clock = {header_of(AVR_CLOCK, sizeof(clock), session), ((const avr_clock *)data)->asked,
                           vr_time_us()};
        send_to(&g_peer, &clock, sizeof(clock));
    } else if (IS(AVR_STATS, avr_stats)) {
        g_stats = *(const avr_stats *)data;
        __atomic_store_n(&g_stats_pkts, (uint64_t)g_stats.lost_packets << 32 | g_stats.packets,
                         __ATOMIC_RELAXED);
        __atomic_store_n(&g_stats_lost_frames, g_stats.lost_frames, __ATOMIC_RELAXED);
        __atomic_store_n(&g_stats_latency, g_stats.latency_us, __ATOMIC_RELAXED);
        __atomic_store_n(&g_stats_decode, g_stats.decode_us, __ATOMIC_RELAXED);
        spread(&g_stats);
        adapt(&g_stats);
    } else if (IS(AVR_DEVICE, avr_device)) {
        net_device_copy copy = {*(const avr_device *)data};
        stream_publish(&g_headset_pass.fresh, g_headset_copies, &copy, sizeof(copy));
    } else if (IS(AVR_VIEW, avr_view)) {
        net_view_copy copy = {*(const avr_view *)data};
        stream_publish(&g_view_pass.fresh, g_view_copies, &copy, sizeof(copy));
    } else if (IS(AVR_PACE, avr_pace)) {
        pace(((const avr_pace *)data)->later_us, now);
    } else if (IS(AVR_STALL, avr_stall)) {
        const avr_stall *stall = (const avr_stall *)data;
        static uint32_t logged;
        g_late = stall->late;
        if (vr_should_log(&logged))
            vr_log("  headset: %u pictures late, %u the game was slow with, the longest wait %u us; delay %u us, "
                   "%u kbit/s\n", stall->late, stall->game, stall->longest_us, g_stats.latency_us,
                   net_bitrate());
    } else if (IS(AVR_MARK, avr_mark)) {
        keep_mark((const avr_mark *)data);
    } else if (IS(AVR_BYE, avr_header)) {
        leave("the app closed");
    }
}

static void write_status(uint64_t elapsed_us)
{
    static uint64_t last_bytes;
    uint64_t bytes = __atomic_load_n(&g_sent_bytes, __ATOMIC_RELAXED);
    uint32_t session = __atomic_load_n(&g_session, __ATOMIC_ACQUIRE);
    net_name_copy peer_name = {0};
    int has_name = session && stream_take(&g_name_pass, g_name_copies, &peer_name, sizeof(peer_name)) &&
                   peer_name.session == session;
    uint64_t pkts = __atomic_load_n(&g_stats_pkts, __ATOMIC_RELAXED);
    char text[1024];
    size_t size = vr_text(text, sizeof(text), "time=%u\ntitle=%s\nconnected=%d\nheadset=%s\n"
                          "kbits=%u\ntarget_kbits=%u\nlost_frames=%u\nlost_packets=%u\n"
                          "latency_us=%u\ndecode_us=%u\n", (uint32_t)os_unix_time(),
                          g_api->title, session != 0, has_name ? peer_name.name : "",
                          (uint32_t)((bytes - last_bytes) * 8000 / (elapsed_us + 1)), net_bitrate(),
                          __atomic_load_n(&g_stats_lost_frames, __ATOMIC_RELAXED),
                          (uint32_t)(pkts >> 32),
                          __atomic_load_n(&g_stats_latency, __ATOMIC_RELAXED),
                          __atomic_load_n(&g_stats_decode, __ATOMIC_RELAXED));
    last_bytes = bytes;
    size += stream_status(text + size, sizeof(text) - size);
    os_write_file(STREAM_STATUS, text, size);
}

static void *notes_thread(void *arg)
{
    (void)arg;
    uint64_t last = vr_time_us();
    while (__atomic_load_n(&g_running, __ATOMIC_ACQUIRE)) {
        uint64_t now = vr_time_us();
        if (now - last > STATUS_US) {
            write_status(now - last);
            last = now;
        }
        write_mark();
        sceKernelUsleep(20000);
    }
    return 0;
}

static int open_socket(void)
{
    int fd = socket(2, 2, 0);
    if (fd < 0)
        return -1;
    int on = 1, send_buffer = 1 << 20, receive_buffer = 1 << 18;
    os_time timeout = {0, 10000};
    int a = setsockopt(fd, OS_SOCKET, OS_BROADCAST, &on, sizeof(on));
    int b = setsockopt(fd, OS_SOCKET, OS_SEND_BUFFER, &send_buffer, sizeof(send_buffer));
    int c = setsockopt(fd, OS_SOCKET, OS_RECEIVE_BUFFER, &receive_buffer, sizeof(receive_buffer));
    int d = setsockopt(fd, OS_SOCKET, OS_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    int f = setsockopt(fd, OS_SOCKET, OS_SEND_TIMEOUT, &timeout, sizeof(timeout));
    /* Class 5: the access point puts it in the queue of video, ahead of downloads. Refused = only that. */
    int service = 5 << 5, e = setsockopt(fd, OS_IP, OS_SERVICE, &service, sizeof(service));
    vr_log("  net: socket %d, options %d %d %d %d %d %d\n", fd, a, b, c, d, f, e);
    if (!d)
        return fd;
    close(fd); /* with no limit on the wait, the thread would never end */
    return -1;
}

/* The network went away and came back, maybe with another address: a socket the system gave up on is
 * replaced. The new one enters before the old one closes, so no other thread uses a closed number. */
static void renew_socket(uint64_t now)
{
    if (g_renewed && now - g_renewed < 5000000)
        return;
    g_renewed = now;
    int fresh = open_socket();
    if (fresh < 0)
        return;
    int old = __atomic_exchange_n(&g_socket, fresh, __ATOMIC_ACQ_REL);
    __atomic_store_n(&g_refused, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_rest_until, 0, __ATOMIC_RELEASE);
    sceKernelUsleep(20000);
    if (old >= 0)
        close(old);
    send_game(); /* gives it a port */
    if (__atomic_load_n(&g_session, __ATOMIC_ACQUIRE))
        send_session(&g_peer, AVR_ACCEPTED); /* tells the headset the new port right away */
}

static void *net_thread(void *arg)
{
    (void)arg;
    static uint8_t data[2048];
    uint64_t last_hello = 0, last_session = 0;
    uint64_t last_game = 0, called = 0;
    uint32_t errors = 0;
    int could = 0;
    while (__atomic_load_n(&g_running, __ATOMIC_ACQUIRE)) {
        int fd = __atomic_load_n(&g_socket, __ATOMIC_ACQUIRE);
        if (fd < 0) {
            sceKernelUsleep(50000);
            renew_socket(vr_time_us());
            continue;
        }
        os_address from;
        uint32_t length = sizeof(from);
        uint64_t before = vr_time_us();
        int64_t size = recvfrom(fd, data, sizeof(data), 0, &from, &length);
        uint64_t now = vr_time_us();
        int broken = size < 0 && now - before < 1000;
        if (broken)
            sceKernelUsleep(5000); /* an error at once: do not spin */
        errors = broken ? errors + 1 : 0;
        uint32_t session = __atomic_load_n(&g_session, __ATOMIC_ACQUIRE);
        uint32_t refused = __atomic_load_n(&g_refused, __ATOMIC_RELAXED);
        if (errors > 200 || refused > REFUSED_LIMIT * 8 || (!session && refused >= 8)) {
            errors = 0;
            renew_socket(now);
        }
        if (size > 0)
            receive(data, size, &from, now);
        session = __atomic_load_n(&g_session, __ATOMIC_ACQUIRE);
        if (session && now - g_heard > ALIVE_US) {
            leave("no answer");
            session = 0;
        }
        if (g_paced && now - g_paced > ALIVE_US) {
            g_paced = 0;
            g_api->pace(0, 0);
        }
        int may = net_may_call();
        if (net_source == AVR_FROM_GAME && CONFIG->daemon &&
            (may != could || now - last_game > GAME_US)) {
            last_game = now;
            send_game();
        }
        if (may && !could)
            called = now;
        could = may;
        if (session && !may) {
            avr_header bye = header_of(AVR_BYE, sizeof(bye), session);
            send_to(&g_peer, &bye, sizeof(bye));
            leave("it is the turn of the other side");
            session = 0;
        }
        if (session && now - last_session > SESSION_US) {
            last_session = now;
            send_session(&g_peer, AVR_ACCEPTED);
        }
        /* A moment for the other side to let go of the encoder and the headset. */
        if (!session && may && now - called > HANDOVER_US && now - last_hello > HELLO_US) {
            uint32_t seen[8], count = CONFIG->daemon ? seen_headsets(seen, 8, 30) : 0;
            last_hello = now;
            if (CONFIG->headset)
                send_hello(CONFIG->headset);
            for (uint32_t i = 0; i < count; i++)
                send_hello(seen[i]);
            send_hello(BROADCAST);
        }
    }
    return 0;
}

int net_start(void)
{
    int fd = open_socket();
    if (fd < 0) {
        vr_log("  net: no socket\n");
        return -1;
    }
    __atomic_store_n(&g_socket, fd, __ATOMIC_RELEASE);
    __atomic_store_n(&g_kbits, (uint32_t)CONFIG->bitrate, __ATOMIC_RELAXED);
    __atomic_store_n(&g_refused, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_rest_until, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_peer_ep, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_session, 0, __ATOMIC_RELEASE);
    reset_stats_live();
    g_renewed = 0;
    __atomic_store_n(&g_running, 1, __ATOMIC_RELEASE);
    /* The first send gives the socket a port: before it nothing can arrive. */
    send_game();
    if (os_thread(&g_thread, net_thread, "othervisor-net")) {
        int old = __atomic_exchange_n(&g_socket, -1, __ATOMIC_ACQ_REL);
        if (old >= 0)
            close(old);
        __atomic_store_n(&g_running, 0, __ATOMIC_RELEASE);
        return -1;
    }
    if (os_thread(&g_notes, notes_thread, "othervisor-notes"))
        g_notes = 0; /* only the page goes without news */
    return 0;
}

void net_stop(void)
{
    if (!__atomic_exchange_n(&g_running, 0, __ATOMIC_ACQ_REL))
        return;
    scePthreadJoin(g_thread, 0);
    if (g_notes)
        scePthreadJoin(g_notes, 0);
    uint32_t session = __atomic_load_n(&g_session, __ATOMIC_ACQUIRE);
    if (session) {
        avr_header bye = header_of(AVR_BYE, sizeof(bye), session);
        send_to(&g_peer, &bye, sizeof(bye));
        leave("the game closed VR");
    }
    int old = __atomic_exchange_n(&g_socket, -1, __ATOMIC_ACQ_REL);
    sceKernelUsleep(5000); /* any in-flight send_to() finishes before the descriptor closes */
    if (old >= 0)
        close(old);
}
