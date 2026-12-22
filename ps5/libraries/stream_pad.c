/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The headset controllers in the role of the two Sense.
 *
 *   left hand                         right hand
 *   X -> square     Y -> triangle     A -> cross   B -> circle
 *   grip -> L1      trigger -> L2     grip -> R1   trigger -> R2
 *   stick -> L3                       stick -> R3
 *   menu, short press -> Options      menu, held 0.6 s -> Create
 *   AVR_BUTTON_CREATE and AVR_BUTTON_OPTIONS, the app's shortcuts, last as long as they are held
 *
 * The PS button belongs to the system: there is no way to press it from inside the game. */
#include "stream.h"

enum {
    PAD_CREATE = 0x1,
    PAD_L3 = 0x2,
    PAD_R3 = 0x4,
    PAD_OPTIONS = 0x8,
    PAD_L2 = 0x100,
    PAD_R2 = 0x200,
    PAD_L1 = 0x400,
    PAD_R1 = 0x800,
    PAD_TRIANGLE = 0x1000,
    PAD_CIRCLE = 0x2000,
    PAD_CROSS = 0x4000,
    PAD_SQUARE = 0x8000,
};

static const struct {
    uint32_t from;
    uint32_t to;
    int hand;
} g_map[] = {
    {AVR_BUTTON_X, PAD_SQUARE, 0},        {AVR_BUTTON_Y, PAD_TRIANGLE, 0},
    {AVR_BUTTON_STICK_LEFT, PAD_L3, 0},   {AVR_BUTTON_TRIGGER_LEFT, PAD_L2, 0},
    {AVR_BUTTON_A, PAD_CROSS, 1},         {AVR_BUTTON_B, PAD_CIRCLE, 1},
    {AVR_BUTTON_STICK_RIGHT, PAD_R3, 1},  {AVR_BUTTON_TRIGGER_RIGHT, PAD_R2, 1},
};

#define ALIVE_US 1000000u
#define HOLD_US 600000u
#define TAP_US 100000u

/* Written by the network thread, read by the game's: see stream_publish. */
typedef struct {
    stream_hand hand[2];
    int valid[2];
} pad_sample;
_Static_assert(sizeof(pad_sample) % 4 == 0, "pad_sample");
static stream_pass g_pass;
static uint32_t g_copies[STREAM_COPIES(pad_sample)];
static uint64_t g_received, g_menu_since, g_tap_until;
static int g_pressed_grip[2], g_pressed_trigger[2];

/* Pressed at 60% and released at 40%, so that it does not flicker halfway. */
static int press(int *held, float value)
{
    if (value > 0.6f)
        *held = 1;
    else if (value < 0.4f)
        *held = 0;
    return *held;
}

static uint8_t axis(float value) /* -1 to 1 -> 0 to 255, with 128 in the middle */
{
    float at = 128.0f + value * 127.5f;
    if (at != at)
        return 128;
    return at <= 0.0f ? 0 : at >= 255.0f ? 255 : (uint8_t)at;
}

static uint8_t level(float value)
{
    return !(value > 0.0f) ? 0 : value >= 1.0f ? 255 : (uint8_t)(value * 255.0f + 0.5f);
}

static int usable(const float *values, int count)
{
    for (int i = 0; i < count; i++)
        if (!(values[i] > -1000.0f && values[i] < 1000.0f)) /* refuses NaN too */
            return 0;
    return 1;
}

/* A vector of the room seen from the axes of the controller. */
static void to_body(const float q[4], const float v[3], float out[3])
{
    float x = -q[0], y = -q[1], z = -q[2], w = q[3];
    float t[3] = {2 * (y * v[2] - z * v[1]), 2 * (z * v[0] - x * v[2]), 2 * (x * v[1] - y * v[0])};
    out[0] = v[0] + w * t[0] + y * t[2] - z * t[1];
    out[1] = v[1] + w * t[1] + z * t[0] - x * t[2];
    out[2] = v[2] + w * t[2] + x * t[1] - y * t[0];
}

void pad_receive(const avr_state *state, uint64_t now)
{
    static const float gravity[3] = {0.0f, 1.0f, 0.0f};
    pad_sample next;
    for (int hand = 0; hand < 2; hand++) {
        stream_hand *out = &next.hand[hand];
        memset(out, 0, sizeof(*out));
        for (size_t i = 0; i < sizeof(g_map) / sizeof(*g_map); i++) {
            if (g_map[i].hand != hand)
                continue;
            if (state->buttons & g_map[i].from)
                out->buttons |= g_map[i].to;
            if (state->touched & g_map[i].from)
                out->touched |= g_map[i].to;
        }
        if (press(&g_pressed_trigger[hand], state->trigger[hand]))
            out->buttons |= hand ? PAD_R2 : PAD_L2;
        if (press(&g_pressed_grip[hand], state->grip[hand]))
            out->buttons |= hand ? PAD_R1 : PAD_L1;
        if (state->grip[hand] > 0.05f)
            out->touched |= hand ? PAD_R1 : PAD_L1;
        out->touched |= out->buttons;
        float x = state->stick[hand][0], y = state->stick[hand][1];
        if (usable(state->stick[hand], 2))
            stream_dead_zone(&x, &y, CONFIG->stick_dead);
        out->stick[0] = axis(x);
        out->stick[1] = axis(-y); /* on the PS5, down is positive */
        out->trigger = level(state->trigger[hand]);
        out->grip = level(state->grip[hand]);
        const avr_pose *pose = &state->hand[hand];
        next.valid[hand] = (pose->flags & AVR_POSE_VALID) && usable(pose->orientation, 4) &&
                           usable(pose->angular_velocity, 3);
        if (!next.valid[hand])
            continue;
        for (int i = 0; i < 4; i++)
            out->orientation[i] = pose->orientation[i];
        to_body(pose->orientation, gravity, out->acceleration);
        to_body(pose->orientation, pose->angular_velocity, out->angular_velocity);
    }

    if (state->buttons & AVR_BUTTON_MENU) {
        if (!g_menu_since)
            g_menu_since = now;
        if (now - g_menu_since >= HOLD_US)
            next.hand[0].buttons |= PAD_CREATE;
    } else if (g_menu_since) {
        if (now - g_menu_since < HOLD_US)
            g_tap_until = now + TAP_US;
        g_menu_since = 0;
    }
    if (now < g_tap_until || state->buttons & AVR_BUTTON_OPTIONS)
        next.hand[1].buttons |= PAD_OPTIONS;
    if (state->buttons & AVR_BUTTON_CREATE)
        next.hand[0].buttons |= PAD_CREATE;

    stream_publish(&g_pass.fresh, g_copies, &next, sizeof(next));
    __atomic_store_n(&g_received, now, __ATOMIC_RELEASE);
}

void pad_direct(const avr_pad *pad)
{
    (void)pad;
}

void pad_forget(void)
{
    g_menu_since = g_tap_until = 0;
    __atomic_store_n(&g_received, 0, __ATOMIC_RELEASE);
}

int pad_hand(int hand, stream_hand *out)
{
    uint64_t received = __atomic_load_n(&g_received, __ATOMIC_ACQUIRE);
    pad_sample sample;
    if (!CONFIG->hands || !received || vr_time_us() - received > ALIVE_US ||
        !stream_take(&g_pass, g_copies, &sample, sizeof(sample)) || !sample.valid[hand])
        return 0;
    *out = sample.hand[hand];
    return 1;
}
