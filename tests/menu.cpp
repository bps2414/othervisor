// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the menu button and the panel shortcut mean (quest/src/menu.hpp, what read_menu() runs on).
#include "../quest/src/menu.hpp"

#include "case.h"

#include <initializer_list>

constexpr uint64_t MS = 1000;
constexpr uint32_t STICKS = AVR_BUTTON_STICK_LEFT | AVR_BUTTON_STICK_RIGHT;

struct Pad {
    Menu menu;
    uint64_t now = 1000000;
    bool open = false, on_screen = false, blocked = false;
    avr_state out{}; // what is left for the PS5

    // The same input for ms milliseconds, read every 10 ms.
    void hold(avr_state in, int ms)
    {
        for (int t = 0; t < ms; t += 10) {
            out = in;
            now += 10 * MS;
            open = menu.read(out, now, on_screen, open, blocked);
        }
    }
};

static avr_state input(uint32_t buttons = 0, float left = 0, float right = 0, float x = 0, float y = 0)
{
    avr_state s{};
    s.buttons = buttons;
    s.trigger[0] = left, s.trigger[1] = right;
    s.stick[1][0] = x, s.stick[1][1] = y;
    return s;
}

static void tap()
{
    Pad p;
    p.hold(input(AVR_BUTTON_MENU), 100);
    CHECK(!p.menu.holding() && !p.menu.tapped(p.now) && !(p.out.buttons & AVR_BUTTON_MENU));
    p.hold(input(), 10);
    CHECK(p.menu.tapped(p.now) && !p.menu.holding());
    CHECK(p.menu.tapped(p.now + TAP_US - 1) && !p.menu.tapped(p.now + TAP_US));
}

static void long_hold()
{
    Pad p;
    p.hold(input(AVR_BUTTON_MENU), HOLD_US / MS);
    CHECK(!p.menu.holding(), "too early");
    p.hold(input(AVR_BUTTON_MENU), 100);
    CHECK(p.menu.holding());
    p.hold(input(), 10);
    CHECK(!p.menu.holding() && !p.menu.tapped(p.now), "letting go of a hold is not a tap");
}

static void pairs()
{
    Pad p;
    p.hold(input(AVR_BUTTON_MENU), 50);
    p.hold(input(AVR_BUTTON_MENU | AVR_BUTTON_A), 50);
    CHECK(p.menu.touchpad() && !p.menu.ps() && !(p.out.buttons & AVR_BUTTON_A));
    p.hold(input(AVR_BUTTON_MENU | AVR_BUTTON_B), 50);
    CHECK(p.menu.ps() && !p.menu.touchpad() && !(p.out.buttons & AVR_BUTTON_B));
    p.hold(input(AVR_BUTTON_MENU, 1.0f), 50);
    CHECK(p.menu.create() && p.out.trigger[0] == 0);
    p.hold(input(AVR_BUTTON_MENU, 0.5f), 50);
    CHECK(p.menu.create(), "held down until it goes below 0.4");
    p.hold(input(AVR_BUTTON_MENU, 0.3f), 50);
    CHECK(!p.menu.create() && p.out.trigger[0] == 0, "still part of the pair");
    p.hold(input(), 10);
    CHECK(!p.menu.tapped(p.now) && !p.menu.holding(), "a pair is not Options");
}

static void there_before_menu()
{
    Pad p;
    p.hold(input(AVR_BUTTON_A, 1.0f), 100);
    p.hold(input(AVR_BUTTON_MENU | AVR_BUTTON_A, 1.0f), 100);
    CHECK(!p.menu.touchpad() && !p.menu.create(), "pressed before menu: not a pair");
    CHECK((p.out.buttons & AVR_BUTTON_A) && p.out.trigger[0] == 1.0f);
}

static void stick_arrows()
{
    Pad p;
    p.on_screen = true;
    static const struct { float x, y; uint32_t arrow; } sides[] = {
        {1, 0, PAD_RIGHT}, {-1, 0, PAD_LEFT}, {0, 1, PAD_UP}, {0, -1, PAD_DOWN}, {0.3f, 0.3f, 0}};
    for (const auto &side : sides) {
        p.hold(input(AVR_BUTTON_MENU, 0, 0, side.x, side.y), 30);
        CHECK(p.menu.arrows() == side.arrow, "%g,%g: %x", side.x, side.y, p.menu.arrows());
        CHECK(p.out.stick[1][0] == 0 && p.out.stick[1][1] == 0);
    }
    p.hold(input(), 10);
    p.on_screen = false; // in a VR game the stick stays the game's
    p.hold(input(AVR_BUTTON_MENU, 0, 0, 1, 0), 30);
    CHECK(!p.menu.arrows() && p.out.stick[1][0] == 1);
}

static void panel()
{
    Pad p;
    p.hold(input(STICKS, 1, 1), 100);
    CHECK(p.open);
    p.hold(input(STICKS, 1, 1), 500);
    CHECK(p.open, "holding does not close it again");
    p.hold(input(), 10);
    p.hold(input(STICKS, 1, 1), 10);
    CHECK(!p.open);
    p.hold(input(), 10);
    p.open = true;
    p.hold(input(AVR_BUTTON_MENU), 50);
    p.hold(input(), 10);
    CHECK(!p.open && !p.menu.tapped(p.now), "a tap of menu closes the panel");
}

// The clicks that may be the panel shortcut do not reach the game at once; a lone click does.
static void clicks()
{
    Pad p;
    p.hold(input(AVR_BUTTON_STICK_LEFT), 10);
    CHECK(p.out.buttons & AVR_BUTTON_STICK_LEFT, "a lone click does not wait");
    p.hold(input(), 10);
    p.hold(input(AVR_BUTTON_STICK_LEFT, 1, 1), 100);
    CHECK(!(p.out.buttons & AVR_BUTTON_STICK_LEFT) && p.out.trigger[0] == 1, "waits, triggers do not");
    p.hold(input(AVR_BUTTON_STICK_LEFT, 1, 1), 100);
    CHECK(p.out.buttons & AVR_BUTTON_STICK_LEFT, "no shortcut came: it was a click");
    p.hold(input(), 10);
    p.hold(input(AVR_BUTTON_STICK_RIGHT, 1, 1), 50);
    p.hold(input(0, 1, 1), 10);
    CHECK(p.out.buttons & AVR_BUTTON_STICK_RIGHT, "a quick click is not lost");
    p.hold(input(0, 1, 1), TAP_US / MS);
    CHECK(!(p.out.buttons & AVR_BUTTON_STICK_RIGHT));
}

static void blocked_and_clear()
{
    Pad p;
    p.blocked = true;
    p.hold(input(AVR_BUTTON_MENU | AVR_BUTTON_A), 100);
    CHECK(!p.menu.touchpad(), "nothing starts while everything has to be let go");
    p = Pad{};
    p.hold(input(AVR_BUTTON_MENU), HOLD_US / MS + 100);
    CHECK(p.menu.holding());
    p.menu.clear();
    CHECK(!p.menu.holding() && !p.menu.create() && !p.menu.touchpad() && !p.menu.ps() && !p.menu.arrows());
}

int main()
{
    static const struct { const char *name; void (*test)(); } cases[] = {
        {"short press = Options", tap},
        {"long press holds Options", long_hold},
        {"menu with another control", pairs},
        {"what was pressed before menu", there_before_menu},
        {"stick as the D-pad", stick_arrows},
        {"panel shortcut", panel},
        {"clicks that may be the shortcut", clicks},
        {"blocked and cleared", blocked_and_clear},
    };
    for (const auto &c : cases)
        run_case(c.name, c.test);
    return finish("menu");
}
