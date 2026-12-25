// SPDX-License-Identifier: GPL-3.0-or-later
//
// A small canvas for the panel: rounded boxes, text and icons, drawn with OpenGL ES. A picture is
// described from scratch every frame and only painted when the description changed.
#pragma once

#include "android.hpp"

#include <GLES3/gl3.h>
#include <map>
#include <string>
#include <vector>

struct Tint { // sRGB, 0 to 1, alpha not multiplied
    float r = 0, g = 0, b = 0, a = 0;
    Tint fade(float by) const { return {r, g, b, a * by}; }
};
constexpr Tint tint(uint32_t rgb, float alpha = 1)
{
    return {static_cast<float>(rgb >> 16 & 255) / 255.0f, static_cast<float>(rgb >> 8 & 255) / 255.0f,
            static_cast<float>(rgb & 255) / 255.0f, alpha};
}
inline Tint blend(const Tint &a, const Tint &b, float t)
{
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

struct Box {
    float x, y, w, h; // from the top left corner
    bool has(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

enum class Icon { Home, Screen, Picture, Person, Sound, Wifi, Close, Good, Warn, Cross, Circle, Square, Triangle, Globe, Hand, Count };
enum class Align { Left, Center, Right };

class Ui {
public:
    bool start(Java &java); // with the OpenGL context active
    void begin();
    void box(const Box &at, float radius, const Tint &top, const Tint &bottom, const Tint &edge = {}, float edge_width = 0);
    void box(const Box &at, float radius, const Tint &fill) { box(at, radius, fill, fill); }
    // y = baseline. Shrinks to fit room, if given. Returns the width.
    float text(float x, float y, const std::string &words, float size, int weight, const Tint &color,
               Align align = Align::Left, float room = 0);
    // Breaks lines at room. Returns the baseline of the line after the last one.
    float paragraph(float x, float y, float room, const std::string &words, float size, int weight,
                    const Tint &color, float line_height = 1.35f);
    // For what changes all the time: each letter is drawn once and used again. Returns the width.
    float digits(float right, float y, const std::string &words, float size, int weight, const Tint &color);
    void icon(Icon which, float x, float y, float size, const Tint &color); // x, y = middle
    float measure(const std::string &words, float size, int weight);

    bool changed() const { return !painted_ || commands_ != last_; }
    void paint(GLuint target, int width, int height);

private:
    struct Command {
        Box at;
        float radius, edge_width;
        Tint top, bottom, edge;
        GLuint mask; // 0 = box
        bool operator==(const Command &other) const;
    };
    struct Word {
        GLuint texture;
        float width, height, baseline;
        uint32_t used;
    };
    const Word &word(const std::string &words, float size, int weight);

    Java *java_ = nullptr;
    GLuint program_ = 0, framebuffer_ = 0, corners_ = 0;
    GLint at_ = -1, canvas_ = -1, size_ = -1, shape_ = -1, top_ = -1, bottom_ = -1, edge_ = -1;
    GLuint icons_[static_cast<int>(Icon::Count)] = {};
    std::map<std::string, Word> words_;
    std::map<std::string, float> widths_;
    std::vector<Command> commands_, last_;
    bool painted_ = false;
    uint32_t turn_ = 0;
};
