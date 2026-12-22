/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The whole PS5 screen on the headset, with its controllers standing in for a DualSense, whenever no game
 * is in VR. */
#pragma once

#include "../../protocol/stream_proto.h"

#include <stddef.h>

int screen_start(void); /* once, when the service starts */
void screen_stop(void);
/* Messages that arrive at the port of the service; address in network order. */
void screen_game(const avr_game *game);
void screen_hub(const avr_hub *hub);
void screen_probe(const avr_ask_probe *ask, uint32_t address, int socket);
/* The page is open on the PS5 itself: it gets out of the way when the headset connects. */
void screen_page_open(void);
void screen_reload(void); /* config.ini changed */
int screen_vr(void); /* 1 = a game is drawing for the headset right now */
/* {"on":..,"connected":..,"capture":..} */
size_t screen_status(char *out, size_t size);
