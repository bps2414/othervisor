// SPDX-License-Identifier: GPL-3.0-or-later
//
// quest/src/jitter.hpp against pictures made here, whose shift is known.
extern "C" {
#include "case.h"
}
#include "../quest/src/jitter.hpp"
#include "../quest/src/judder.hpp"

#include <random>

static constexpr int SIDE = 128;
static constexpr float POINT = 0.0013f; // tangent of one video point in the middle

static float halton(int index, int base)
{
    float out = 0, part = 1;
    for (; index; index /= base) {
        part /= static_cast<float>(base);
        out += part * static_cast<float>(index % base);
    }
    return out - 0.5f;
}

// A smooth world seen with its content moved by at, in points.
static std::vector<uint8_t> picture(Shift at, float noise, std::mt19937 &random)
{
    std::normal_distribution<float> grain(0, 1);
    std::vector<uint8_t> out(SIDE * SIDE);
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++) {
            float u = static_cast<float>(x) - at.x, v = static_cast<float>(y) - at.y;
            float light = 120 + 40 * std::sin(u * 0.31f + v * 0.12f) + 35 * std::sin(v * 0.27f - u * 0.05f) +
                          20 * std::sin(u * 0.9f) * std::cos(v * 0.7f) + noise * grain(random);
            out[static_cast<size_t>(y * SIDE + x)] = static_cast<uint8_t>(std::clamp(light, 0.0f, 255.0f));
        }
    return out;
}

static void shift()
{
    std::mt19937 random(1);
    for (Shift want : {Shift{0, 0}, Shift{0.3f, -0.2f}, Shift{-0.45f, 0.4f}, Shift{2.6f, -1.7f}}) {
        auto a = picture({}, 2, random), b = picture(want, 2, random);
        Shift got, guess{std::round(want.x), std::round(want.y)};
        CHECK(find_shift(a.data(), b.data(), SIDE, guess, got));
        NEAR(got.x, want.x, 0.03);
        NEAR(got.y, want.y, 0.03);
    }
    std::vector<uint8_t> flat(SIDE * SIDE, 90);
    Shift got;
    CHECK(!find_shift(flat.data(), flat.data(), SIDE, {}, got), "a plain wall says nothing");
    CHECK(!find_shift(flat.data(), flat.data(), SIDE, {1e9f, NAN}, got));
}

// Largest error left after a while, in points; cycle 0 = a game without jitter.
static float left_over(int cycle, float noise, int losses)
{
    std::mt19937 random(7);
    std::normal_distribution<float> grain(0, noise);
    Jitter jitter;
    auto real = [cycle](uint32_t n) {
        int step = cycle ? static_cast<int>(n % static_cast<uint32_t>(cycle)) + 1 : 0;
        return cycle ? Shift{halton(step, 2) * POINT, halton(step, 3) * POINT} : Shift{};
    };
    float worst = 0;
    Shift middle;
    for (int i = 0; i < cycle; i++) {
        middle.x += real(static_cast<uint32_t>(i)).x / static_cast<float>(cycle);
        middle.y += real(static_cast<uint32_t>(i)).y / static_cast<float>(cycle);
    }
    for (uint32_t n = 1; n < 1800; n++) {
        if (losses && n % static_cast<uint32_t>(losses) == 0)
            continue;
        Shift now = real(n), before = real(n - 1);
        jitter.add(n, {now.x - before.x + grain(random) * POINT, now.y - before.y + grain(random) * POINT});
        Shift out = jitter.of(n);
        if (n > 900)
            worst = std::max({worst, std::fabs(out.x - now.x + middle.x), std::fabs(out.y - now.y + middle.y)});
    }
    return worst / POINT;
}

static void cycle()
{
    for (int length : {2, 4, 8, 16, 32})
        CHECK(left_over(length, 0.05f, 0) < 0.1f, "cycle of %d: %g points left", length,
              static_cast<double>(left_over(length, 0.05f, 0)));
    CHECK(left_over(16, 0.2f, 7) < 0.25f, "head moving, pictures lost: %g",
          static_cast<double>(left_over(16, 0.2f, 7)));
}

static void nothing()
{
    CHECK(left_over(0, 0.3f, 0) == 0, "noise must not become a correction");
    Jitter jitter;
    for (uint32_t n = 0; n < 500; n++)
        jitter.add(n, {n % 3 ? NAN : 1e30f, 0});
    Shift out = jitter.of(3);
    CHECK(out.x == 0 && out.y == 0 && !jitter.found());
}

static void late()
{
    Judder judder;
    uint64_t drawn = 1000000, shown = 1080000;
    int seen[3] = {};
    auto next = [&](uint64_t made, uint64_t wait) { seen[judder.add(shown += wait, drawn += made, 60)]++; };
    for (int i = 0; i < 100; i++) // 60 on a display of 72: one refresh, then two
        next(16667, i % 5 ? 13889 : 27778);
    CHECK(!seen[Judder::Late] && !seen[Judder::Game], "%d late, %d of the game", seen[1], seen[2]);
    next(50000, 50000);
    CHECK(seen[Judder::Game] == 1 && !judder.rough(shown), "the game was slow");
    for (int i = 0; i < 3; i++) {
        CHECK(!judder.rough(shown));
        next(16667, 41667);
        next(41667, 16667);
    }
    CHECK(seen[Judder::Late] == 3 && judder.rough(shown), "%d late", seen[1]);
    CHECK(!judder.rough(shown + 11000000), "never calm again");
}

int main()
{
    run_case("how far a patch moved", shift);
    run_case("shift of each step of the cycle", cycle);
    run_case("games without jitter", nothing);
    run_case("pictures that came late", late);
    return finish("jitter");
}
