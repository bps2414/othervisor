// SPDX-License-Identifier: GPL-3.0-or-later
//
// Crooked packets on the headset side. client.cpp comes in whole, with receive() open, so that each
// packet arrives in a block of the exact size: ASan reports one byte read too many.
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <time.h>
#include <unistd.h>
#include <vector>
#define private public
#include "../quest/src/client.cpp"
#undef private

#include "case.h"

static const uint32_t PEER = 0x0100007F, SESSION = 77;
static const uint16_t PORT = 1234;

struct Test {
    Client client;
    uint64_t now = 1000000;
    uint32_t sounds = 0;

    Test()
    {
        client.on_sound = [this](const avr_sound &s) { sounds += s.samples[479] != 1; };
        client.on_rumble = [](const uint8_t *) {};
        avr_session session{};
        session.header = {AVR_MAGIC, AVR_VERSION, AVR_SESSION, sizeof(session), SESSION};
        session.state = AVR_ACCEPTED;
        deliver(&session, sizeof(session));
        CHECK(client.link() == Link::Connected);
    }
    void deliver(const void *data, size_t size, uint32_t address = PEER)
    {
        std::vector<uint8_t> exact(static_cast<const uint8_t *>(data),
                                   static_cast<const uint8_t *>(data) + size);
        exact.shrink_to_fit();
        client.receive(exact.data(), size, address, PORT, now);
    }
    void video(uint32_t frame, uint32_t index, uint32_t count, uint32_t bytes, size_t size, bool key = true)
    {
        std::vector<uint8_t> packet(sizeof(avr_video) + size, static_cast<uint8_t>(frame));
        avr_video head{};
        head.header = {AVR_MAGIC, AVR_VERSION, AVR_VIDEO, static_cast<uint16_t>(packet.size()), SESSION};
        head.frame = frame, head.index = static_cast<uint16_t>(index);
        head.count = static_cast<uint16_t>(count), head.bytes = bytes;
        memcpy(packet.data(), &head, sizeof(head));
        if (!index && size > 4)
            packet[sizeof(head) + 4] = key;
        deliver(packet.data(), packet.size());
    }
    size_t queued() { return client.queue_.size(); }
    size_t memory()
    {
        size_t total = 0;
        for (auto &[number, pending] : client.pending_)
            total += pending.data.size();
        return total;
    }
};

// ---- cases ----

static void sizes()
{
    Test t;
    uint8_t data[2048] = {};
    for (int kind = 0; kind < 256; kind++)
        for (size_t size = 0; size <= sizeof(data); size += kind < 40 && size < sizeof(avr_sound) + 8 ? 1 : 97)
            for (int honest = 0; honest < 2; honest++) {
                avr_header head{AVR_MAGIC, AVR_VERSION, static_cast<uint8_t>(kind),
                                static_cast<uint16_t>(honest ? size : sizeof(avr_sound)), SESSION};
                memcpy(data, &head, sizeof(head));
                t.deliver(data, size);
                if (t.client.link() != Link::Connected) { // it was a BYE
                    CHECK(kind == AVR_BYE && honest && size == sizeof(avr_header));
                    t.client.link_ = Link::Connected;
                    t.client.peer_ = PEER, t.client.session_id_ = SESSION;
                }
            }
    CHECK(!t.queued());
}

static void fragments()
{
    Test t;
    const uint32_t C = AVR_CHUNK, F = sizeof(avr_frame);
    const struct { uint32_t index, count, bytes; size_t size; } bad[] = {
        {0, 0, 1000, 1000},         {5, 5, C * 5, C},           {65535, 65535, 0xFFFFFFFF, C},
        {0, 65535, C * 4, C},       {0, AVR_MAX_CHUNKS + 1, C * 4, C}, {0, 1, 0, 100},
        {0, 1, F, F},               {0, 1, F - 1, F - 1},       {0, 1, 0xFFFFFFFF, C},
        {1, 2, C + 10, 11},         {1, 2, C + 10, C},          {0, 2, C * 2 + 1, C},
        {0, 2, C * 2, C - 1},       {0, 1, 200, 201},           {1535, 1536, C, C},
        {1, 3, C + 10, C},          {0, 10, C, C},              {0, 2, 500, 500}};
    for (auto &b : bad) {
        t.video(1, b.index, b.count, b.bytes, b.size);
        CHECK(t.client.pending_.empty() && !t.queued(), "accepted %u/%u of %u with %zu", b.index, b.count,
              b.bytes, b.size);
        t.client.pending_.clear();
    }
    // The same picture changing size in the middle does not write outside the first one.
    t.video(2, 0, 2, C + 100, C);
    t.video(2, 1500, 1536, C * 1536, C);
    t.video(2, 1, 2, C + 100, 100);
    CHECK(t.queued() == 1);
    // Repeated, out of order and from the past.
    t.video(3, 1, 2, C + 100, 100);
    t.video(3, 1, 2, C + 100, 100);
    CHECK(t.queued() == 1);
    t.video(3, 0, 2, C + 100, C);
    t.video(3, 0, 2, C + 100, C);
    t.video(1, 0, 1, 500, 500);
    CHECK(t.queued() == 2, "%zu", t.queued());
}

// An end of picture shorter than the declared size: what did not arrive cannot be handed over.
static void short_end()
{
    Test t;
    t.video(1, 1, 2, AVR_CHUNK + 500, 100);
    t.video(1, 0, 2, AVR_CHUNK + 500, AVR_CHUNK);
    CHECK(!t.queued(), "handed over a picture with 400 bytes that never arrived");
}

static void strangers()
{
    Test t;
    avr_header bye{AVR_MAGIC, AVR_VERSION, AVR_BYE, sizeof(bye), SESSION};
    t.deliver(&bye, sizeof(bye), PEER ^ 1);
    bye.session++;
    t.deliver(&bye, sizeof(bye));
    bye.session--, bye.version++;
    t.deliver(&bye, sizeof(bye));
    CHECK(t.client.link() == Link::Connected);
    avr_session session{};
    session.header = {AVR_MAGIC, AVR_VERSION, AVR_SESSION, sizeof(session), 5};
    session.state = AVR_ACCEPTED;
    t.deliver(&session, sizeof(session), PEER ^ 1);
    CHECK(t.client.session_id_ == SESSION, "another PS5 took the session");
}

// Scattered picture numbers and huge pictures that never end: the memory has a ceiling.
static void memory_limit()
{
    Test t;
    size_t most = 0;
    for (uint32_t n = 1; n < 3000; n++) {
        t.video(n, 0, AVR_MAX_CHUNKS, AVR_MAX_CHUNKS * AVR_CHUNK, AVR_CHUNK, false);
        t.now += 2000;
        t.client.check_frames(t.now);
        most = std::max(most, t.memory());
    }
    CHECK(most < (65u << 20), "%zu MiB held", most >> 20);
}

static void decreasing_and_wrap()
{
    /* Decreasing huge frame numbers before any delivery must not grow pending_ without bound. */
    Test t;
    size_t most = 0;
    for (uint32_t n = 10000; n > 9500; n--) {
        t.video(n, 0, AVR_MAX_CHUNKS, AVR_MAX_CHUNKS * AVR_CHUNK, AVR_CHUNK, false);
        most = std::max(most, t.memory());
    }
    CHECK(most <= (64u << 20) && t.client.pending_.size() <= 32, "%zu MiB, %zu frames",
          most >> 20, t.client.pending_.size());

    /* Frame number wrap-around across UINT32_MAX -> 0 -> 1. */
    Test w;
    w.video(0xFFFFFFFEu, 0, 1, 500, 500, true);
    w.video(0xFFFFFFFFu, 0, 1, 500, 500, false);
    w.video(0u, 0, 1, 500, 500, false);
    w.video(1u, 0, 1, 500, 500, false);
    VideoFrame frame;
    uint32_t got[4] = {0};
    int count = 0;
    while (count < 4 && w.client.next_frame(frame, 0))
        got[count++] = frame.info.frame;
    CHECK(count == 4 && got[0] == 0xFFFFFFFEu && got[1] == 0xFFFFFFFFu && got[2] == 0u && got[3] == 1u,
          "got %d: %u %u %u %u", count, got[0], got[1], got[2], got[3]);

    /* Keyframe at 0xFFFFFFFF completing while newer frame 0 is in flight must NOT erase frame 0. */
    Test wk;
    wk.video(0xFFFFFFFFu, 0, 2, AVR_CHUNK + 100, AVR_CHUNK, true);
    wk.video(0u, 0, 2, AVR_CHUNK + 100, AVR_CHUNK, false);
    wk.video(0xFFFFFFFFu, 1, 2, AVR_CHUNK + 100, 100, true);
    wk.video(0u, 1, 2, AVR_CHUNK + 100, 100, false);
    int kcount = 0;
    uint32_t kgot[2] = {99, 99};
    while (kcount < 2 && wk.client.next_frame(frame, 0))
        kgot[kcount++] = frame.info.frame;
    CHECK(kcount == 2 && kgot[0] == 0xFFFFFFFFu && kgot[1] == 0u, "wrap key got %d: %u %u",
          kcount, kgot[0], kgot[1]);

    /* AVR_PROBE with id == 0 must be ignored when no probe is active. */
    avr_probe probe{};
    probe.header = {AVR_MAGIC, AVR_VERSION, AVR_PROBE, sizeof(probe), 0};
    probe.id = 0;
    probe.count = 10;
    w.deliver(&probe, sizeof(probe));
    CHECK(w.client.probe().received == 0, "accepted id=0 probe");

    /* Non-NUL-terminated 16-byte HELLO title. */
    avr_hello hello{};
    hello.header = {AVR_MAGIC, AVR_VERSION, AVR_HELLO, sizeof(hello), 0};
    memset(hello.title, 'X', sizeof(hello.title));
    w.deliver(&hello, sizeof(hello));
    CHECK(w.client.title().size() == 16);
}

static void random_packets()
{
    Test t;
    const char *seed = getenv("OTHERVISOR_RANDOM"); /* run.py --long */
    const int count = seed ? 200000 : 20000;
    srand(seed ? (unsigned)atoi(seed) : 5u);
    const struct { uint8_t type; size_t size; } kinds[] = {
        {AVR_HELLO, sizeof(avr_hello)}, {AVR_SESSION, sizeof(avr_session)}, {AVR_SOUND, sizeof(avr_sound)},
        {AVR_RUMBLE, sizeof(avr_rumble)}, {AVR_CLOCK, sizeof(avr_clock)}, {AVR_BYE, sizeof(avr_header)}};
    uint32_t delivered = 0;
    for (int n = 0; n < count; n++) {
        t.now += static_cast<uint64_t>(rand() % 3000);
        if (rand() % 3) {
            uint32_t count = static_cast<uint32_t>(rand() % 6), frame = t.client.last_seen_ + static_cast<uint32_t>(rand() % 7) - 3;
            uint32_t bytes = count * AVR_CHUNK - static_cast<uint32_t>(rand() % AVR_CHUNK);
            uint32_t index = static_cast<uint32_t>(rand()) % (count + 1);
            size_t size = AVR_CHUNK;
            if (index + 1 == count)
                size = bytes - index * AVR_CHUNK;
            switch (rand() % 12) { // now and then, an absurd field
            case 0: frame = static_cast<uint32_t>(rand()) * 3u; break;
            case 1: count = static_cast<uint32_t>(rand()); break;
            case 2: index = static_cast<uint32_t>(rand()); break;
            case 3: bytes = static_cast<uint32_t>(rand()) * 3u; break;
            case 4: size = static_cast<size_t>(rand()) % 1900 + 1; break;
            }
            t.video(frame, index, count, bytes, size, rand() % 2);
        } else {
            auto &kind = kinds[rand() % 6];
            size_t size = rand() % 8 ? kind.size : static_cast<size_t>(rand() % 2048);
            std::vector<uint8_t> data(size + 1);
            for (auto &b : data)
                b = static_cast<uint8_t>(rand());
            avr_header head{AVR_MAGIC, AVR_VERSION, kind.type, static_cast<uint16_t>(size),
                            t.client.session_id_.load()};
            if (size >= sizeof(head) && rand() % 16)
                memcpy(data.data(), &head, sizeof(head));
            t.deliver(data.data(), size);
        }
        if (t.client.link() == Link::Connected)
            t.client.check_frames(t.now);
        else {
            avr_session session{};
            session.header = {AVR_MAGIC, AVR_VERSION, AVR_SESSION, sizeof(session), SESSION};
            session.state = AVR_ACCEPTED;
            t.deliver(&session, sizeof(session));
        }
        VideoFrame frame;
        while (t.client.next_frame(frame, 0))
            delivered++;
        uint64_t at;
        t.client.to_ps5(t.now, at);
    }
    CHECK(delivered > 100, "only %u pictures: the test did not reach what matters", delivered);
}

int main()
{
    run_case("sizes from 0 to 2048, every type", sizes);
    run_case("fragments out of range", fragments);
    run_case("last fragment shorter than declared", short_end);
    run_case("another PS5, session and version", strangers);
    run_case("pictures that never end", memory_limit);
    run_case("decreasing flood, wrap-around and probe edge cases", decreasing_and_wrap);
    run_case("random packets", random_packets);
    return finish("packets on the headset");
}
