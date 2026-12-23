// SPDX-License-Identifier: GPL-3.0-or-later
//
// How the picture is going, in half seconds: what the numbers over the game show, and what goes to the logs when the
// person marks a moment. Knows nothing about OpenXR.
#pragma once

#include "../../protocol/stream_proto.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

class Numbers {
public:
    static constexpr uint64_t HALF = 500000;
    static constexpr int SHOWN = 4; // half seconds the numbers are about: less would flicker

    struct Now { // of the last two seconds
        uint32_t fps = 0, hz = 0, late = 0, slow = 0, extra = 0, delay_ms = 0, trip_ms = 0, kbits = 0;
        float loss = 0; // part of the packets
    };

    void drew(uint32_t number) // the game numbers each picture it draws, sent or not
    {
        // Another game, or a stop longer than any the numbers are for: count from here.
        if (known_ && number > drawn_ && number - drawn_ < 1000)
            now_.fps = more(now_.fps, number - drawn_);
        drawn_ = number;
        known_ = number != 0;
    }
    void late() { now_.late = more(now_.late, 1); }
    void slow() { now_.slow = more(now_.slow, 1); }
    void extra() { now_.extra = more(now_.extra, 1); }

    // At every refresh. true = a half second ended and what is shown changes.
    bool tick(uint64_t now, int hz, uint32_t delay_us, uint32_t trip_us, uint32_t kbits, uint32_t lost)
    {
        if (!since_)
            since_ = now;
        if (now - since_ < HALF)
            return false;
        uint64_t took = now - since_;
        since_ = now;
        now_.fps = static_cast<uint8_t>(std::min<uint64_t>((now_.fps * 1000000ull + took / 2) / took, 255));
        now_.hz = static_cast<uint8_t>(std::clamp(hz, 0, 255));
        now_.delay_ms = static_cast<uint16_t>(std::min(delay_us / 1000, 65535u));
        now_.trip_ms = static_cast<uint16_t>(std::min((trip_us + 500) / 1000, 65535u));
        now_.kbits = kbits;
        now_.lost = static_cast<uint16_t>(std::min(lost, 65535u));
        moments_[next_++ % AVR_MOMENTS] = now_;
        now_ = {};
        return true;
    }

    Now shown() const
    {
        Now out;
        uint32_t count = std::min<uint32_t>(next_, SHOWN), lost = 0, kbits = 0, fps = 0;
        for (uint32_t i = 0; i < count; i++) {
            const avr_moment &m = moments_[(next_ - 1 - i) % AVR_MOMENTS];
            fps += m.fps;
            kbits += m.kbits;
            lost += m.lost;
            out.late += m.late;
            out.slow += m.slow;
            out.extra += m.extra;
        }
        if (!count)
            return out;
        const avr_moment &last = moments_[(next_ - 1) % AVR_MOMENTS];
        out.fps = (fps + count / 2) / count;
        out.kbits = kbits / count;
        out.extra = out.extra * 2 / count; // a second, like the pictures of the game
        out.hz = last.hz;
        out.delay_ms = last.delay_ms;
        out.trip_ms = last.trip_ms;
        float came = static_cast<float>(kbits) / 2 * 1000 / 8 / AVR_CHUNK;
        out.loss = lost ? static_cast<float>(lost) / (static_cast<float>(lost) + came) : 0;
        return out;
    }

    // The moments of the last half minute, oldest first.
    void fill(avr_mark &mark) const
    {
        uint32_t count = std::min<uint32_t>(next_, AVR_MOMENTS);
        mark.count = static_cast<uint8_t>(count);
        for (uint32_t i = 0; i < count; i++)
            mark.moment[i] = moments_[(next_ - count + i) % AVR_MOMENTS];
    }

private:
    static uint8_t more(uint8_t value, uint32_t by) { return static_cast<uint8_t>(std::min<uint32_t>(value + by, 255)); }

    avr_moment now_{}, moments_[AVR_MOMENTS] = {};
    uint32_t next_ = 0, drawn_ = 0;
    uint64_t since_ = 0;
    bool known_ = false;
};
