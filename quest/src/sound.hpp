// SPDX-License-Identifier: GPL-3.0-or-later
//
// Ring between the network and the speaker. Packets arrive in bursts and the two clocks run at
// slightly different paces: keeps about 60 ms and corrects the speed by up to 0.5%.
#pragma once

#include "../../protocol/stream_proto.h"

#include <algorithm>
#include <atomic>

class SoundRing {
public:
    static constexpr uint32_t RATE = 48000, SIZE = 32768; // power of 2
    std::atomic<uint32_t> target{RATE * 60 / 1000};       // samples kept

    // Network thread.
    void write(const int16_t *samples, uint32_t sequence)
    {
        uint32_t missing = last_ ? sequence - last_ - 1 : 0;
        if (last_ && static_cast<int32_t>(sequence - last_) <= 0) {
            if (last_ - sequence < 1000)
                return; // repeated or out of order
            missing = 0; // another run
        }
        last_ = sequence;
        for (uint32_t i = 0; i < std::min(missing, 10u); i++)
            push(nullptr); // silence in place of what was lost, to stay in time
        push(samples);
    }

    // Sound thread: always fills everything.
    void read(int16_t *out, uint32_t frames)
    {
        uint64_t head = head_.load(std::memory_order_acquire);
        uint32_t want = target.load(std::memory_order_relaxed);
        double fill = static_cast<double>(head) - at_;
        if (fill > SIZE - 4096 || fill > want + RATE / 8.0) {
            at_ = static_cast<double>(head) - want; // too far behind: skips
            fill = average_ = want;
        }
        if (!playing_ && fill >= want) {
            playing_ = true;
            average_ = fill;
        }
        average_ += (fill - average_) / 64;
        double step = 1 + std::clamp((average_ - want) / (RATE * 4.0), -0.005, 0.005);
        for (uint32_t i = 0; i < frames; i++) {
            if (playing_ && at_ + 2 >= static_cast<double>(head)) {
                playing_ = false; // ran out: gathers again before coming back
                gaps++;
            }
            if (!playing_) {
                out[i * 2] = out[i * 2 + 1] = 0;
                continue;
            }
            uint64_t whole = static_cast<uint64_t>(at_);
            float part = static_cast<float>(at_ - static_cast<double>(whole));
            for (uint32_t c = 0; c < 2; c++) {
                float a = ring_[whole % SIZE][c], b = ring_[(whole + 1) % SIZE][c];
                out[i * 2 + c] = static_cast<int16_t>(a + (b - a) * part);
            }
            at_ += step;
        }
    }

    std::atomic<uint32_t> gaps{0};

private:
    void push(const int16_t *samples)
    {
        uint64_t head = head_.load(std::memory_order_relaxed);
        for (uint32_t i = 0; i < AVR_SOUND_FRAMES; i++)
            for (uint32_t c = 0; c < 2; c++)
                ring_[(head + i) % SIZE][c] = samples ? samples[i * 2 + c] : 0;
        head_.store(head + AVR_SOUND_FRAMES, std::memory_order_release);
    }

    int16_t ring_[SIZE][2] = {};
    std::atomic<uint64_t> head_{0};
    double at_ = 0, average_ = 0;
    bool playing_ = false;
    uint32_t last_ = 0;
};
