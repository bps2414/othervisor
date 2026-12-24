// SPDX-License-Identifier: GPL-3.0-or-later
//
// The app of the headset on a computer: quest/src as it is, over stand-ins for Android (android.cpp), for OpenXR
// (openxr.cpp) and for the person (window.cpp). To see the panel, the menus and the picture and to follow what the
// app does with the network; how it feels, how fast the headset is and how it gets hot only the headset tells.
//
// What it is told, from tools/bench/pc.py:
//   OTHERVISOR_DESKTOP    folder with "properties" (name value, one a line: what setprop does on the headset), data/
//                         and the photos
//   OTHERVISOR_FONT       brand/Onest.ttf
//   OTHERVISOR_VIEW       tangents of the left eye: outer inner up down
//   OTHERVISOR_RATES      display rates, as 72,80,90,120
//   OTHERVISOR_MOTION     movement to play back, in turns; OTHERVISOR_MOTION_OUT writes the movement of this run
//   OTHERVISOR_HIDDEN     1 = no window and no sound; OTHERVISOR_VIDEO writes what the window shows to this file
#pragma once

#undef eglGetProcAddress
#undef glShaderSource

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

struct Vec {
    float x = 0, y = 0, z = 0;
};
struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
};
struct Pose {
    Quat q;
    Vec p;
};

inline Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec operator*(Vec a, float by) { return {a.x * by, a.y * by, a.z * by}; }
inline Quat operator*(Quat a, Quat b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Quat back(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }
inline Vec turn(Quat q, Vec v)
{
    Quat out = q * Quat{v.x, v.y, v.z, 0} * back(q);
    return {out.x, out.y, out.z};
}
inline Pose operator*(Pose a, Pose b) { return {a.q * b.q, a.p + turn(a.q, b.p)}; }
inline Pose back(Pose a) { return {back(a.q), turn(back(a.q), a.p) * -1}; }
inline Quat around_y(float angle) { return {0, std::sin(angle / 2), 0, std::cos(angle / 2)}; }
inline Quat around_x(float angle) { return {std::sin(angle / 2), 0, 0, std::cos(angle / 2)}; }
inline Quat looking(Vec d) // -z towards d
{
    return around_y(std::atan2(-d.x, -d.z)) * around_x(std::atan2(d.y, std::hypot(d.x, d.z)));
}

// Everything the person does, at one moment. Buttons as in AVR_BUTTON_*.
struct Person {
    double at = 0; // s
    Pose head{{}, {0, 1.6f, 0}}, hand[2]; // left, right; on the floor of the room
    uint32_t buttons = 0, touched = 0;
    float stick[2][2] = {}, trigger[2] = {}, grip[2] = {};
};

double now_s(); // CLOCK_MONOTONIC
std::string option(const char *name, const char *otherwise = "");

// ---- window.cpp ----
void window_open(int width, int height);
void window_events();                      // once per turn of the loop of the app
void window_show(const uint32_t *pixels);  // RGBA, lowest row first
bool window_both();                        // both eyes instead of the left one
bool window_closed();
bool window_asleep();                      // nobody wears it
void window_sound(void (*fill)(void *self, void *data, int frames), void *self); // null = stops
Person person_at(double when);             // played back, or what mouse and keyboard did
Vec person_speed(double when, int what, Vec &spin); // of the head (-1) or of a hand
int push_haptic(int hand, float strength);

// ---- android.cpp ----
void desktop_app(struct android_app *app);
void app_finish();
// What the decoder made: uploaded to the texture bound now.
void upload_picture(const void *buffer);
