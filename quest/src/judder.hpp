// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tells the pictures that came late from the ones the game itself was late to draw: both freeze the image, but
// only the first kind is for the network, or the headset, to solve.
#pragma once

#include <algorithm>
#include <cstdint>

class Judder {
public:
    enum Kind { Fine, Late, Game };

    // A picture on the display at that time, drawn at that other time, both of the clock of the PS5, in us.
    Kind add(uint64_t display, uint64_t drawn, uint32_t fps)
    {
        int64_t shown = static_cast<int64_t>(display - display_), made = static_cast<int64_t>(drawn - drawn_);
        bool known = display_ && fps && shown > 0 && shown < 1000000 && made > 0 && made < 1000000;
        display_ = display;
        drawn_ = drawn;
        if (!known)
            return Fine;
        int64_t each = 1000000 / fps;
        if (shown - made > each * 3 / 4) {
            wait_us = static_cast<uint32_t>(shown);
            // Three in five seconds: guessing what moves would only add to it. Calm again ten seconds later.
            std::rotate(late_, late_ + 1, late_ + 3);
            late_[2] = display;
            if (late_[0] && display - late_[0] < 5000000)
                rough_until_ = display + 10000000;
            return Late;
        }
        if (made > each * 7 / 4) {
            wait_us = static_cast<uint32_t>(shown);
            return Game;
        }
        return Fine;
    }

    bool rough(uint64_t display) const { return display < rough_until_; }
    uint32_t wait_us = 0; // how long the picture before the last late one stayed

private:
    uint64_t display_ = 0, drawn_ = 0, late_[3] = {}, rough_until_ = 0;
};
