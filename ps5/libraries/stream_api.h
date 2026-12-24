/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The contract between libSceHmd2 (inside the game from the start) and libOthervisorStream, which only
 * goes into memory when some part of the streaming is on in config.ini. */
#pragma once

#include <immintrin.h>
#include <stddef.h>
#include <stdint.h>

#define STREAM_API_VERSION 12
#define TV_WIDTH 3840u
#define TV_HEIGHT 2160u
#define TV_COLUMNS (TV_WIDTH / 128u) /* blocks of 128x128 */
enum { TV_OPEN, TV_REGISTER, TV_UNREGISTER, TV_SUBMIT, TV_PENDING, TV_FUNCTIONS };
#define TV_IMAGES 3
#define TV_SMALL 1920u /* across, where the game leaves little memory */
#define TV_BYTES(width) (((width) / 128u) * (((width) / 16u * 9u + 127u) / 128u) << 16) /* of one, 16:9 */
#define STREAM_4K_MEMORY 32 /* MiB: with less, 4K only fits one encoder input */
#define STREAM_10_BITS_MEMORY 80 /* MB; seen to be enough up to 3840x2160; with 32 not even 2560x1440 fit */
#define LAYER_WORDS 72 /* of the registered layer */
/* Words from one layer of a list to the next: when the images are registered, and for each picture. */
#define LAYER_STEP 76
#define PICTURE_LAYER_STEP 82
#define LISTED 8 /* a longer list is not one: rubbish */
#ifndef STREAM_FOLDER /* the tests on the PC use another folder */
#define STREAM_FOLDER "/data/othervisor"
#endif
#define STREAM_PAINTS STREAM_FOLDER "/paints_%s" /* title: 1 = its picture reaches the corners */

enum { SOUND_TV, SOUND_HEADSET, SOUND_BOTH };
enum { CODEC_H264 = 1, CODEC_HEVC = 2 };

/* The comments give the key in config.ini where it is not the name of the field. */
typedef struct {
    /* one switch per part; all off = only the fake libraries */
    int record;    /* 10 s to video.h264 */
    int video;     /* sends the picture to the headset */
    int head;
    int hands;     /* controllers */
    int sound;     /* audio: SOUND_* */
    int quality;   /* unlocks codec, hz, center, adaptive and fps above 60 */
    int daemon;    /* app: uses what the service left in STREAM_FOLDER */
    /* settings */
    int width, height; /* of both eyes together */
    int fps;
    int bitrate;     /* kbit/s */
    int gpu;         /* conversion: 0 CPU, 1 GPU */
    int codec;       /* CODEC_* */
    int hz;          /* pace given to the game; 0 = what it asked for */
    int center;      /* 0 to 60: how much the resolution gathers in the middle */
    int adaptive;    /* 1 = the bitrate follows the network */
    int auto_detect; /* headset: 1 = with no headset around, the game sees "no headset" */
    int height_cm;   /* added to the height of the floor */
    int hand_angle;  /* degrees added to the tilt of the hand */
    int stick_dead;  /* % of the way a stick may drift without the game knowing */
    int hand_steady; /* 0 = the hands as they came, to 100 = the calmest */
    int extra_memory; /* MiB asked from the game on top, in the reprojection area, for the encoder */
    int prediction;  /* ms beyond what the game asked for; -1 = measured */
    int prediction_order; /* 0 none, 1 with the speed of the head, 2 with its change too */
    int exact_pose;  /* 1 = the picture keeps the pose the game really drew with, not the closest answer */
    int own_gpu;     /* 1 = GPU conversion also for a game that flips from the CPU, in a list of ours */
    int gpu_lens;    /* 1 = the GPU reads the lens of the game, when the picture is ready */
    int tv;          /* 0 = the left eye as the game drew it, 1 = 16:9 and straight */
    int tv_info;     /* what goes over it: 0 nothing, 1 two corners, 2 a bar */
    int tv_fps;      /* how often it is drawn with a headset in use; 0 = every picture */
    int view;        /* what the headset does not show: 0 sent as before, 1 cut, 2 not even drawn by a game without a mask of its own */
    int depth;       /* bits a colour in H.265, 8 or 10 */
    int follow;      /* 1 = the pace of the game follows the display of the headset */
    int hand_ahead;  /* ms a hand is predicted at most, with hand_steady */
    int trace;       /* writes every head pose to pose.bin, for tools/measure/pose_trace.py */
    int photos;      /* writes three raw images of the game to photo1..3.bin, for the tests */
    int calls;       /* seconds; writes what the game asks to calls.bin, for tools/bench/calls.py; 0 = off */
    int screen;        /* the service shows the whole PS5 outside VR */
    int screen_height; /* 720 to 2160 */
    int screen_bitrate; /* kbit/s */
    uint32_t headset; /* headset_ip, in network order; 0 = look for one */
} stream_config;

/* A layer that goes over the picture: subtitles, notices, hints. */
enum { LAYER_STEREO = 0x10, LAYER_PANEL = 0x11 /* flat, somewhere in front of the person */ };
#define OVERS 4
typedef struct {
    uint32_t type; /* 0 = none, or one we do not know */
    uint32_t width, height;
    uint64_t base[2]; /* of the picture of each eye; a panel has the same for both */
    uint32_t words[4];
} layer_over;

typedef struct {
    uint64_t base;
    uint32_t width, height; /* of one slice */
    uint32_t columns, rows; /* blocks of 128x128 of one slice */
    uint32_t slices;        /* 1 = eyes side by side; 2 = one eye per slice */
    uint32_t words[4]; /* start of the descriptor (T#) */
    layer_over over[OVERS]; /* in the order of the list */
    uint32_t layer[LAYER_WORDS]; /* a copy: the game may reuse the memory after registering it */
} stream_image;

typedef struct {
    uint32_t buttons, touched; /* scePad bits */
    uint8_t stick[2];
    uint8_t trigger;
    uint8_t grip;
    float orientation[4];
    float acceleration[3];
    float angular_velocity[3];
} stream_hand;

typedef struct {
    uint32_t version;
    const stream_config *config;
    const char *title;
    void *(*find)(const char *name); /* address of a system function */
    /* The virtual vblank: its period, 0 = as it is, and how much slower (+) or faster, in millionths. */
    void (*pace)(uint32_t period_us, int32_t slower);

    /* filled in by libOthervisorStream */
    int (*connected)(void);
    /* On the drawing thread: never waits. dcb = 0 when the flip does not come through the GPU. */
    void (*flip)(void *dcb, const stream_image *image, int64_t flip_arg);
    void (*layer)(uint32_t index, int64_t flip_arg, const void *layer, uint32_t count);
    /* count: how many layers are listed from there on, one after the other */
    /* device: 0 head, 1 right hand, 2 left hand. 1 = the result was replaced. */
    int (*tracker)(int device, uint32_t system, uint8_t *result);
    int (*locate)(uint32_t system, uint32_t current, float pose[8]);
    int (*hand)(int hand, stream_hand *out); /* 0 left, 1 right */
    void (*rumble)(int hand, uint8_t strength);
    void (*sound)(uint32_t source, const float *stereo, uint32_t frames);
    /* The area the game reserved for the PS VR2 reprojection, which nobody uses. The second one only
     * returns after nothing points there any more. */
    void (*lend)(void *address, size_t size);
    void (*give_back)(void);
    /* The picture for the TV, at target: as tv_draw in stream.h. */
    int (*tv)(void *dcb, const stream_image *image, int64_t flip_arg, uint64_t target, uint32_t width);
    uint64_t (*tv_images)(uint32_t *width); /* as in stream.h */
    void *const *video_out; /* TV_FUNCTIONS of the system: a game that never opens the TV does not have them all */
    void (*left)(void); /* the game turned VR off by itself; drawing again takes it back */
    /* What the game listed, for the log: where the layers are and how many. registered = with the images. */
    void (*layers)(const void *list, int registered);
    int (*marked)(void); /* 1, once, after the person marked the moment on the headset */
    void (*quiet)(void); /* waits for the reading of the images to end: they are about to go away */
    void (*stop)(void);
} stream_api;

/* ---- the libSceHmd2 side (stream_link.c) ---- */

void vr_link_start(void); /* in module_start: reads config.ini */
void vr_link_load(void);  /* in sceHmd2Initialize: loads libOthervisorStream */
void vr_link_stop(void);
int vr_link_active(void); /* some part is on: the optional hooks go in */
int vr_link_headset(void); /* 0 = answer "no headset" */
int vr_link_photos(void);
uint32_t vr_link_period(uint32_t asked);
void vr_link_view(float tangents[4]); /* in: what a PS VR2 shows; out: what the game should draw */
void vr_link_image(int index, uint64_t base, uint32_t width, uint32_t height, uint32_t slices,
                   const uint32_t *words);
int vr_link_tight(const char *what); /* the game counted the memory it leaves for the headset */
size_t vr_link_extra_memory(void);
void vr_link_lend(void *address, size_t size);
void vr_link_give_back(void);
void vr_link_quiet(void);
void vr_link_left(void);
void vr_link_layers(const void *list, int registered);
int vr_link_marked(void);
void vr_link_flip(void *dcb, int index, int64_t flip_arg);
int vr_link_tv(void *dcb, int index, int64_t flip_arg, uint64_t target, uint32_t width);
uint64_t vr_link_tv_images(uint32_t *width);
void *vr_link_video_out(int function); /* TV_*, 0 = streaming is off */
void vr_link_overs(int index, const layer_over over[OVERS]);
void vr_link_layer(uint32_t index, int64_t flip_arg, const void *layer, uint32_t count);
/* The two below return 1 when the headset answered. hand: 0 left, 1 right, -1 other. */
int vr_link_tracker(int hand, const int32_t *param, uint8_t *result);
int vr_link_hand(int hand, stream_hand *out);
void vr_link_sticks(uint8_t stick[4]);
int vr_link_rumble(int hand, const uint8_t motors[2]);

/* hooks.c */
void *vr_find_original(const char *name);

/* Optional hooks of stream_link.c, listed in the table of hooks.c. */
typedef struct {
    uint32_t id, reserved;
    const void *value;
    uint64_t size;
} audio_attribute;
typedef struct {
    int handle;
    const void *samples;
} audio_output;
#define STREAM_HOOK(result, name, ...)          \
    extern result (*orig_##name)(__VA_ARGS__);  \
    result hook_##name(__VA_ARGS__)
STREAM_HOOK(int, sceVrTracker2LocateCoordinateSystem, uint32_t, float *);
STREAM_HOOK(int, sceAudioOut2ContextCreate, const uint32_t *, void *, uint64_t, uint64_t *);
STREAM_HOOK(int, sceAudioOut2ContextDestroy, uint64_t);
STREAM_HOOK(int, sceAudioOut2PortCreate, uint64_t, const uint32_t *, uint64_t *);
STREAM_HOOK(int, sceAudioOut2PortDestroy, uint64_t);
STREAM_HOOK(int, sceAudioOut2PortSetAttributes, uint64_t, const audio_attribute *, uint32_t);
STREAM_HOOK(int, sceAudioOut2ContextAdvance, uint64_t);
STREAM_HOOK(int, sceAudioOutOpen, int, int, int, uint32_t, uint32_t, uint32_t);
STREAM_HOOK(int, sceAudioOutOutput, int, const void *);
STREAM_HOOK(int, sceAudioOutOutputs, const audio_output *, uint32_t);

/* A stick from -1 to 1: nothing inside the dead zone, and the whole way still there outside it. */
static inline void stream_dead_zone(float *x, float *y, int percent)
{
    float dead = (float)percent * 0.01f;
    float far = _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(*x * *x + *y * *y)));
    if (percent <= 0)
        return;
    float keep = !(far > dead) ? 0.0f : far < 1.0f ? (far - dead) / ((1.0f - dead) * far) : 1.0f;
    *x *= keep;
    *y *= keep;
}

/* stream_config.c */
void stream_config_defaults(stream_config *config);
void stream_config_text(stream_config *config, const char *text, size_t size);
void stream_config_finish(stream_config *config);
/* Today's name of a key, or of a value, that config.ini had in Portuguese; 0 = it was never renamed. */
const char *stream_config_new_name(const char *text, size_t length, int is_value);
