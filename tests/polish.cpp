// SPDX-License-Identifier: GPL-3.0-or-later
//
// The small things around the game: the dark between two places, the battery, the sounds of the app, the light of the PS5
// screen, and that what the person chose is still there tomorrow.
#include "../quest/src/battery.hpp"
#include "../quest/src/chime.hpp"
#include "../quest/src/curtain.hpp"
#include "../quest/src/lobby.cpp"
#include "../quest/src/settings.hpp"

#include "case.h"

#include <cstdlib>

using Place = Curtain::Place;

static float after(Curtain &curtain, uint64_t &now, double seconds, Place place, bool leaving)
{
    float dark = 0, before = -1;
    for (int i = 0; i < static_cast<int>(seconds * 90 + 0.5); i++) {
        now += 1000000 / 90;
        dark = curtain.step(now, place, leaving);
        CHECK(dark >= 0 && dark <= 1);
        if (i > 0)
            CHECK(std::fabs(dark - before) < 0.08f, "the dark jumps from %.2f to %.2f", static_cast<double>(before), static_cast<double>(dark));
        before = dark;
    }
    return dark;
}

static void curtain()
{
    Curtain c;
    uint64_t now = 5000000;
    CHECK(c.step(now, Place::Lobby, false) > 0.9f, "the app does not begin in the dark");
    CHECK(after(c, now, 0.7, Place::Lobby, false) == 0);
    CHECK(c.step(now += 11111, Place::Game, false) > 0.9f, "a cut between two places");
    CHECK(after(c, now, 0.7, Place::Game, false) == 0, "the game stays in the dark");
    float gone = after(c, now, 1, Place::Game, true);
    CHECK(gone > 0.85f && gone < 1, "what leaves stays at %.2f", static_cast<double>(gone));
    CHECK(after(c, now, 0.7, Place::Game, false) == 0, "it came back, and the dark did not go");
    now += 60000000; // the headset was off the head
    CHECK(c.step(now, Place::Game, false) == 0);
}

static void battery()
{
    LowBattery b;
    CHECK(!b.step(-1, false) && !b.step(60, false) && !b.step(16, false));
    CHECK(b.step(15, false) && !b.step(15, false) && !b.step(16, false) && !b.step(14, false));
    CHECK(b.step(5, false) && !b.step(4, false) && !b.step(6, false));
    CHECK(!b.step(6, true) && b.step(5, false), "after charging it says so again");
    LowBattery late;
    CHECK(late.step(3, false) && !late.step(3, false), "both notices at once");
}

static void chime()
{
    Chime c;
    std::vector<int16_t> out(480 * 2);
    c.mix(out.data(), 480);
    for (int16_t one : out)
        CHECK(one == 0, "a sound nobody asked for");
    for (uint32_t which = 0; which < Chime::COUNT; which++) {
        c.play(static_cast<Chime::Sound>(which));
        int most = 0, last = 0, step = 0;
        for (int block = 0; block < 120; block++) { // 1.2 s
            std::fill(out.begin(), out.end(), static_cast<int16_t>(0));
            c.mix(out.data(), 480);
            for (size_t i = 0; i < out.size(); i += 2) {
                CHECK(out[i] == out[i + 1]);
                most = std::max(most, std::abs(out[i]));
                step = std::max(step, std::abs(out[i] - last)), last = out[i];
            }
        }
        CHECK(most > 200 && most < 6000, "sound %u peaks at %d", which, most);
        CHECK(step < most / 2 + 200, "sound %u clicks: %d at once", which, step);
        CHECK(last == 0, "sound %u does not end", which);
    }
    std::fill(out.begin(), out.end(), static_cast<int16_t>(32767)); // over a loud game
    c.play(Chime::Done);
    c.mix(out.data(), 480);
    for (int16_t one : out)
        CHECK(one > 0, "the sound turned over");
}

static void light()
{
    constexpr int WIDE = 64, TALL = 32;
    std::vector<uint8_t> seen(WIDE * TALL * 4);
    for (int y = 0; y < TALL; y++)
        for (int x = 0; x < WIDE; x++)
            seen[static_cast<size_t>((y * WIDE + x) * 4 + (x < WIDE / 2 ? 1 : 3))] = 255; // red on the left, blue on the right
    ScreenLight light;
    light.follow({}, WIDE, TALL, 1); // nothing seen yet
    CHECK(light.color[0][0][0] == 0);
    light.follow(seen, WIDE, TALL, 0.1f);
    CHECK(light.color[0][0][0] > 0.05f && light.color[0][0][0] < 0.6f, "the light jumps");
    for (int i = 0; i < 40; i++)
        light.follow(seen, WIDE, TALL, 0.1f);
    CHECK(light.color[1][0][0] > 0.98f && light.color[1][0][2] < 0.02f && light.color[1][7][2] > 0.98f);
    std::vector<uint32_t> out;
    lobby_ambient(out, light);
    CHECK(out.size() == static_cast<size_t>(AMBIENT_WIDTH * AMBIENT_HEIGHT));
    auto at = [&](int wide, int x, int y) { return out[static_cast<size_t>(y * wide + x)]; };
    for (uint32_t one : out)
        CHECK(one >> 24 == 0, "it covers what is behind");
    CHECK((at(AMBIENT_WIDTH, AMBIENT_WIDTH / 5, AMBIENT_HEIGHT / 2) & 255) > 20 && at(AMBIENT_WIDTH, 0, AMBIENT_HEIGHT / 2) == 0 &&
          at(AMBIENT_WIDTH, AMBIENT_WIDTH / 2, 0) == 0, "the light has an edge");
    CHECK((at(AMBIENT_WIDTH, AMBIENT_WIDTH * 4 / 5, AMBIENT_HEIGHT / 2) >> 16 & 255) > 20);
    lobby_pool(out, light);
    CHECK(out.size() == static_cast<size_t>(POOL_SIZE * POOL_SIZE) && at(POOL_SIZE, 0, POOL_SIZE / 2) == 0);
}

static void settings()
{
    char path[] = "/tmp/othervisor-settings-XXXXXX";
    int file = mkstemp(path);
    CHECK(file >= 0);
    close(file);
    Settings chosen;
    chosen.height = -35, chosen.tilt = -12, chosen.seated = 1, chosen.ambient = 0, chosen.feedback = 0, chosen.guest = 1;
    chosen.save(path);
    Settings read;
    read.load(path);
    CHECK(read == chosen, "not all of it came back");
    FILE *wrong = fopen(path, "w");
    CHECK(wrong != nullptr);
    fputs("height=71\ntilt=-61\nseated=2\nambient=-1\n", wrong);
    fclose(wrong);
    Settings fresh;
    fresh.load(path);
    CHECK(fresh == Settings(), "a number out of place was taken");
    unlink(path);
}

int main()
{
    run_case("curtain", curtain);
    run_case("battery", battery);
    run_case("chime", chime);
    run_case("light", light);
    run_case("settings", settings);
    return finish("polish");
}
