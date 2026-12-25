// SPDX-License-Identifier: GPL-3.0-or-later
//
// The small sounds of the app: a touch, something done, the PS5 found, the battery low. Computed as they play, quiet
// and short, over whatever the game plays.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

class Chime {
public:
    enum Sound : uint32_t { Touch, Done, Found, Low, COUNT };

    void play(Sound sound) { asked_.store((++number_ << 8) | sound, std::memory_order_relaxed); } // one thread only

    // Sound thread: adds to what is there.
    void mix(int16_t *out, uint32_t frames)
    {
        uint32_t asked = asked_.load(std::memory_order_relaxed);
        if (asked != heard_) {
            heard_ = asked;
            sound_ = std::min(asked & 255, COUNT - 1u);
            at_ = 0;
        }
        if (at_ >= LONGEST)
            return;
        for (uint32_t i = 0; i < frames && at_ < LONGEST; i++, at_++) {
            float value = 0;
            for (const Note &note : SOUNDS[sound_]) {
                float age = static_cast<float>(at_) / RATE - note.start;
                if (age <= 0 || !(note.loud > 0))
                    continue;
                float turn = 6.2831853f * note.hz * age, shape = std::min(age / 0.006f, 1.0f) * std::exp(-age / note.fall);
                value += note.loud * shape * (std::sin(turn) + 0.18f * std::sin(2 * turn));
            }
            value *= std::min(static_cast<float>(LONGEST - at_) / 2400, 1.0f) * 32767; // ends in silence
            for (uint32_t side = 0; side < 2; side++)
                out[i * 2 + side] = static_cast<int16_t>(std::clamp(static_cast<float>(out[i * 2 + side]) + value, -32768.0f, 32767.0f));
        }
    }

private:
    static constexpr uint32_t RATE = 48000, LONGEST = RATE;
    struct Note {
        float hz, start, loud, fall; // seconds; loud: 1 = all there is
    };
    static constexpr Note SOUNDS[COUNT][3] = {
        {{1174.66f, 0, 0.022f, 0.022f}, {}, {}},
        {{587.33f, 0, 0.045f, 0.10f}, {880, 0.07f, 0.045f, 0.16f}, {}},
        {{440, 0, 0.040f, 0.16f}, {659.26f, 0.09f, 0.036f, 0.18f}, {880, 0.18f, 0.032f, 0.26f}},
        {{523.25f, 0, 0.050f, 0.13f}, {392, 0.16f, 0.050f, 0.22f}, {}}};

    std::atomic<uint32_t> asked_{0};
    uint32_t number_ = 0;
    uint32_t heard_ = 0, sound_ = 0, at_ = LONGEST; // of the sound thread
};
