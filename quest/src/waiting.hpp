// SPDX-License-Identifier: GPL-3.0-or-later
//
// What takes the place of the black while a game loads, moment by moment: an opening the first time a game goes into VR,
// and later only a calm dust. Decides and nothing else: dust.cpp draws it and opening_sound.hpp plays it.
//
// The game never waits for it: the first picture with something in it ends whatever was going on.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

struct Dust {
    bool on = false, calm = false; // calm = a load in the middle of the game: fewer and darker, and no sun
    float time = 0;                // seconds of its movement
    float open = 0, sun = 0, gone = 0, fade = 0; // 0 to 1: the stream opens, the sun forms, all flies past; brightness
    float cover = 0;               // how much of the game's picture it hides
};

class Waiting {
public:
    static constexpr uint64_t FIRST_US = 500000;    // black for this long before the opening
    static constexpr uint64_t BLACK_US = 2000000;   // and before the calm one: a cut between scenes is shorter
    static constexpr uint64_t FROZEN_US = 1500000;  // no new picture: it is loading too
    static constexpr uint64_t SETTLED_US = 20000000; // something to see for this long: the game has begun
    static constexpr uint32_t LATE = 3600;          // pictures: the app came to a game that was already running

    enum class Sound { None, Opening, Bed, Leaving };

    struct Seen {
        uint64_t now = 0;
        bool game = false;  // there is a picture of a game in VR
        bool black = false; // with nothing in it
        uint64_t frozen = 0; // since the last one, us
        uint32_t drawn = 0; // pictures the game has made since it opened, 0 = unknown
    };

    const Dust &step(const Seen &seen, bool wanted)
    {
        if (!seen.game) {
            kind_ = Kind::None;
            black_since_ = lit_since_ = 0;
            return dust_ = {};
        }
        // Another game, or the same one opened again. Its name does not tell: the PS5 screen calls from the same address
        // with a name of its own, and the last one to call is the one the app knows.
        if (!known_ || (seen.drawn && seen.drawn < drawn_)) {
            known_ = true;
            first_ = seen.drawn < LATE;
            opened_ = false;
            kind_ = Kind::None;
            black_since_ = lit_since_ = 0;
        }
        drawn_ = seen.drawn;
        bool empty = seen.black || seen.frozen > FROZEN_US;
        since(black_since_, seen.black, seen.now);
        since(lit_since_, !empty, seen.now);
        if (lit_since_ && seen.now - lit_since_ > SETTLED_US)
            first_ = false;

        if (kind_ == Kind::None && wanted && empty &&
            (seen.frozen > FROZEN_US || seen.now - black_since_ > (first_ ? FIRST_US : BLACK_US))) {
            kind_ = !first_ ? Kind::Calm : opened_ ? Kind::Again : Kind::Opening;
            opened_ |= kind_ == Kind::Opening;
            began_ = seen.now;
            left_ = 0;
        }
        if (kind_ != Kind::None && !left_ && (!wanted || !empty)) {
            left_ = seen.now;
            brief_ = kind_ == Kind::Calm || !wanted;
        }
        return dust_ = shown(seen.now);
    }

    const Dust &dust() const { return dust_; }
    uint64_t began() const { return kind_ == Kind::None ? 0 : began_; } // when it took the place of the black
    bool notice() const { return notice_ && dust_.on; } // time to say that the game is loading
    Sound sound() const
    {
        return !dust_.on || dust_.calm ? Sound::None
               : left_                 ? Sound::Leaving
               : kind_ == Kind::Opening ? Sound::Opening
                                        : Sound::Bed;
    }

private:
    enum class Kind { None, Opening, Again, Calm }; // Again = black once more before the game has begun: no second opening

    static void since(uint64_t &at, bool is, uint64_t now)
    {
        if (!is)
            at = 0;
        else if (!at)
            at = now;
    }
    static float ramp(float from, float to, float x) { return std::clamp((x - from) / (to - from), 0.0f, 1.0f); }
    static float ease(float from, float to, float x)
    {
        x = ramp(from, to, x);
        return x * x * (3 - 2 * x);
    }

    Dust shown(uint64_t now)
    {
        if (kind_ == Kind::None)
            return {};
        float age = static_cast<float>(now - began_) / 1e6f, left = left_ ? static_cast<float>(now - left_) / 1e6f : 0;
        if (left_ && left >= (brief_ ? 0.3f : 0.9f)) {
            kind_ = Kind::None;
            return {};
        }
        Dust d;
        d.on = true;
        d.calm = kind_ == Kind::Calm;
        d.time = 12 + age * (d.calm ? 0.6f : 1.0f);
        d.open = kind_ == Kind::Opening ? ramp(0, 4, age) : 1;
        d.sun = d.calm ? 0 : kind_ == Kind::Opening ? ramp(1.6f, 5.4f, age) : 1;
        d.fade = d.calm ? ease(0.3f, 1.8f, age) : kind_ == Kind::Opening ? 1 : ease(0, 1.2f, age);
        d.cover = ease(0, 0.7f, age);
        if (age > 4) // a long wait breathes, slowly: something is alive in there
            d.fade *= 1 - 0.09f * (1 - std::cos((age - 4) * 0.9f));
        notice_ = !left_ && age > (kind_ == Kind::Opening ? 3.2f : 0.5f);
        if (!left_)
            return d;
        if (brief_)
            d.fade *= 1 - ease(0, 0.3f, left);
        else
            d.gone = ramp(0, 0.9f, left);
        d.cover *= 1 - ease(0, brief_ ? 0.3f : 0.5f, left); // the game shows before the last of the dust has passed
        return d;
    }

    Dust dust_;
    Kind kind_ = Kind::None;
    uint32_t drawn_ = 0;
    bool known_ = false;                  // a game was seen
    bool first_ = false, opened_ = false; // first = the game has not begun yet
    bool brief_ = false, notice_ = false;
    uint64_t began_ = 0, left_ = 0, black_since_ = 0, lit_since_ = 0;
};
