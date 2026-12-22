// SPDX-License-Identifier: GPL-3.0-or-later
//
// The real code on the other side of each simulator; tests/simulators.py is the one that calls it.
//   simulators app seconds output.bin            the app's Client, against tools/simulators/fake_ps5.py
//   simulators ps5 seconds pictures.bin [host]   the PS5's network, against tools/simulators/fake_headset.py
// The .bin files hold, per picture: number, whole, size (32 bits each) and the data.
#include "../quest/src/client.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

extern "C" {
#define restrict
#define _Static_assert static_assert
#include "../ps5/libraries/stream_api.h"
extern stream_api *g_api;
uint64_t sceKernelGetProcessTime(void);
int net_start(void);
void net_stop(void);
int net_connected(void);
void net_video(const avr_frame *frame, const uint8_t *data, uint32_t size);
void net_rumble(int hand, uint8_t strength);
int net_take_key(void);
void sound_mix(uint32_t source, const float *stereo, uint32_t frames);
int pose_tracker(int device, uint32_t system, uint8_t *result);
int pad_hand(int hand, stream_hand *out);
stream_api *g_api;
}

static int g_failures;
#define CHECK(condition, ...)                                               \
    do {                                                                    \
        if (!(condition)) {                                                 \
            printf("    %s:%d: %s ", __FILE__, __LINE__, #condition);       \
            printf("" __VA_ARGS__);                                         \
            puts("");                                                       \
            g_failures++;                                                   \
        }                                                                   \
    } while (0)

static bool wait_for(const std::function<bool()> &ready, int ms)
{
    for (; ms > 0 && !ready(); ms -= 5)
        usleep(5000);
    return ready();
}

// ---- app ----

static int run_app(double seconds, const char *path)
{
    Client client;
    std::atomic<uint32_t> sounds{0}, gaps{0}, rumble{0};
    std::vector<int16_t> run, longest; // left channel of a stretch with no gap
    client.on_sound = [&](const avr_sound &s) {
        static uint32_t last;
        if (last && s.sequence != last + 1)
            gaps++, run.clear();
        last = s.sequence;
        sounds++;
        for (int i = 0; i < AVR_SOUND_FRAMES; i++)
            run.push_back(s.samples[i * 2]);
        if (run.size() > longest.size() && run.size() <= 4800)
            longest = run;
    };
    client.on_rumble = [&](const uint8_t *strength) { rumble = strength[0] << 8 | strength[1]; };
    CHECK(client.start(0x1234, "Test Quest", {72, 90, 120}, true));
    CHECK(wait_for([&] { return client.link() == Link::Connected; }, 5000));
    CHECK(client.title() == "FAKE00000", "%s", client.title().c_str());
    CHECK(client.session().codec == 1 && client.session().sound == 1 && client.session().fps == 60);
    CHECK(client.session().width == 640 && client.session().height == 360, "%ux%u",
          client.session().width, client.session().height);

    FILE *out = fopen(path, "wb");
    uint32_t got = 0, last = 0, jumps = 0, after = 0;
    uint64_t start = local_us(), asked = 0, answered = 0;
    while (static_cast<double>(local_us() - start) < seconds * 1e6) {
        uint64_t local = local_us(), ps5 = 0;
        if (client.to_ps5(local, ps5)) {
            avr_state s{};
            s.time = ps5;
            s.latency_us = 41000;
            s.eye_distance = 0.064f;
            s.head = {{0.1f, 1.6f, -0.2f}, {0, std::sin(0.15f), 0, std::cos(0.15f)}, {}, {}, 3};
            s.hand[0] = {{-0.2f, 1.1f, -0.4f}, {std::sin(0.25f), 0, 0, std::cos(0.25f)}, {}, {}, 1};
            s.hand[1] = {{0.2f, 1.1f, -0.4f}, {0, 0, 0, 1}, {}, {}, 0};
            s.buttons = AVR_BUTTON_A | AVR_BUTTON_X | AVR_BUTTON_MENU;
            s.stick[1][1] = -0.75f;
            s.trigger[1] = 0.8f;
            client.send_state(s);
            client.report(33000, 4000);
        }
        if (!asked && local - start > 1500000) { // the decoder lost its way
            asked = local, after = last;
            client.need_key();
        }
        VideoFrame frame;
        while (client.next_frame(frame, 5)) {
            uint32_t n = frame.info.frame, head[3] = {n, frame.info.key, static_cast<uint32_t>(frame.data.size())};
            if (got && n != last + 1) {
                jumps++;
                CHECK(frame.info.key, "jump from %u to %u without a whole picture", last, n);
            }
            CHECK(got || frame.info.key);
            if (asked && !answered && frame.info.key && n > after + 1)
                answered = local_us();
            last = n;
            got++;
            fwrite(head, 4, 3, out);
            fwrite(frame.data.data(), 1, frame.data.size(), out);
            uint64_t now = 0;
            if (client.to_ps5(local_us(), now) && got > 20)
                CHECK(now - frame.info.render_time < 300000, "delay of %llu us",
                      static_cast<unsigned long long>(now - frame.info.render_time));
        }
    }
    fclose(out);
    uint64_t ps5 = 0;
    CHECK(client.to_ps5(local_us(), ps5));
    int64_t error = static_cast<int64_t>(ps5 - local_us() - 5000000000ull); // the clock of fake_ps5
    CHECK(std::llabs(error) < 3000, "clock off by %lld us", static_cast<long long>(error));
    CHECK(answered && answered - asked < 700000, "the whole picture asked for took too long");
    CHECK(rumble == 204, "%x", rumble.load());
    double tone[2] = {};
    for (int f = 0; f < 2; f++) {
        double re = 0, im = 0, hz = f ? 700 : 440;
        for (size_t i = 0; i < longest.size(); i++) {
            re += longest[i] / 32768.0 * std::cos(static_cast<double>(i) * hz * 6.2831853 / 48000);
            im += longest[i] / 32768.0 * std::sin(static_cast<double>(i) * hz * 6.2831853 / 48000);
        }
        tone[f] = 2 * std::hypot(re, im) / static_cast<double>(longest.size() + 1);
    }
    CHECK(tone[0] > 0.2 && tone[1] < 0.05, "440 Hz %.3f, 700 Hz %.3f", tone[0], tone[1]);
    CHECK(sounds > seconds * 200 * 0.85, "%u sound packets", sounds.load());
    client.stop();
    printf("  app: %u pictures, %u jumps, sound %u packets and %u gaps, clock off by %lld us\n", got, jumps,
           sounds.load(), gaps.load(), static_cast<long long>(error));
    return g_failures != 0;
}

// ---- PS5 ----

struct Answer {
    alignas(16) uint8_t bytes[0x1A8];
    const float *position() const { return reinterpret_cast<const float *>(bytes + 0x60); }
    const float *orientation() const { return reinterpret_cast<const float *>(bytes + 0x70); }
};

static bool ask(int device, uint64_t time, Answer &out)
{
    out = {};
    memcpy(out.bytes + 0x10, &time, 8);
    return pose_tracker(device, 2, out.bytes) == 1;
}

static int run_ps5(double seconds, const char *path, const char *host)
{
    stream_config config;
    stream_config_defaults(&config);
    // hand_steady holds the prediction of the hands back on purpose: tests/pose.c covers it
    std::string text = "video=1\nhead=1\ncontrollers=1\naudio=both\nprediction=0\nhand_steady=0\nheadset_ip=" + std::string(host);
    stream_config_text(&config, text.data(), text.size());
    stream_config_finish(&config);
    stream_api api{};
    api.config = &config;
    api.title = "PPSA00002";
    g_api = &api;

    struct Frame { uint32_t key; std::vector<uint8_t> data; };
    std::vector<Frame> frames;
    FILE *in = fopen(path, "rb");
    for (uint32_t head[3]; in && fread(head, 4, 3, in) == 3;) {
        frames.push_back({head[1], std::vector<uint8_t>(head[2])});
        if (fread(frames.back().data.data(), 1, head[2], in) != head[2])
            return 2;
    }
    if (frames.empty())
        return 2;
    fclose(in);

    CHECK(net_start() == 0);
    if (!wait_for([] { return net_connected() != 0; }, 8000)) {
        CHECK(!"the fake headset did not get in");
        return 1;
    }
    std::atomic<bool> running{true};
    std::thread sound([&] {
        std::vector<float> samples(512 * 2, 0.1f);
        for (uint64_t start = local_us(), at = 0; running; at += 512) {
            sound_mix(0, samples.data(), 512);
            uint64_t due = start + at * 1000000 / 48000, now = local_us();
            if (due > now)
                usleep(static_cast<useconds_t>(due - now));
        }
    });

    // Each 60 ms prediction waits for its time to come before being checked.
    struct Guess { int device; uint64_t time; Answer answer; };
    std::deque<Guess> guesses;
    uint32_t buttons[2] = {}, number = 0, sent = 0, compared = 0;
    int low[4] = {255, 255, 255, 255}, high[4] = {};
    float least[3] = {9, 9, 9}, most[3] = {-9, -9, -9};
    double worst_place = 0, worst_turn = 0;
    size_t at = 0;
    uint64_t start = local_us();
    while (static_cast<double>(local_us() - start) < seconds * 1e6 && net_connected()) {
        uint64_t due = start + static_cast<uint64_t>(sent) * 16667, before = local_us();
        if (due > before)
            usleep(static_cast<useconds_t>(due - before));
        if (net_take_key())
            while (!frames[at].key)
                at = (at + 1) % frames.size();
        avr_frame info{};
        info.frame = ++number;
        info.key = static_cast<uint8_t>(frames[at].key);
        info.codec = 1, info.width = 640, info.height = 360;
        info.render_time = sceKernelGetProcessTime();
        net_video(&info, frames[at].data.data(), static_cast<uint32_t>(frames[at].data.size()));
        at = (at + 1) % frames.size();
        if (++sent % 30 == 0)
            net_rumble(1, static_cast<uint8_t>(sent % 200 + 1));

        uint64_t now = sceKernelGetProcessTime();
        for (int device = 0; device < 3; device++) {
            Guess guess{device, now + 60000, {}};
            if (ask(device, guess.time, guess.answer))
                guesses.push_back(guess);
        }
        while (!guesses.empty() && guesses.front().time <= now) {
            Guess guess = guesses.front();
            guesses.pop_front();
            Answer real;
            if (!ask(guess.device, guess.time, real))
                continue;
            const float *p = guess.answer.position(), *q = real.position();
            const float *a = guess.answer.orientation(), *b = real.orientation();
            double dot = std::fabs(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]);
            worst_place = std::max(worst_place, std::hypot(double(p[0] - q[0]), double(p[1] - q[1]), double(p[2] - q[2])));
            worst_turn = std::max(worst_turn, 2 * std::acos(std::min(1.0, dot)));
            compared++;
            least[guess.device] = std::min(least[guess.device], q[0]);
            most[guess.device] = std::max(most[guess.device], q[0]);
        }
        for (int hand = 0; hand < 2; hand++) {
            stream_hand state;
            if (!pad_hand(hand, &state))
                continue;
            buttons[hand] |= state.buttons;
            const int values[4] = {state.stick[0], state.stick[1], state.trigger, state.grip};
            for (int i = 0; i < 4; i++)
                low[i] = std::min(low[i], values[i]), high[i] = std::max(high[i], values[i]);
        }
    }
    CHECK(net_connected(), "the headset left too early");
    running = false;
    sound.join();
    net_stop();
    printf("  ps5: %u pictures sent, 60 ms prediction off by at most %.1f mm and %.1f degrees (%u checked)\n",
           sent, worst_place * 1000, worst_turn * 57.29578, compared);
    CHECK(compared > seconds * 100, "%u", compared);
    CHECK(worst_place < 0.008 && worst_turn < 0.04);
    if (seconds > 7) { // one whole round of the buttons and of the movement
        CHECK(buttons[0] == (0x8000 | 0x1000 | 0x2 | 0x100 | 0x400 | 0x1), "left %x", buttons[0]);
        CHECK(buttons[1] == (0x4000 | 0x2000 | 0x4 | 0x200 | 0x800 | 0x8), "right %x", buttons[1]);
        for (int i = 0; i < 4; i++)
            CHECK(low[i] <= 2 && high[i] >= 253, "axis %d: %d to %d", i, low[i], high[i]);
        const float centers[3] = {0, 0.25f, -0.25f}, radius[3] = {0.1f, 0.15f, 0.15f};
        for (int i = 0; i < 3; i++)
            CHECK(std::fabs(least[i] - centers[i] + radius[i]) < 0.005f && std::fabs(most[i] - centers[i] - radius[i]) < 0.005f,
                  "device %d went from %.3f to %.3f", i, least[i], most[i]);
    }
    return g_failures != 0;
}

int main(int count, char **args)
{
    if (count < 4)
        return 2;
    return !strcmp(args[1], "app") ? run_app(atof(args[2]), args[3])
                                   : run_ps5(atof(args[2]), args[3], count > 4 ? args[4] : "");
}
