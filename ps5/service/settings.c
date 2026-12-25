/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "settings.h"

#include "../libraries/stream_api.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

#ifndef FOLDER
#define FOLDER "/data/othervisor"
#endif
#define CONFIG_FILE FOLDER "/config.ini"
#define LIMIT 16384
#define CENTER 40

/* Resolution, bitrate and memory change together: 4K without the extra memory only fits one encoder
 * input and drops to 35 frames. All of them back off when the network cannot take the rate. */
static const struct {
    const char *name, *before; /* before = what older versions call it */
    int width, height, kbits, memory, adaptive;
} g_levels[] = {
    {"economy", "economia", 1920, 1080, 15000, 0, 1},
    {"recommended", "recomendado", 2560, 1440, 30000, 0, 1},
    {"maximum", "maxima", 3840, 2160, 80000, STREAM_4K_MEMORY, 1},
};
#define LEVELS (sizeof(g_levels) / sizeof(*g_levels))
#define SCREEN_KBITS(i) (g_levels[i].kbits < 30000 ? g_levels[i].kbits : 30000)

static size_t key_length(const char *line, size_t length, size_t *start)
{
    size_t at = 0, end;
    while (at < length && isspace((unsigned char)line[at]))
        at++;
    *start = at;
    for (end = at; end < length && line[end] != '='; end++)
        if (line[end] == ';' || line[end] == '#')
            return 0;
    if (end == length)
        return 0;
    while (end > at && isspace((unsigned char)line[end - 1]))
        end--;
    return end - at;
}

static int same_key(const char *line, size_t length, const char *key, size_t key_size)
{
    size_t start, size = key_length(line, length, &start);
    return size && size == key_size && !strncasecmp(line + start, key, size);
}

static size_t line_length(const char *at)
{
    return strcspn(at, "\n");
}

/* Copies a file with the new names of the keys and values; comments stay. Returns the size, 0 when it does
 * not fit. */
static size_t rename_keys(const char *from, char *out, size_t size)
{
    size_t used = 0;
    for (const char *at = from; *at;) {
        size_t length = line_length(at), start, key = key_length(at, length, &start);
        size_t value = 0, value_size = 0;
        const char *new_key = key ? stream_config_new_name(at + start, key, 0) : 0, *new_value = 0;
        if (key) {
            value = strcspn(at, "=") + 1;
            while (value < length && isspace((unsigned char)at[value]))
                value++;
            while (value + value_size < length && !strchr(";# \t\r", at[value + value_size]))
                value_size++;
            new_value = stream_config_new_name(at + value, value_size, 1);
        }
        if (length >= size - used)
            return 0;
        int wrote = !key ? snprintf(out + used, size - used, "%.*s\n", (int)length, at)
                         : snprintf(out + used, size - used, "%.*s=%.*s%.*s\n",
                                    new_key ? (int)strlen(new_key) : (int)key, new_key ? new_key : at + start,
                                    new_value ? (int)strlen(new_value) : (int)value_size,
                                    new_value ? new_value : at + value,
                                    (int)(length - value - value_size), at + value + value_size);
        if (wrote < 0 || (size_t)wrote >= size - used)
            return 0;
        used += (size_t)wrote;
        at += length + (at[length] == '\n');
    }
    return used;
}

static void update_names_locked(const char *path)
{
    static char old[LIMIT], renamed[LIMIT];
    if (read_file(path, old, sizeof(old)) <= 0 || strlen(old) >= sizeof(old) - 1)
        return;
    size_t size = rename_keys(old, renamed, sizeof(renamed));
    if (size && strcmp(old, renamed))
        write_file(path, renamed, size);
}

void settings_update_names(const char *path)
{
    pthread_mutex_lock(&g_lock);
    update_names_locked(path);
    pthread_mutex_unlock(&g_lock);
}

static int merge_locked(const char *changes)
{
    static char renamed[LIMIT];
    if (*changes && !rename_keys(changes, renamed, sizeof(renamed)))
        return -1;
    if (*changes)
        changes = renamed;
    update_names_locked(CONFIG_FILE);
    static char old[LIMIT], merged[LIMIT];
    size_t used = 0;
    read_file(CONFIG_FILE, old, sizeof(old));
    if (strlen(old) >= sizeof(old) - 1)
        return -1; /* cut short: writing it back would lose the rest */
    /* Old lines, minus the keys that change. */
    for (const char *at = old; *at;) {
        size_t length = line_length(at);
        int replaced = 0;
        for (const char *change = changes; *change && !replaced;) {
            size_t size = line_length(change), start, key = key_length(change, size, &start);
            replaced = key && same_key(at, length, change + start, key);
            change += size + (change[size] == '\n');
        }
        if (!replaced && length) {
            if (used + length + 1 > sizeof(merged))
                return -1;
            memcpy(merged + used, at, length);
            used += length;
            merged[used++] = '\n';
        }
        at += length + (at[length] == '\n');
    }
    for (const char *change = changes; *change;) {
        size_t size = line_length(change), start;
        if (key_length(change, size, &start)) {
            if (used + size + 1 > sizeof(merged))
                return -1;
            memcpy(merged + used, change, size);
            used += size;
            merged[used++] = '\n';
        }
        change += size + (change[size] == '\n');
    }
    return write_file(CONFIG_FILE, merged, used);
}

int settings_merge(const char *changes)
{
    pthread_mutex_lock(&g_lock);
    int result = merge_locked(changes);
    pthread_mutex_unlock(&g_lock);
    return result;
}

static int set_level_locked(const char *name)
{
    char text[320];
    for (size_t i = 0; i < LEVELS; i++) {
        if (strcmp(name, g_levels[i].name) && strcmp(name, g_levels[i].before))
            continue;
        snprintf(text, sizeof(text),
                 "quality=1\nwidth=%d\nheight=%d\nbitrate=%d\nextra_memory=%d\ncenter=%d\n"
                 "codec=h265\nconversion=gpu\nfps=60\nadaptive=%d\nscreen_height=%d\nscreen_bitrate=%d\n",
                 g_levels[i].width, g_levels[i].height, g_levels[i].kbits, g_levels[i].memory, CENTER,
                 g_levels[i].adaptive, g_levels[i].height, SCREEN_KBITS(i));
        return merge_locked(text);
    }
    return -1;
}

int settings_set_level(const char *name)
{
    pthread_mutex_lock(&g_lock);
    int result = set_level_locked(name);
    pthread_mutex_unlock(&g_lock);
    return result;
}

/* 0 = there is no config.ini. */
static int load_locked(stream_config *config)
{
    static char text[LIMIT];
    stream_config_defaults(config);
    long size = read_file(CONFIG_FILE, text, sizeof(text));
    if (size > 0)
        stream_config_text(config, text, (size_t)size);
    stream_config_finish(config);
    return size >= 0;
}

static const char *level_of(const stream_config *c)
{
    for (size_t i = 0; i < LEVELS; i++)
        /* The network test may have lowered the bitrate: it is still the same level. */
        if (c->quality && c->width == g_levels[i].width && c->height == g_levels[i].height &&
            c->screen_height == g_levels[i].height && c->bitrate <= g_levels[i].kbits &&
            c->center == CENTER && c->gpu && c->fps == 60) /* older files have H.264 and a fixed rate */
            return g_levels[i].name;
    return "custom";
}

const char *settings_level(void)
{
    stream_config config;
    pthread_mutex_lock(&g_lock);
    const char *level = load_locked(&config) ? level_of(&config) : "";
    pthread_mutex_unlock(&g_lock);
    return level;
}

int settings_first_time(void)
{
    pthread_mutex_lock(&g_lock);
    int wrote = 0;
    if (access(CONFIG_FILE, F_OK))
        wrote = !merge_locked("video=1\nhead=1\ncontrollers=1\naudio=both\napp=1\n") &&
                !set_level_locked("recommended");
    pthread_mutex_unlock(&g_lock);
    return wrote;
}

size_t settings_summary(char *out, size_t size)
{
    stream_config c;
    pthread_mutex_lock(&g_lock);
    int exists = load_locked(&c);
    pthread_mutex_unlock(&g_lock);
    int wrote = snprintf(out, size, "level=%s\nvideo=%d\nwidth=%d\nheight=%d\nbitrate=%d\n"
                         "screen_height=%d\nscreen_bitrate=%d\naudio=%s\n", exists ? level_of(&c) : "", c.video,
                         c.width, c.height, c.bitrate, c.screen_height, c.screen_bitrate,
                         c.sound == SOUND_BOTH ? "both" : c.sound == SOUND_HEADSET ? "headset" : "tv");
    return wrote > 0 && (size_t)wrote < size ? (size_t)wrote : 0;
}
