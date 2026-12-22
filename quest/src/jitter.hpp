// SPDX-License-Identifier: GPL-3.0-or-later
//
// Many games draw each picture a fraction of a pixel to the side, in a short cycle, for their antialiasing
// to work with. When that shift is still in the finished picture, the whole world trembles 60 times a second
// even with the head still, and the game does not tell anyone about it. Here it is measured in the video
// itself: how much a patch moved from one picture to the next, beyond what the head explains. What repeats
// at the same step of the cycle is the game's shift; everything else (noise, things that move) averages out.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

struct Shift {
    float x = 0, y = 0;
};

// How far a square of side x side brightnesses moved from one picture to the next, in points; guess is
// where to begin. Returns false when it has too little detail or does not match.
inline bool find_shift(const uint8_t *before, const uint8_t *after, int side, Shift guess, Shift &out)
{
    // Slopes of the older picture, smoothed over 3 points: video noise lives in the finest detail.
    constexpr int EDGE = 8;
    auto smooth = [side](const uint8_t *p) {
        return static_cast<float>(p[-side - 1] + 2 * p[-side] + p[-side + 1] + 2 * p[-1] + 4 * p[0] + 2 * p[1] +
                                  p[side - 1] + 2 * p[side] + p[side + 1]) / 16;
    };
    std::vector<float> a(static_cast<size_t>(side * side)), b(a.size());
    for (int y = 1; y < side - 1; y++)
        for (int x = 1; x < side - 1; x++) {
            a[static_cast<size_t>(y * side + x)] = smooth(before + y * side + x);
            b[static_cast<size_t>(y * side + x)] = smooth(after + y * side + x);
        }
    Shift at = guess;
    for (int step = 0; step < 4; step++) {
        float limit = static_cast<float>(EDGE - 3);
        if (!(std::fabs(at.x) < limit && std::fabs(at.y) < limit))
            return false;
        int left = static_cast<int>(std::floor(at.x)), top = static_cast<int>(std::floor(at.y));
        float u = at.x - static_cast<float>(left), v = at.y - static_cast<float>(top);
        double xx = 0, xy = 0, yy = 0, ex = 0, ey = 0;
        for (int y = EDGE; y < side - EDGE; y++) {
            const float *p = &a[static_cast<size_t>(y * side)];
            const float *q = &b[static_cast<size_t>((y + top) * side + left)], *r = q + side;
            for (int x = EDGE; x < side - EDGE; x++) {
                float gx = (p[x + 1] - p[x - 1]) / 2, gy = (p[x + side] - p[x - side]) / 2;
                float now = (1 - v) * ((1 - u) * q[x] + u * q[x + 1]) + v * ((1 - u) * r[x] + u * r[x + 1]);
                float error = p[x] - now;
                float weight = std::fabs(error) < 12 ? 1.0f : 12 / std::fabs(error); // things that moved count less
                xx += weight * gx * gx;
                xy += weight * gx * gy;
                yy += weight * gy * gy;
                ex += weight * gx * error;
                ey += weight * gy * error;
            }
        }
        double area = (side - 2 * EDGE) * (side - 2 * EDGE), det = xx * yy - xy * xy;
        // Both directions need slopes: a single straight edge does not say how far it slid along itself.
        if (det < 0.02 * area * (xx + yy) || !(det > 0))
            return false;
        float dx = static_cast<float>((yy * ex - xy * ey) / det), dy = static_cast<float>((xx * ey - xy * ex) / det);
        at.x += dx;
        at.y += dy;
        if (std::fabs(dx) + std::fabs(dy) < 0.002f)
            break;
    }
    out = at;
    return std::fabs(at.x) < EDGE && std::fabs(at.y) < EDGE;
}

class Jitter {
public:
    static constexpr int CYCLE = 32; // holds the cycles of 2, 4, 8, 16 and 32 pictures

    // The move from picture drawn-1 to picture drawn, in tangents, without the turn of the head.
    void add(uint32_t drawn, Shift move)
    {
        if (!(std::fabs(move.x) < MOST && std::fabs(move.y) < MOST))
            return; // walking, or a cut: says nothing about the cycle
        drift_.x += (move.x - drift_.x) / 64;
        drift_.y += (move.y - drift_.y) / 64;
        move = {move.x - drift_.x, move.y - drift_.y};
        Step &step = steps_[drawn % CYCLE];
        if (step.seen >= 2) { // how much of it was already known
            float dx = move.x - step.move.x, dy = move.y - step.move.y;
            total_ += (move.x * move.x + move.y * move.y - total_) / 64;
            wrong_ += (dx * dx + dy * dy - wrong_) / 64;
        }
        step.seen = std::min(step.seen + 1, 24);
        step.move.x += (move.x - step.move.x) / static_cast<float>(step.seen);
        step.move.y += (move.y - step.move.y) / static_cast<float>(step.seen);
        if (++count_ % CYCLE == 0)
            solve();
    }

    // How far to the right and up picture drawn was moved, in tangents; zero while there is no cycle.
    Shift of(uint32_t drawn) const
    {
        const Shift &at = offsets_[drawn % CYCLE];
        return {at.x * strength_, at.y * strength_};
    }

    bool found() const { return found_; }
    float known() const { return total_ > 0 ? 1 - wrong_ / total_ : 0; } // 1 = the cycle explains it all

private:
    static constexpr float MOST = 0.004f; // no antialiasing moves the picture this much (about 5 points)
    struct Step {
        Shift move;
        int seen = 0;
    };

    void solve()
    {
        Shift mean, sum, middle;
        for (const Step &step : steps_) {
            if (step.seen < 3)
                return;
            mean.x += step.move.x / CYCLE;
            mean.y += step.move.y / CYCLE;
        }
        Shift now[CYCLE];
        for (int i = 0; i < CYCLE; i++) {
            sum.x += steps_[i].move.x - mean.x;
            sum.y += steps_[i].move.y - mean.y;
            now[i] = sum;
            middle.x += sum.x / CYCLE;
            middle.y += sum.y / CYCLE;
        }
        // In and out little by little, and with room between the two: it must never blink.
        found_ = found_ ? known() > 0.15f : known() > 0.4f;
        strength_ = std::clamp(strength_ + (found_ ? 0.25f : -0.25f), 0.0f, 1.0f);
        for (int i = 0; i < CYCLE; i++)
            offsets_[i] = {now[i].x - middle.x, now[i].y - middle.y};
    }

    Step steps_[CYCLE];
    Shift offsets_[CYCLE], drift_;
    float total_ = 0, wrong_ = 0, strength_ = 0;
    uint32_t count_ = 0;
    bool found_ = false;
};
