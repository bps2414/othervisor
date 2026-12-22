/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Looks for a new version, and installs it when someone asks: on the page or on the headset. */
#pragma once

#include <stddef.h>

void update_start(void);          /* its thread: looks for a version now and then */
void update_ask(const char *what); /* "check", "app" = only fetch the app of this version, "" = install */
size_t update_json(char *out, size_t size);
size_t update_lines(char *out, size_t size); /* the same for the headset, as "key=value" lines */
const char *update_app(void);     /* the file of the app for the headset, or 0 when it is not here */

/* In service.c. */
int service_leaving(void);
int service_game_open(void);
