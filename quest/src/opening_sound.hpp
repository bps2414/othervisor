// SPDX-License-Identifier: GPL-3.0-or-later
//
// The sound of the opening (waiting.hpp), computed as it plays: a soft chord that grows with the stream, a low bed while
// the game loads and a breath when it arrives. The game comes first: as soon as it makes any sound, this one goes away.
#pragma once

#include "waiting.hpp"

#include <atomic>
#include <cmath>
#include <cstdint>

class OpeningSound {
public:
    std::atomic<Waiting::Sound> want{Waiting::Sound::None};

    // Sound thread: adds to what the game plays.
    void mix(int16_t *out, uint32_t frames)
    {
        using S = Waiting::Sound;
        S now = want.load(std::memory_order_relaxed);
        float loudest = 0;
        for (uint32_t i = 0; i < frames * 2; i++)
            loudest = std::max(loudest, std::fabs(static_cast<float>(out[i])));
        busy_ = std::max(loudest / 32768, busy_ * std::exp(-static_cast<float>(frames) / (0.6f * RATE)));
        if (now == S::None && !awake_)
            return;
        if (!awake_ || ((now == S::Opening || now == S::Bed) && now != before_ && before_ != S::Opening))
            begin(now);
        if (now == S::Leaving && before_ != S::Leaving)
            left_ = 0;
        before_ = now;

        bool held = now == S::Opening || now == S::Bed;
        float to = held ? 1 : 0, pace = slow(now == S::Bed ? 0.8f : held ? 0.05f : now == S::Leaving ? 0.35f : 0.12f);
        float quiet = busy_ > 0.004f ? 0 : 1, giving = slow(quiet > 0 ? 1.5f : 0.25f);
        float energy = 0;
        for (uint32_t i = 0; i < frames; i++) {
            level_ += (to - level_) * pace;
            room_ += (quiet - room_) * giving;
            float side[2] = {}, wet[2] = {};
            chord(side);
            sparks(side, held);
            air(side, now);
            echo((side[0] + side[1]) * 0.5f, wet);
            for (int c = 0; c < 2; c++) {
                float value = (side[c] * 0.75f + wet[c] * 0.6f) * GAIN * room_;
                energy = std::max(energy, std::fabs(value));
                out[i * 2 + static_cast<uint32_t>(c)] = static_cast<int16_t>(
                    std::clamp(static_cast<float>(out[i * 2 + static_cast<uint32_t>(c)]) + value * 32767, -32768.0f, 32767.0f));
            }
            time_ += 1.0f / RATE;
            left_ += 1.0f / RATE;
        }
        for (Voice &voice : voices_)
            for (auto &turn : voice.at) { // the small errors of so many turns
                float size = 1 / std::hypot(turn[0], turn[1]);
                turn[0] *= size, turn[1] *= size;
            }
        awake_ = now != S::None || level_ > 1e-4f || (energy > 2e-5f && left_ < 20);
    }

private:
    static constexpr int RATE = 48000, VOICES = 6, SPARKS = 10;
    static constexpr float TURN = 6.2831853f, GAIN = 0.36f;

    struct Voice {
        float at[2][2] = {{1, 0}, {1, 0}}, step[2][2] = {}; // two, slightly apart, one for each ear
        float start = 0, loud = 0, wave = 0;
    };
    struct Spark {
        float turn[2] = {1, 0}, step[2] = {}, loud = 0, rise = 0, fall = 0, pan = 0;
    };

    static float slow(float seconds) { return 1 - std::exp(-1 / (seconds * RATE)); }
    float random() // 0 to 1
    {
        seed_ = seed_ * 1664525 + 1013904223;
        return static_cast<float>(seed_ >> 8) / 16777216.0f;
    }

    void begin(Waiting::Sound now)
    {
        static constexpr struct {
            float hz, start, loud;
        } NOTES[VOICES] = {{146.83f, 0, 0.30f}, {220, 0.3f, 0.24f}, {293.66f, 0.9f, 0.17f},
                           {369.99f, 1.7f, 0.12f}, {440, 2.4f, 0.09f}, {659.26f, 3.2f, 0.05f}};
        for (int i = 0; i < VOICES; i++) {
            Voice &voice = voices_[i];
            for (int side = 0; side < 2; side++) {
                float by = TURN * NOTES[i].hz * (side ? 1.0011f : 0.9989f) / RATE;
                voice.step[side][0] = std::cos(by), voice.step[side][1] = std::sin(by);
            }
            voice.start = NOTES[i].start, voice.loud = NOTES[i].loud, voice.wave = static_cast<float>(i) * 1.7f;
        }
        time_ = now == Waiting::Sound::Opening ? 0 : 12; // the bed has no beginning of its own
        next_ = time_ + 0.7f;
        left_ = 0;
        awake_ = true;
    }

    void chord(float side[2])
    {
        float swell = std::clamp((time_ - 4.5f) / 5, 0.0f, 1.0f);
        swell = 1 - 0.68f * swell * swell * (3 - 2 * swell);
        for (Voice &voice : voices_) {
            float age = time_ - voice.start;
            if (age <= 0)
                continue;
            float grown = std::min(age / 3.5f, 1.0f); // no attack to be heard
            grown = grown * grown * (3 - 2 * grown);
            float loud = voice.loud * grown * swell * level_ * (0.8f + 0.2f * std::sin(time_ * (0.35f + 0.07f * voice.wave) + voice.wave));
            for (int s = 0; s < 2; s++) {
                float *at = voice.at[s], c = at[0] * voice.step[s][0] - at[1] * voice.step[s][1];
                at[1] = at[0] * voice.step[s][1] + at[1] * voice.step[s][0];
                at[0] = c;
                side[s] += loud * (at[1] + 0.22f * at[0] * at[1]); // a little of the octave above
            }
        }
    }

    // The grains that shine: many while the stream opens, then one now and again.
    void sparks(float side[2], bool held)
    {
        static constexpr float NOTES[] = {587.33f, 659.26f, 880, 987.77f, 1174.66f, 1479.98f};
        if (held && time_ >= next_) {
            next_ = time_ + (time_ < 5.5f ? 0.16f + 0.35f * random() : 1.6f + 3.5f * random());
            Spark &spark = sparks_[last_ = (last_ + 1) % SPARKS];
            float by = TURN * NOTES[static_cast<int>(random() * 5.99f)] / RATE;
            spark = {{1, 0}, {std::cos(by), std::sin(by)}, 0.012f + 0.022f * random(), 0, 1, random()};
        }
        for (Spark &spark : sparks_) {
            if (spark.fall < 1e-3f)
                continue;
            float c = spark.turn[0] * spark.step[0] - spark.turn[1] * spark.step[1];
            spark.turn[1] = spark.turn[0] * spark.step[1] + spark.turn[1] * spark.step[0];
            spark.turn[0] = c;
            spark.rise += (1 - spark.rise) * RISE;
            spark.fall *= FALL;
            float value = spark.turn[1] * spark.loud * spark.rise * spark.fall * level_;
            side[0] += value * (1 - spark.pan);
            side[1] += value * spark.pan;
        }
    }

    // Noise with only a band of it left: a wind far away while the stream opens, a breath as it flies past.
    void air(float side[2], Waiting::Sound now)
    {
        float loud = 0.05f * std::exp(-(time_ - 2.6f) * (time_ - 2.6f) / 2.4f) * level_, band = 0.05f;
        if (now == Waiting::Sound::Leaving) {
            float up = std::min(left_ / 0.22f, 1.0f);
            loud += 0.30f * up * up * std::exp(-std::max(left_ - 0.22f, 0.0f) / 0.2f);
            band = 0.05f + 0.22f * std::min(left_ / 0.6f, 1.0f);
        }
        for (int s = 0; s < 2; s++) {
            float noise = random() * 2 - 1;
            low_[s] += (noise - low_[s]) * band;
            lower_[s] += (low_[s] - lower_[s]) * band * 0.4f;
            side[s] += (low_[s] - lower_[s]) * loud;
        }
    }

    // A large and soft room: four delays that feed one another.
    void echo(float in, float wet[2])
    {
        static constexpr int LONG[4] = {1447, 1933, 2459, 3181};
        float out[4], sum = 0;
        for (int i = 0; i < 4; i++) {
            float value = lines_[i][place_[i]];
            dull_[i] += (value - dull_[i]) * 0.35f;
            out[i] = dull_[i];
            sum += out[i];
        }
        for (int i = 0; i < 4; i++) {
            lines_[i][place_[i]] = in * 0.5f + (out[i] - sum * 0.5f) * 0.86f + 1e-20f;
            place_[i] = (place_[i] + 1) % LONG[i];
        }
        wet[0] = out[0] + out[2], wet[1] = out[1] + out[3];
    }

    inline static const float RISE = slow(0.012f), FALL = std::exp(-1 / (0.55f * RATE));

    Voice voices_[VOICES];
    Spark sparks_[SPARKS];
    float lines_[4][3181] = {};
    int place_[4] = {}, last_ = 0;
    float dull_[4] = {}, low_[2] = {}, lower_[2] = {};
    float time_ = 0, next_ = 0, left_ = 0, level_ = 0;
    float busy_ = 0, room_ = 1; // how loud the game is; how much of this one it leaves
    uint32_t seed_ = 20261223;
    bool awake_ = false;
    Waiting::Sound before_ = Waiting::Sound::None;
};
