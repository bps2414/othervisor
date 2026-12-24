// SPDX-License-Identifier: GPL-3.0-or-later
//
// The window, the sound and the person: mouse and keyboard, or a movement played back. SDL 2 is only opened when it
// runs; the few structures of it used here have not changed since 2.0.
#include "desktop.hpp"

#include "../../protocol/stream_proto.h"

#include <android/log.h>
#include <sys/system_properties.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <dlfcn.h>
#include <mutex>
#include <set>
#include <thread>
#include <atomic>
#include <unistd.h>

#define LOG(...) __android_log_print(0, "Desktop", __VA_ARGS__)

namespace {

union Event { // SDL_Event
    uint32_t type;
    struct { uint32_t type, time, window; uint8_t event, pad[3]; int32_t a, b; } window;
    struct { uint32_t type, time, window; uint8_t state, repeat, pad[2]; int32_t scancode, sym; } key;
    struct { uint32_t type, time, window, which, state; int32_t x, y, dx, dy; } motion;
    struct { uint32_t type, time, window, which; uint8_t button, state, clicks, pad; int32_t x, y; } button;
    uint8_t whole[128];
};
struct AudioSpec {
    int rate;
    uint16_t format;
    uint8_t channels, silence;
    uint16_t samples, pad;
    uint32_t size;
    void (*fill)(void *, uint8_t *, int);
    void *self;
};

struct Sdl {
    int (*init)(uint32_t);
    void *(*create_window)(const char *, int, int, int, int, uint32_t);
    void *(*create_renderer)(void *, int, uint32_t);
    void *(*create_texture)(void *, uint32_t, int, int, int);
    void (*destroy_texture)(void *);
    int (*update)(void *, const void *, const void *, int);
    int (*copy)(void *, void *, const void *, const void *, double, const void *, int);
    void (*present)(void *);
    int (*poll)(Event *);
    void (*get_size)(void *, int *, int *);
    void (*set_size)(void *, int, int);
    void (*set_title)(void *, const char *);
    uint32_t (*open_audio)(const char *, int, const AudioSpec *, AudioSpec *, int);
    void (*pause_audio)(uint32_t, int);
    void (*close_audio)(uint32_t);
    const char *(*error)();
    void *window = nullptr, *renderer = nullptr, *texture = nullptr;

    bool open()
    {
        void *library = dlopen("libSDL2-2.0.so.0", RTLD_NOW);
        if (!library) {
            LOG("window: no SDL 2 (libsdl2-2.0-0)");
            return false;
        }
        auto load = [library](auto &function, const char *name) {
            function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(dlsym(library, name));
        };
        load(init, "SDL_Init"), load(create_window, "SDL_CreateWindow"), load(create_renderer, "SDL_CreateRenderer");
        load(create_texture, "SDL_CreateTexture"), load(destroy_texture, "SDL_DestroyTexture"), load(update, "SDL_UpdateTexture");
        load(copy, "SDL_RenderCopyEx"), load(present, "SDL_RenderPresent"), load(poll, "SDL_PollEvent");
        load(get_size, "SDL_GetWindowSize"), load(set_size, "SDL_SetWindowSize"), load(set_title, "SDL_SetWindowTitle");
        load(open_audio, "SDL_OpenAudioDevice"), load(pause_audio, "SDL_PauseAudioDevice"), load(close_audio, "SDL_CloseAudioDevice");
        load(error, "SDL_GetError");
        return true;
    }
} g_sdl;

int g_width, g_height;
bool g_closed, g_both, g_asleep, g_window;
std::set<int> g_down; // scancodes held
bool g_mouse[4];
float g_cursor[2] = {0.5f, 0.5f}, g_yaw, g_pitch, g_view[4] = {1.3f, 0.9f, 1.0f, 1.1f};
Vec g_at{0, 1.6f, 0};
std::mutex g_mutex; // of the movement: the sound and the network never ask, but the end may come from another thread
std::deque<Person> g_live;
std::vector<Person> g_played;
FILE *g_written;
double g_start;

// SDL scancodes
enum { A = 4, B = 5, C = 6, D = 7, E = 8, F = 9, G = 10, I = 12, J = 13, K = 14, L = 15, M = 16, P = 19, Q = 20, R = 21, S = 22,
       T = 23, V = 25, W = 26, X = 27, Y = 28, ENTER = 40, ESCAPE = 41, BACKSPACE = 42, TAB = 43, SPACE = 44, F1 = 58, F2 = 59,
       RIGHT = 79, LEFT = 80, DOWN = 81, UP = 82, SHIFT = 225 };

const char HELP[] = "Othervisor on this computer: mouse points, left button = trigger, right button looks, WASD QE walk, arrows and IJKL = sticks, "
                    "Tab = panel, Space = A, B, X, Y, M = menu, T G F = left trigger and grips, C V = stick clicks, F1 = both eyes, "
                    "P = takes the headset off, Esc = closes";

Quat between(Quat a, Quat b, float t)
{
    float near = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w, sign = near < 0 ? -1.0f : 1.0f;
    Quat q{a.x + (b.x * sign - a.x) * t, a.y + (b.y * sign - a.y) * t, a.z + (b.z * sign - a.z) * t, a.w + (b.w * sign - a.w) * t};
    float size = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return {q.x / size, q.y / size, q.z / size, q.w / size};
}
Person between(const Person &a, const Person &b, double when)
{
    // A little past the last one, as a headset guesses ahead.
    float t = b.at > a.at ? static_cast<float>(std::clamp((when - a.at) / (b.at - a.at), 0.0, 4.0)) : 1;
    Person out = t < 1 ? a : b; // buttons do not mix
    auto mix = [t](const Pose &x, const Pose &y) { return Pose{between(x.q, y.q, t), x.p + (y.p - x.p) * t}; };
    out.at = when;
    out.head = mix(a.head, b.head);
    for (int hand = 0; hand < 2; hand++)
        out.hand[hand] = mix(a.hand[hand], b.hand[hand]);
    return out;
}

// One line per moment: seconds, head, left hand, right hand (position and turn of each), buttons and touches in hex,
// sticks, triggers, grips. Only the seconds and the head are needed.
void read_motion(const std::string &path)
{
    FILE *file = fopen(path.c_str(), "r");
    if (!file) {
        LOG("movement: %s does not open", path.c_str());
        return;
    }
    char line[1024];
    while (fgets(line, sizeof(line), file)) {
        Person p;
        Pose *poses[3] = {&p.head, &p.hand[0], &p.hand[1]};
        float v[21];
        int used = 0, count = 0;
        const char *at = line;
        if (sscanf(at, "%lf%n", &p.at, &used) != 1)
            continue;
        for (at += used; count < 21 && sscanf(at, "%f%n", &v[count], &used) == 1; count++)
            at += used;
        if (count < 7)
            continue;
        for (int i = 0; i < 3; i++)
            if (count >= i * 7 + 7)
                *poses[i] = {{v[i * 7 + 3], v[i * 7 + 4], v[i * 7 + 5], v[i * 7 + 6]}, {v[i * 7], v[i * 7 + 1], v[i * 7 + 2]}};
        if (count < 21)
            for (int hand = 0; hand < 2; hand++)
                p.hand[hand] = p.head * Pose{{}, {hand ? 0.2f : -0.2f, -0.3f, -0.35f}};
        sscanf(at, "%x %x %f %f %f %f %f %f %f %f", &p.buttons, &p.touched, &p.stick[0][0], &p.stick[0][1], &p.stick[1][0],
               &p.stick[1][1], &p.trigger[0], &p.trigger[1], &p.grip[0], &p.grip[1]);
        g_played.push_back(p);
    }
    fclose(file);
    if (g_played.size() < 2)
        g_played.clear();
    double first = g_played.empty() ? 0 : g_played.front().at;
    for (Person &p : g_played)
        p.at -= first;
    LOG("movement: %zu moments, %.1f s", g_played.size(), g_played.empty() ? 0 : g_played.back().at);
}

void write_motion(const Person &p)
{
    fprintf(g_written, "%.4f", p.at - g_start);
    for (const Pose *pose : {&p.head, &p.hand[0], &p.hand[1]})
        fprintf(g_written, " %.5f %.5f %.5f %.6f %.6f %.6f %.6f", pose->p.x, pose->p.y, pose->p.z, pose->q.x, pose->q.y, pose->q.z, pose->q.w);
    fprintf(g_written, " %x %x %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f\n", p.buttons, p.touched, p.stick[0][0], p.stick[0][1],
            p.stick[1][0], p.stick[1][1], p.trigger[0], p.trigger[1], p.grip[0], p.grip[1]);
}

Person played(double when)
{
    double length = g_played.back().at, at = std::fmod(std::max(when - g_start, 0.0), length);
    auto next = std::upper_bound(g_played.begin() + 1, g_played.end() - 1, at, [](double t, const Person &p) { return t < p.at; });
    Person out = between(*(next - 1), *next, at);
    out.at = when;
    return out;
}

void start()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    g_start = now_s();
    sscanf(option("OTHERVISOR_VIEW").c_str(), "%f %f %f %f", &g_view[0], &g_view[1], &g_view[2], &g_view[3]);
    if (std::string path = option("OTHERVISOR_MOTION"); !path.empty())
        read_motion(path);
    if (std::string path = option("OTHERVISOR_MOTION_OUT"); !path.empty())
        g_written = fopen(path.c_str(), "w");
    Person first;
    first.at = g_start;
    g_live.push_back(first);
}

// What mouse and keyboard hold now, added to the movement.
void step()
{
    static double last = now_s();
    double now = now_s();
    if (now - last < 0.002)
        return;
    auto passed = static_cast<float>(std::min(now - last, 0.1));
    last = now;
    auto held = [](int key) { return g_down.count(key) ? 1.0f : 0.0f; };
    float walk = (held(SHIFT) > 0 ? 3.0f : 1.0f) * passed;
    g_at = g_at + turn(around_y(g_yaw), {(held(D) - held(A)) * walk, 0, (held(S) - held(W)) * walk});
    g_at.y = std::clamp(g_at.y + (held(E) - held(Q)) * walk * 0.5f, 0.3f, 2.2f);
    Person p;
    p.at = now;
    p.head = {around_y(g_yaw) * around_x(g_pitch), g_at};
    // The right hand aims at what is under the mouse, 1.5 m ahead.
    float across = g_both ? std::fmod(g_cursor[0] * 2, 1.0f) : g_cursor[0];
    Vec look = turn(p.head.q, {-g_view[0] + across * (g_view[0] + g_view[1]), g_view[2] - g_cursor[1] * (g_view[2] + g_view[3]), -1});
    for (int hand = 0; hand < 2; hand++) {
        Pose at = Pose{around_y(g_yaw), g_at} * Pose{{}, {hand ? 0.2f : -0.2f, -0.35f, -0.3f}};
        p.hand[hand] = {looking(g_at + look * 1.5f - at.p), at.p};
    }
    bool panel = held(TAB) > 0;
    for (auto [key, bit] : {std::pair<int, uint32_t>{SPACE, AVR_BUTTON_A}, {ENTER, AVR_BUTTON_A}, {B, AVR_BUTTON_B}, {BACKSPACE, AVR_BUTTON_B},
                            {X, AVR_BUTTON_X}, {Y, AVR_BUTTON_Y}, {M, AVR_BUTTON_MENU}, {C, AVR_BUTTON_STICK_LEFT}, {V, AVR_BUTTON_STICK_RIGHT}})
        p.buttons |= held(key) > 0 ? bit : 0;
    if (panel)
        p.buttons |= AVR_BUTTON_STICK_LEFT | AVR_BUTTON_STICK_RIGHT;
    p.stick[0][0] = held(RIGHT) - held(LEFT), p.stick[0][1] = held(UP) - held(DOWN);
    p.stick[1][0] = held(L) - held(J), p.stick[1][1] = held(I) - held(K);
    p.trigger[0] = std::max(held(T), panel ? 1.0f : 0.0f), p.trigger[1] = g_mouse[1] || panel ? 1 : 0;
    p.grip[0] = held(G), p.grip[1] = std::max(held(F), g_mouse[2] ? 1.0f : 0.0f);
    std::lock_guard lock(g_mutex);
    g_live.push_back(p);
    while (g_live.size() > 64)
        g_live.pop_front();
}

// ---- sound ----
uint32_t g_audio;
std::thread g_silent;
std::atomic<bool> g_silent_on;

} // namespace

Person person_at(double when)
{
    start();
    std::lock_guard lock(g_mutex);
    if (!g_played.empty())
        return played(when);
    if (g_live.size() < 2)
        return g_live.back();
    size_t i = g_live.size() - 1;
    while (i > 1 && g_live[i - 1].at > when)
        i--;
    return between(g_live[i - 1], g_live[i], std::min(when, g_live.back().at + 0.03));
}

Vec person_speed(double when, int what, Vec &spin)
{
    constexpr double STEP = 0.01;
    Person a = person_at(when - STEP), b = person_at(when);
    const Pose &from = what < 0 ? a.head : a.hand[what], &to = what < 0 ? b.head : b.hand[what];
    if (std::hypot(to.p.x - from.p.x, to.p.y - from.p.y, to.p.z - from.p.z) > 0.2f) { // the movement began again
        spin = {};
        return {};
    }
    Quat turned = to.q * back(from.q);
    float by = (turned.w < 0 ? -2.0f : 2.0f) / static_cast<float>(STEP);
    spin = {turned.x * by, turned.y * by, turned.z * by};
    return (to.p - from.p) * (1 / static_cast<float>(STEP));
}

void window_open(int width, int height)
{
    start();
    g_width = width, g_height = height;
    if (option("OTHERVISOR_HIDDEN") == "1" || !g_sdl.open())
        return;
    if (g_sdl.init(0x20)) {
        LOG("window: %s", g_sdl.error());
        return;
    }
    constexpr int CENTER = 0x2FFF0000;
    constexpr uint32_t RESIZABLE = 0x20, SOFTWARE = 1;
    g_sdl.window = g_sdl.create_window("Othervisor", CENTER, CENTER, width, height, RESIZABLE);
    g_sdl.renderer = g_sdl.window ? g_sdl.create_renderer(g_sdl.window, -1, SOFTWARE) : nullptr;
    g_window = g_sdl.renderer != nullptr;
    LOG("window: %s", g_window ? "open" : g_sdl.error());
    LOG("%s", HELP);
}

void window_events()
{
    start();
    char value[PROP_VALUE_MAX] = "";
    if (__system_property_get("desktop.both", value) > 0)
        g_both = *value == '1';
    if (__system_property_get("desktop.sleep", value) > 0)
        g_asleep = *value == '1';
    if (__system_property_get("desktop.quit", value) > 0)
        g_closed = true;
    Event event;
    while (g_window && g_sdl.poll(&event)) {
        if (event.type == 0x100) {
            g_closed = true;
        } else if (event.type == 0x300 || event.type == 0x301) {
            int key = event.key.scancode;
            if (event.type == 0x301) {
                g_down.erase(key);
            } else if (!event.key.repeat) {
                g_down.insert(key);
                g_closed |= key == ESCAPE;
                g_both ^= key == F1;
                g_asleep ^= key == P;
            }
        } else if (event.type == 0x400) {
            int width = 1, height = 1;
            g_sdl.get_size(g_sdl.window, &width, &height);
            g_cursor[0] = static_cast<float>(event.motion.x) / static_cast<float>(width);
            g_cursor[1] = static_cast<float>(event.motion.y) / static_cast<float>(height);
            if (g_mouse[3]) {
                g_yaw -= static_cast<float>(event.motion.dx) * 0.003f;
                g_pitch = std::clamp(g_pitch - static_cast<float>(event.motion.dy) * 0.003f, -1.5f, 1.5f);
            }
        } else if (event.type == 0x401 || event.type == 0x402) {
            if (event.button.button < 4)
                g_mouse[event.button.button] = event.type == 0x401;
        } else if (event.type == 0x200 && event.window.event == 13) { // another window is in use: nothing stays held
            g_down.clear();
            memset(g_mouse, 0, sizeof(g_mouse));
        }
    }
    step();
    if (g_written && !g_closed)
        write_motion(person_at(now_s()));
    else if (g_written)
        fclose(g_written), g_written = nullptr;
}

void window_show(const uint32_t *pixels)
{
    if (!g_window)
        return;
    static int made = 0;
    int width = g_width * (g_both ? 2 : 1);
    if (made != width) {
        if (g_sdl.texture)
            g_sdl.destroy_texture(g_sdl.texture);
        constexpr uint32_t RGBA = 0x16762004;
        g_sdl.texture = g_sdl.create_texture(g_sdl.renderer, RGBA, 1, width, g_height);
        g_sdl.set_size(g_sdl.window, width, g_height);
        made = width;
    }
    g_sdl.update(g_sdl.texture, nullptr, pixels, width * 4);
    g_sdl.copy(g_sdl.renderer, g_sdl.texture, nullptr, nullptr, 0, nullptr, 2); // the lowest row came first
    g_sdl.present(g_sdl.renderer);
}

bool window_both() { return g_both; }
bool window_closed() { return g_closed; }
bool window_asleep() { return g_asleep; }

int push_haptic(int hand, float strength)
{
    static float last[2];
    if (std::fabs(last[hand] - strength) > 0.3f)
        LOG("vibration: %s %.0f%%", hand ? "right" : "left", strength * 100);
    last[hand] = strength;
    return 0;
}

void window_sound(void (*fill)(void *, void *, int), void *self)
{
    static void (*filler)(void *, void *, int);
    if (g_audio)
        g_sdl.close_audio(g_audio);
    g_audio = 0;
    g_silent_on = false;
    if (g_silent.joinable())
        g_silent.join();
    filler = fill;
    if (!fill)
        return;
    if (option("OTHERVISOR_HIDDEN") != "1" && g_sdl.open() && !g_sdl.init(0x10)) {
        AudioSpec wanted{48000, 0x8010, 2, 0, 480, 0, 0, [](void *self, uint8_t *data, int size) { filler(self, data, size / 4); }, self}, got;
        g_audio = g_sdl.open_audio(nullptr, 0, &wanted, &got, 0);
        if (g_audio) {
            g_sdl.pause_audio(g_audio, 0);
            return;
        }
        LOG("sound: %s", g_sdl.error());
    }
    // Nobody listens, but the app still counts on being asked for sound.
    g_silent_on = true;
    g_silent = std::thread([self] {
        int16_t data[960];
        for (double next = now_s(); g_silent_on; next += 0.01) {
            filler(self, data, 480);
            if (double left = next + 0.01 - now_s(); left > 0)
                usleep(static_cast<useconds_t>(left * 1e6));
        }
    });
}
