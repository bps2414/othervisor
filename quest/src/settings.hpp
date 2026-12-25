// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the person chose in the panel. Lives in a small text file on the headset.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

struct Settings {
    float width = 3.4f, distance = 2.5f, curve = 0; // meters, meters, 0 = flat to 1 = around you
    int hz = 0;                                     // 0 = automatic
    int left_dpad = 0;                              // 1 = the left stick acts as the D-pad on the PS5 screen
    uint32_t ps5 = 0;                               // last address, network order
    std::string language;                           // empty = the headset's
    int swap_ab = 0, swap_grip = 0, swap_sticks = 0; // 1 = swapped; grip = with the trigger, on both hands
    int guide_seen = 0;                             // the drawing of the controllers was already shown
    int around = 0;                                 // around the PS5 screen, see Around in lobby.hpp
    int frame = 0;                                  // around the PS5 screen: 0 = none, 1 = thin, 2 = glow
    int ambient = 1;                                // the light of the PS5 screen on what is around it
    int power = 0;                                  // 0 = automatic, 1 = quality, 2 = economy
    int sharp = 1;                                  // 0 = off, 1 = normal, 2 = strong
    int tv = 0;                                     // AVR_TV_*
    int smooth = 0;                                 // 1 = makes the pictures between the ones of the game

    int loading = 2;                                // while a game loads: 0 = black, 1 = dust of light, 2 = and its sound
    int numbers = 0;                                // over the game: 0 = none, 1 = three of them, 2 = all
    int corner = 0;                                 // where: 0 and 1 = above, 2 and 3 = below, left and right; 4 = below, middle

    int seated = 0;                                 // the way the person plays: only what the panel shows
    int height = 0, tilt = 0;                       // cm added to the floor, degrees added to the hands: goes in every pose sent
    int feedback = 1;                               // vibration and sounds of the app itself
    int guest = 0;                                  // the next one to put the headset on sees the drawing of the controllers

    static constexpr int MIN_HEIGHT = -50, MAX_HEIGHT = 70, MAX_TILT = 60;
    static constexpr float MIN_WIDTH = 1.6f, MAX_WIDTH = 6, MIN_DISTANCE = 1.2f, MAX_DISTANCE = 6;

    bool operator==(const Settings &) const = default;

    void load(const std::string &path)
    {
        FILE *file = fopen(path.c_str(), "r");
        if (!file)
            return;
        char line[128];
        while (fgets(line, sizeof(line), file)) {
            char *value = strchr(line, '=');
            if (!value)
                continue;
            *value++ = '\0';
            value[strcspn(value, "\r\n")] = '\0';
            if (!strcmp(line, "width"))
                number(value, MIN_WIDTH, MAX_WIDTH, width);
            else if (!strcmp(line, "distance"))
                number(value, MIN_DISTANCE, MAX_DISTANCE, distance);
            else if (!strcmp(line, "curve"))
                number(value, 0, 1, curve);
            else if (!strcmp(line, "hz")) {
                int v = atoi(value);
                if (v == 0 || (v >= 60 && v <= 144))
                    hz = v;
            }
            else if (!strcmp(line, "left_dpad"))
                left_dpad = !strcmp(value, "1");
            else if (!strcmp(line, "ps5"))
                ps5 = static_cast<uint32_t>(strtoul(value, nullptr, 16));
            else if (!strcmp(line, "language"))
                language = value;
            for (const Option &option : OPTIONS)
                if (int chosen = atoi(value); !strcmp(line, option.name) && chosen >= option.first && chosen <= option.last)
                    this->*option.field = chosen;
        }
        fclose(file);
    }

    void save(const std::string &path) const
    {
        std::string fresh = path + ".new";
        FILE *file = fopen(fresh.c_str(), "w");
        if (!file)
            return;
        bool fine = fprintf(file, "width=%.2f\ndistance=%.2f\ncurve=%.2f\nhz=%d\nleft_dpad=%d\nps5=%08x\nlanguage=%s\n",
                            static_cast<double>(width), static_cast<double>(distance), static_cast<double>(curve),
                            hz, left_dpad, ps5, language.c_str()) > 0;
        for (const Option &option : OPTIONS)
            fine = fprintf(file, "%s=%d\n", option.name, this->*option.field) > 0 && fine;
        if (!fclose(file) && fine)
            rename(fresh.c_str(), path.c_str());
        else
            remove(fresh.c_str());
    }

private:
    struct Option { // one of first to last
        const char *name;
        int Settings::*field;
        int first, last;
    };
    static constexpr Option OPTIONS[] = {
        {"swap_ab", &Settings::swap_ab, 0, 1},
        {"swap_grip", &Settings::swap_grip, 0, 1}, {"swap_sticks", &Settings::swap_sticks, 0, 1},
        {"guide_seen", &Settings::guide_seen, 0, 1}, {"around", &Settings::around, 0, 4},
        {"frame", &Settings::frame, 0, 2}, {"power", &Settings::power, 0, 2},
        {"sharp", &Settings::sharp, 0, 2}, {"tv", &Settings::tv, 0, 3},
        {"smooth", &Settings::smooth, 0, 1}, {"numbers", &Settings::numbers, 0, 2},
        {"loading", &Settings::loading, 0, 2}, {"ambient", &Settings::ambient, 0, 1},
        {"seated", &Settings::seated, 0, 1}, {"height", &Settings::height, MIN_HEIGHT, MAX_HEIGHT},
        {"tilt", &Settings::tilt, -MAX_TILT, MAX_TILT}, {"feedback", &Settings::feedback, 0, 1},
        {"guest", &Settings::guest, 0, 1},
        {"corner", &Settings::corner, 0, 4}};

    static void number(const char *text, float low, float high, float &out)
    {
        float value = strtof(text, nullptr);
        if (value >= low && value <= high)
            out = value;
    }
};
