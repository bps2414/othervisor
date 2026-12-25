/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The protocol between the PS5 and the headset. One UDP socket on each side, little-endian, with nothing
 * that depends on the model of the headset.
 *
 *   PS5 -> headset (port AVR_PORT_HEADSET): HELLO until someone answers with JOIN; then SESSION
 *   (every second), VIDEO, SOUND, RUMBLE and CLOCK.
 *   headset -> PS5 (the port HELLO came from): JOIN, STATE, LOST, KEY, ASK_CLOCK, STATS, VIEW, PACE, STALL,
 *   BYE.
 *   headset -> service (port AVR_PORT_DAEMON): ANNOUNCE by broadcast, HUB, ASK_PROBE and VIEW.
 *   game -> service (the same port, inside the PS5): GAME.
 *   computer -> service: FIND, by broadcast; the service answers HERE to who asked.
 *
 * The one who talks to the headset is the game, while it is in VR, or the service, which sends the PS5
 * screen (AVR_FROM_SCREEN) the rest of the time. The switch is a new session from the same address.
 *
 * Every time is in microseconds of the PS5 clock. Poses are in meters and quaternions x,y,z,w, with Y up
 * and -Z forward, from the floor. */
#pragma once

#include <stdint.h>

#define AVR_MAGIC 0x31525641u /* "AVR1" */
#define AVR_VERSION 2
#define AVR_PORT_HEADSET 9777
#define AVR_PORT_DAEMON 9778
#define AVR_CHUNK 1360    /* bytes of video per packet: fits an MTU of 1500 with room to spare */
#define AVR_MAX_CHUNKS 1536
#define AVR_SOUND_FRAMES 240 /* 5 ms at 48 kHz, 16-bit stereo */

enum {
    AVR_HELLO = 1,
    AVR_SESSION,
    AVR_VIDEO,
    AVR_SOUND,
    AVR_RUMBLE,
    AVR_CLOCK,
    AVR_PROBE,
    AVR_HERE,
    AVR_GAME = 16,
    AVR_JOIN = 32,
    AVR_STATE,
    AVR_LOST,
    AVR_KEY,
    AVR_ASK_CLOCK,
    AVR_STATS,
    AVR_BYE,
    AVR_ANNOUNCE,
    AVR_HUB,
    AVR_PAD,
    AVR_ASK_PROBE,
    AVR_DEVICE,
    AVR_VIEW,
    AVR_PACE,
    AVR_STALL,
    AVR_MARK,
    AVR_FIND, /* only the header */
};

#pragma pack(push, 1)

typedef struct {
    uint32_t magic;
    uint8_t version;
    uint8_t type;
    uint16_t size;    /* of the whole packet */
    uint32_t session; /* 0 before the session */
} avr_header;

typedef struct {
    avr_header header;
    char title[16];
} avr_hello;

/* Which console this is. The identity is a random number the service made for itself: it says nothing about the
 * console and stays the same when its address changes. */
typedef struct {
    avr_header header;
    uint64_t identity;
    uint16_t web; /* port of the page */
    char version[16], build[16];
} avr_here;

enum { AVR_H264 = 1, AVR_H265, AVR_H265_10 /* 10 bits a colour: only for who said so in JOIN */ };
enum { AVR_REFUSED, AVR_ACCEPTED };
enum { AVR_FROM_GAME, AVR_FROM_SCREEN };
typedef struct {
    avr_header header;
    uint8_t state; /* AVR_REFUSED = not allowed on the PS5 page yet */
    uint8_t codec; /* AVR_H264... */
    uint8_t sound; /* 1 = sound will come */
    uint8_t source; /* AVR_FROM_* */
    uint16_t width, height;
    uint16_t fps;
    uint16_t hz; /* display rate wanted; 0 = the headset chooses */
} avr_session;

enum { AVR_STEREO, AVR_FLAT };
/* Comes before the compressed data, inside the same block that is split into packets. */
typedef struct {
    uint32_t frame;
    uint8_t key;
    uint8_t layout; /* AVR_STEREO: eyes side by side; AVR_FLAT: cinema screen */
    uint8_t codec;
    uint8_t center;       /* distortion: 0 to 60, see avr_warp */
    uint16_t width, height;
    uint64_t pose_time;   /* the time the pose was predicted for */
    uint64_t render_time; /* when the game handed the picture over */
    int32_t residual_us;  /* how much the PS5 had to predict beyond the sample it got */
    float position[3];
    float orientation[4];
    float tangents[2][4]; /* per eye: left, right, up, down (all positive) */
    uint16_t convert_us, encode_us;
    uint32_t drawn; /* pictures the game had drawn by then, sent or not; 0 = unknown */
} avr_frame;

typedef struct {
    avr_header header;
    uint32_t frame;
    uint16_t index, count;
    uint32_t bytes; /* of the whole picture, with avr_frame */
    uint64_t sent;
} avr_video;

typedef struct {
    avr_header header;
    uint32_t sequence;
    uint64_t time;
    int16_t samples[AVR_SOUND_FRAMES * 2];
} avr_sound;

typedef struct {
    avr_header header;
    uint8_t strength[2]; /* left, right; good for 100 ms */
} avr_rumble;

typedef struct {
    avr_header header;
    uint64_t asked; /* clock of the headset, handed back as it came */
    uint64_t now;
} avr_clock;

typedef struct {
    avr_header header;
    uint64_t device; /* drawn at random the first time the app opens */
    char name[32];
    uint16_t hz[8];
    uint8_t hevc;
    uint8_t depth; /* bits a colour it decodes in H.265; 0 = 8 */
    uint8_t reserved[2];
} avr_join; /* ANNOUNCE too */

enum {
    AVR_BUTTON_A = 1 << 0, /* right hand, the lower one */
    AVR_BUTTON_B = 1 << 1,
    AVR_BUTTON_X = 1 << 2, /* left hand, the lower one */
    AVR_BUTTON_Y = 1 << 3,
    AVR_BUTTON_STICK_LEFT = 1 << 4,
    AVR_BUTTON_STICK_RIGHT = 1 << 5,
    AVR_BUTTON_MENU = 1 << 6,
    AVR_BUTTON_TRIGGER_LEFT = 1 << 7, /* only in touched */
    AVR_BUTTON_TRIGGER_RIGHT = 1 << 8,
    AVR_BUTTON_OPTIONS = 1 << 9, /* held for as long as the person holds it, unlike MENU */
    AVR_BUTTON_CREATE = 1 << 10,
};
enum { AVR_POSE_VALID = 1, AVR_POSE_TRACKED = 2 };

typedef struct {
    float position[3];
    float orientation[4];
    float velocity[3];         /* m/s */
    float angular_velocity[3]; /* rad/s, in the axes of the room */
    uint32_t flags;
} avr_pose;

typedef struct {
    avr_header header;
    uint32_t sequence;
    uint64_t time;       /* time of the poses, usually a little ahead */
    int32_t latency_us;  /* measured: picture on the display minus pose_time */
    float eye_distance;  /* meters */
    avr_pose head;
    avr_pose hand[2];    /* left, right */
    uint32_t buttons, touched;
    float stick[2][2];   /* -1 to 1, positive = right and up */
    float trigger[2], grip[2];
} avr_state;

typedef struct {
    avr_header header;
    uint32_t frame;
    uint16_t count;
    uint16_t index[64];
} avr_lost;

typedef struct {
    avr_header header;
    uint32_t frame; /* the last one received */
} avr_key;

typedef struct {
    avr_header header;
    uint32_t frames, lost_frames, lost_packets, packets; /* since the last STATS */
    uint32_t latency_us, decode_us;
} avr_stats;

/* Every 2 s and on each change, in the session: what the TV shows about the headset. */
enum { AVR_TV_PS5, AVR_TV_CLEAN, AVR_TV_CORNERS, AVR_TV_DOCK }; /* AVR_TV_PS5 = as in config.ini */
enum { AVR_NOW_LOADING = 1, AVR_NOW_PANEL = 2 }; /* what the person sees: the game is loading; the panel of the app */
typedef struct {
    avr_header header;
    uint8_t battery; /* 0 to 100; 255 = unknown */
    uint8_t charging;
    uint8_t thermal; /* 0 fine to 6 shutting down, as in Android */
    uint8_t tv;      /* AVR_TV_* */
    uint16_t hz;
    uint16_t now;    /* AVR_NOW_*; 0 from apps older than 0.4.0 */
} avr_device;

/* What the headset shows of each eye, with some room around for the turn of the head: the PS5 leaves the rest
 * out. To the service with ANNOUNCE, because the game asks for its field of view before there is a session, and
 * to the game with DEVICE. */
typedef struct {
    avr_header header;
    float tangents[4]; /* the side away from the nose, the one of the nose, up and down (all positive) */
} avr_view;

/* Twice a second, when the display shows each picture a whole number of times: how much later the pictures
 * could come and still be in time. Below 0 = they have to come earlier. */
typedef struct {
    avr_header header;
    int32_t later_us;
} avr_pace;

/* Before STATS, when some picture stayed too long on the display since the last one. */
typedef struct {
    avr_header header;
    uint16_t late; /* because the next one came late */
    uint16_t game; /* because the game took long to draw it */
    uint32_t longest_us;
} avr_stall;

/* When the person marks a moment in the panel: the half seconds before it, oldest first, for the log of the PS5.
 * Sent a few times with the same number, in case one is lost. */
#define AVR_MOMENTS 60
typedef struct {
    uint8_t fps;      /* drawn by the game */
    uint8_t hz;       /* of the display */
    uint8_t late;     /* pictures shown too long because the next came late */
    uint8_t slow;     /* because the game took long to draw it */
    uint8_t extra;    /* pictures made by the headset */
    uint8_t reserved;
    uint16_t lost;    /* packets */
    uint16_t delay_ms, trip_ms;
    uint32_t kbits;
} avr_moment;
typedef struct {
    avr_header header;
    uint32_t number;
    uint8_t count, battery, thermal, reserved; /* battery and thermal as in DEVICE */
    avr_moment moment[AVR_MOMENTS];
} avr_mark;

/* DualSense buttons, in the bits of libScePad. Only in the session of the PS5 screen. */
typedef struct {
    avr_header header;
    uint32_t sequence;
    uint32_t buttons;
    uint8_t stick[4]; /* left x and y, right x and y; 128 = at rest, 0 = left and up */
    uint8_t trigger[2];
    uint8_t reserved[2];
} avr_pad;

/* On each change and every 300 ms: what the app wants, in any session. */
typedef struct {
    avr_header header;
    uint64_t device;
    uint32_t sequence;
    uint32_t buttons; /* held on the virtual DualSense for as long as this keeps coming */
    uint8_t screen;   /* 1 = show the PS5 screen even with a game in VR */
    uint8_t reserved[3];
} avr_hub;

typedef struct {
    avr_header header;
    char title[16];
    uint8_t vr; /* 1 = drawing for the headset right now */
    uint8_t linked; /* 1 = a headset is in its session */
    uint8_t reserved[2];
} avr_game;

/* Network test: the service sends PROBE at this rate for this long, and the headset counts. */
typedef struct {
    avr_header header;
    uint64_t device;
    uint32_t id, kbits, milliseconds;
} avr_ask_probe;

#define AVR_PROBE_SIZE 1400
typedef struct {
    avr_header header;
    uint32_t id, index, count; /* count = how many will be sent in all */
    uint32_t reserved;
    uint64_t sent;
    uint8_t padding[AVR_PROBE_SIZE - 36];
} avr_probe;

#pragma pack(pop)

/* More resolution in the middle: the compressed picture is a stretched version of the image. Given a point
 * of the picture (0 to 1 along one axis of one eye), returns the point of the image. middle = where the
 * optical axis is, which stays in place. */
static inline float avr_warp(float at, float middle, float center)
{
    float side = at < middle ? middle : 1.0f - middle;
    float t = (at - middle) / side, size = t < 0.0f ? -t : t;
    return middle + side * t * (1.0f - center + center * size * size);
}
