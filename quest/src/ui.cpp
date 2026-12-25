// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui.hpp"

#include "log.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr int ICON_SIZE = 128;
constexpr size_t WORD_LIMIT = 400;

const char VERTEX[] = R"(#version 300 es
layout(location = 0) in vec2 corner; // 0 to 1
uniform vec4 at;      // x, y, width, height, from the top left
uniform vec2 canvas;
out highp vec2 inside; // points from the middle of the box
out vec2 uv;
void main() {
    vec2 p = at.xy + corner * at.zw;
    inside = p - at.xy - at.zw * 0.5;
    uv = corner;
    gl_Position = vec4(p.x / canvas.x * 2.0 - 1.0, 1.0 - p.y / canvas.y * 2.0, 0.0, 1.0);
}
)";

// The target is sRGB: colors leave linear, already multiplied by alpha.
const char FRAGMENT[] = R"(#version 300 es
precision highp float;
uniform vec2 size;
uniform vec3 shape;   // radius, edge width, 1 = coverage comes from the mask
uniform vec4 top, bottom, edge;
uniform sampler2D mask;
in highp vec2 inside;
in vec2 uv;
out vec4 color;
vec4 linear(vec4 c) {
    return vec4(mix(c.rgb / 12.92, pow((c.rgb + 0.055) / 1.055, vec3(2.4)), step(0.04045, c.rgb)), c.a);
}
void main() {
    vec4 fill = mix(top, bottom, clamp(inside.y / size.y + 0.5, 0.0, 1.0));
    float cover;
    if (shape.z > 0.5) {
        cover = texture(mask, uv).r;
    } else {
        vec2 q = abs(inside) - size * 0.5 + shape.x;
        float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - shape.x;
        cover = clamp(0.5 - d, 0.0, 1.0);
        if (shape.y > 0.0) {
            float line = clamp(0.5 + d + shape.y, 0.0, 1.0) * edge.a;
            float a = line + fill.a * (1.0 - line);
            fill = vec4((edge.rgb * line + fill.rgb * fill.a * (1.0 - line)) / max(a, 0.001), a);
        }
    }
    fill = linear(fill);
    color = vec4(fill.rgb, 1.0) * fill.a * cover;
}
)";

GLuint compile(GLenum kind, const char *source)
{
    GLuint shader = glCreateShader(kind);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char text[512] = {};
        glGetShaderInfoLog(shader, sizeof(text) - 1, nullptr, text);
        LOG("panel shader: %s", text);
    }
    return shader;
}

GLuint mask_texture(int width, int height, const uint8_t *pixels, bool shrinks)
{
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, width, height, 0, GL_RED, GL_UNSIGNED_BYTE, pixels);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (shrinks)
        glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, shrinks ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return texture;
}

// ---- icons: distance to the outline, in a square from -1 to 1 with y down ----

constexpr float LINE = 0.075f; // half the stroke

float round_box(float x, float y, float half_w, float half_h, float radius)
{
    float dx = std::fabs(x) - half_w + radius, dy = std::fabs(y) - half_h + radius;
    return std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f)) + std::min(std::max(dx, dy), 0.0f) - radius;
}

float segment(float x, float y, float ax, float ay, float bx, float by)
{
    float dx = bx - ax, dy = by - ay;
    float t = std::clamp(((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
    return std::hypot(x - ax - t * dx, y - ay - t * dy);
}

float stroke(float distance)
{
    return std::fabs(distance) - LINE;
}

float shape(Icon icon, float x, float y)
{
    switch (icon) {
    case Icon::Home: {
        float roof = std::min(segment(x, y, -0.8f, -0.04f, 0, -0.74f), segment(x, y, 0, -0.74f, 0.8f, -0.04f));
        float walls = std::min({segment(x, y, -0.56f, -0.2f, -0.56f, 0.7f), segment(x, y, 0.56f, -0.2f, 0.56f, 0.7f),
                                segment(x, y, -0.56f, 0.7f, 0.56f, 0.7f)});
        return std::min({roof, walls, segment(x, y, 0, 0.3f, 0, 0.66f)}) - LINE;
    }
    case Icon::Person: { // sitting on nothing in particular: a head and shoulders
        float head = stroke(std::hypot(x, y + 0.38f) - 0.32f);
        float shoulders = std::max(stroke(round_box(x, y - 0.78f, 0.62f, 0.6f, 0.5f)), y - 0.76f);
        return std::min({head, shoulders, segment(x, y, -0.62f, 0.74f, 0.62f, 0.74f) - LINE});
    }
    case Icon::Sound: { // a screen for the room, and what comes out of it
        float body = std::min({segment(x, y, -0.8f, -0.24f, -0.8f, 0.24f), segment(x, y, -0.8f, -0.24f, -0.48f, -0.24f),
                               segment(x, y, -0.8f, 0.24f, -0.48f, 0.24f), segment(x, y, -0.48f, -0.24f, -0.08f, -0.58f),
                               segment(x, y, -0.48f, 0.24f, -0.08f, 0.58f), segment(x, y, -0.08f, -0.58f, -0.08f, 0.58f)}) - LINE;
        float r = std::hypot(x + 0.1f, y), wedge = std::fabs(y) * 0.72f - (x + 0.1f) * 0.7f;
        return std::min(body, std::max(std::min(stroke(r - 0.5f), stroke(r - 0.86f)), wedge));
    }
    case Icon::Screen:
        return std::min(stroke(round_box(x, y + 0.12f, 0.84f, 0.54f, 0.14f)), segment(x, y, -0.36f, 0.72f, 0.36f, 0.72f) - LINE);
    case Icon::Picture: {
        float frame = stroke(round_box(x, y, 0.8f, 0.64f, 0.16f)), sun = std::hypot(x + 0.36f, y + 0.22f) - 0.13f;
        float hills = std::min({segment(x, y, -0.7f, 0.42f, -0.24f, 0.06f), segment(x, y, -0.24f, 0.06f, 0.08f, 0.32f),
                                segment(x, y, 0.08f, 0.32f, 0.38f, -0.02f), segment(x, y, 0.38f, -0.02f, 0.74f, 0.32f)}) - LINE;
        return std::min({frame, sun, hills});
    }
    case Icon::Wifi: {
        float r = std::hypot(x, y - 0.58f), wedge = std::fabs(x) * 0.78f + (y - 0.58f) * 0.62f; // open upwards
        float arcs = std::min({stroke(r - 0.42f), stroke(r - 0.8f), stroke(r - 1.18f)});
        return std::min(std::max(arcs, wedge), r - 0.13f);
    }
    case Icon::Close:
    case Icon::Cross: {
        float reach = icon == Icon::Close ? 0.5f : 0.62f;
        return std::min(segment(x, y, -reach, -reach, reach, reach), segment(x, y, -reach, reach, reach, -reach)) - LINE;
    }
    case Icon::Good:
        return std::min(segment(x, y, -0.5f, 0.04f, -0.14f, 0.4f), segment(x, y, -0.14f, 0.4f, 0.54f, -0.36f)) - LINE * 1.4f;
    case Icon::Warn:
        return std::min(segment(x, y, 0, -0.52f, 0, 0.14f) - LINE * 1.4f, std::hypot(x, y - 0.5f) - 0.13f);
    case Icon::Circle:
        return stroke(std::hypot(x, y) - 0.66f);
    case Icon::Square:
        return stroke(round_box(x, y, 0.6f, 0.6f, 0.05f));
    case Icon::Triangle:
        return std::min({segment(x, y, 0, -0.66f, 0.72f, 0.54f), segment(x, y, 0.72f, 0.54f, -0.72f, 0.54f),
                         segment(x, y, -0.72f, 0.54f, 0, -0.66f)}) - LINE;
    case Icon::Globe: {
        float r = std::hypot(x, y), oval = (std::hypot(x / 0.42f, y) - 0.8f) * 0.42f;
        float inner = std::max(std::min(stroke(oval), std::fabs(y) - LINE), r - 0.8f);
        return std::min(stroke(r - 0.8f), inner);
    }
    case Icon::Hand: { // a controller: the ring and the handle
        float ring = stroke(std::hypot(x, y + 0.32f) - 0.52f), handle = stroke(round_box(x, y - 0.56f, 0.2f, 0.36f, 0.18f));
        return std::min({ring, handle, std::hypot(x, y + 0.32f) - 0.16f});
    }
    case Icon::Count:
        break;
    }
    return 1;
}
} // namespace

bool Ui::Command::operator==(const Command &o) const
{
    static_assert(sizeof(Command) == 19 * 4, "no padding: compared as bytes");
    return !memcmp(this, &o, sizeof(o));
}

bool Ui::start(Java &java)
{
    java_ = &java;
    program_ = glCreateProgram();
    glAttachShader(program_, compile(GL_VERTEX_SHADER, VERTEX));
    glAttachShader(program_, compile(GL_FRAGMENT_SHADER, FRAGMENT));
    glLinkProgram(program_);
    GLint ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);
    at_ = glGetUniformLocation(program_, "at");
    canvas_ = glGetUniformLocation(program_, "canvas");
    size_ = glGetUniformLocation(program_, "size");
    shape_ = glGetUniformLocation(program_, "shape");
    top_ = glGetUniformLocation(program_, "top");
    bottom_ = glGetUniformLocation(program_, "bottom");
    edge_ = glGetUniformLocation(program_, "edge");
    glGenFramebuffers(1, &framebuffer_);
    static const float corners[] = {0, 0, 1, 0, 0, 1, 1, 1};
    glGenBuffers(1, &corners_);
    glBindBuffer(GL_ARRAY_BUFFER, corners_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(corners), corners, GL_STATIC_DRAW);
    std::vector<uint8_t> pixels(ICON_SIZE * ICON_SIZE);
    for (int icon = 0; icon < static_cast<int>(Icon::Count); icon++) {
        for (int y = 0; y < ICON_SIZE; y++)
            for (int x = 0; x < ICON_SIZE; x++) {
                auto place = [](int at) { return (static_cast<float>(at) + 0.5f) / ICON_SIZE * 2 - 1; };
                float ink = 0.5f - shape(static_cast<Icon>(icon), place(x), place(y)) * ICON_SIZE / 2;
                pixels[static_cast<size_t>(y * ICON_SIZE + x)] =
                    static_cast<uint8_t>(std::clamp(ink, 0.0f, 1.0f) * 255 + 0.5f);
            }
        icons_[icon] = mask_texture(ICON_SIZE, ICON_SIZE, pixels.data(), true);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    return ok;
}

void Ui::begin()
{
    commands_.clear();
    turn_++;
}

void Ui::box(const Box &at, float radius, const Tint &top, const Tint &bottom, const Tint &edge, float edge_width)
{
    commands_.push_back({at, std::min({radius, at.w / 2, at.h / 2}), edge_width, top, bottom, edge, 0});
}

float Ui::measure(const std::string &words, float size, int weight)
{
    std::string key = std::to_string(size) + "/" + std::to_string(weight) + "/" + words;
    auto found = widths_.find(key);
    if (found != widths_.end())
        return found->second;
    if (widths_.size() > 4000)
        widths_.clear();
    return widths_[key] = java_->measure(words, size, weight);
}

const Ui::Word &Ui::word(const std::string &words, float size, int weight)
{
    std::string key = std::to_string(size) + "/" + std::to_string(weight) + "/" + words;
    auto found = words_.find(key);
    if (found == words_.end()) {
        // Only what the previous picture did not use: last_ still points at those.
        for (auto it = words_.begin(); words_.size() >= WORD_LIMIT && it != words_.end();)
            if (it->second.used + 1 < turn_) {
                glDeleteTextures(1, &it->second.texture);
                it = words_.erase(it);
            } else {
                ++it;
            }
        TextMask mask = java_->mask(words, size, weight);
        Word made{};
        if (mask.width > 0) {
            made = {mask_texture(mask.width, mask.height, mask.pixels.data(), false),
                    static_cast<float>(mask.width), static_cast<float>(mask.height), mask.baseline, 0};
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        found = words_.emplace(key, made).first;
    }
    found->second.used = turn_;
    return found->second;
}

float Ui::text(float x, float y, const std::string &words, float size, int weight, const Tint &color, Align align, float room)
{
    if (words.empty())
        return 0;
    float width = measure(words, size, weight);
    if (room > 0 && width > room) {
        size = std::floor(size * room / width * 2) / 2;
        width = measure(words, size, weight);
    }
    const Word &made = word(words, size, weight);
    if (!made.texture)
        return 0;
    if (align != Align::Left)
        x -= align == Align::Center ? width / 2 : width;
    // Whole points: a line of text drawn between two rows goes soft.
    commands_.push_back({{std::round(x) - 2, std::round(y - made.baseline), made.width, made.height}, 0, 0, color, color, {}, made.texture});
    return width;
}

float Ui::digits(float right, float y, const std::string &words, float size, int weight, const Tint &color)
{
    float wide = measure("0", size, weight), x = right; // figures of the same width do not dance
    for (size_t i = words.size(); i--;) {
        std::string letter(1, words[i]);
        bool figure = letter[0] >= '0' && letter[0] <= '9';
        float each = figure ? wide : letter[0] == ' ' ? wide * 0.45f : measure(letter, size, weight);
        x -= each;
        if (letter[0] != ' ')
            text(x + (figure ? (wide - measure(letter, size, weight)) / 2 : 0), y, letter, size, weight, color);
    }
    return right - x;
}

float Ui::paragraph(float x, float y, float room, const std::string &words, float size, int weight,
                    const Tint &color, float line_height)
{
    std::string line;
    for (size_t at = 0; at < words.size();) {
        size_t end = std::min(words.find(' ', at), words.size());
        std::string longer = line + (line.empty() ? "" : " ") + words.substr(at, end - at);
        if (!line.empty() && measure(longer, size, weight) > room) {
            text(x, y, line, size, weight, color);
            y += size * line_height;
            longer = words.substr(at, end - at);
        }
        line = longer;
        at = end + 1;
    }
    text(x, y, line, size, weight, color);
    return y + size * line_height;
}

void Ui::icon(Icon which, float x, float y, float size, const Tint &color)
{
    commands_.push_back({{x - size / 2, y - size / 2, size, size}, 0, 0, color, color, {}, icons_[static_cast<int>(which)]});
}

void Ui::paint(GLuint target, int width, int height)
{
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    glViewport(0, 0, width, height);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(program_);
    glUniform2f(canvas_, static_cast<float>(width), static_cast<float>(height));
    glActiveTexture(GL_TEXTURE0);
    glBindBuffer(GL_ARRAY_BUFFER, corners_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    for (const Command &c : commands_) {
        glUniform4f(at_, c.at.x, c.at.y, c.at.w, c.at.h);
        glUniform2f(size_, c.at.w, c.at.h);
        glUniform3f(shape_, c.radius, c.edge_width, c.mask ? 1.0f : 0.0f);
        glUniform4fv(top_, 1, &c.top.r);
        glUniform4fv(bottom_, 1, &c.bottom.r);
        glUniform4fv(edge_, 1, &c.edge.r);
        glBindTexture(GL_TEXTURE_2D, c.mask);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_BLEND);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glFlush();
    GLenum error = glGetError();
    if (error)
        LOG("panel: OpenGL 0x%x", error);
    last_ = commands_;
    painted_ = true;
}
