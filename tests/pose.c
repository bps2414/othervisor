/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Head and hands: what the game receives against sums done here with matrices, in double. */
#include "stream.h"

#include "case.h"

extern uint64_t host_skew;
stream_api *g_api;
static stream_config g_config;
static stream_api g_table = {.config = &g_config, .title = "TEST"};

typedef struct { double m[3][3]; } matrix;
typedef struct {
    uint8_t bytes[0x1A8];
} answer;

/* A turn of angle radians around a unit axis. */
static matrix turn(double x, double y, double z, double angle)
{
    double c = cos(angle), s = sin(angle), t = 1 - c;
    return (matrix){{{t * x * x + c, t * x * y - s * z, t * x * z + s * y},
                     {t * x * y + s * z, t * y * y + c, t * y * z - s * x},
                     {t * x * z - s * y, t * y * z + s * x, t * z * z + c}}};
}
static matrix times(matrix a, matrix b)
{
    matrix out;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            out.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
    return out;
}
static matrix of_quat(const float *q)
{
    double x = q[0], y = q[1], z = q[2], w = q[3];
    return (matrix){{{1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)},
                     {2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)},
                     {2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)}}};
}
static void quat_of(double x, double y, double z, double angle, float *q)
{
    q[0] = (float)(x * sin(angle / 2)), q[1] = (float)(y * sin(angle / 2));
    q[2] = (float)(z * sin(angle / 2)), q[3] = (float)cos(angle / 2);
}

static const float *position(const answer *a) { return (const float *)(a->bytes + 0x60); }
static const float *orientation(const answer *a) { return (const float *)(a->bytes + 0x70); }

#define SAME_PLACE(p, x, y, z, margin) \
    do {                               \
        NEAR((p)[0], x, margin);       \
        NEAR((p)[1], y, margin);       \
        NEAR((p)[2], z, margin);       \
    } while (0)

static void check_turn(const float *q, matrix wanted, double margin, int line)
{
    matrix got = of_quat(q);
    double worst = 0;
    for (int i = 0; i < 9; i++)
        worst = fmax(worst, fabs(got.m[i / 3][i % 3] - wanted.m[i / 3][i % 3]));
    CHECK(worst <= margin, "(line %d: orientation off by %g)", line, worst);
}
#define SAME_TURN(q, wanted, margin) check_turn(q, wanted, margin, __LINE__)

static avr_state standing(void) /* standing at the origin, hands in front */
{
    avr_state s = {.time = vr_time_us(), .eye_distance = 0.064f};
    s.head = (avr_pose){{0, 1.6f, 0}, {0, 0, 0, 1}, {0}, {0}, 3};
    s.hand[0] = (avr_pose){{-0.2f, 1.1f, -0.4f}, {0, 0, 0, 1}, {0}, {0}, 3};
    s.hand[1] = (avr_pose){{0.2f, 1.1f, -0.4f}, {0, 0, 0, 1}, {0}, {0}, 3};
    return s;
}

enum { FLOOR = 2, LOCAL = 1, STANDING = 0, HEAD = 0, RIGHT = 1, LEFT = 2 };

static int ask(int device, uint32_t system, uint64_t time, uint32_t resets, answer *out)
{
    memset(out, 0, sizeof(*out));
    memcpy(out->bytes + 0x08, &resets, 4);
    memcpy(out->bytes + 0x10, &time, 8);
    return pose_tracker(device, system, out->bytes);
}

static void base_config(void)
{
    stream_config_defaults(&g_config);
    g_config.video = g_config.head = g_config.hands = 1;
    g_config.prediction = g_config.hand_steady = 0;
    g_api = &g_table;
}

/* ---- cases ---- */

static void linear(void)
{
    avr_state s = standing();
    answer a;
    s.head.velocity[0] = 1, s.head.velocity[1] = 2, s.head.velocity[2] = -0.5f;
    s.hand[0].velocity[2] = 3;
    s.hand[1].velocity[0] = -3;
    pose_receive(&s, vr_time_us());
    CHECK(ask(HEAD, FLOOR, s.time, 0, &a) == 1);
    SAME_PLACE(position(&a), 0, 1.6, 0, 1e-5);
    ask(HEAD, FLOOR, s.time + 50000, 0, &a);
    SAME_PLACE(position(&a), 0.05, 1.7, -0.025, 1e-5);
    ask(HEAD, FLOOR, s.time - 20000, 0, &a);
    SAME_PLACE(position(&a), -0.02, 1.56, 0.01, 1e-5);
    CHECK(ask(LEFT, FLOOR, s.time + 50000, 0, &a) == 1);
    SAME_PLACE(position(&a), -0.2, 1.1, -0.25, 1e-5);
    CHECK(ask(RIGHT, FLOOR, s.time + 50000, 0, &a) == 1);
    SAME_PLACE(position(&a), 0.05, 1.1, -0.4, 1e-5);
}

static void angular(void)
{
    static const struct { double axis[3], speed; int ms; } turns[] = {
        {{0, 1, 0}, 2, 50}, {{1, 0, 0}, -3, 80}, {{0, 0, 1}, 5, 100}, {{0.6, 0, 0.8}, 15, 100},
        {{0, 1, 0}, 30, 100}, {{0.48, 0.64, 0.6}, 4, -60}};
    matrix start = times(turn(0, 1, 0, 0.7), turn(1, 0, 0, -0.5));
    for (size_t i = 0; i < sizeof(turns) / sizeof(*turns); i++) {
        avr_state s = standing();
        answer a;
        float y[4], x[4];
        quat_of(0, 1, 0, 0.7, y), quat_of(1, 0, 0, -0.5, x);
        s.head.orientation[0] = y[3] * x[0], s.head.orientation[1] = y[1] * x[3];
        s.head.orientation[2] = -y[1] * x[0], s.head.orientation[3] = y[3] * x[3];
        for (int k = 0; k < 3; k++)
            s.head.angular_velocity[k] = (float)(turns[i].axis[k] * turns[i].speed);
        s.hand[1] = s.head;
        pose_receive(&s, vr_time_us());
        /* The velocity comes in the axes of the room: the turn goes in on the left. */
        matrix wanted = times(turn(turns[i].axis[0], turns[i].axis[1], turns[i].axis[2],
                                   turns[i].speed * turns[i].ms / 1000.0), start);
        uint64_t when = s.time + (uint64_t)((int64_t)turns[i].ms * 1000);
        CHECK(ask(HEAD, FLOOR, when, 0, &a) == 1);
        SAME_TURN(orientation(&a), wanted, 0.002);
        ask(RIGHT, FLOOR, when, 0, &a);
        SAME_TURN(orientation(&a), wanted, 0.002);
    }
}

static void prediction_limits(void)
{
    avr_state s = standing();
    answer a;
    s.head.velocity[0] = 1;
    pose_receive(&s, vr_time_us());
    ask(HEAD, FLOOR, s.time + 5000000, 0, &a); /* at most 100 ms either way */
    NEAR(position(&a)[0], 0.1, 1e-5);
    ask(HEAD, FLOOR, s.time - 5000000, 0, &a);
    NEAR(position(&a)[0], -0.1, 1e-5);
    ask(HEAD, FLOOR, 0, 0, &a);
    NEAR(position(&a)[0], -0.1, 1e-5);
    s.time = UINT64_MAX;
    pose_receive(&s, vr_time_us());
    ask(HEAD, FLOOR, vr_time_us(), 0, &a);
    CHECK(fabsf(position(&a)[0]) <= 0.1001f, "%g", position(&a)[0]);
}

/* A fixed "prediction" or the one the headset measures, with no jumps and capped at 80 ms. */
static void prediction_extra(void)
{
    static const struct { int config, latency, wanted_ms; } cases[] = {
        {40, 5000, 40}, {0, 60000, 0}, {-1, 30000, 30}, {-1, 500000, 80}, {-1, -9000, 0},
        {100, 0, 80}, {-1, INT32_MIN, 0}, {-1, INT32_MAX, 80}};
    float last = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        g_config.prediction = cases[i].config;
        avr_state s = standing();
        answer a;
        s.head.velocity[0] = 1;
        s.latency_us = cases[i].latency;
        for (int n = 0; n < 500; n++) {
            pose_receive(&s, vr_time_us());
            ask(HEAD, FLOOR, s.time, 0, &a);
            CHECK(fabsf(position(&a)[0] - last) < 0.0026f, "jump of %g m", position(&a)[0] - last);
            last = position(&a)[0];
        }
        NEAR(last, cases[i].wanted_ms / 1000.0, 0.0001);
    }
}

static void recenter(void)
{
    avr_state s = standing();
    answer a;
    s.head.position[0] = 1, s.head.position[2] = 2;
    quat_of(0, 1, 0, M_PI / 2, s.head.orientation); /* looking towards -X */
    s.hand[1].position[0] = 0.5f, s.hand[1].position[1] = 1.1f, s.hand[1].position[2] = 2;
    memcpy(s.hand[1].orientation, s.head.orientation, 16);
    pose_receive(&s, vr_time_us());
    CHECK(ask(HEAD, LOCAL, s.time, 7, &a) == 1);
    SAME_PLACE(position(&a), 0, 0, 0, 1e-5);
    SAME_TURN(orientation(&a), turn(0, 1, 0, 0), 1e-5);
    ask(RIGHT, LOCAL, s.time, 7, &a); /* half a meter in front, half a meter below */
    SAME_PLACE(position(&a), 0, -0.5, -0.5, 1e-5);
    SAME_TURN(orientation(&a), turn(0, 1, 0, 0), 1e-5);
    ask(HEAD, FLOOR, s.time, 7, &a);
    SAME_PLACE(position(&a), 1, 1.6, 2, 1e-5);
    SAME_TURN(orientation(&a), turn(0, 1, 0, M_PI / 2), 1e-5);

    /* Walks 1 m forward and 0.3 to the right: the center does not move by itself. */
    s.head.position[0] = 0, s.head.position[2] = 1.7f;
    pose_receive(&s, vr_time_us());
    ask(HEAD, LOCAL, s.time, 7, &a);
    SAME_PLACE(position(&a), 0.3, 0, -1, 1e-5);

    /* The game recenters with the head tilted: only the turn around the vertical counts. */
    float y[4], x[4];
    quat_of(0, 1, 0, -0.6, y), quat_of(1, 0, 0, 0.4, x);
    s.head.orientation[0] = y[3] * x[0], s.head.orientation[1] = y[1] * x[3];
    s.head.orientation[2] = -y[1] * x[0], s.head.orientation[3] = y[3] * x[3];
    pose_receive(&s, vr_time_us());
    ask(HEAD, LOCAL, s.time, 8, &a);
    SAME_PLACE(position(&a), 0, 0, 0, 1e-5);
    SAME_TURN(orientation(&a), turn(1, 0, 0, 0.4), 1e-5);
    CHECK(ask(HEAD, FLOOR, s.time, 8, &a) == 1);
    SAME_PLACE(position(&a), 0, 1.6, 1.7, 1e-5);
    ask(HEAD, STANDING, s.time, 8, &a); /* centered like the local one, but from the floor */
    SAME_PLACE(position(&a), 0, 1.6, 0, 1e-5);
    SAME_TURN(orientation(&a), turn(1, 0, 0, 0.4), 1e-5);
    float floor[8];
    CHECK(pose_locate(STANDING, LOCAL, floor) == 1);
    SAME_PLACE(floor, 0, -1.6, 0, 1e-5);
}

static void eyes(void)
{
    static const struct { float distance, wanted; } cases[] = {
        {0.064f, 0.064f}, {0.058f, 0.058f}, {0, 0.063f}, {-1, 0.063f}, {1, 0.063f}, {NAN, 0.063f},
        {INFINITY, 0.063f}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        avr_state s = standing();
        answer a;
        s.eye_distance = cases[i].distance;
        quat_of(0, 1, 0, M_PI / 2, s.head.orientation); /* right is towards -Z */
        pose_receive(&s, vr_time_us());
        ask(HEAD, FLOOR, s.time, 0, &a);
        double half = cases[i].wanted / 2;
        SAME_PLACE((const float *)(a.bytes + 0xA0), 0, 1.6, half, 1e-5);
        SAME_PLACE((const float *)(a.bytes + 0xE0), 0, 1.6, -half, 1e-5);
        SAME_TURN((const float *)(a.bytes + 0xB0), turn(0, 1, 0, M_PI / 2), 1e-5);
        SAME_TURN((const float *)(a.bytes + 0xF0), turn(0, 1, 0, M_PI / 2), 1e-5);
    }
}

static void height(void)
{
    g_config.height_cm = 20;
    avr_state s = standing();
    answer a;
    pose_receive(&s, vr_time_us());
    ask(HEAD, FLOOR, s.time, 0, &a);
    SAME_PLACE(position(&a), 0, 1.8, 0, 1e-5);
    ask(LEFT, FLOOR, s.time, 0, &a);
    SAME_PLACE(position(&a), -0.2, 1.3, -0.4, 1e-5);
    ask(HEAD, LOCAL, s.time, 0, &a); /* counted from the head, the floor height does not show */
    SAME_PLACE(position(&a), 0, 0, 0, 1e-5);
    ask(LEFT, LOCAL, s.time, 0, &a);
    SAME_PLACE(position(&a), -0.2, -0.5, -0.4, 1e-5);
    /* The picture goes back to its real place in the headset's room. */
    avr_frame frame = {.orientation = {0, 0, 0, 1}, .position = {0, 1.8f, 0}};
    CHECK(pose_of_frame(s.time, &frame) == 1);
    SAME_PLACE(frame.position, 0, 1.6, 0, 1e-5);
    frame = (avr_frame){.orientation = {0, 0, 0, 1}};
    CHECK(pose_of_frame(1, &frame) == 1); /* no pose at that time: still, in the center */
    SAME_PLACE(frame.position, 0, 1.6, 0, 1e-5);
}

static void hand_angle(void)
{
    g_config.hand_angle = 30;
    avr_state s = standing();
    answer a;
    quat_of(0, 1, 0, 0.8, s.hand[0].orientation);
    pose_receive(&s, vr_time_us());
    ask(HEAD, FLOOR, s.time, 0, &a);
    SAME_TURN(orientation(&a), turn(0, 1, 0, 0), 1e-5);
    ask(LEFT, FLOOR, s.time, 0, &a);
    SAME_PLACE(position(&a), -0.2, 1.1, -0.4, 1e-5);
    SAME_TURN(orientation(&a), times(turn(0, 1, 0, 0.8), turn(1, 0, 0, M_PI / 6)), 1e-4);
    ask(RIGHT, FLOOR, s.time, 0, &a);
    SAME_TURN(orientation(&a), turn(1, 0, 0, M_PI / 6), 1e-4);
    g_config.hand_angle = -90;
    ask(RIGHT, FLOOR, s.time, 0, &a);
    SAME_TURN(orientation(&a), turn(1, 0, 0, -M_PI / 2), 1e-4);
}

/* A hand that trembles 9 times a second must come out smaller than it went in, and one that moves fast must
 * not fall behind: the worst of each, with the 72 ms of a real headset. */
static void hand_steady(void)
{
    double worst[2][2] = {{0}}; /* [steady][0 tremble, degrees; 1 fast, meters] */
    for (int steady = 0; steady < 2; steady++)
        for (int fast = 0; fast < 2; fast++) {
            g_config.hand_steady = steady * 50;
            g_config.prediction = -1;
            for (int n = 0; n < 600; n++) {
                double t = n / 120.0, w = 2 * M_PI * 9;
                avr_state s = standing();
                answer a;
                s.time = 50000000 + (uint64_t)(fast * 100000000) + (uint64_t)(t * 1000000);
                s.latency_us = 72000;
                if (fast) { /* 2 m/s back and forth */
                    s.hand[1].position[0] = (float)(0.5 * sin(4 * t));
                    s.hand[1].velocity[0] = (float)(2 * cos(4 * t));
                } else {
                    quat_of(1, 0, 0, 0.005 * sin(w * t), s.hand[1].orientation);
                    s.hand[1].angular_velocity[0] = (float)(0.005 * w * cos(w * t));
                }
                pose_receive(&s, vr_time_us());
                ask(HEAD, FLOOR, s.time, 0, &a);
                CHECK(ask(RIGHT, FLOOR, s.time, 0, &a) == 1);
                double off = fast ? fabs(position(&a)[0] - 0.5 * sin(4 * t))
                                  : fabs(2 * asin(orientation(&a)[0])) * 180 / M_PI;
                if (n > 240)
                    worst[steady][fast] = fmax(worst[steady][fast], off);
            }
        }
    printf("    tremble of 0.29 degrees: %.2f as it was, %.2f steady; fast hand off by %.0f mm, %.0f mm\n",
           worst[0][0], worst[1][0], worst[0][1] * 1000, worst[1][1] * 1000);
    CHECK(worst[0][0] > 1.0 && worst[1][0] < 0.2, "%g %g", worst[0][0], worst[1][0]);
    CHECK(worst[1][1] < 0.1, "%g", worst[1][1]);
}

/* The game may ask about the hand before the head. */
static void hand_angle_first(void)
{
    g_config.hand_angle = 30;
    avr_state s = standing();
    answer a;
    pose_receive(&s, vr_time_us());
    CHECK(ask(RIGHT, FLOOR, s.time, 0, &a) == 1);
    SAME_TURN(orientation(&a), turn(1, 0, 0, M_PI / 6), 1e-4);
}

static void locate(void)
{
    float out[8];
    CHECK(pose_locate(LOCAL, FLOOR, out) == 0); /* no center yet */
    g_config.height_cm = 10;
    avr_state s = standing();
    answer floor, local;
    s.head.position[0] = 0.7f, s.head.position[2] = -0.4f;
    quat_of(0, 1, 0, 1.1, s.head.orientation);
    pose_receive(&s, vr_time_us());
    ask(HEAD, LOCAL, s.time, 0, &local);
    s.hand[0].position[1] = 0.9f;
    pose_receive(&s, vr_time_us());
    ask(LEFT, FLOOR, s.time, 0, &floor);
    ask(LEFT, LOCAL, s.time, 0, &local);
    for (int back = 0; back < 2; back++) { /* the same hand, taken from one system to the other */
        const answer *from = back ? &floor : &local, *to = back ? &local : &floor;
        CHECK(pose_locate(back ? FLOOR : LOCAL, back ? LOCAL : FLOOR, out) == 1);
        matrix r = of_quat(out + 4);
        const float *p = position(from);
        double q[3];
        for (int i = 0; i < 3; i++)
            q[i] = out[i] + r.m[i][0] * p[0] + r.m[i][1] * p[1] + r.m[i][2] * p[2];
        SAME_PLACE(position(to), q[0], q[1], q[2], 1e-5);
        SAME_TURN(orientation(to), times(r, of_quat(orientation(from))), 1e-5);
    }
    for (uint32_t i = 0; i < 3; i++) {
        CHECK(pose_locate(i, i, out) == 1);
        SAME_PLACE(out, 0, 0, 0, 0);
        SAME_TURN(out + 4, turn(0, 1, 0, 0), 0);
    }
    pose_forget();
    CHECK(pose_locate(LOCAL, FLOOR, out) == 0);
}

static void old_or_lost(void)
{
    answer a;
    avr_state s = standing();
    CHECK(ask(HEAD, FLOOR, s.time, 0, &a) == 0); /* nothing arrived */
    CHECK(!pose_active());
    pose_receive(&s, vr_time_us());
    CHECK(ask(HEAD, FLOOR, s.time, 0, &a) == 1);
    host_skew += 900000;
    CHECK(ask(HEAD, FLOOR, vr_time_us(), 0, &a) == 1);
    host_skew += 200000;
    CHECK(ask(HEAD, FLOOR, vr_time_us(), 0, &a) == 0); /* 1 s with no answer: the controller counts */
    CHECK(ask(LEFT, FLOOR, vr_time_us(), 0, &a) == 0);
    for (size_t i = 0; i < sizeof(a); i++)
        CHECK(!a.bytes[i] || (i >= 0x10 && i < 0x18), "wrote at 0x%zx without a pose", i);
    pose_receive(&s, vr_time_us());
    CHECK(ask(HEAD, FLOOR, vr_time_us(), 0, &a) == 1);
    pose_forget();
    CHECK(ask(HEAD, FLOOR, vr_time_us(), 0, &a) == 0);

    s.hand[0].flags = 0;              /* hand out of sight */
    s.hand[1].flags = AVR_POSE_VALID; /* estimated: still good */
    pose_receive(&s, vr_time_us());
    CHECK(ask(LEFT, FLOOR, s.time, 0, &a) == 0);
    CHECK(ask(RIGHT, FLOOR, s.time, 0, &a) == 1);
    s.head.flags = 0;
    pose_receive(&s, vr_time_us());
    CHECK(ask(HEAD, FLOOR, s.time, 0, &a) == 0);
    s = standing();
    pose_receive(&s, vr_time_us());
    g_config.head = 0;
    CHECK(ask(HEAD, FLOOR, s.time, 0, &a) == 0);
    CHECK(ask(LEFT, FLOOR, s.time, 0, &a) == 1);
    g_config.head = 1, g_config.hands = 0;
    CHECK(ask(HEAD, FLOOR, s.time, 0, &a) == 1);
    CHECK(ask(LEFT, FLOOR, s.time, 0, &a) == 0);
}

static void refused(void)
{
    static const float bad[] = {NAN, INFINITY, -INFINITY, 1e9f, -1e30f};
    avr_state good = standing();
    answer a;
    pose_receive(&good, vr_time_us());
    ask(HEAD, FLOOR, good.time, 0, &a);
    for (int device = 0; device < 3; device++)
        for (int field = 0; field < 13; field++) {
            avr_state s = standing();
            s.head.position[0] = 0.5f;
            avr_pose *pose = device ? &s.hand[device - 1] : &s.head;
            ((float *)pose)[field] = bad[(device + field) % 5];
            pose_receive(&s, vr_time_us());
            CHECK(ask(HEAD, FLOOR, good.time, 0, &a) == 1);
            NEAR(position(&a)[0], 0, 0); /* the last good one stays */
        }
}

/* Any pose that gets through the door comes out finite, of unit length and with no arithmetic error. */
static void anything(void)
{
    srand(1);
    for (int n = 0; n < 20000; n++) {
        avr_state s = {.time = (uint64_t)rand() << (rand() % 34), .latency_us = rand() - rand(),
                       .eye_distance = (float)(rand() % 200) / 1000};
        float *v = (float *)&s.head;
        float scale = powf(10, (float)(rand() % 7) - 4);
        for (int device = 0; device < 3; device++) {
            for (int i = 0; i < 13; i++)
                v[device * 14 + i] = rand() % 9 ? ((float)(rand() % 2000) / 1000 - 1) * scale : 0;
            memcpy(v + device * 14 + 13, &(uint32_t){3}, 4);
        }
        g_config.height_cm = rand() % 301 - 100, g_config.hand_angle = rand() % 181 - 90;
        g_config.hand_steady = rand() % 101;
        g_config.prediction = rand() % 102 - 1;
        pose_receive(&s, vr_time_us());
        for (int device = 0; device < 3; device++) {
            answer a;
            CHECK(ask(device, (uint32_t)rand() % 4, (uint64_t)rand() << (rand() % 34),
                      (uint32_t)rand() % 3, &a) == 1);
            const float *q = orientation(&a), *p = position(&a);
            CHECK(isfinite(p[0]) && isfinite(p[1]) && isfinite(p[2]));
            NEAR(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3], 1, 1e-4);
        }
        avr_frame frame = {.orientation = {0, 0, 0, 1}};
        CHECK(pose_of_frame((uint64_t)rand() << (rand() % 34), &frame) == 1);
    }
}

static void of_frame(void)
{
    avr_frame frame = {.orientation = {0, 0, 0, 1}};
    CHECK(pose_of_frame(1000, &frame) == 0); /* no pose at all */
    avr_state s = standing();
    answer given[40];
    uint64_t base = s.time;
    for (int i = 0; i < 40; i++) {
        s.time = base + (uint64_t)i * 11000;
        s.head.position[0] = (float)i * 0.05f;
        quat_of(0, 1, 0, i * 0.02, s.head.orientation);
        pose_receive(&s, vr_time_us());
        ask(HEAD, LOCAL, s.time + 15000, 0, &given[i]);
    }
    for (int i = 0; i < 40; i++) { /* the layer comes back with the pose given, perhaps at another time */
        frame.residual_us = -1;
        memcpy(frame.position, position(&given[i]), 12);
        memcpy(frame.orientation, orientation(&given[i]), 16);
        CHECK(pose_of_frame(base + (uint64_t)i * 11000 + 15000 + 22000, &frame) == 1);
        NEAR(frame.position[0], i * 0.05, 1e-4);
        NEAR(frame.position[1], 1.6, 1e-4);
        SAME_TURN(frame.orientation, turn(0, 1, 0, i * 0.02), 1e-4);
        CHECK(frame.residual_us == 15000, "%d", frame.residual_us);
        /* a pose that is not ours: decided by the time */
        frame.position[0] = 50;
        CHECK(pose_of_frame(base + (uint64_t)i * 11000 + 15000, &frame) == 1);
        NEAR(frame.position[0], i * 0.05, 1e-4);
    }
}

/* A head almost at rest: a layer whose time is that of a neighbour still gets its own pose. */
static void of_frame_still(void)
{
    avr_state s = standing();
    answer given[40];
    float wanted[40];
    uint64_t base = s.time;
    for (int i = 0; i < 40; i++) {
        s.time = base + (uint64_t)i * 8333;
        s.head.position[0] = wanted[i] = (float)(i * 7 % 11) * 0.0002f;
        quat_of(0, 1, 0, (i * 5 % 13) * 0.0003, s.head.orientation);
        pose_receive(&s, vr_time_us());
        ask(HEAD, LOCAL, s.time, 0, &given[i]);
    }
    for (int i = 2; i < 38; i++) {
        avr_frame frame = {0};
        memcpy(frame.position, position(&given[i]), 12);
        memcpy(frame.orientation, orientation(&given[i]), 16);
        CHECK(pose_of_frame(base + (uint64_t)(i + 2) * 8333, &frame) == 1);
        NEAR(frame.position[0], wanted[i], 1e-6);
        SAME_TURN(frame.orientation, turn(0, 1, 0, (i * 5 % 13) * 0.0003), 1e-6);
    }
}

int main(void)
{
    static const struct { const char *name; void (*test)(void); } cases[] = {
        {"prediction with linear velocity", linear},
        {"prediction with angular velocity", angular},
        {"prediction limit", prediction_limits},
        {"fixed and measured prediction", prediction_extra},
        {"recenter", recenter},
        {"distance between the eyes", eyes},
        {"height_cm", height},
        {"hand_angle", hand_angle},
        {"hands held steady", hand_steady},
        {"hand_angle with the hand read before the head", hand_angle_first},
        {"between local and floor", locate},
        {"old or lost pose", old_or_lost},
        {"NaN, infinity and absurd values", refused},
        {"random poses", anything},
        {"pose of the frame that comes back", of_frame},
        {"pose of the frame, head almost at rest", of_frame_still},
    };
    base_config();
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++)
        run_case(cases[i].name, cases[i].test);
    return finish("pose");
}
