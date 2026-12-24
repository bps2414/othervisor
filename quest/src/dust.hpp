// SPDX-License-Identifier: GPL-3.0-or-later
//
// Draws the dust of light that takes the place of the black while a game loads. When and how much: waiting.hpp.
// Every grain is computed by the GPU from its number and the time, so there is nothing to keep or to send.
#pragma once

#include "waiting.hpp"

#include <GLES3/gl3.h>

struct DustEye {
    float sides[4];  // tangents, with their signs: left, right, down, up
    float turn[9];   // by columns, from the place of the dust to the eye
    float at[3];     // the eye in the place of the dust: its middle is where the head was, looking to -z
};
struct DustHand { // pushes the grains around the line it points along
    float from[3], to[3], push; // push: 0 to 1, for how fast it moves
};

class DustDrawing {
public:
    bool start(); // the context has to be current
    // Both eyes, side by side, with the colour already multiplied by alpha. share = how many of the grains, 0 to 1.
    bool draw(GLuint target, int width, int height, const Dust &dust, const DustEye eyes[2], const DustHand *hands,
              int hand_count, float share);

private:
    GLuint grains_ = 0, behind_ = 0, framebuffer_ = 0, nothing_ = 0;
};
