/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The headset's head and hands in the result of sceVrTracker2GetResult. The headset's room already
 * has the PS5 axes (Y up, -Z forward) and its origin on the floor; this adds the prediction for the
 * time asked, recentering and the coordinate systems. */
#include "stream.h"

#include <immintrin.h>

typedef struct { float x, y, z; } vec3;
typedef struct { float x, y, z, w; } quat;
typedef struct { vec3 position; quat orientation; } pose;

/* ---- math ---- */

static float root(float v)
{
    return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(v)));
}

static quat multiply(quat a, quat b)
{
    return (quat){a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
                  a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                  a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
                  a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

static quat inverse(quat q)
{
    return (quat){-q.x, -q.y, -q.z, q.w};
}

static quat normalize(quat q)
{
    float size = root(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!(size > 0.0001f))
        return (quat){0, 0, 0, 1};
    return (quat){q.x / size, q.y / size, q.z / size, q.w / size};
}

static vec3 rotate(quat q, vec3 v)
{
    vec3 t = {2 * (q.y * v.z - q.z * v.y), 2 * (q.z * v.x - q.x * v.z), 2 * (q.x * v.y - q.y * v.x)};
    return (vec3){v.x + q.w * t.x + q.y * t.z - q.z * t.y, v.y + q.w * t.y + q.z * t.x - q.x * t.z,
                  v.z + q.w * t.z + q.x * t.y - q.y * t.x};
}

static vec3 add(vec3 a, vec3 b, float times)
{
    return (vec3){a.x + b.x * times, a.y + b.y * times, a.z + b.z * times};
}

/* Quaternion of a turn (vector in radians). The series are good up to about 90 degrees, far more
 * than the prediction can hold. */
static quat from_rotation(vec3 v)
{
    float half2 = (v.x * v.x + v.y * v.y + v.z * v.z) * 0.25f;
    float sine = 0.5f * (1 - half2 / 6 * (1 - half2 / 20 * (1 - half2 / 42)));
    float cosine = 1 - half2 / 2 * (1 - half2 / 12 * (1 - half2 / 30));
    return normalize((quat){v.x * sine, v.y * sine, v.z * sine, cosine});
}

/* Only the turn around the vertical axis. */
static quat heading(quat q)
{
    if (q.y * q.y + q.w * q.w < 0.0001f)
        return (quat){0, 0, 0, 1};
    return normalize((quat){0, q.y, 0, q.w});
}

/* ---- latest sample from the headset ---- */

#define ALIVE_US 1000000u
#define MAX_PREDICTION_US 100000
#define DEFAULT_EYE_DISTANCE 0.063f

typedef struct { float move, turn; } leads; /* 0 to 1, how much of a hand to predict */

/* All that goes together, written by the network thread and read by the game's: see stream_publish.
 * aligned: avr_state is packed. */
typedef struct {
    avr_state state __attribute__((aligned(4)));
    struct { vec3 push, turn; } changes; /* how the head's speeds are changing, per second */
    leads hand[2];
    int32_t extra_us;
} pose_sample;
_Static_assert(sizeof(pose_sample) % 4 == 0, "pose_sample");
static pose_sample g_latest; /* of the network thread only */
static stream_pass g_pass;
static uint32_t g_copies[STREAM_COPIES(pose_sample)];
static uint64_t g_received;
static int32_t g_extra_us;

typedef struct {
    pose origin; /* origin of the local system, in the headset's room */
    uint32_t resets;
    int known;
} origin_state;
_Static_assert(sizeof(origin_state) % 4 == 0, "origin_state");
static origin_state g_origin_cur;
static int g_origin_lock;
static stream_pass g_origin_pass;
static uint32_t g_origin_copies[STREAM_COPIES(origin_state)];

static int usable(const float *values, int count)
{
    for (int i = 0; i < count; i++)
        if (!(values[i] > -1000.0f && values[i] < 1000.0f)) /* refuses NaN too */
            return 0;
    return 1;
}

/* The headset only sends speeds; their change comes from two samples, smoothed because it is noisy. */
static vec3 change_of(vec3 last, const float *before, const float *after, float seconds, float limit)
{
    float *out = &last.x;
    for (int i = 0; i < 3; i++) {
        float raw = (after[i] - before[i]) / seconds;
        raw = raw < -limit ? -limit : raw > limit ? limit : raw;
        out[i] += (raw - out[i]) * 0.3f;
    }
    return last;
}

/* ---- calmer hands ----
 * Nobody holds a hand still: it trembles some 10 times a second. Predicting 70 ms with the speed of that
 * makes it several times larger, and the game shows an arm that never stops. So a slow hand is smoothed and
 * not predicted, and a fast one goes through as it came, with the prediction up to hand_ahead. The
 * speed that decides is smoothed too: a tremble comes and goes, and adds up to almost nothing. */

#define TWO_PI 6.2831853f

static struct {
    vec3 position, velocity, turning;
    quat orientation;
    uint64_t time;
    int known;
} g_calm[2];

static float length(vec3 v)
{
    return root(v.x * v.x + v.y * v.y + v.z * v.z);
}

static vec3 toward(vec3 from, vec3 to, float part)
{
    return add(from, add(to, from, -1), part);
}

/* How much of the new sample a filter that lets through up to hz takes. */
static float part_of(float hz, float seconds)
{
    float turns = TWO_PI * hz * seconds;
    return turns / (turns + 1);
}

static float between(float value, float low, float high)
{
    return value <= low ? 0 : value >= high ? 1 : (value - low) / (high - low);
}

static void calm_hand(int hand, avr_pose *sample, uint64_t time, leads *lead)
{
    vec3 position = {sample->position[0], sample->position[1], sample->position[2]};
    vec3 velocity = {sample->velocity[0], sample->velocity[1], sample->velocity[2]};
    vec3 turning = {sample->angular_velocity[0], sample->angular_velocity[1], sample->angular_velocity[2]};
    quat q = normalize((quat){sample->orientation[0], sample->orientation[1], sample->orientation[2],
                              sample->orientation[3]});
    lead->move = lead->turn = 1;
    if (!CONFIG->hand_steady || !(sample->flags & AVR_POSE_VALID)) {
        g_calm[hand].known = 0;
        return;
    }
    int64_t passed = (int64_t)(time - g_calm[hand].time);
    g_calm[hand].time = time;
    if (!g_calm[hand].known || passed <= 0 || passed > 100000) { /* first one, or back after a pause */
        g_calm[hand].known = 1;
        g_calm[hand].position = position;
        g_calm[hand].orientation = q;
        g_calm[hand].velocity = velocity;
        g_calm[hand].turning = turning;
    }
    float seconds = passed <= 0 || passed > 100000 ? 0.0f : (float)passed * 0.000001f;
    g_calm[hand].velocity = toward(g_calm[hand].velocity, velocity, part_of(4, seconds));
    g_calm[hand].turning = toward(g_calm[hand].turning, turning, part_of(4, seconds));
    float speed = length(g_calm[hand].velocity), spin = length(g_calm[hand].turning); /* m/s, rad/s */

    float base = 150.0f / (float)CONFIG->hand_steady; /* Hz with the hand at rest: 3 at 50 */
    g_calm[hand].position = toward(g_calm[hand].position, position, part_of(base + 40 * speed, seconds));
    quat old = g_calm[hand].orientation;
    float same = old.x * q.x + old.y * q.y + old.z * q.z + old.w * q.w < 0 ? -1.0f : 1.0f;
    float part = part_of(base + 10 * spin, seconds);
    g_calm[hand].orientation = normalize((quat){
        old.x + (same * q.x - old.x) * part, old.y + (same * q.y - old.y) * part,
        old.z + (same * q.z - old.z) * part, old.w + (same * q.w - old.w) * part});
    memcpy(sample->position, &g_calm[hand].position, sizeof(sample->position));
    memcpy(sample->orientation, &g_calm[hand].orientation, sizeof(sample->orientation));
    lead->move = between(speed, 0.1f, 0.8f);
    lead->turn = between(spin, 0.4f, 3.0f);
}

/* The speeds of a hand as the prediction may use them. */
static int64_t hold_back(avr_pose *sample, leads lead, int64_t ahead_us)
{
    if (!CONFIG->hand_steady)
        return ahead_us;
    for (int i = 0; i < 3; i++) {
        sample->velocity[i] *= lead.move;
        sample->angular_velocity[i] *= lead.turn;
    }
    int64_t most = (int64_t)CONFIG->hand_ahead * 1000;
    return ahead_us > most ? most : ahead_us;
}

void pose_receive(const avr_state *state, uint64_t now)
{
    if (!usable(state->head.position, 13) || !usable(state->hand[0].position, 13) ||
        !usable(state->hand[1].position, 13))
        return;
    const avr_state *last = &g_latest.state;
    int64_t passed = (int64_t)(state->time - last->time);
    if (passed > 2000 && passed < 50000) {
        float seconds = (float)passed * 0.000001f;
        g_latest.changes.push = change_of(g_latest.changes.push, last->head.velocity,
                                          state->head.velocity, seconds, 20.0f);
        g_latest.changes.turn = change_of(g_latest.changes.turn, last->head.angular_velocity,
                                          state->head.angular_velocity, seconds, 100.0f);
    } else {
        memset(&g_latest.changes, 0, sizeof(g_latest.changes));
    }
    g_latest.state = *state;
    for (int hand = 0; hand < 2; hand++)
        calm_hand(hand, &g_latest.state.hand[hand], state->time, &g_latest.hand[hand]);
    int32_t extra = CONFIG->prediction >= 0 ? CONFIG->prediction * 1000 : state->latency_us;
    extra = extra < 0 ? 0 : extra > 80000 ? 80000 : extra;
    /* No jumps: the game would feel every change as a jerk of the head. */
    __atomic_store_n(&g_extra_us, g_extra_us + (extra - g_extra_us) / 32, __ATOMIC_RELAXED);
    g_latest.extra_us = g_extra_us;
    stream_publish(&g_pass.fresh, g_copies, &g_latest, sizeof(g_latest));
    __atomic_store_n(&g_received, now, __ATOMIC_RELEASE);
}

void pose_forget(void)
{
    __atomic_store_n(&g_received, 0, __ATOMIC_RELEASE);
}

int pose_active(void)
{
    uint64_t received = __atomic_load_n(&g_received, __ATOMIC_ACQUIRE);
    return received && vr_time_us() - received < ALIVE_US;
}

static pose predict(const avr_pose *sample, int64_t ahead_us)
{
    if (ahead_us > MAX_PREDICTION_US)
        ahead_us = MAX_PREDICTION_US;
    if (ahead_us < -MAX_PREDICTION_US)
        ahead_us = -MAX_PREDICTION_US;
    float seconds = (float)ahead_us * 0.000001f;
    vec3 position = {sample->position[0], sample->position[1], sample->position[2]};
    vec3 velocity = {sample->velocity[0], sample->velocity[1], sample->velocity[2]};
    vec3 turn = {sample->angular_velocity[0] * seconds, sample->angular_velocity[1] * seconds,
                 sample->angular_velocity[2] * seconds};
    quat q = {sample->orientation[0], sample->orientation[1], sample->orientation[2],
              sample->orientation[3]};
    return (pose){add(position, velocity, seconds), normalize(multiply(from_rotation(turn), q))};
}

/* Second order: what the change of the speeds adds. Past 60 ms it would only amplify noise. */
static pose bend(pose p, const pose_sample *seen, int64_t ahead_us)
{
    float seconds = (float)(ahead_us < 0 ? 0 : ahead_us > 60000 ? 60000 : ahead_us) * 0.000001f;
    float half = seconds * seconds * 0.5f;
    vec3 turn = seen->changes.turn;
    turn = (vec3){turn.x * half, turn.y * half, turn.z * half};
    p.position = add(p.position, seen->changes.push, half);
    p.orientation = normalize(multiply(from_rotation(turn), p.orientation));
    return p;
}

/* ---- headset's room <-> system asked by the game ---- */

/* As in the original library: the reset moves the first two, and only the last is fixed. */
enum {
    SYSTEM_FLOOR, /* under the head at the reset, facing its way, height from the floor */
    SYSTEM_LOCAL, /* the head at the reset */
    SYSTEM_AREA,  /* the room */
};

static float height_offset(void)
{
    return (float)CONFIG->height_cm * 0.01f;
}

static int read_origin(origin_state *out)
{
    return stream_take(&g_origin_pass, g_origin_copies, out, sizeof(*out)) && out->known;
}

static pose origin_of(pose origin, uint32_t system)
{
    if (system == SYSTEM_FLOOR)
        origin.position.y = 0;
    return system <= SYSTEM_LOCAL ? origin : (pose){{0, 0, 0}, {0, 0, 0, 1}};
}

static pose seen_from(pose origin, pose p)
{
    quat back = inverse(origin.orientation);
    return (pose){rotate(back, add(p.position, origin.position, -1)), multiply(back, p.orientation)};
}

static pose to_game(pose p, pose origin, uint32_t system)
{
    p.position.y += height_offset();
    return seen_from(origin_of(origin, system), p);
}

static int set_origin(pose head, uint32_t resets, int check_resets, origin_state *out)
{
    while (__atomic_exchange_n(&g_origin_lock, 1, __ATOMIC_ACQUIRE))
        __builtin_ia32_pause();
    int changed = !g_origin_cur.known || (check_resets && resets != g_origin_cur.resets);
    if (changed) {
        g_origin_cur.origin.position = head.position;
        g_origin_cur.origin.position.y += height_offset();
        g_origin_cur.origin.orientation = heading(head.orientation);
        if (check_resets)
            g_origin_cur.resets = resets;
        g_origin_cur.known = 1;
        stream_publish(&g_origin_pass.fresh, g_origin_copies, &g_origin_cur, sizeof(g_origin_cur));
    }
    if (out)
        *out = g_origin_cur;
    __atomic_store_n(&g_origin_lock, 0, __ATOMIC_RELEASE);
    return changed;
}

int pose_locate(uint32_t system, uint32_t current, float out[8])
{
    origin_state orig;
    if (!pose_active() || !CONFIG->head || !read_origin(&orig))
        return 0;
    pose p = {{0, 0, 0}, {0, 0, 0, 1}};
    if (system != current)
        p = seen_from(origin_of(orig.origin, current), origin_of(orig.origin, system));
    memcpy(out, &p.position, 12);
    out[3] = 0;
    memcpy(out + 4, &p.orientation, 16);
    return 1;
}

/* ---- trace: trace=1 in config.ini, read by tools/measure/pose_trace.py ---- */

#define TRACE_ROOM 1024 /* about 5 s of game and video */
#define TRACE_LIMIT 40000
typedef struct {
    uint32_t kind; /* 1 = the game asked for the head, 2 = a picture came back */
    int32_t extra_us;
    uint64_t now, time;
    uint64_t sample_time;  /* 1: of the headset's sample; 2: time of the request matched, 0 = none */
    float sample[13];      /* 1: position, orientation, velocity, turn */
    pose room;             /* predicted, or matched */
    pose game;             /* 1: handed to the game; 2: what the game drew with */
} trace_entry;
static trace_entry g_trace[TRACE_ROOM];
static uint32_t g_trace_next, g_trace_written;

static trace_entry *trace(uint32_t kind, uint64_t time)
{
    if (!CONFIG->trace)
        return 0;
    trace_entry *entry = &g_trace[__atomic_fetch_add(&g_trace_next, 1, __ATOMIC_RELAXED) % TRACE_ROOM];
    memset(entry, 0, sizeof(*entry));
    entry->kind = kind;
    entry->extra_us = __atomic_load_n(&g_extra_us, __ATOMIC_RELAXED);
    entry->now = vr_time_us();
    entry->time = time;
    return entry;
}

void pose_trace_write(void)
{
    static int file = -1, closed;
    uint32_t next = __atomic_load_n(&g_trace_next, __ATOMIC_ACQUIRE);
    if (closed || next - g_trace_written < 256)
        return;
    if (file < 0)
        file = sceKernelOpen(STREAM_FOLDER "/pose.bin", OS_WRITE_NEW, 0666);
    /* One large write, so the video thread does not stop; the newest ones may still be filling. */
    uint32_t start = g_trace_written % TRACE_ROOM, count = next - g_trace_written - 64;
    if (count > TRACE_ROOM - start)
        count = TRACE_ROOM - start;
    if (file >= 0)
        sceKernelWrite(file, &g_trace[start], count * sizeof(trace_entry));
    g_trace_written += count;
    if (file >= 0 && g_trace_written < TRACE_LIMIT)
        return;
    if (file >= 0)
        sceKernelClose(file);
    closed = 1;
}

/* ---- poses handed to the game, to match with the picture that comes back ---- */

#define HISTORY 128
typedef struct {
    uint64_t time;
    pose room, game;
    int32_t residual_us;
} history_entry;
static struct {
    uint32_t lock; /* 0 = idle, 1 = writer or reader holds this slot */
    history_entry data;
} g_history[HISTORY];
static uint32_t g_history_next;
static uint32_t g_matches[POSE_MATCHES]; /* video thread only */

static void put(uint8_t *out, vec3 position, quat orientation)
{
    memcpy(out, &position, 12);
    memcpy(out + 0x10, &orientation, 16);
}

int pose_tracker(int device, uint32_t system, uint8_t *result)
{
    if (!pose_active() || !(device == 0 ? CONFIG->head : CONFIG->hands))
        return 0;
    pose_sample seen;
    if (!stream_take(&g_pass, g_copies, &seen, sizeof(seen)))
        return 0;
    avr_state state = seen.state;
    int hand = device == 1;
    avr_pose *sample = device == 0 ? &state.head : &state.hand[hand];
    if (!(sample->flags & AVR_POSE_VALID))
        return 0;
    uint64_t time = *(const uint64_t *)(result + 0x10);
    int64_t ahead = (int64_t)(time + (uint64_t)seen.extra_us - state.time);
    if (device)
        ahead = hold_back(sample, seen.hand[hand], ahead);
    pose room = predict(sample, ahead);
    if (device == 0 && CONFIG->prediction_order != 1) /* 0 = the sample as it came, 2 = with the changes */
        room = CONFIG->prediction_order ? bend(room, &seen, ahead) : predict(sample, 0);

    origin_state orig = {0};
    int have_origin = read_origin(&orig);
    if (device == 0) {
        uint32_t resets = *(const uint32_t *)(result + 0x08); /* goes up at each recentering */
        if (!have_origin || resets != orig.resets) {
            if (set_origin(room, resets, 1, &orig))
                vr_log("  head: center at %d %d %d cm, coordinates=%u\n",
                       (int)(room.position.x * 100), (int)(room.position.y * 100),
                       (int)(room.position.z * 100), system);
        }
    } else {
        if (!have_origin)
            set_origin(predict(&state.head, 0), 0, 0, &orig);
        if (CONFIG->hand_angle) {
            vec3 tilt = {(float)CONFIG->hand_angle * 0.01745329f, 0, 0};
            room.orientation = normalize(multiply(room.orientation, from_rotation(tilt)));
        }
    }

    pose p = to_game(room, orig.origin, system);
    put(result + 0x60, p.position, p.orientation);
    if (device)
        return 1;
    float half = state.eye_distance > 0.04f && state.eye_distance < 0.09f
                     ? state.eye_distance / 2 : DEFAULT_EYE_DISTANCE / 2;
    vec3 side = rotate(p.orientation, (vec3){half, 0, 0});
    put(result + 0xA0, add(p.position, side, -1), p.orientation);
    put(result + 0xE0, add(p.position, side, 1), p.orientation);
    put(result + 0x120, p.position, p.orientation);
    put(result + 0x160, p.position, p.orientation);

    uint32_t slot = __atomic_fetch_add(&g_history_next, 1, __ATOMIC_RELAXED) % HISTORY;
    if (!__atomic_exchange_n(&g_history[slot].lock, 1, __ATOMIC_ACQUIRE)) {
        g_history[slot].data = (history_entry){
            .time = time, .room = room, .game = p,
            .residual_us = (int32_t)(ahead > 1000000 ? 1000000 : ahead < -1000000 ? -1000000 : ahead),
        };
        __atomic_store_n(&g_history[slot].lock, 0, __ATOMIC_RELEASE);
    }
    trace_entry *entry = trace(1, time);
    if (entry) {
        entry->sample_time = state.time;
        memcpy(entry->sample, state.head.position, sizeof(entry->sample));
        entry->room = room;
        entry->game = p;
    }
    return 1;
}

/* frame comes with the pose of the game's layer and leaves with the one in the headset's room. The
 * layer keeps the pose we gave the game, so the closest one wins, even among those of a head at rest:
 * a neighbour's pose would shake the picture. The time only decides between equal poses, or when the
 * game changed the pose. */
int pose_of_frame(uint64_t time, avr_frame *frame)
{
    const float *q = frame->orientation, *p = frame->position;
    float best = 1e9f;
    int found = 0, match = POSE_LOST;
    history_entry best_entry = {0};
    for (int i = 0; i < HISTORY; i++) {
        if (__atomic_exchange_n(&g_history[i].lock, 1, __ATOMIC_ACQUIRE))
            continue;
        history_entry item = g_history[i].data;
        __atomic_store_n(&g_history[i].lock, 0, __ATOMIC_RELEASE);
        if (!item.time)
            continue;
        int64_t late = (int64_t)(item.time - time);
        if (late < -50000 || late > 50000)
            continue;
        quat o = item.game.orientation;
        vec3 at = item.game.position;
        float sign = q[0] * o.x + q[1] * o.y + q[2] * o.z + q[3] * o.w < 0 ? -1.0f : 1.0f;
        float turn[4] = {q[0] - sign * o.x, q[1] - sign * o.y, q[2] - sign * o.z, q[3] - sign * o.w};
        float dx = p[0] - at.x, dy = p[1] - at.y, dz = p[2] - at.z;
        float score = turn[0] * turn[0] + turn[1] * turn[1] + turn[2] * turn[2] + turn[3] * turn[3] +
                      dx * dx + dy * dy + dz * dz, far = (float)(late < 0 ? -late : late);
        score = score > 0.0001f ? 1.0f + far * 0.00001f : score + far * 1e-13f;
        if (score < best) {
            best = score;
            found = 1;
            best_entry = item;
        }
    }
    trace_entry *entry = trace(2, time);
    if (entry) {
        memcpy(&entry->game, p, sizeof(vec3));
        memcpy(&entry->game.orientation, q, sizeof(quat));
        if (found) {
            entry->sample_time = best_entry.time;
            entry->room = best_entry.room;
        }
    }
    pose room;
    origin_state orig;
    if (found) {
        room = best_entry.room;
        frame->residual_us = best_entry.residual_us;
        match = best < 1e-8f ? POSE_EXACT : best < 1.0f ? POSE_NEAR : POSE_FAR;
        /* The game drew with a pose that is close to ours but not ours (its own prediction, or one between
         * two answers): the same small difference, carried to the room. */
        if (match == POSE_NEAR && CONFIG->exact_pose) {
            pose drawn, answered = best_entry.game;
            memcpy(&drawn.position, p, sizeof(drawn.position));
            memcpy(&drawn.orientation, q, sizeof(drawn.orientation));
            pose step = seen_from(answered, (pose){drawn.position, normalize(drawn.orientation)});
            room.position = add(room.position, rotate(room.orientation, step.position), 1);
            room.orientation = normalize(multiply(room.orientation, step.orientation));
        }
    } else if (read_origin(&orig)) {
        room = orig.origin; /* no head: the picture stays still in the room */
        room.position.y -= height_offset();
    } else if (pose_active()) {
        pose_sample seen;
        if (!stream_take(&g_pass, g_copies, &seen, sizeof(seen)))
            return 0;
        avr_pose head = seen.state.head;
        set_origin(predict(&head, 0), 0, 0, &orig);
        room = orig.origin;
        room.position.y -= height_offset();
    } else {
        return 0;
    }
    g_matches[match]++;
    memcpy(frame->position, &room.position, 12);
    memcpy(frame->orientation, &room.orientation, 16);
    return 1;
}

void pose_matches(uint32_t out[POSE_MATCHES])
{
    memcpy(out, g_matches, sizeof(g_matches));
    memset(g_matches, 0, sizeof(g_matches));
}
