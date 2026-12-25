// SPDX-License-Identifier: GPL-3.0-or-later
//
// The app's panel: what is on it and what each touch does. Knows nothing about OpenXR: it gets a
// point on its surface and whether the trigger is down.
#pragma once

#include "checkup.hpp"
#include "numbers.hpp"
#include "settings.hpp"
#include "ui.hpp"

#include <algorithm>
#include <cstdio>
#include <functional>

struct PanelPointer {
    bool on = false, down = false; // on = the laser hits the panel
    float x = 0, y = 0;
};

struct PanelView { // what there is to show
    bool linked = false, game_video = false; // game_video = the picture comes from the game
    bool screen_asked = false;
    bool loading = false; // the game has sent only black for a while
    std::string ps5;
    Console::Values summary;
    Traffic traffic;
    uint32_t latency_us = 0;
    DeviceFacts facts;
    int rate = 0; // Hz in use
    bool cooling = false; // hot: the automatic performance took some speed away
    bool testing = false;
    float progress = 0;
    bool marked = false; // a moment ago
    std::vector<Check> checks;
    const char *update = ""; // the text for what the update of the app is doing, "" = nothing
    bool update_busy = false;
    std::string clock;                       // the time now
    uint32_t held = 0;                       // AVR_BUTTON_* down now, wherever the controllers point
    float trigger[2] = {}, grip[2] = {};
    float eyes = 0;                          // how high the head is from the floor, m; 0 = unknown
};

// Whether version a came after b ("0.2.0"); an empty one never did.
inline bool newer(const std::string &a, const std::string &b)
{
    int x[3] = {}, y[3] = {};
    sscanf(a.c_str(), "%d.%d.%d", &x[0], &x[1], &x[2]);
    sscanf(b.c_str(), "%d.%d.%d", &y[0], &y[1], &y[2]);
    return std::lexicographical_compare(y, y + 3, x, x + 3) && !b.empty();
}

struct PanelAsk { // what the person did in this frame
    uint32_t buttons = 0; // DualSense, while held
    bool close = false, recenter = false, test = false, mark = false, guide = false, visit = false;
    bool tick = false, press = false; // something new under the laser; something pressed
    bool update_ps5 = false, update_app = false;
    int screen = -1; // 1 = show the PS5 screen, 0 = back to automatic
    std::string level, audio; // as config.ini calls them
};

// The numbers over the game: a surface of their own, of which draw_numbers uses the first lines. Returns how many.
constexpr int NUMBERS_WIDTH = 380, NUMBERS_ROW = 32, NUMBERS_ROWS = 11, NUMBERS_EDGE = 14;
constexpr int NUMBERS_HEIGHT = NUMBERS_ROWS * NUMBERS_ROW + 2 * NUMBERS_EDGE;
struct NumbersView {
    Numbers::Now now;
    bool all = false, game = false; // all = every number; game = the picture comes from the game
    int battery = -1;
    bool charging = false;
    int heat = 0;
};
int draw_numbers(Ui &ui, const NumbersView &view, const std::function<std::string(const std::string &)> &text);

class Panel {
public:
    static constexpr int WIDTH = 1280, HEIGHT = 800;
    using Texts = std::function<std::string(const std::string &)>;

    Panel(Ui &ui, Settings &settings, Texts text) : ui_(ui), settings_(settings), text_(std::move(text)) {}
    void open() // a trigger already down does not click
    {
        active_ = 0;
        was_down_ = true;
        guide_ = Guide::None;
    }
    void show_test()
    {
        tab_ = CONNECTION;
        test_page_ = true;
    }
    // Only the drawing of the controllers, until the panel opens again; then the shortcut of the panel, for the person to
    // try it once; and that it worked.
    enum class Guide { None, Drawing, Trying, Done };
    void show_guide(Guide step = Guide::Drawing) { guide_ = step; }
    Guide guide() const { return guide_; }
    PanelAsk draw(const PanelView &view, const PanelPointer &pointer, float seconds);

private:
    enum { HOME, SCREEN, PICTURE, COMFORT, CONTROLLERS, ROOM, CONNECTION, PAGES };

    bool touch(uint32_t id, const Box &at, bool enabled); // true = clicked now
    bool button(uint32_t id, const Box &at, const std::string &label, bool accent, bool enabled = true, float size = 27);
    // The option clicked now, or -1.
    int choice(uint32_t id, const Box &at, const std::vector<std::string> &options, int chosen, bool enabled = true);
    void card(float y, float tall);
    // One setting: its name and what it does on the left, under one another, and what changes it on the right.
    void label(float y, float tall, const std::string &name, const std::string &help, bool enabled = true, bool reopen = false);
    void slider(uint32_t id, float y, float tall, const char *name, const std::string &help, const std::string &shown,
                float &value, float low, float high, float step);
    // Which option was clicked now, or -1. What is written under the name is about the option pointed at, or else the one
    // in use: name.0_d, name.1_d, or name_d for all of them; or help, if given. reopen = a VR game takes it when it opens.
    int row(uint32_t id, float y, const char *name, const std::vector<std::string> &options, int chosen, bool enabled = true,
            bool reopen = false, const std::string &help = "");
    void setting(uint32_t id, float y, const char *name, const std::vector<std::string> &options, int &value);
    std::vector<std::string> options(const char *name, int count) const; // name.0, name.1...
    float glow(uint32_t id, float target); // a value that follows target smoothly
    std::string phrase(const std::string &key, const std::string &value) const;
    enum class Offer { None, Ps5, App };
    static Offer offer(const PanelView &view);
    void version(const PanelView &view, float y);

    void menu_mark(float x, float y, float size, const Tint &color); // the three lines of the menu button
    void controllers(float x, float y, float scale); // 904 x 240 points, times scale
    void combinations(float x, float y, float wide, float height, float size);

    void rail(bool notice);
    void status(const PanelView &view, float right); // the time and the battery, ending there
    void draw_guide(const PanelView &view);
    void page_home(const PanelView &view);
    void page_screen();
    void page_picture(const PanelView &view);
    void page_comfort(const PanelView &view);
    void page_controllers();
    void page_room(const PanelView &view);
    void page_connection(const PanelView &view);
    void page_test(const PanelView &view);
    // What was asked of the PS5 shows at once; the PS5 confirms a moment later.
    struct Asked {
        std::string value;
        float until = 0;
    };
    std::string told(const PanelView &view, const char *key, Asked &asked) const; // "" = the PS5 did not say

    Ui &ui_;
    Settings &settings_;
    Texts text_;
    PanelPointer pointer_;
    PanelAsk ask_;
    int tab_ = HOME;
    bool test_page_ = false;
    Guide guide_ = Guide::None;
    uint32_t held_ = 0; // as in PanelView
    float trigger_[2] = {}, grip_[2] = {};
    uint32_t active_ = 0, hovered_ = 0;
    bool was_down_ = true, pressed_ = false, released_ = false;
    float seconds_ = 0, clock_ = 0;
    std::map<uint32_t, float> glows_;
    Asked level_, audio_;
    float visit_until_ = 0;
    float loss_ = 0, frames_ = 60; // of the last seconds: part of the packets, pictures a second
};
