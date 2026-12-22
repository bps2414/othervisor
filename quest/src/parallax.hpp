// SPDX-License-Identifier: GPL-3.0-or-later
//
// The headset corrects the turn of the head after the picture was drawn, but not where the head went: the
// picture comes without depth. What is near then slides with every sway, by whatever the prediction missed.
// Here the picture moves as if everything were at one distance, the one of what is in the middle of the
// view. That distance comes from the video itself: how much the middle moves for each centimeter of head.
#pragma once

#include "jitter.hpp"

struct Step3 { // meters, in the axes of the picture: right, up, back
    float right = 0, up = 0, back = 0;
};

class Depth {
public:
    // Between two pictures: how far the head went, and how far the middle moved beyond the turn, in tangents.
    void add(const Step3 &head, Shift moved)
    {
        float far = head.right * head.right + head.up * head.up;
        if (!(far > 1e-7f) || !(far < 1e-3f) || !(std::fabs(moved.x) < 0.05f && std::fabs(moved.y) < 0.05f))
            return; // standing still says nothing; more than 3 cm is a cut
        // What moves by itself in the game does not follow the head, so it averages out.
        along_ += -(moved.x * head.right + moved.y * head.up) - along_ / MEMORY;
        across_ += far - across_ / MEMORY;
    }

    // 1 / meters. Until there is enough movement it leans to 2 m, where most of a game is.
    float closeness() const
    {
        return std::clamp((along_ + GUESS * TRUST) / (across_ + TRUST), 0.0f, 2.0f);
    }

private:
    static constexpr float MEMORY = 180, GUESS = 0.5f, TRUST = 1e-4f; // TRUST = ten steps of 3 mm
    float along_ = 0, across_ = 0;
};

// Where a point of the picture (tangents, right and up) shows up from a head that went that far.
inline Shift seen_from(Shift point, const Step3 &head, float closeness)
{
    float deeper = std::max(1 + head.back * closeness, 0.5f);
    return {(point.x - head.right * closeness) / deeper, (point.y - head.up * closeness) / deeper};
}
