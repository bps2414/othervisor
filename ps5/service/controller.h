/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A DualSense that only exists for the PS5 system: it works in the menus and in any game. */
#pragma once

#include <stdint.h>

enum {
    CONTROL_CREATE = 1 << 0,
    CONTROL_L3 = 1 << 1,
    CONTROL_R3 = 1 << 2,
    CONTROL_OPTIONS = 1 << 3,
    CONTROL_UP = 1 << 4,
    CONTROL_RIGHT = 1 << 5,
    CONTROL_DOWN = 1 << 6,
    CONTROL_LEFT = 1 << 7,
    CONTROL_L2 = 1 << 8,
    CONTROL_R2 = 1 << 9,
    CONTROL_L1 = 1 << 10,
    CONTROL_R1 = 1 << 11,
    CONTROL_TRIANGLE = 1 << 12,
    CONTROL_CIRCLE = 1 << 13,
    CONTROL_CROSS = 1 << 14,
    CONTROL_SQUARE = 1 << 15,
    CONTROL_PS = 1 << 16,
    CONTROL_TOUCHPAD = 1 << 20,
};

typedef struct {
    uint32_t buttons;
    uint8_t stick[4]; /* x and y of the left one, then of the right one; 128 = at rest, 0 = left and up */
    uint8_t trigger[2];
} control_state;

#define CONTROL_WAIT 1 /* not yet: ask again in a moment */
/* Once, when the service starts: removes the ones nobody owns and the one of a run that died. 0 = done. */
int control_clean(void (*log)(const char *line));
/* 1 = "Who is using this controller?" is on the screen. */
int control_asking(void);
/* Takes up to 6 s. 0 = ready; negative = failed, with the reason in the log. Never leaves a second one behind:
 * while the number of the first is unknown, it keeps looking for it. */
int control_open(void (*log)(const char *line));
/* Call it often: gives the device to the profile now in use. Negative = the system refused; close it and open
 * another. */
int control_follow(void);
/* 0 = the system accepted it. */
int control_send(const control_state *state);
/* Turns off the other controllers of the user, so that games read this one. The PS button turns them back on. */
void control_alone(void);
void control_close(void);
