// SPDX-License-Identifier: GPL-3.0-or-later
//
// When to say that the battery of the headset is low: once at 15% and once at 5%, until it charges again.
#pragma once

class LowBattery {
public:
    static constexpr int LOW = 15, LAST = 5;

    // percent below 0 = unknown. true = say it now.
    bool step(int percent, bool charging)
    {
        if (percent < 0)
            return false;
        if (charging || percent > LOW + 3) { // the number goes up and down by itself
            told_ = 0;
            return false;
        }
        int now = percent <= LAST ? 2 : percent <= LOW ? 1 : 0;
        if (now <= told_)
            return false;
        told_ = now;
        return true;
    }

private:
    int told_ = 0;
};
