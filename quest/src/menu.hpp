// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the menu button and the panel shortcut mean, apart from OpenXR: the tests run this file on a PC.
//
// Menu is Options, short or held. Together with it: left trigger = Create for as long as it is held, right
// stick = D-pad, A = touchpad, B = PS. Both sticks clicked with both triggers pulled = the panel.
// These are places on the controllers: swapping buttons in the panel does not move them.
#pragma once

#include "../../protocol/stream_proto.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>

// DualSense buttons, as in ps5/service/controller.h.
enum : uint32_t {
    PAD_CREATE = 1 << 0, PAD_TOUCHPAD = 1 << 20,
    PAD_L3 = 1 << 1, PAD_R3 = 1 << 2, PAD_OPTIONS = 1 << 3, PAD_UP = 1 << 4, PAD_RIGHT = 1 << 5,
    PAD_DOWN = 1 << 6, PAD_LEFT = 1 << 7, PAD_L2 = 1 << 8, PAD_R2 = 1 << 9, PAD_L1 = 1 << 10,
    PAD_R1 = 1 << 11, PAD_TRIANGLE = 1 << 12, PAD_CIRCLE = 1 << 13, PAD_CROSS = 1 << 14,
    PAD_SQUARE = 1 << 15, PAD_PS = 1 << 16,
};
constexpr uint64_t HOLD_US = 250000;  // menu alone for this long is Options held, no longer part of a pair
constexpr uint64_t TAP_US = 120000;   // the shortest press the PS5 always sees
constexpr uint64_t CLICK_US = 150000; // a click that may be the start of the panel shortcut waits this long

inline uint32_t arrows(const float stick[2])
{
    float x = stick[0], y = stick[1];
    if (std::hypot(x, y) < 0.5f)
        return 0;
    if (std::fabs(x) > std::fabs(y))
        return x > 0 ? PAD_RIGHT : PAD_LEFT;
    return y > 0 ? PAD_UP : PAD_DOWN;
}

class Menu {
public:
    // Takes out of state what was meant for the menu. Returns whether the panel should be open.
    // on_screen = the PS5 screen, not a VR game; blocked = waiting for everything to be let go.
    bool read(avr_state &state, uint64_t now, bool on_screen, bool open, bool blocked)
    {
        bool all = (state.buttons & STICKS) == STICKS && pulled(state);
        if (all && !panel_keys_)
            open = !open;
        panel_keys_ = all;
        hold_clicks(state, now, open);

        bool down = state.buttons & AVR_BUTTON_MENU, first = down && !down_;
        state.buttons &= ~static_cast<uint32_t>(AVR_BUTTON_MENU);
        if (first) {
            since_ = now;
            used_ = false;
        }

        auto pressed = [&](uint32_t bit) { return state.buttons & bit ? 1.0f : 0.0f; };
        const float force[] = {pressed(AVR_BUTTON_A), pressed(AVR_BUTTON_B), state.trigger[0],
                               on_screen ? std::hypot(state.stick[1][0], state.stick[1][1]) : 0};
        uint32_t touched = 0, held = 0;
        for (uint32_t i = 0; i < std::size(force); i++) {
            touched |= static_cast<uint32_t>(force[i] > 0.12f) << i;
            held |= static_cast<uint32_t>(force[i] > (held_ >> i & 1 ? 0.4f : 0.6f)) << i;
        }
        if (first)
            free_ = touched & touched_ & ~WITH_STICK;
        free_ &= touched;
        if (down && !open && !blocked)
            own_ |= touched & ~free_;
        own_ &= touched;
        touched_ = touched;
        held &= own_;
        uint32_t started = held & ~held_;
        held_ = held;
        arrows_ = down && on_screen ? ::arrows(state.stick[1]) : 0;
        if (down && (started || arrows_)) {
            used_ = true;
            holds_ = false;
        }
        if (own_ & WITH_A)
            state.buttons &= ~static_cast<uint32_t>(AVR_BUTTON_A);
        if (own_ & WITH_B)
            state.buttons &= ~static_cast<uint32_t>(AVR_BUTTON_B);
        if (own_ & WITH_LEFT)
            state.trigger[0] = 0;
        if (own_ & WITH_STICK || (down && on_screen))
            state.stick[1][0] = state.stick[1][1] = 0;

        if (down && !used_ && !open && now - since_ > HOLD_US)
            used_ = holds_ = true;
        if (!down)
            holds_ = false;
        if (!down && down_ && !used_) {
            if (open)
                open = false;
            else
                tap_until_ = now + TAP_US;
        }
        down_ = down;
        return open;
    }

    // Nothing of it goes to the PS5: the panel is open, or everything has to be let go first.
    void clear()
    {
        tap_until_ = click_until_ = 0;
        held_ = arrows_ = waiting_ = 0;
        holds_ = false;
    }

    bool tapped(uint64_t now) const { return now < tap_until_; }
    bool holding() const { return holds_; } // holding menu is holding Options
    bool create() const { return held_ & WITH_LEFT; }
    bool touchpad() const { return held_ & WITH_A; }
    bool ps() const { return held_ & WITH_B; }
    uint32_t arrows() const { return arrows_; }

private:
    static constexpr uint32_t STICKS = AVR_BUTTON_STICK_LEFT | AVR_BUTTON_STICK_RIGHT;
    // What means something else while menu is down, in the order read() looks at them.
    enum : uint32_t { WITH_A = 1 << 0, WITH_B = 1 << 1, WITH_LEFT = 1 << 2, WITH_STICK = 1 << 3 };

    static bool pulled(const avr_state &state) { return std::min(state.trigger[0], state.trigger[1]) > 0.6f; }

    // With both triggers pulled, or the other stick already clicked, a new click is probably the panel
    // shortcut: it waits a moment, so that the game does not get L3 and R3. The triggers never wait.
    void hold_clicks(avr_state &state, uint64_t now, bool open)
    {
        uint32_t clicks = state.buttons & STICKS, fresh = clicks & ~clicks_;
        clicks_ = clicks;
        if (open) {
            waiting_ = 0;
            click_until_ = 0;
            return;
        }
        if (fresh && (pulled(state) || clicks == STICKS)) {
            if (!waiting_)
                click_since_ = now;
            waiting_ |= fresh;
        }
        if (uint32_t quick = waiting_ & ~clicks) { // let go while waiting: it was a click after all
            tapped_clicks_ = quick;
            click_until_ = now + TAP_US;
        }
        waiting_ &= clicks;
        if (waiting_ && now - click_since_ >= CLICK_US)
            waiting_ = 0;
        state.buttons &= ~waiting_;
        if (now < click_until_)
            state.buttons |= tapped_clicks_;
    }

    bool down_ = false, used_ = false, holds_ = false, panel_keys_ = false;
    uint64_t since_ = 0, tap_until_ = 0;
    // Pressed now; there before menu, so not part of a pair; part of one; that one held down.
    uint32_t touched_ = 0, free_ = 0, own_ = 0, held_ = 0;
    uint32_t arrows_ = 0;
    uint32_t clicks_ = 0, waiting_ = 0, tapped_clicks_ = 0;
    uint64_t click_since_ = 0, click_until_ = 0;
};
