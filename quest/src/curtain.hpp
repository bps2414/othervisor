// SPDX-License-Identifier: GPL-3.0-or-later
//
// The dark between two places, as in a cinema: the PS5 screen, a game in VR and the lobby. It never holds a picture back:
// the new one is already there while the dark lifts. Decides and nothing else: main.cpp draws it.
#pragma once

#include <algorithm>
#include <cstdint>

class Curtain {
public:
    enum class Place { Nowhere, Lobby, Screen, Game };
    static constexpr float CLOSES = 0.35f, OPENS = 0.6f; // seconds
    static constexpr float LEAVING = 0.88f;              // not all black: a black display looks like an app that died

    // leaving = what is shown is on its way out and nothing took its place yet. How dark, 0 to 1.
    float step(uint64_t now, Place place, bool leaving)
    {
        float passed = std::min(static_cast<float>(now - last_) / 1e6f, 0.05f); // after a pause it goes on from where it was
        last_ = now;
        if (place != place_) {
            place_ = place;
            dark_ = 1;
        } else if (leaving) {
            dark_ = std::max(dark_, std::min(dark_ + passed / CLOSES, LEAVING));
        } else {
            dark_ = std::max(dark_ - passed / OPENS, 0.0f);
        }
        return dark_ * dark_ * (3 - 2 * dark_);
    }

private:
    uint64_t last_ = 0;
    Place place_ = Place::Nowhere;
    float dark_ = 1;
};
