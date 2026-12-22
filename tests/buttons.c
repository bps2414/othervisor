/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The headset's controllers in the role of the two Sense controllers. */
#include "stream.h"

#include "case.h"

extern uint64_t host_skew;
stream_api *g_api;
static stream_config g_config;
static stream_api g_table = {.config = &g_config, .title = "TEST"};

enum { CREATE = 0x1, OPTIONS = 0x8, L2 = 0x100, R2 = 0x200, L1 = 0x400, R1 = 0x800 };
#define MS 1000u

static avr_state resting(void)
{
    avr_state s = {0};
    s.head = s.hand[0] = s.hand[1] = (avr_pose){{0, 1, 0}, {0, 0, 0, 1}, {0}, {0}, 3};
    return s;
}

static stream_hand hand_of(int hand)
{
    stream_hand out;
    memset(&out, 0xEE, sizeof(out));
    CHECK(pad_hand(hand, &out) == 1);
    return out;
}

static uint32_t pressed(void) /* of both hands */
{
    return hand_of(0).buttons | hand_of(1).buttons;
}

/* A sample received at when, with the console's clock there. */
static void receive_at(const avr_state *s, uint64_t when)
{
    host_skew += when - vr_time_us();
    pad_receive(s, when);
}

/* Menu held for hold ms, with a sample every 10 ms. */
static uint32_t menu(uint64_t start, uint32_t hold, uint32_t *after)
{
    avr_state s = resting();
    uint32_t during = 0;
    s.buttons = AVR_BUTTON_MENU;
    for (uint32_t ms = 0; ms < hold; ms += 10) {
        receive_at(&s, start + ms * MS);
        during |= pressed();
    }
    s.buttons = 0;
    receive_at(&s, start + hold * MS);
    *after = pressed();
    return during;
}

/* ---- cases ---- */

static void mapping(void)
{
    static const struct { uint32_t from; int hand; uint32_t to; } map[] = {
        {AVR_BUTTON_A, 1, 0x4000}, {AVR_BUTTON_B, 1, 0x2000}, {AVR_BUTTON_X, 0, 0x8000},
        {AVR_BUTTON_Y, 0, 0x1000}, {AVR_BUTTON_STICK_LEFT, 0, 0x2},
        {AVR_BUTTON_STICK_RIGHT, 1, 0x4}};
    for (size_t i = 0; i < sizeof(map) / sizeof(*map); i++) {
        avr_state s = resting();
        s.buttons = map[i].from;
        pad_receive(&s, vr_time_us());
        stream_hand hand = hand_of(map[i].hand), other = hand_of(!map[i].hand);
        CHECK(hand.buttons == map[i].to && hand.touched == map[i].to, "%x %x", hand.buttons, hand.touched);
        CHECK(!other.buttons && !other.touched, "%x %x", other.buttons, other.touched);
        s.buttons = 0, s.touched = map[i].from; /* only touched */
        pad_receive(&s, vr_time_us());
        hand = hand_of(map[i].hand);
        CHECK(!hand.buttons && hand.touched == map[i].to, "%x %x", hand.buttons, hand.touched);
    }
    avr_state s = resting();
    s.touched = AVR_BUTTON_TRIGGER_LEFT | AVR_BUTTON_TRIGGER_RIGHT;
    pad_receive(&s, vr_time_us());
    CHECK(hand_of(0).touched == L2 && hand_of(1).touched == R2 && !pressed());
    s.touched = 0;
    s.buttons = 0xFFFFF800; /* bits the protocol does not have */
    pad_receive(&s, vr_time_us());
    CHECK(!pressed(), "%x", pressed());
}

/* Options and Create from the app's shortcuts: held for as long as the person holds them. */
static void held_shortcuts(void)
{
    uint64_t now = vr_time_us();
    avr_state s = resting();
    s.buttons = AVR_BUTTON_OPTIONS;
    for (uint32_t ms = 0; ms <= 3000; ms += 100) {
        receive_at(&s, now + ms * MS);
        CHECK(hand_of(1).buttons == OPTIONS && !hand_of(0).buttons, "%x at %u ms", pressed(), ms);
    }
    s.buttons = AVR_BUTTON_CREATE;
    receive_at(&s, now + 3010 * MS);
    CHECK(hand_of(0).buttons == CREATE && !hand_of(1).buttons, "%x", pressed());
    s.buttons = 0;
    receive_at(&s, now + 3020 * MS);
    CHECK(!pressed(), "%x after letting go", pressed());
}

static void short_menu(void)
{
    uint64_t now = vr_time_us();
    uint32_t after, during = menu(now, 100, &after);
    CHECK(!during, "pressed %x before letting go", during);
    CHECK(after == OPTIONS, "%x", after);
    avr_state s = resting();
    receive_at(&s, now + 190 * MS);
    CHECK(pressed() == OPTIONS, "the tap was too short");
    receive_at(&s, now + 210 * MS);
    CHECK(!pressed(), "%x stuck", pressed());
}

static void long_menu(void)
{
    uint64_t now = vr_time_us();
    uint32_t after;
    avr_state s = resting();
    s.buttons = AVR_BUTTON_MENU;
    receive_at(&s, now);
    receive_at(&s, now + 599 * MS);
    CHECK(!pressed(), "%x too early", pressed());
    receive_at(&s, now + 600 * MS);
    CHECK(pressed() == CREATE, "%x", pressed());
    receive_at(&s, now + 3000 * MS);
    CHECK(pressed() == CREATE, "%x", pressed());
    s.buttons = 0;
    receive_at(&s, now + 3010 * MS);
    CHECK(!pressed(), "%x after letting go", pressed());
    CHECK(menu(now + 4000 * MS, 590, &after) == 0 && after == OPTIONS, "%x", after);
    CHECK(menu(now + 5000 * MS, 700, &after) == CREATE && !after, "%x", after);
}

/* The headset goes away with menu held; on the way back, the time away does not count as holding. */
static void menu_across_sessions(void)
{
    uint64_t now = vr_time_us();
    avr_state s = resting();
    s.buttons = AVR_BUTTON_MENU;
    receive_at(&s, now);
    pad_forget();
    receive_at(&s, now + 10000 * MS); /* another session, menu just pressed */
    CHECK(!pressed(), "%x at the first instant", pressed());
}

static void press_and_release(void)
{
    static const struct { float value; int held; } steps[] = {
        {0, 0}, {0.5f, 0}, {0.6f, 0}, {0.61f, 1}, {0.5f, 1}, {0.4f, 1}, {0.39f, 0}, {0.59f, 0},
        {1, 1}, {0, 0}, {50, 1}, {-50, 0}, {INFINITY, 1}, {-INFINITY, 0}};
    for (int hand = 0; hand < 2; hand++)
        for (size_t i = 0; i < sizeof(steps) / sizeof(*steps); i++) {
            avr_state s = resting();
            s.trigger[hand] = s.grip[hand] = steps[i].value;
            pad_receive(&s, vr_time_us());
            uint32_t wanted = !steps[i].held ? 0 : hand ? R2 | R1 : L2 | L1;
            CHECK(hand_of(hand).buttons == wanted, "step %zu, %g: %x", i, (double)steps[i].value,
                  hand_of(hand).buttons);
            CHECK(!hand_of(!hand).buttons);
        }
    avr_state s = resting();
    s.grip[0] = 0.2f; /* resting on the grip, not pressing */
    pad_receive(&s, vr_time_us());
    CHECK(hand_of(0).touched == L1 && !hand_of(0).buttons);
}

static void analog_limits(void)
{
    static const struct { float value; int stick, level; } cases[] = {
        {0, 128, 0}, {1, 255, 255}, {-1, 0, 0}, {2, 255, 255}, {-2, 0, 0}, {1e30f, 255, 255},
        {-1e30f, 0, 0}, {INFINITY, 255, 255}, {-INFINITY, 0, 0}, {0.5f, 191, 128}, {-0.5f, 64, 0}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++)
        for (int hand = 0; hand < 2; hand++) {
            avr_state s = resting();
            s.stick[hand][0] = cases[i].value;
            s.stick[hand][1] = -cases[i].value; /* on the PS5, down is positive */
            s.trigger[hand] = s.grip[hand] = cases[i].value;
            pad_receive(&s, vr_time_us());
            stream_hand out = hand_of(hand), other = hand_of(!hand);
            CHECK(abs(out.stick[0] - cases[i].stick) <= 1 && abs(out.stick[1] - cases[i].stick) <= 1,
                  "%g -> %u %u", (double)cases[i].value, out.stick[0], out.stick[1]);
            CHECK(out.trigger == cases[i].level && out.grip == cases[i].level, "%g -> %u %u",
                  (double)cases[i].value, out.trigger, out.grip);
            CHECK(other.stick[0] == 128 && other.stick[1] == 128 && !other.trigger && !other.grip);
        }
}

/* A worn stick that rests off the middle says nothing; pushed, it still goes all the way. */
static void drift(void)
{
    static const struct { float value; int stick; } cases[] = {
        {0, 128}, {0.14f, 128}, {-0.14f, 128}, {0.16f, 129}, {0.575f, 191}, {1, 255}, {-1, 0}};
    g_config.stick_dead = 15;
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        avr_state s = resting();
        s.stick[0][0] = cases[i].value;
        pad_receive(&s, vr_time_us());
        stream_hand out = hand_of(0);
        CHECK(abs(out.stick[0] - cases[i].stick) <= 1 && out.stick[1] == 128, "%g -> %u %u",
              (double)cases[i].value, out.stick[0], out.stick[1]);
    }
    g_config.stick_dead = 0;
}

/* Input that makes no sense leaves the controller still: no stick in a corner, no undefined sum. */
static void nan_sticks(void)
{
    avr_state s = resting();
    s.stick[0][0] = s.stick[0][1] = s.stick[1][0] = s.stick[1][1] = NAN;
    pad_receive(&s, vr_time_us());
    for (int hand = 0; hand < 2; hand++) {
        stream_hand out = hand_of(hand);
        CHECK(out.stick[0] == 128 && out.stick[1] == 128, "%u %u", out.stick[0], out.stick[1]);
    }
}

static void nan_triggers(void)
{
    avr_state s = resting();
    s.trigger[0] = s.trigger[1] = s.grip[0] = s.grip[1] = NAN;
    pad_receive(&s, vr_time_us());
    CHECK(!pressed() && !hand_of(0).trigger && !hand_of(1).grip);
}

/* pose_receive refuses the whole sample; the motion sensor must not hand NaN to the game. */
static void nan_pose(void)
{
    avr_state s = resting();
    s.hand[0].orientation[1] = NAN;
    s.hand[1].angular_velocity[2] = INFINITY;
    pose_receive(&s, vr_time_us());
    pad_receive(&s, vr_time_us());
    for (int hand = 0; hand < 2; hand++) {
        stream_hand out;
        if (!pad_hand(hand, &out))
            continue; /* refusing is fine too */
        for (int i = 0; i < 4; i++)
            CHECK(isfinite(out.orientation[i]), "hand %d: orientation", hand);
        for (int i = 0; i < 3; i++)
            CHECK(isfinite(out.acceleration[i]) && isfinite(out.angular_velocity[i]),
                  "hand %d: motion", hand);
    }
}

static void motion(void)
{
    avr_state s = resting();
    pad_receive(&s, vr_time_us());
    stream_hand out = hand_of(0);
    NEAR(out.acceleration[1], 1, 1e-6); /* still and lying flat: 1 g upwards */
    /* right hand with the tip up (90 degrees in X): gravity goes to the controller's -Z */
    s.hand[1].orientation[0] = (float)M_SQRT1_2, s.hand[1].orientation[3] = (float)M_SQRT1_2;
    s.hand[1].angular_velocity[1] = 2; /* turns around the room's vertical axis */
    pad_receive(&s, vr_time_us());
    out = hand_of(1);
    NEAR(out.acceleration[0], 0, 1e-6);
    NEAR(out.acceleration[1], 0, 1e-6);
    NEAR(out.acceleration[2], -1, 1e-6);
    NEAR(out.angular_velocity[1], 0, 1e-6);
    NEAR(out.angular_velocity[2], -2, 1e-6);
}

static void old_or_lost(void)
{
    stream_hand out;
    avr_state s = resting();
    CHECK(!pad_hand(0, &out) && !pad_hand(1, &out));
    s.hand[0].flags = 0;
    pad_receive(&s, vr_time_us());
    CHECK(!pad_hand(0, &out) && pad_hand(1, &out));
    host_skew += 900 * MS;
    CHECK(pad_hand(1, &out));
    host_skew += 200 * MS;
    CHECK(!pad_hand(1, &out), "the last button of 1.1 s ago still counts");
    pad_receive(&s, vr_time_us());
    CHECK(pad_hand(1, &out));
    g_config.hands = 0;
    CHECK(!pad_hand(1, &out));
    g_config.hands = 1;
    pad_forget();
    CHECK(!pad_hand(1, &out));
}

int main(void)
{
    static const struct { const char *name; void (*test)(void); } cases[] = {
        {"each button in the right place", mapping},
        {"held Options and Create", held_shortcuts},
        {"short menu = Options", short_menu},
        {"long menu = Create", long_menu},
        {"menu held across the reconnection", menu_across_sessions},
        {"triggers and grips, press and release", press_and_release},
        {"sticks at the limits and beyond", analog_limits},
        {"a stick that drifts", drift},
        {"NaN in the sticks", nan_sticks},
        {"NaN in the triggers", nan_triggers},
        {"NaN in the hand pose", nan_pose},
        {"gravity and turn in the controller's axes", motion},
        {"old or lost controller", old_or_lost},
    };
    stream_config_defaults(&g_config);
    g_config.stick_dead = 0;
    g_config.hands = 1;
    g_api = &g_table;
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++)
        run_case(cases[i].name, cases[i].test);
    return finish("buttons");
}
