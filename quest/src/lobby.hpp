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
// Puts the card and the drawings behind the text (which comes with colour already multiplied by alpha).
void lobby_card(std::vector<uint32_t> &text, Mood mood);
void lobby_wire(std::vector<uint32_t> &out, float seconds, Mood mood);
