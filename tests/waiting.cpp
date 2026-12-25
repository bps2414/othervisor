// SPDX-License-Identifier: GPL-3.0-or-later
//
// What shows and sounds while a game loads (quest/src/waiting.hpp and opening_sound.hpp).
// OTHERVISOR_WAV=file writes the sound of a whole opening, to listen to.
#include "../quest/src/opening_sound.hpp"

#include "case.h"

#include <vector>

// A game seen by the app, 72 times a second.
struct Play {
    Waiting waiting;
    Waiting::Seen seen;
    bool wanted = true;
    float darkest = 0, sun = 0, open = 1; // the most cover and sun, and the least open, of the last run
    int shown = 0;

    Play()
    {
        seen.now = 1000000;
        seen.game = true;
        seen.drawn = 1;
    }
    const Dust &run(double seconds, bool black, bool frozen = false)
    {
        darkest = sun = 0, open = 1, shown = 0;
        for (int i = 0; i < static_cast<int>(seconds * 72 + 0.5); i++) {
            seen.now += 1000000 / 72;
            seen.black = black;
            seen.frozen = frozen ? seen.frozen + 1000000 / 72 : 0;
            seen.drawn += frozen ? 0 : 1;
            const Dust &dust = waiting.step(seen, wanted);
            CHECK(dust.cover >= 0 && dust.cover <= 1 && dust.fade >= 0 && dust.fade <= 1 && dust.gone >= 0 && dust.gone <= 1);
            if (dust.on) {
                shown++;
                darkest = std::max(darkest, dust.cover), sun = std::max(sun, dust.sun), open = std::min(open, dust.open);
            }
        }
        return waiting.dust();
    }
};

static void opens_once()
{
    Play p;
    CHECK(!p.run(0.4, true).on);
    p.run(8, true);
    CHECK(p.open < 0.1f && p.sun == 1 && p.darkest == 1 && p.waiting.notice() && !p.waiting.dust().calm);
    CHECK(p.waiting.sound() == Waiting::Sound::Opening);
    p.run(0.1, false); // the game arrives
    CHECK(p.waiting.dust().gone > 0 && p.waiting.sound() == Waiting::Sound::Leaving && !p.waiting.notice());
    CHECK(p.run(0.5, false).cover == 0, "the game is hidden for longer than half a second");
    CHECK(!p.run(0.5, false).on);
    p.run(5, true); // a logo and black again: the same waiting, without opening again
    CHECK(p.open == 1 && p.sun == 1 && p.waiting.sound() == Waiting::Sound::Bed);
    p.run(25, false);
    p.run(5, true); // the game has begun
    CHECK(p.waiting.dust().calm && p.sun == 0 && p.waiting.sound() == Waiting::Sound::None);
    CHECK(!p.run(0.4, false).on);
}

static void never_waits()
{
    Play p;
    p.run(1.5, true); // ready in the middle of the opening
    CHECK(p.waiting.dust().on && p.waiting.dust().sun < 0.1f);
    CHECK(p.run(0.6, false).cover == 0);
    CHECK(!p.run(0.5, false).on);
    Play lit; // a game that never loads in the dark
    lit.run(60, false);
    CHECK(!lit.shown);
}

static void only_real_waits()
{
    Play p;
    p.run(30, false);
    for (int i = 0; i < 5; i++) { // cuts between scenes, and one picture late
        p.run(1.5, true);
        CHECK(!p.shown);
        p.run(1, false);
        p.run(1, false, true);
        CHECK(!p.shown);
        p.run(1, false);
    }
    p.run(4, false, true); // stopped on its last picture
    CHECK(p.waiting.dust().calm && p.darkest == 1);
    CHECK(!p.run(0.4, false).on);
}

static void which_game()
{
    Play p;
    p.run(30, false);
    p.seen.game = false; // the PS5 menu, and back to the same game
    p.run(5, false);
    CHECK(!p.shown);
    p.seen.game = true;
    p.run(4, true);
    CHECK(p.waiting.dust().calm);
    p.run(1, false);
    p.seen.drawn = 3; // closed and opened again
    p.run(3, true);
    CHECK(!p.waiting.dust().calm && p.open < 0.1f);
    p.run(30, false);
    p.seen.drawn = 5;
    p.run(3, true);
    CHECK(!p.waiting.dust().calm && p.open < 0.1f);
    Play late; // the app opened with the game already running
    late.seen.drawn = 50000;
    late.run(4, true);
    CHECK(late.waiting.dust().calm);
}

static void turned_off()
{
    Play p;
    p.wanted = false;
    p.run(10, true);
    CHECK(!p.shown);
    p.wanted = true; // chosen while it was black
    p.run(3, true);
    CHECK(p.shown && !p.waiting.dust().calm);
    p.wanted = false;
    CHECK(!p.run(0.4, true).on);
    p.wanted = true;
    p.run(3, true);
    p.seen.game = false; // the link went away
    p.run(0.02, true);
    CHECK(!p.shown && p.waiting.sound() == Waiting::Sound::None);
}

struct Listener {
    OpeningSound sound;
    std::vector<int16_t> all;
    double run(double seconds, Waiting::Sound want, int16_t game = 0) // how loud, 0 to 1 (rms)
    {
        sound.want = want;
        double sum = 0;
        size_t count = 0;
        for (int i = 0; i < static_cast<int>(seconds * 250); i++) {
            int16_t block[384];
            for (int j = 0; j < 384; j++)
                block[j] = static_cast<int16_t>(j / 2 % 48 < 24 ? game : -game);
            sound.mix(block, 192);
            for (int j = 0; j < 384; j++) {
                double own = (block[j] - (j / 2 % 48 < 24 ? game : -game)) / 32768.0;
                sum += own * own, count++;
            }
            all.insert(all.end(), block, block + 384);
        }
        return std::sqrt(sum / static_cast<double>(count));
    }
};

static void sounds()
{
    using S = Waiting::Sound;
    Listener l;
    CHECK(l.run(1, S::None) == 0, "silence is exactly silence");
    l.run(3, S::Opening);
    double swell = l.run(3, S::Opening);
    l.run(5, S::Opening);
    double bed = l.run(8, S::Opening);
    CHECK(swell > 0.02 && swell < 0.12, "%.4f", swell);
    CHECK(bed > 0.004 && bed < swell * 0.6, "%.4f of %.4f", bed, swell);
    l.run(0.9, S::Leaving);
    l.run(4, S::None);
    CHECK(l.run(2, S::None) < 1e-4);
    l.run(12, S::None);
    CHECK(l.run(1, S::None) == 0);
    int largest = 0, jump = 0;
    for (size_t i = 0; i < l.all.size(); i++) {
        largest = std::max(largest, std::abs(l.all[i]));
        if (i >= 2)
            jump = std::max(jump, std::abs(l.all[i] - l.all[i - 2]));
    }
    CHECK(largest < 16000, "%d", largest);
    CHECK(jump < 2500, "a click: %d", jump);
    if (const char *path = getenv("OTHERVISOR_WAV")) {
        uint32_t bytes = static_cast<uint32_t>(l.all.size() * 2), rate = 48000, each = 192000, riff = bytes + 36, sixteen = 16;
        uint16_t kind[2] = {1, 2}, align[2] = {4, 16};
        FILE *file = fopen(path, "wb");
        CHECK(file != nullptr);
        if (!file)
            return;
        fwrite("RIFF", 1, 4, file), fwrite(&riff, 4, 1, file), fwrite("WAVEfmt ", 1, 8, file), fwrite(&sixteen, 4, 1, file);
        fwrite(kind, 2, 2, file), fwrite(&rate, 4, 1, file), fwrite(&each, 4, 1, file), fwrite(align, 2, 2, file);
        fwrite("data", 1, 4, file), fwrite(&bytes, 4, 1, file), fwrite(l.all.data(), 2, l.all.size(), file);
        fclose(file);
    }
}

static void game_first()
{
    using S = Waiting::Sound;
    Listener l;
    l.run(6, S::Opening);
    l.run(1.5, S::Opening, 3000); // the game begins to play
    CHECK(l.run(1, S::Opening, 3000) < 0.001);
    l.run(6, S::Opening);
    CHECK(l.run(2, S::Opening) > 0.003, "it comes back when the game is quiet");
    Listener loud; // never past the end of the scale
    loud.run(4, S::Opening, 32767);
}

static void breathes()
{
    Play p;
    p.run(8, true);
    float low = 1, high = 0;
    for (int i = 0; i < 200; i++) {
        float now = p.run(0.05, true).fade;
        low = std::min(low, now), high = std::max(high, now);
    }
    CHECK(low > 0.78f && low < 0.9f && high > 0.98f, "from %.2f to %.2f", static_cast<double>(low), static_cast<double>(high));
    CHECK(p.waiting.began() && p.seen.now - p.waiting.began() > 17000000);
    p.run(2, false);
    CHECK(!p.waiting.began());
}

int main()
{
    run_case("opens once", opens_once);
    run_case("never waits", never_waits);
    run_case("only real waits", only_real_waits);
    run_case("which game", which_game);
    run_case("turned off", turned_off);
    run_case("sounds", sounds);
    run_case("breathes", breathes);
    run_case("game first", game_first);
    return finish("waiting");
}
