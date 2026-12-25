/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * config.ini and the game's profile. stream_link.c comes in whole so that vr_link_start reads the real
 * files; what it uses of the rest of libSceHmd2 is not called here. */
#include "../ps5/libraries/stream_link.c"

#include "case.h"

#include <string.h>
#include <sys/stat.h>

/* A copy of the exact size, with no zero at the end: ASan catches one byte read too many. */
static void read_config(stream_config *config, const char *text, size_t size)
{
    char *exact = malloc(size ? size : 1);
    memcpy(exact, text, size);
    stream_config_text(config, exact, size);
    free(exact);
}
static stream_config parsed(const char *text)
{
    stream_config config;
    stream_config_defaults(&config);
    read_config(&config, text, strlen(text));
    return config;
}
static void write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        exit(2);
    fputs(text, f);
    fclose(f);
}
#define SAME_CONFIG(a, b) CHECK(!memcmp(&(a), &(b), sizeof(stream_config)))

static const struct {
    const char *name;
    size_t offset;
    int low, high;
} g_ranges[] = {
#define RANGE(name, field, low, high) {name, offsetof(stream_config, field), low, high}
    RANGE("record", record, 0, 1), RANGE("video", video, 0, 1), RANGE("head", head, 0, 1),
    RANGE("controllers", hands, 0, 1), RANGE("audio", sound, 0, 2), RANGE("quality", quality, 0, 1),
    RANGE("app", daemon, 0, 1), RANGE("width", width, 640, 3840),
    RANGE("height", height, 360, 2160), RANGE("fps", fps, 10, 120),
    RANGE("bitrate", bitrate, 1000, 200000), RANGE("conversion", gpu, 0, 1),
    RANGE("codec", codec, 1, 2), RANGE("hz", hz, 0, 120), RANGE("center", center, 0, 60),
    RANGE("adaptive", adaptive, 0, 1), RANGE("headset", auto_detect, 0, 1),
    RANGE("height_cm", height_cm, -100, 200), RANGE("hand_angle", hand_angle, -90, 90),
    RANGE("hand_steady", hand_steady, 0, 100), RANGE("stick_dead", stick_dead, 0, 60),
    RANGE("prediction", prediction, -1, 100), RANGE("extra_memory", extra_memory, 0, 256),
    RANGE("prediction_order", prediction_order, 0, 2), RANGE("exact_pose", exact_pose, 0, 1),
    RANGE("own_gpu", own_gpu, 0, 1), RANGE("gpu_lens", gpu_lens, 0, 1), RANGE("tv", tv, 0, 1),
    RANGE("tv_info", tv_info, 0, 2),
};
#define RANGES (sizeof(g_ranges) / sizeof(*g_ranges))

static int field(const stream_config *config, size_t i)
{
    return *(const int *)((const char *)config + g_ranges[i].offset);
}

/* ---- cases ---- */

static void limits(void)
{
    char text[64];
    for (size_t i = 0; i < RANGES; i++) {
        const int asked[] = {g_ranges[i].low, g_ranges[i].high, g_ranges[i].low - 1,
                             g_ranges[i].high + 1, -9999999, 9999999};
        for (size_t n = 0; n < 6; n++) {
            snprintf(text, sizeof(text), "%s=%d", g_ranges[i].name, asked[n]);
            stream_config config = parsed(text);
            int wanted = asked[n] < g_ranges[i].low ? g_ranges[i].low
                         : asked[n] > g_ranges[i].high ? g_ranges[i].high : asked[n];
            CHECK(field(&config, i) == wanted, "%s -> %d", text, field(&config, i));
        }
    }
}

static void invalid(void)
{
    static const char *const bad[] = {
        "", "=", "=5", "fps", "fps=", "fps= ", "fps=-", "fps=abc", "fps=3x", "fps=60.5", "fps=0x40",
        "fps=--30", "fps=+30", "fps=99999999999999999999", "fps=-99999999999999999999",
        "f ps=30", "fps_=30", "fp=30", "made_up=30", "[fps=30", "\xEF\xBB\xBF; only a comment",
        ";fps=30", "# fps=30", "[fps]", "fps:30", "==", "fps==30",
        "codec=h\x12\x16\x15", "codec=h\x12\x16\x14"};
    stream_config defaults;
    stream_config_defaults(&defaults);
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        stream_config config = parsed(bad[i]);
        CHECK(!memcmp(&config, &defaults, sizeof(config)), "\"%s\" changed something", bad[i]);
    }
}

static void format(void)
{
    stream_config c = parsed("[general]\r\n  FPS =\t45  ; comment\r\n\r\nvideo=Yes\r\ncodec=HEVC\r\n"
                             "audio=both#x\r\n\tbitrate = 12000\r\nconversion=gpu\r\nhz=1\nhz=90");
    CHECK(c.fps == 45 && c.video == 1 && c.codec == CODEC_HEVC && c.sound == SOUND_BOTH, "%d %d %d %d",
          c.fps, c.video, c.codec, c.sound);
    CHECK(c.bitrate == 12000 && c.gpu == 1 && c.hz == 90, "%d %d %d", c.bitrate, c.gpu, c.hz);
    c = parsed("codec=h264\ncodec=h265\naudio=headset\nhead=no\nfps=0000000030");
    CHECK(c.codec == CODEC_HEVC && c.sound == SOUND_HEADSET && !c.head && c.fps == 30);
    stream_config defaults;
    stream_config_defaults(&defaults);
    read_config(&defaults, "video=1\nfps=30\0fps=40\n", 22); /* a zero in the middle of the file */
    CHECK(defaults.video == 1);
}

/* A config.ini written while the project was in Portuguese means the same as the new one. */
static void old_names(void)
{
    stream_config old = parsed("gravar=sim\ncabeca=nao\ncontroles=sim\nqualidade=sim\nlargura=1280\n"
                               "altura=720\nconversao=cpu\ncentro=20\nadaptativo=sim\naltura_cm=7\n"
                               "angulo_mao=12\nprevisao=30\nprevisao_ordem=2\npose_exata=nao\n"
                               "gpu_propria=sim\nlente_gpu=nao\nmemoria_extra=64\ntela=nao\n"
                               "tela_altura=1080\ntela_bitrate=9000\nip_oculos=192.168.0.10\n"
                               "audio=ambos");
    stream_config now = parsed("record=yes\nhead=no\ncontrollers=yes\nquality=yes\nwidth=1280\n"
                               "height=720\nconversion=cpu\ncenter=20\nadaptive=yes\nheight_cm=7\n"
                               "hand_angle=12\nprediction=30\nprediction_order=2\nexact_pose=no\n"
                               "own_gpu=yes\ngpu_lens=no\nextra_memory=64\nscreen=no\n"
                               "screen_height=1080\nscreen_bitrate=9000\nheadset_ip=192.168.0.10\n"
                               "audio=both");
    SAME_CONFIG(old, now);
    CHECK(now.record == 1 && !now.head && now.width == 1280 && !now.gpu && now.sound == SOUND_BOTH &&
          now.headset == 0x0A00A8C0 && now.screen_height == 1080);
    CHECK(parsed("audio=oculos").sound == SOUND_HEADSET);
}

static void addresses(void)
{
    static const struct { const char *text; uint32_t wanted; } cases[] = {
        {"192.168.0.10", 0x0A00A8C0}, {"255.255.255.255", 0xFFFFFFFF}, {"127.0.0.1", 0x0100007F},
        {"0.0.0.0", 0}, {"256.1.1.1", 0}, {"1.2.3", 0}, {"1.2.3.4.5", 0}, {"1.2.3.", 0},
        {".1.2.3", 0}, {"1..2.3", 0}, {"1.2.3.4x", 0}, {"1.2.3.0004", 0}, {"-1.2.3.4", 0}, {"", 0},
        {"999.999.999.999", 0}, {"1.2.3.4 ", 0x04030201}};
    char text[64];
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        snprintf(text, sizeof(text), "headset_ip=%s", cases[i].text);
        stream_config c = parsed(text);
        CHECK(c.headset == cases[i].wanted, "%s -> %x", text, c.headset);
    }
}

static void quality(void)
{
    stream_config c = parsed("fps=120\ncodec=h265\nhz=90\ncenter=40\nadaptive=1\n");
    stream_config_finish(&c);
    CHECK(c.fps == 60 && c.codec == CODEC_H264 && !c.hz && !c.center && !c.adaptive);
    c = parsed("quality=1\nfps=120\ncodec=h265\nhz=30\ncenter=40\nadaptive=1\n");
    stream_config_finish(&c);
    CHECK(c.fps == 120 && c.codec == CODEC_HEVC && c.hz == 60 && c.center == 40 && c.adaptive);
}

static void random_text(void)
{
    static const char alphabet[] = "=;#\n\r\t []-_.0123456789abcdefhilmoprstuvxz";
    srand(2);
    for (int n = 0; n < 30000; n++) {
        char text[200];
        size_t size = (size_t)rand() % sizeof(text), at = 0;
        while (at < size)
            if (rand() % 6 == 0) {
                const char *name = g_ranges[(size_t)rand() % RANGES].name;
                for (; *name && at < size; name++)
                    text[at++] = *name;
                if (at < size)
                    text[at++] = '=';
            } else {
                text[at++] = rand() % 20 ? alphabet[(size_t)rand() % (sizeof(alphabet) - 1)] : (char)rand();
            }
        stream_config c;
        stream_config_defaults(&c);
        read_config(&c, text, size);
        stream_config_finish(&c);
        for (size_t i = 0; i < RANGES; i++)
            CHECK(field(&c, i) >= g_ranges[i].low && field(&c, i) <= g_ranges[i].high, "%s = %d",
                  g_ranges[i].name, field(&c, i));
    }
}

/* ---- the files, through vr_link_start ---- */

#define CONFIG_FILE STREAM_FOLDER "/config.ini"
#define PROFILE_FILE STREAM_FOLDER "/profiles/.ini" /* with no game open, the title is empty */

static void files(void)
{
    stream_config wanted;
    vr_link_start(); /* no file: everything off */
    stream_config_defaults(&wanted);
    SAME_CONFIG(g_config, wanted);
    CHECK(!vr_link_active());

    write_text(PROFILE_FILE, "video=1\n"); /* a profile alone turns nothing on */
    vr_link_start();
    SAME_CONFIG(g_config, wanted);

    write_text(CONFIG_FILE, "video=1\nhead=1\nquality=1\nfps=60\nbitrate=20000\nheight_cm=5\n");
    write_text(PROFILE_FILE, "bitrate=50000\nhead=0\nfps=72\nmade_up=3\nheight_cm=x");
    vr_link_start();
    CHECK(vr_link_active());
    CHECK(g_config.bitrate == 50000 && !g_config.head && g_config.fps == 72, "%d %d %d",
          g_config.bitrate, g_config.head, g_config.fps);
    CHECK(g_config.video == 1 && g_config.quality == 1 && g_config.height_cm == 5,
          "the profile erased what it did not mention");

    write_text(PROFILE_FILE, "quality=0"); /* the cut comes after both files */
    vr_link_start();
    CHECK(g_config.fps == 60 && !g_config.quality);
    write_text(PROFILE_FILE, "");
    write_text(CONFIG_FILE, "");
    vr_link_start();
    stream_config_finish(&wanted); /* without "quality", what depends on it goes off */
    SAME_CONFIG(g_config, wanted);
    unlink(PROFILE_FILE);
}

/* More than fits in the read: the start counts, and the broken line must not turn into another value. */
static void big_file(void)
{
    size_t size = 1 << 20;
    char *text = malloc(size + 1);
    memset(text, ';', size);
    text[size] = 0;
    memcpy(text, "video=1\nfps=30\n", 15);
    write_text(CONFIG_FILE, text);
    vr_link_start();
    CHECK(g_config.video == 1 && g_config.fps == 30);
    for (int digits = 1; digits < 5; digits++) {
        memset(text + 15, ';', size - 15);
        size_t line = 16383 - 8 - (size_t)digits; /* the read stops in the middle of 45000 */
        memcpy(text + line - 1, "\nbitrate=45000\n", 15);
        write_text(CONFIG_FILE, text);
        vr_link_start();
        CHECK(g_config.bitrate == 45000 || g_config.bitrate == 30000,
              "bitrate=45000 cut at %d digit(s) became %d", digits, g_config.bitrate);
    }
    free(text);
    unlink(CONFIG_FILE);
}

static void seen_overflow(void)
{
    write_text(STREAM_FOLDER "/headsets.txt",
               "192.168.0.10 1234 99999999999999999999999999999 Quest\n");
    (void)seen_recently();
    write_text(STREAM_FOLDER "/headsets.txt", "192.168.0.10 1234 0 Quest\n");
    CHECK(seen_recently() == 0);
    unlink(STREAM_FOLDER "/headsets.txt");
}

int main(void)
{
    mkdir(STREAM_FOLDER "/profiles", 0777);
    run_case("limits of each key", limits);
    run_case("invalid values and lines", invalid);
    run_case("spaces, comments, CRLF and no final newline", format);
    run_case("old Portuguese names", old_names);
    run_case("headset_ip", addresses);
    run_case("quality off", quality);
    run_case("random text", random_text);
    run_case("game profile over the general one", files);
    run_case("big file", big_file);
    run_case("headsets timestamp overflow", seen_overflow);
    return finish("config");
}
