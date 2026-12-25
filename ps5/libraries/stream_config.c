/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * config.ini: "key=value" per line, ; or # starts a comment, [sections] are ignored.
 * The profile of a game (profiles/<title>.ini) uses the same keys and goes on top. */
#include "stream_api.h"

typedef struct {
    const char *text;
    int value;
} word;

static const word g_words[] = {
    {"yes", 1}, {"no", 0}, {"tv", SOUND_TV}, {"headset", SOUND_HEADSET}, {"both", SOUND_BOTH},
    {"cpu", 0}, {"gpu", 1}, {"h264", CODEC_H264}, {"h265", CODEC_HEVC}, {"hevc", CODEC_HEVC},
    {"always", 0}, {"auto", 1},
};

/* The names config.ini had while the project was in Portuguese: files written then still work. */
static const struct {
    const char *before, *now;
} g_old_keys[] = {
    {"gravar", "record"}, {"cabeca", "head"}, {"controles", "controllers"}, {"qualidade", "quality"},
    {"largura", "width"}, {"altura", "height"}, {"conversao", "conversion"}, {"centro", "center"},
    {"adaptativo", "adaptive"}, {"altura_cm", "height_cm"}, {"angulo_mao", "hand_angle"},
    {"previsao", "prediction"}, {"previsao_ordem", "prediction_order"}, {"pose_exata", "exact_pose"},
    {"gpu_propria", "own_gpu"}, {"lente_gpu", "gpu_lens"}, {"memoria_extra", "extra_memory"},
    {"tela", "screen"}, {"tela_altura", "screen_height"}, {"tela_bitrate", "screen_bitrate"},
    {"ip_oculos", "headset_ip"},
}, g_old_words[] = {
    {"sim", "yes"}, {"nao", "no"}, {"oculos", "headset"}, {"ambos", "both"}, {"sempre", "always"},
};

#define KEY(name, field, low, high) {name, offsetof(stream_config, field), low, high}
static const struct {
    const char *name;
    size_t offset;
    int low, high;
} g_keys[] = {
    KEY("record", record, 0, 1),
    KEY("video", video, 0, 1),
    KEY("head", head, 0, 1),
    KEY("controllers", hands, 0, 1),
    KEY("audio", sound, SOUND_TV, SOUND_BOTH),
    KEY("quality", quality, 0, 1),
    KEY("app", daemon, 0, 1),
    KEY("width", width, 640, 3840),
    KEY("height", height, 360, 2160),
    KEY("fps", fps, 10, 120),
    KEY("bitrate", bitrate, 1000, 200000),
    KEY("conversion", gpu, 0, 1),
    KEY("codec", codec, CODEC_H264, CODEC_HEVC),
    KEY("hz", hz, 0, 120),
    KEY("center", center, 0, 60),
    KEY("adaptive", adaptive, 0, 1),
    KEY("headset", auto_detect, 0, 1),
    KEY("height_cm", height_cm, -100, 200),
    KEY("hand_angle", hand_angle, -90, 90),
    KEY("hand_steady", hand_steady, 0, 100),
    KEY("stick_dead", stick_dead, 0, 60),
    KEY("prediction", prediction, -1, 100),
    KEY("prediction_order", prediction_order, 0, 2),
    KEY("exact_pose", exact_pose, 0, 1),
    KEY("own_gpu", own_gpu, 0, 1),
    KEY("gpu_lens", gpu_lens, 0, 1),
    KEY("tv", tv, 0, 1),
    KEY("tv_info", tv_info, 0, 2),
    KEY("tv_fps", tv_fps, 0, 120),
    KEY("view", view, 0, 2),
    KEY("depth", depth, 8, 10),
    KEY("follow", follow, 0, 1),
    KEY("hand_ahead", hand_ahead, 0, 80),
    KEY("extra_memory", extra_memory, 0, 256),
    KEY("trace", trace, 0, 1),
    KEY("photos", photos, 0, 1),
    KEY("calls", calls, 0, 600),
    KEY("screen", screen, 0, 1),
    KEY("screen_height", screen_height, 720, 2160),
    KEY("screen_bitrate", screen_bitrate, 2000, 100000),
};

static int same(const char *text, size_t length, const char *name)
{
    size_t i = 0;
    for (; i < length && name[i]; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c >= 'A' && c <= 'Z')
            c = (unsigned char)(c + 32);
        if (c != (unsigned char)name[i])
            return 0;
    }
    return i == length && !name[i];
}

const char *stream_config_new_name(const char *text, size_t length, int is_value)
{
    for (size_t i = 0; !is_value && i < sizeof(g_old_keys) / sizeof(*g_old_keys); i++)
        if (same(text, length, g_old_keys[i].before))
            return g_old_keys[i].now;
    for (size_t i = 0; is_value && i < sizeof(g_old_words) / sizeof(*g_old_words); i++)
        if (same(text, length, g_old_words[i].before))
            return g_old_words[i].now;
    return 0;
}

static int number(const char *text, size_t length, int *out)
{
    int negative = length && *text == '-', value = 0;
    size_t i = (size_t)negative;
    if (i == length)
        return 0;
    for (; i < length; i++) {
        if (text[i] < '0' || text[i] > '9' || value > 10000000)
            return 0;
        value = value * 10 + text[i] - '0';
    }
    *out = negative ? -value : value;
    return 1;
}

static uint32_t address(const char *text, size_t length)
{
    uint32_t parts[4] = {0}, count = 0, digits = 0;
    for (size_t i = 0; i < length; i++) {
        if (text[i] == '.') {
            if (!digits || ++count > 3)
                return 0;
            digits = 0;
        } else if (text[i] >= '0' && text[i] <= '9' && digits < 3) {
            parts[count] = parts[count] * 10 + (uint32_t)(text[i] - '0');
            digits++;
        } else {
            return 0;
        }
    }
    if (count != 3 || !digits || (parts[0] | parts[1] | parts[2] | parts[3]) > 255)
        return 0;
    return parts[0] | parts[1] << 8 | parts[2] << 16 | parts[3] << 24;
}

static void set(stream_config *config, const char *name, size_t name_size, const char *value,
                size_t value_size)
{
    int parsed;
    const char *renamed = stream_config_new_name(name, name_size, 0);
    if (renamed)
        for (name = renamed, name_size = 0; name[name_size];)
            name_size++;
    renamed = stream_config_new_name(value, value_size, 1);
    if (renamed)
        for (value = renamed, value_size = 0; value[value_size];)
            value_size++;
    if (same(name, name_size, "headset_ip")) {
        config->headset = address(value, value_size);
        return;
    }
    int known = number(value, value_size, &parsed);
    for (size_t i = 0; !known && i < sizeof(g_words) / sizeof(*g_words); i++)
        if (same(value, value_size, g_words[i].text)) {
            parsed = g_words[i].value;
            known = 1;
        }
    for (size_t i = 0; known && i < sizeof(g_keys) / sizeof(*g_keys); i++)
        if (same(name, name_size, g_keys[i].name)) {
            if (parsed < g_keys[i].low)
                parsed = g_keys[i].low;
            if (parsed > g_keys[i].high)
                parsed = g_keys[i].high;
            *(int *)((char *)config + g_keys[i].offset) = parsed;
        }
}

void stream_config_defaults(stream_config *config)
{
    *config = (stream_config){
        .width = 2560, .height = 1440, .fps = 60, .bitrate = 30000, .gpu = 1, .codec = CODEC_H264,
        .stick_dead = 15, .hand_steady = 50, .prediction = -1, .prediction_order = 1, .exact_pose = 1, .gpu_lens = 1, .tv = 1,
        .tv_fps = 30, .view = 2, .depth = 8, .follow = 1, .hand_ahead = 40, .own_gpu = 1,
        .screen = 1, .screen_height = 1440, .screen_bitrate = 50000,
    };
}

void stream_config_text(stream_config *config, const char *text, size_t size)
{
    size_t at = 0;
    while (at < size) {
        size_t start = at, equal = 0, end;
        while (at < size && text[at] != '\n' && text[at])
            at++;
        end = at++;
        for (size_t i = start; i < end; i++)
            if (text[i] == ';' || text[i] == '#') {
                end = i;
                break;
            }
        for (size_t i = start; i < end && !equal; i++)
            if (text[i] == '=')
                equal = i;
        if (!equal)
            continue;
#define BLANK(c) ((c) == ' ' || (c) == '\t' || (c) == '\r')
        size_t name_end = equal, value = equal + 1;
        while (start < name_end && BLANK(text[start]))
            start++;
        while (name_end > start && BLANK(text[name_end - 1]))
            name_end--;
        while (value < end && BLANK(text[value]))
            value++;
        while (end > value && BLANK(text[end - 1]))
            end--;
        set(config, text + start, name_end - start, text + value, end - value);
    }
}

/* Without "quality", the conservative values hold, even with the keys in the file. */
void stream_config_finish(stream_config *config)
{
    if (!config->quality) {
        config->codec = CODEC_H264;
        config->hz = config->center = config->adaptive = config->view = 0;
        config->depth = 8;
        if (config->fps > 60)
            config->fps = 60;
    }
    if (config->hz && config->hz < 60)
        config->hz = 60;
    if (config->depth != 10)
        config->depth = 8;
    /* The encoder takes 10 ms for a 4K picture: more than there is between two of these. */
    if (config->fps > 60 && config->width > 2560) {
        config->width = 2560;
        config->height = 1440;
    }
    if (config->width > 2560 && config->extra_memory < STREAM_4K_MEMORY)
        config->extra_memory = STREAM_4K_MEMORY;
    if (config->depth == 10 && config->extra_memory < STREAM_10_BITS_MEMORY)
        config->extra_memory = STREAM_10_BITS_MEMORY;
}
