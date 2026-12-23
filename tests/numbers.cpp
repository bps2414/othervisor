// SPDX-License-Identifier: GPL-3.0-or-later
//
// The numbers over the game and the moments that a mark sends (quest/src/numbers.hpp).
#include "../quest/src/numbers.hpp"

#include "case.h"

// Seconds of a game at fps on a display at hz; at = time and picture numbers go on from one call to the next.
struct Play {
    Numbers numbers;
    uint64_t now = 1000000;
    uint32_t drawn = 1;
    int halves = 0;

    void run(double seconds, int fps, int hz, uint32_t kbits = 30000, uint32_t lost = 0)
    {
        double owed = 0;
        for (int i = 0; i < static_cast<int>(seconds * hz); i++) {
            now += static_cast<uint64_t>(1000000 / hz);
            for (owed += static_cast<double>(fps) / hz; owed >= 1; owed--)
                numbers.drew(++drawn);
            halves += numbers.tick(now, hz, 71400, 4600, kbits, lost);
        }
    }
};

static void steady()
{
    Play p;
    CHECK(p.numbers.shown().fps == 0 && p.numbers.shown().loss == 0);
    p.run(5, 60, 120);
    Numbers::Now n = p.numbers.shown();
    CHECK(p.halves >= 9 && p.halves <= 10, "%d", p.halves);
    CHECK(n.fps >= 59 && n.fps <= 61, "%u", n.fps);
    CHECK(n.hz == 120 && n.delay_ms == 71 && n.trip_ms == 5 && n.kbits == 30000 && !n.late && !n.slow && !n.extra);
}

static void stops_and_changes()
{
    Play p;
    p.run(3, 60, 72);
    p.run(3, 0, 72, 0); // the game loads
    CHECK(p.numbers.shown().fps == 0, "%u", p.numbers.shown().fps);
    p.drawn = 0; // another game starts its count again
    p.run(3, 90, 90);
    CHECK(p.numbers.shown().fps >= 88 && p.numbers.shown().fps <= 92, "%u", p.numbers.shown().fps);
    p.numbers.drew(4000000000u); // not a thousand pictures at once
    p.run(0.6, 0, 90);
    CHECK(p.numbers.shown().fps <= 92);
}

static void counts()
{
    Play p;
    p.run(3, 60, 120, 30000, 14); // half a second at 30 Mbit/s is some 1378 packets
    CHECK(p.numbers.shown().loss > 0.008f && p.numbers.shown().loss < 0.012f, "%f", static_cast<double>(p.numbers.shown().loss));
    for (int i = 0; i < 300; i++)
        p.numbers.late(), p.numbers.slow();
    p.numbers.extra();
    p.run(0.6, 60, 120);
    CHECK(p.numbers.shown().late == 255 && p.numbers.shown().slow == 255, "goes around");
}

static void mark()
{
    Play p;
    avr_mark mark{};
    p.numbers.fill(mark);
    CHECK(mark.count == 0);
    p.run(2.1, 60, 60);
    p.numbers.fill(mark);
    CHECK(mark.count == 4, "%u", mark.count);
    p.run(60, 30, 60);
    p.run(1.1, 60, 60);
    p.numbers.fill(mark);
    CHECK(mark.count == AVR_MOMENTS && mark.moment[0].fps <= 32 && mark.moment[AVR_MOMENTS - 1].fps >= 58,
          "%u: %u to %u", mark.count, mark.moment[0].fps, mark.moment[AVR_MOMENTS - 1].fps);
}

int main()
{
    run_case("a steady game", steady);
    run_case("a game that stops, and another one", stops_and_changes);
    run_case("losses and counts", counts);
    run_case("the half minute of a mark", mark);
    return finish("numbers");
}
