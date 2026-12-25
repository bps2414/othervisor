// SPDX-License-Identifier: GPL-3.0-or-later
//
// The PS5's network module and the app's core, both for real, talking over loopback.
#include "../quest/src/client.hpp"
#include "../quest/src/sound.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

extern "C" {
#define restrict
#define _Static_assert static_assert
#include "../ps5/libraries/stream_api.h"
extern int host_loss;
extern uint64_t host_skew;
extern stream_api *g_api;
uint64_t sceKernelGetProcessTime(void);
int net_start(void);
void net_stop(void);
int net_connected(void);
void net_video(const avr_frame *frame, const uint8_t *data, uint32_t size);
void net_rumble(int hand, uint8_t strength);
int net_take_key(void);
uint32_t net_bitrate(void);
void sound_mix(uint32_t source, const float *stereo, uint32_t frames);
int pose_tracker(int device, uint32_t system, uint8_t *result);
int pose_of_frame(uint64_t time, avr_frame *frame);
int pad_hand(int hand, stream_hand *out);
stream_api *g_api;
}

static int g_failures;
#define CHECK(condition, ...)                                  \
    do {                                                       \
        if (!(condition)) {                                    \
            printf("FAILED %s:%d %s ", __FILE__, __LINE__, #condition); \
            printf("" __VA_ARGS__);                            \
            puts("");                                          \
            g_failures++;                                      \
        }                                                      \
    } while (0)

static bool wait_for(const std::function<bool()> &ready, int ms)
{
    for (; ms > 0 && !ready(); ms -= 5)
        usleep(5000);
    return ready();
}

static std::vector<uint8_t> content(uint32_t number, uint32_t size)
{
    std::vector<uint8_t> data(size);
    uint32_t v = number * 2654435761u;
    for (auto &b : data)
        b = static_cast<uint8_t>((v = v * 1664525 + 1013904223) >> 24);
    return data;
}

static avr_state make_state(float x, float yaw, uint64_t time)
{
    avr_state s{};
    s.time = time;
    s.latency_us = 40000;
    s.eye_distance = 0.064f;
    s.head = {{x, 1.6f, -0.2f}, {0, std::sin(yaw / 2), 0, std::cos(yaw / 2)}, {0, 0, 0}, {0, 0, 0}, 3};
    s.hand[0] = {{-0.2f, 1.1f, -0.4f}, {0, 0, 0, 1}, {0, 0, 0}, {0, 0, 0}, 3};
    s.hand[1] = {{0.2f, 1.1f, -0.4f}, {0, 0, 0, 1}, {0, 0, 0}, {0, 0, 0}, 3};
    s.buttons = AVR_BUTTON_A | AVR_BUTTON_X;
    s.stick[1][1] = 1.0f;
    s.trigger[1] = 0.8f;
    s.grip[0] = 0.9f;
    return s;
}

static void stream_for(Client &client, int frames, int loss, uint32_t &number, const char *name)
{
    __atomic_store_n(&host_loss, loss, __ATOMIC_RELAXED);
    std::atomic<bool> run{true};
    uint32_t got = 0, keys = 0, wrong = 0, jumps = 0, last = number;
    uint64_t worst = 0, total = 0;
    std::thread reader([&] {
        VideoFrame frame;
        while (run || client.next_frame(frame, 0)) {
            if (!run)
                goto have;
            if (!client.next_frame(frame, 20))
                continue;
        have:
            uint32_t n = frame.info.frame;
            if (n != last + 1) {
                jumps++;
                if (!frame.info.key)
                    wrong++; // a hole without a whole picture would break the decoder
            }
            last = n;
            wrong += frame.data != content(n, static_cast<uint32_t>(frame.data.size()));
            uint64_t late = sceKernelGetProcessTime() - frame.info.render_time;
            worst = std::max(worst, late);
            total += late;
            got++;
            keys += frame.info.key;
        }
    });
    for (int i = 0; i < frames; i++) {
        avr_frame info{};
        info.frame = ++number;
        info.key = static_cast<uint8_t>(net_take_key());
        info.render_time = sceKernelGetProcessTime();
        uint32_t size = (info.key ? 150000 : 30000) + number * 7919 % 40000;
        auto data = content(number, size);
        net_video(&info, data.data(), size);
        uint64_t local = local_us(), ps5 = 0;
        if (client.to_ps5(local, ps5)) {
            avr_state s = make_state(0.1f, 0.3f, ps5);
            client.send_state(s);
        }
        usleep(9000);
    }
    usleep(200000);
    run = false;
    reader.join();
    __atomic_store_n(&host_loss, 0, __ATOMIC_RELAXED);
    printf("%s: %u of %d pictures, %u whole, %u jumps, mean delay %.1f ms, worst %.1f ms\n",
           name, got, frames, keys, jumps, static_cast<double>(total) / (got + 1) / 1000,
           static_cast<double>(worst) / 1000);
    CHECK(wrong == 0, "%u wrong pictures", wrong);
    CHECK(got > static_cast<uint32_t>(frames) * (loss > 20 ? 50 : 90) / 100, "%u", got);
}

// "video" = clock, pictures and losses; "rest" = poses, buttons, sound and who gets in. Side by side in run.py.
int main(int count, char **args)
{
    const bool video = count < 2 || !strcmp(args[1], "video"), rest = count < 2 || !video;
    stream_config config;
    stream_config_defaults(&config);
    const char text[] = "video=1\nhead=1\ncontrollers=1\naudio=both\nquality=1\nadaptive=1\n"
                        "headset_ip=127.0.0.1\n";
    stream_config_text(&config, text, sizeof(text) - 1);
    stream_config_finish(&config);
    stream_api api{};
    api.config = &config;
    api.title = "PPSA00002";
    g_api = &api;

    Client client;
    SoundRing *ring = new SoundRing;
    std::atomic<uint32_t> sounds{0}, rumble{0}, bad_sound{0};
    client.on_sound = [&](const avr_sound &s) {
        static uint32_t last;
        if (last && s.sequence != last + 1)
            bad_sound++;
        last = s.sequence;
        sounds++;
        ring->write(s.samples, s.sequence);
    };
    client.on_rumble = [&](const uint8_t *strength) { rumble = strength[0] << 8 | strength[1]; };
    CHECK(client.start(0x1234, "Test Quest", {72, 90, 120}, true));
    CHECK(net_start() == 0);
    CHECK(wait_for([&] { return client.link() == Link::Connected && net_connected(); }, 3000));
    CHECK(client.title() == "PPSA00002");
    CHECK(client.session().width == 2560 && client.session().sound == 1);

    // clock
    uint64_t ps5 = 0;
    CHECK(wait_for([&] { return client.to_ps5(local_us(), ps5); }, 1000));
    usleep(400000);
    client.to_ps5(local_us(), ps5);
    int64_t error = static_cast<int64_t>(ps5 - sceKernelGetProcessTime());
    printf("clock: off by %lld us\n", static_cast<long long>(error));
    CHECK(std::llabs(error) < 2000);

    uint32_t number = 0;
    if (video) {
        stream_for(client, 200, 0, number, "no loss");
        CHECK(net_bitrate() == 30000, "%u", net_bitrate());
        stream_for(client, 300, 50, number, "5% loss");
        CHECK(net_bitrate() < 30000, "the bitrate did not go down: %u", net_bitrate());
        stream_for(client, 200, 0, number, "recovered");
    }
    if (!rest) {
        client.stop();
        net_stop();
        delete ring;
        puts(g_failures ? "FAILED" : "all passed");
        return g_failures != 0;
    }

    // head and hands on the PS5 side
    client.to_ps5(local_us(), ps5);
    avr_state s = make_state(0.1f, 0.3f, ps5);
    client.send_state(s);
    usleep(50000);
    alignas(16) uint8_t result[0x1A8] = {};
    *reinterpret_cast<uint64_t *>(result + 0x10) = sceKernelGetProcessTime();
    CHECK(pose_tracker(0, 2, result) == 1);
    auto *p = reinterpret_cast<float *>(result + 0x60);
    CHECK(std::fabs(p[0] - 0.1f) < 0.001f && std::fabs(p[1] - 1.6f) < 0.001f, "%f %f", p[0], p[1]);
    auto *left = reinterpret_cast<float *>(result + 0xA0), *right = reinterpret_cast<float *>(result + 0xE0);
    float ipd = std::hypot(right[0] - left[0], right[1] - left[1], right[2] - left[2]);
    CHECK(std::fabs(ipd - 0.064f) < 0.0005f, "%f", ipd);
    CHECK(right[0] > left[0]);
    avr_frame frame{};
    memcpy(frame.position, p, 12);
    memcpy(frame.orientation, result + 0x70, 16);
    CHECK(pose_of_frame(*reinterpret_cast<uint64_t *>(result + 0x10), &frame) == 1);
    CHECK(std::fabs(frame.position[0] - 0.1f) < 0.001f);
    stream_hand hand;
    CHECK(pad_hand(1, &hand) == 1);
    CHECK(hand.buttons == (0x4000 | 0x200), "%x", hand.buttons); // cross and R2
    CHECK(hand.stick[1] == 0 && hand.trigger == 204, "%u %u", hand.stick[1], hand.trigger);
    CHECK(pad_hand(0, &hand) == 1);
    CHECK(hand.buttons == (0x8000 | 0x400), "%x", hand.buttons); // square and L1

    // rumble
    net_rumble(1, 200);
    CHECK(wait_for([&] { return rumble == 200; }, 500), "%x", rumble.load());

    // two audio contexts, on different threads and grain sizes, as in Village
    sounds = bad_sound = 0;
    auto play = [&](uint32_t source, uint32_t grain, float frequency) {
        std::vector<float> data(grain * 2);
        uint64_t at = 0, start = local_us();
        while (local_us() - start < 2000000) {
            for (uint32_t i = 0; i < grain; i++, at++)
                data[i * 2] = data[i * 2 + 1] =
                    0.3f * std::sin(static_cast<float>(at) * frequency * 6.2831853f / 48000);
            sound_mix(source, data.data(), grain);
            uint64_t due = start + at * 1000000 / 48000, now = local_us();
            if (due > now)
                usleep(static_cast<useconds_t>(due - now));
        }
    };
    std::vector<int16_t> heard;
    std::thread speaker([&] {
        int16_t out[192 * 2];
        uint64_t start = local_us();
        for (uint64_t i = 0; i < 500; i++) {
            ring->read(out, 192);
            heard.insert(heard.end(), out, out + 384);
            while (local_us() < start + (i + 1) * 4000)
                usleep(200);
        }
    });
    std::thread a(play, 0, 1024, 440.0f), b(play, 2, 512, 1000.0f);
    a.join(), b.join(), speaker.join();
    printf("sound: %u packets in 2 s (expected 400), %u out of order, %u gaps in the ring\n",
           sounds.load(), bad_sound.load(), ring->gaps.load());
    CHECK(sounds > 385 && sounds < 410);
    CHECK(bad_sound == 0);
    CHECK(ring->gaps <= 1);
    double tone[3] = {}; // 440 and 1000 present and 700 absent, in the middle of the stretch
    const float hz[3] = {440, 1000, 700};
    size_t half = heard.size() / 4, n = 2400;
    for (int f = 0; f < 3; f++) {
        double re = 0, im = 0;
        for (size_t i = 0; i < n; i++) {
            double v = heard[(half + i) * 2] / 32768.0, w = static_cast<double>(i) * hz[f] * 6.2831853 / 48000;
            re += v * std::cos(w), im += v * std::sin(w);
        }
        tone[f] = 2 * std::hypot(re, im) / static_cast<double>(n);
    }
    printf("sound: 440 Hz %.3f, 1000 Hz %.3f, 700 Hz %.3f\n", tone[0], tone[1], tone[2]);
    CHECK(tone[0] > 0.2 && tone[1] > 0.2 && tone[2] < 0.03);

    // another headset does not take the session; the same one comes back after dropping
    Client other;
    CHECK(other.start(0x9999, "Other", {72}, false, 9779));
    usleep(300000);
    CHECK(other.link() != Link::Connected);
    other.stop();
    client.stop();
    CHECK(wait_for([] { return !net_connected(); }, 3000));
    CHECK(client.start(0x1234, "Test Quest", {72}, true));
    CHECK(wait_for([&] { return client.link() == Link::Connected; }, 3000));
    stream_for(client, 30, 0, number, "reconnected");

    // the game closes VR and opens it again: the app follows without restarting
    net_stop();
    CHECK(wait_for([&] { return client.link() != Link::Connected; }, 1000));
    config.daemon = 1; // now only who is on the list gets in
    unlink(STREAM_FOLDER "/paired.txt");
    unlink(STREAM_FOLDER "/request.txt");
    if (FILE *f = fopen(STREAM_FOLDER "/paired.txt", "w"))
        fputs("ABCD Older\n", f), fclose(f);
    CHECK(net_start() == 0);
    CHECK(wait_for([&] { return client.link() == Link::Refused; }, 3000));
    CHECK(access(STREAM_FOLDER "/request.txt", F_OK) == 0);
    if (FILE *f = fopen(STREAM_FOLDER "/paired.txt", "w"))
        fputs("abcd Older\n1234 Quest\n", f), fclose(f);
    CHECK(wait_for([&] { return client.link() == Link::Connected; }, 3000));
    stream_for(client, 30, 0, number, "paired");
    client.stop();
    net_stop();
    delete ring;
    puts(g_failures ? "FAILED" : "all passed");
    return g_failures != 0;
}
