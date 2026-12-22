/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Quality levels and small changes to config.ini, for the web page and the headset app. */
#pragma once

#include <stddef.h>

/* Lives in service.c: the whole file at once, so nobody reads half of it. */
int write_file(const char *path, const void *data, size_t size);
long read_file(const char *path, char *out, size_t size);

/* Rewrites a settings file that still has the old names of the keys. A missing file is fine. */
void settings_update_names(const char *path);
/* Applies "key=value" lines on top of config.ini; other lines and comments stay. 0 = saved. */
int settings_merge(const char *changes);
/* 0 = saved; -1 = no such level or not saved. */
int settings_set_level(const char *name);
/* The level config.ini matches, "custom", or "" without a config.ini. */
const char *settings_level(void);
/* With no config.ini yet, writes the recommended one with streaming on. 1 = wrote it. */
int settings_first_time(void);
/* "key=value" lines with the values in use. */
size_t settings_summary(char *out, size_t size);
