// SPDX-License-Identifier: GPL-3.0-or-later
//
// The place where one waits for the game: an evening sky, a card with the notice and a live line
// between the console and the headset. Only arithmetic in memory: it also runs on a PC, to see how it looks.
//
// Pictures in RGBA, bottom to top, with alpha kept apart from the colour.
#pragma once

#include <cstdint>
#include <vector>

constexpr int CARD_WIDTH = 1280, CARD_HEIGHT = 720;
constexpr int WIRE_WIDTH = 384, WIRE_HEIGHT = 32;
constexpr int WIRE_Y = 178; // middle of the line, from the top of the card

enum class Mood { Searching, Asking, Connected };

// What is around the PS5 screen. Black = no picture at all.
enum class Around { Twilight, Cinema, Mountains, Sea, Black };

// A full turn (360 x 180 degrees), with the glow of the horizon in the middle.
// Takes a second or two: not for the thread that draws.
std::vector<uint32_t> lobby_sky(Around around, int width, int height);

// The frame behind the PS5 screen: how far it goes past each side, in widths of the screen.
constexpr int FRAME_WIDTH = 1024, FRAME_HEIGHT = 576;
constexpr float FRAME_PAST[] = {0, 0.008f, 0.12f}; // none, thin, glow
void lobby_frame(std::vector<uint32_t> &out, int kind);
// The light of the PS5 screen on what is around it, as a bright TV in a dark room: the colours near its edges, softened in
// time. Light only (alpha 0 adds it to what is behind).
constexpr int LIGHT_ACROSS = 8, LIGHT_DOWN = 4;
struct ScreenLight {
    float color[LIGHT_DOWN][LIGHT_ACROSS][3] = {}; // 0 to 1, from the top left
    // seen: width by height points of 4 bytes, whose last three are red, green and blue. seconds since the last time.
    void follow(const std::vector<uint8_t> &seen, int width, int height, float seconds);
};
constexpr int AMBIENT_WIDTH = 96, AMBIENT_HEIGHT = 64;
constexpr float AMBIENT_PAST = 0.45f; // widths of the screen past each side
void lobby_ambient(std::vector<uint32_t> &out, const ScreenLight &light);
constexpr int POOL_SIZE = 64; // on the floor in front of the screen; its last row is the far side
void lobby_pool(std::vector<uint32_t> &out, const ScreenLight &light);
// Puts the card and the drawings behind the text (which comes with colour already multiplied by alpha).
void lobby_card(std::vector<uint32_t> &text, Mood mood);
void lobby_wire(std::vector<uint32_t> &out, float seconds, Mood mood);
