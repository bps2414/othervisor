// SPDX-License-Identifier: GPL-3.0-or-later
#include "lobby.hpp"

#include <algorithm>
#include <cmath>
#include <random>

namespace {

struct Color {
    float r, g, b;
};
constexpr Color NIGHT = {11, 26, 32}, AREA = {17, 37, 45}, TEXT = {234, 243, 244};
constexpr Color SOFT = {163, 188, 194}, ACCENT = {255, 143, 94};

Color mix(const Color &a, const Color &b, float t)
{
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

uint32_t pack(const Color &c, float alpha, float noise = 0)
{
    auto byte = [&](float v) { return static_cast<uint32_t>(std::clamp(v + 0.5f + noise, 0.0f, 255.0f)); };
    return byte(c.r) | byte(c.g) << 8 | byte(c.b) << 16 |
           static_cast<uint32_t>(std::clamp(alpha, 0.0f, 1.0f) * 255 + 0.5f) << 24;
}

// Distances to the outline, in points; negative inside.
float box(float x, float y, float half_w, float half_h, float radius)
{
    float dx = std::fabs(x) - half_w + radius, dy = std::fabs(y) - half_h + radius;
    return std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f)) + std::min(std::max(dx, dy), 0.0f) - radius;
}

float circle(float x, float y, float radius)
{
    return std::hypot(x, y) - radius;
}

float line(float distance, float width)
{
    return std::fabs(distance) - width / 2;
}

float cover(float distance)
{
    return std::clamp(0.5f - distance, 0.0f, 1.0f);
}

float headset(float x, float y)
{
    float visor = std::max(box(x, y, 74, 44, 28), -circle(x, y - 58, 26));
    float strap = std::max(line(circle(x, y + 8, 62), 6), y + 46); // only the arc above the visor
    float lenses = std::min(line(circle(x + 34, y + 2, 13), 6), line(circle(x - 34, y + 2, 13), 6));
    return std::min({line(visor, 6), strap, lenses});
}

float console(float x, float y)
{
    float body = line(box(x, y, 34, 70, 14), 6);
    float light = box(x, y - 6, 3, 36, 3);
    float base = box(x, y - 78, 46, 3, 3);
    return std::min({body, light, base});
}

constexpr float PI = 3.14159265f;

float smooth(float from, float to, float x)
{
    float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

struct Stop {
    float degrees;
    Color color;
};

template <size_t N> Color gradient(const Stop (&stops)[N], float degrees)
{
    for (size_t i = 1; i < N; i++)
        if (degrees <= stops[i].degrees)
            return mix(stops[i - 1].color, stops[i].color, smooth(stops[i - 1].degrees, stops[i].degrees, degrees));
    return stops[N - 1].color;
}

// The same number, from 0 to 1, for the same place.
float hashed(uint32_t x, uint32_t y)
{
    uint32_t h = x * 0x8da6b343u ^ y * 0xd8163841u;
    h = (h ^ h >> 13) * 0x5bd1e995u;
    return static_cast<float>((h ^ h >> 15) & 0xffff) / 65535;
}

// Soft blotches, 0 to 1. turn = 0 to 1 around the person, where they repeat without a seam.
float blotches(float turn, uint32_t cells, float y, uint32_t seed)
{
    float x = turn * static_cast<float>(cells), left = std::floor(x), low = std::floor(y);
    float fx = smooth(0, 1, x - left), fy = smooth(0, 1, y - low);
    uint32_t column = static_cast<uint32_t>(left) % cells, next = (column + 1) % cells;
    uint32_t row = static_cast<uint32_t>(static_cast<int>(low) + 4096) + seed * 8192;
    float down = std::lerp(hashed(column, row), hashed(next, row), fx);
    float up = std::lerp(hashed(column, row + 1), hashed(next, row + 1), fx);
    return std::lerp(down, up, fy);
}

// Mountain tops: straight slopes between random points, finer and finer. 0 to 1.
float ridge(float turn, uint32_t cells, uint32_t seed)
{
    float out = 0, part = 0.54f;
    for (uint32_t octave = 0; octave < 6; octave++) {
        float x = turn * static_cast<float>(cells), left = std::floor(x);
        uint32_t column = static_cast<uint32_t>(left) % cells;
        out += part * std::lerp(hashed(column, seed + octave), hashed((column + 1) % cells, seed + octave), x - left);
        part *= 0.46f;
        cells = cells * 2 + 1;
    }
    return out;
}

// paint(up, around) gives the color of each point: degrees above the horizon, and radians to the right.
template <class F> std::vector<uint32_t> all_around(int width, int height, F paint)
{
    std::vector<uint32_t> out(static_cast<size_t>(width) * static_cast<size_t>(height));
    std::minstd_rand random(7);
    std::uniform_real_distribution<float> noise(-0.5f, 0.5f); // against bands
    size_t at = 0;
    for (int row = 0; row < height; row++) {
        float up = (static_cast<float>(row) + 0.5f) / static_cast<float>(height) * 180 - 90;
        for (int column = 0; column < width; column++) {
            float turn = (static_cast<float>(column) + 0.5f) / static_cast<float>(width);
            out[at++] = pack(paint(up, (turn - 0.5f) * 2 * PI), 1, noise(random));
        }
    }
    return out;
}

// A dark room with a screen on the front wall: its light falls on the carpet, the ceiling and the walls.
std::vector<uint32_t> cinema(int width, int height)
{
    constexpr float WALL = 4.6f, FLOOR = -1.25f, CEILING = 2.5f, FRONT = -4.4f, BACK = 7.5f; // from the eyes, meters
    constexpr float HALF_W = 2.6f, HALF_H = 1.46f;                                          // the light
    auto corner = [](float distance) { return 1 - 0.55f * std::exp(-distance / 0.3f); };
    return all_around(width, height, [&](float degrees, float around) {
        float up = degrees * PI / 180, flat = std::cos(up);
        float dx = std::sin(around) * flat, dy = std::sin(up), dz = -std::cos(around) * flat;
        float tx = dx > 0 ? WALL / dx : dx < 0 ? -WALL / dx : 1e9f;
        float ty = dy > 0 ? CEILING / dy : dy < 0 ? FLOOR / dy : 1e9f;
        float tz = dz > 0 ? BACK / dz : dz < 0 ? FRONT / dz : 1e9f;
        float t = std::min({tx, ty, tz}), x = dx * t, y = dy * t, z = dz * t;
        bool side = t == tx, level = !side && t == ty;
        float shade = (side ? 1 : corner(WALL - std::fabs(x))) *
                      (level ? 1 : corner(y - FLOOR) * corner(CEILING - y)) *
                      (side || level ? corner(z - FRONT) * corner(BACK - z) : 1);
        float light = 0;
        if (side || level || dz > 0) {
            for (int i = 0; i < 6; i++) { // six points of the screen
                float lx = x - HALF_W * (static_cast<float>(i % 3) - 1) * 0.67f, ly = y - HALF_H * (i < 3 ? -0.5f : 0.5f);
                float lz = z - FRONT, far = lx * lx + ly * ly + lz * lz + 0.8f; // soft, as from a surface
                float facing = side ? std::fabs(lx) : level ? std::fabs(ly) : lz;
                light += facing * lz / (far * far);
            }
            light *= 0.75f;
        } else { // the wall of the screen: only a halo
            float past = std::hypot(std::max(std::fabs(x) - HALF_W, 0.0f), std::max(std::fabs(y) - HALF_H, 0.0f));
            light = 0.11f * std::exp(-past / 0.55f);
        }
        // Fabric panels on the walls and a soft weave on the carpet.
        float matter = 0.2f;
        if (!level) {
            float along = side ? z : x, seam = std::fabs(along / 1.3f - std::round(along / 1.3f)) * 1.3f;
            matter = 0.24f * (1 - 0.5f * (1 - smooth(0.01f, 0.05f, seam)));
        } else if (y > 0) {
            matter = 0.12f;
        }
        float cool = shade * matter * light, base = shade * 0.0021f;
        Color out = {base * 0.45f + cool * 0.5f, base + cool * 0.86f, base * 1.3f + cool * 1.05f};
        if (side) { // small lamps near the floor
            float lamp = (z / 2.6f - std::floor(z / 2.6f) - 0.5f) * 2.6f, high = y - FLOOR - 0.28f;
            float far = lamp * lamp + high * high * (high > 0 ? 2.5f : 0.7f);
            float warm = 0.05f * std::exp(-far / 0.05f) + 0.012f * std::exp(-far / 0.35f);
            out = {out.r + warm, out.g + warm * 0.42f, out.b + warm * 0.2f};
        } else if (level && y < 0) { // and what they leave on the carpet
            float lamp = (z / 2.6f - std::floor(z / 2.6f) - 0.5f) * 2.6f, away = WALL - std::fabs(x);
            float warm = 0.011f * std::exp(-(lamp * lamp + away * away) / 0.4f);
            out = {out.r + warm, out.g + warm * 0.42f, out.b + warm * 0.2f};
        }
        return Color{std::sqrt(out.r) * 255, std::sqrt(out.g) * 255, std::sqrt(out.b) * 255};
    });
}

// Dusk over the sea, with the sun to the right of the screen, where it can be seen.
std::vector<uint32_t> sea(int width, int height)
{
    static const Stop WARM[] = {{0, {236, 142, 98}},  {5, {206, 112, 88}}, {14, {128, 86, 92}},
                                {30, {56, 64, 82}}, {60, {18, 38, 50}},   {90, {9, 23, 31}}};
    static const Stop COOL[] = {{0, {92, 84, 92}},  {8, {62, 70, 84}}, {24, {32, 52, 66}},
                                {60, {14, 33, 43}}, {90, {9, 23, 31}}};
    constexpr float SUN_AROUND = 0.96f, SUN_UP = 3.4f;
    const float sun_sin = std::sin(SUN_UP * PI / 180), sun_cos = std::cos(SUN_UP * PI / 180);
    auto sky = [&](float up, float around, bool mirrored) {
        float high = up * PI / 180;
        float towards = std::sin(high) * sun_sin + std::cos(high) * sun_cos * std::cos(around - SUN_AROUND);
        float near = 0.5f + 0.5f * towards;
        Color out = mix(gradient(COOL, up), gradient(WARM, up), near * near * std::sqrt(near));
        float far = std::acos(std::clamp(towards, -1.0f, 1.0f)) * 180 / PI;
        // Long thin clouds, lit from below by the sun.
        float turn = around / (2 * PI) + 0.5f, line = up * 0.55f + 1.2f * blotches(turn, 7, 0, 5);
        float cloud = 0.65f * blotches(turn, 11, line, 1) + 0.35f * blotches(turn, 37, line * 2.7f, 2);
        cloud = smooth(0.52f, 0.86f, cloud) * smooth(1.5f, 7, up) * (1 - smooth(24, 44, up));
        out = mix(out, mix({44, 54, 70}, {244, 140, 104}, near * near * near), 0.55f * cloud);
        out = mix(out, {255, 190, 138}, 0.5f * std::exp(-far / 7));
        if (!mirrored)
            out = mix(out, {255, 226, 186}, std::clamp((1.5f - far) * 11 + 0.5f, 0.0f, 1.0f));
        return out;
    };
    return all_around(width, height, [&](float up, float around) {
        if (up >= 0)
            return sky(up, around, false);
        // The water gives the sky back, broken by waves that get finer towards the horizon.
        float down = -up, turn = around / (2 * PI) + 0.5f, row = 15 * std::log(down + 0.6f);
        float waves = 0.6f * blotches(turn, 72, row, 3) + 0.4f * blotches(turn, 170, row * 2.1f, 4) - 0.5f;
        waves *= smooth(0.8f, 6, down) * (1 - smooth(45, 72, down));
        Color out = sky(std::clamp(down * (1 + 0.9f * waves) + 5 * waves, 0.0f, 90.0f), around, true);
        out = mix(out, {10, 30, 39}, 0.35f + 0.45f * smooth(0, 40, down));
        out = mix(out, {6, 18, 24}, std::clamp(-waves, 0.0f, 0.5f));
        // The path of the sun, wider the closer it gets.
        float side = std::fabs(around - SUN_AROUND) * 180 / PI, wide = 2.2f + 0.22f * down;
        float path = std::exp(-side * side / (2 * wide * wide)) * std::exp(-down / 20);
        out = mix(out, {255, 186, 134}, path * std::clamp(0.45f + 2.4f * waves, 0.0f, 1.0f) * 0.8f);
        return mix(out, {214, 132, 100}, 0.25f * std::exp(-down / 0.5f) * smooth(2.4f, 0.4f, std::fabs(around - SUN_AROUND)));
    });
}

void add_stars(std::vector<uint32_t> &out, int width, int height, std::minstd_rand &random);

// Night: three rows of mountains, each darker than the one behind it, and a moon to the left.
std::vector<uint32_t> mountains(int width, int height)
{
    static const Stop SKY[] = {{0, {52, 84, 96}}, {10, {34, 62, 75}}, {28, {17, 40, 52}}, {60, {8, 23, 32}}, {90, {5, 15, 21}}};
    static const struct {
        float low, high; // degrees
        uint32_t cells, seed;
        Color top, foot;
    } ROWS[] = {{2.5f, 16, 13, 11, {30, 58, 70}, {48, 80, 91}},
                {0.8f, 11, 17, 31, {18, 40, 50}, {33, 61, 72}},
                {-1.2f, 5, 23, 51, {8, 21, 27}, {17, 37, 45}}};
    constexpr float MOON_AROUND = -1.05f, MOON_UP = 27;
    std::vector<float> tops[3];
    for (int i = 0; i < 3; i++)
        for (int column = 0; column < width; column++) {
            float tall = ridge((static_cast<float>(column) + 0.5f) / static_cast<float>(width), ROWS[i].cells, ROWS[i].seed);
            tops[i].push_back(ROWS[i].low + (ROWS[i].high - ROWS[i].low) * smooth(0.12f, 0.95f, tall));
        }
    float points = static_cast<float>(height) / 180; // per degree
    auto out = all_around(width, height, [&](float up, float around) {
        Color color = gradient(SKY, std::max(up, 0.0f));
        float aside = (around - MOON_AROUND) * 180 / PI * std::cos(up * PI / 180);
        float far = std::hypot(aside, up - MOON_UP);
        color = mix(color, {150, 186, 196}, 0.3f * std::exp(-far / 5) + 0.1f * std::exp(-far / 22));
        color = mix(color, {232, 238, 234}, std::clamp((1.1f - far) * points + 0.5f, 0.0f, 1.0f));
        auto column = static_cast<size_t>((around / (2 * PI) + 0.5f) * static_cast<float>(width));
        for (int i = 0; i < 3; i++) {
            float top = tops[i][std::min(column, tops[i].size() - 1)];
            float inside = std::clamp((top - up) * points + 0.5f, 0.0f, 1.0f);
            if (inside > 0) // mist gathers at the foot
                color = mix(color, mix(ROWS[i].foot, ROWS[i].top, smooth(0, 1, (up + 1) / (top + 2.5f))), inside);
        }
        // The plain in front, darker the closer it gets.
        Color plain = mix({7, 17, 22}, {17, 37, 45}, std::exp(std::min(up + 1, 0.0f) / 4));
        return mix(color, plain, std::clamp((-1 - up) * points + 0.5f, 0.0f, 1.0f));
    });
    std::minstd_rand random(19);
    add_stars(out, width, height, random);
    return out;
}

std::vector<uint32_t> twilight(int width, int height)
{
    static const Stop SKY[] = {{0, {214, 120, 84}},  {3, {150, 98, 84}},  {9, {74, 82, 88}},
                               {20, {34, 62, 74}},   {42, {15, 38, 48}},  {90, {6, 17, 23}}};
    std::vector<uint32_t> out(static_cast<size_t>(width) * static_cast<size_t>(height));
    std::minstd_rand random(7);
    std::uniform_real_distribution<float> noise(-0.5f, 0.5f); // without this the gradient shows bands
    for (int row = 0; row < height; row++) {
        float up = (static_cast<float>(row) + 0.5f) / static_cast<float>(height) * 180 - 90;
        Color sky = SKY[5].color;
        for (int i = 1; i < 6 && up >= 0; i++)
            if (up <= SKY[i].degrees) {
                float t = (up - SKY[i - 1].degrees) / (SKY[i].degrees - SKY[i - 1].degrees);
                sky = mix(SKY[i - 1].color, SKY[i].color, t * t * (3 - 2 * t));
                break;
            }
        Color dusk = up >= 0 ? sky : mix({9, 21, 27}, {92, 62, 54}, std::exp(up / 2.2f));
        // Opposite the sunset the horizon is just blue.
        Color dark = up >= 0 ? mix({30, 56, 67}, {6, 17, 23}, std::min(up / 45, 1.0f))
                             : mix({9, 21, 27}, {18, 38, 46}, std::exp(up / 2.2f));
        for (int column = 0; column < width; column++) {
            float around = ((static_cast<float>(column) + 0.5f) / static_cast<float>(width) - 0.5f) * 6.2831853f;
            float glow = std::pow(0.5f + 0.5f * std::cos(around), 1.6f);
            out[static_cast<size_t>(row) * static_cast<size_t>(width) + static_cast<size_t>(column)] =
                pack(mix(dark, dusk, glow), 1, noise(random));
        }
    }
    add_stars(out, width, height, random);
    return out;
}

// Stars: rarer near the horizon, where the sky is still light.
void add_stars(std::vector<uint32_t> &out, int width, int height, std::minstd_rand &random)
{
    std::uniform_real_distribution<float> any(0, 1);
    float scale = static_cast<float>(width) / 4096;
    for (int i = 0; i < 900; i++) {
        float up = std::asin(any(random)), around = any(random), light = any(random);
        float visible = std::clamp((up - 0.22f) / 0.5f, 0.0f, 1.0f) * (0.25f + 0.75f * light * light);
        float cx = around * static_cast<float>(width);
        float cy = (up / 3.14159265f + 0.5f) * static_cast<float>(height);
        float radius = (1.0f + 1.3f * light) * scale + 0.4f, wide = radius / std::max(std::cos(up), 0.1f);
        for (int y = static_cast<int>(cy - radius - 1); y <= static_cast<int>(cy + radius + 1); y++)
            for (int x = static_cast<int>(cx - wide - 1); x <= static_cast<int>(cx + wide + 1); x++) {
                if (x < 0 || y < 0 || x >= width || y >= height)
                    continue;
                float dx = (static_cast<float>(x) + 0.5f - cx) * radius / wide;
                float dy = static_cast<float>(y) + 0.5f - cy;
                float ink = std::clamp(radius + 0.5f - std::hypot(dx, dy), 0.0f, 1.0f) * visible;
                uint32_t &at = out[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)];
                Color under = {static_cast<float>(at & 255), static_cast<float>(at >> 8 & 255),
                               static_cast<float>(at >> 16 & 255)};
                at = pack(mix(under, {226, 236, 238}, ink), 1);
            }
    }
}

} // namespace

std::vector<uint32_t> lobby_sky(Around around, int width, int height)
{
    return around == Around::Cinema      ? cinema(width, height)
           : around == Around::Mountains ? mountains(width, height)
           : around == Around::Sea       ? sea(width, height)
                                         : twilight(width, height);
}

void lobby_frame(std::vector<uint32_t> &out, int kind)
{
    out.assign(static_cast<size_t>(FRAME_WIDTH) * FRAME_HEIGHT, 0);
    std::minstd_rand random(7);
    std::uniform_real_distribution<float> noise(-0.5f, 0.5f);
    float past = FRAME_PAST[kind], wide = 1 + 2 * past, tall = 9.0f / 16 + 2 * past; // widths of the screen
    for (int row = 0; row < FRAME_HEIGHT; row++)
        for (int column = 0; column < FRAME_WIDTH; column++) {
            float x = ((static_cast<float>(column) + 0.5f) / FRAME_WIDTH - 0.5f) * wide;
            float y = ((static_cast<float>(row) + 0.5f) / FRAME_HEIGHT - 0.5f) * tall;
            float alpha;
            if (kind == 1) {
                alpha = cover(box(x, y, wide / 2 - wide / FRAME_WIDTH, tall / 2 - wide / FRAME_WIDTH, past) * FRAME_WIDTH / wide);
            } else {
                float far = std::max(box(x, y, 0.5f, 9.0f / 32, 0), 0.0f) / past;
                float left = std::max(1 - far, 0.0f);
                alpha = 0.34f * left * left * left;
            }
            alpha = std::clamp(alpha + (alpha > 0 && alpha < 1 ? noise(random) / 255 : 0), 0.0f, 1.0f);
            out[static_cast<size_t>(row) * FRAME_WIDTH + static_cast<size_t>(column)] =
                pack(kind == 1 ? Color{70, 101, 111} : Color{150, 190, 200}, alpha);
        }
}

void ScreenLight::follow(const std::vector<uint8_t> &seen, int width, int height, float seconds)
{
    if (seen.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * 4)
        return;
    float part = 1 - std::exp(-seconds / 0.35f);
    for (int down = 0; down < LIGHT_DOWN; down++)
        for (int across = 0; across < LIGHT_ACROSS; across++) {
            float sum[3] = {};
            int points = 0;
            for (int y = height * down / LIGHT_DOWN; y < height * (down + 1) / LIGHT_DOWN; y++)
                for (int x = width * across / LIGHT_ACROSS; x < width * (across + 1) / LIGHT_ACROSS; x++, points++)
                    for (int c = 0; c < 3; c++)
                        sum[c] += seen[static_cast<size_t>((y * width + x) * 4 + 1 + c)];
            for (int c = 0; c < 3; c++) {
                float now = sum[c] / static_cast<float>(std::max(points, 1)) / 255;
                color[down][across][c] += (now - color[down][across][c]) * part;
            }
        }
}

namespace {
// x and y from 0 to 1, from the top left: between the middles of the pieces.
Color light_at(const ScreenLight &light, float x, float y)
{
    float at[2] = {std::clamp(x * LIGHT_ACROSS - 0.5f, 0.0f, LIGHT_ACROSS - 1.0f), std::clamp(y * LIGHT_DOWN - 0.5f, 0.0f, LIGHT_DOWN - 1.0f)};
    int left = std::min(static_cast<int>(at[0]), LIGHT_ACROSS - 2), top = std::min(static_cast<int>(at[1]), LIGHT_DOWN - 2);
    float across = at[0] - static_cast<float>(left), down = at[1] - static_cast<float>(top), out[3];
    for (int c = 0; c < 3; c++)
        out[c] = std::lerp(std::lerp(light.color[top][left][c], light.color[top][left + 1][c], across),
                           std::lerp(light.color[top + 1][left][c], light.color[top + 1][left + 1][c], across), down) * 255;
    return {out[0], out[1], out[2]};
}
} // namespace

void lobby_ambient(std::vector<uint32_t> &out, const ScreenLight &light)
{
    out.assign(static_cast<size_t>(AMBIENT_WIDTH) * AMBIENT_HEIGHT, 0);
    std::minstd_rand random(7); // the same points each time: nothing swarms
    std::uniform_real_distribution<float> noise(-0.5f, 0.5f);
    constexpr float WIDE = 1 + 2 * AMBIENT_PAST, TALL = 9.0f / 16 + 2 * AMBIENT_PAST; // widths of the screen
    for (int row = 0; row < AMBIENT_HEIGHT; row++)
        for (int column = 0; column < AMBIENT_WIDTH; column++) {
            float x = ((static_cast<float>(column) + 0.5f) / AMBIENT_WIDTH - 0.5f) * WIDE;
            float y = ((static_cast<float>(row) + 0.5f) / AMBIENT_HEIGHT - 0.5f) * TALL; // up
            float far = std::clamp(box(x, y, 0.5f, 9.0f / 32, 0) / AMBIENT_PAST, 0.0f, 1.0f);
            float fall = 1 - far;
            Color color = light_at(light, x + 0.5f, 0.5f - y / (9.0f / 16));
            fall = 0.42f * fall * fall * fall;
            out[static_cast<size_t>(row) * AMBIENT_WIDTH + static_cast<size_t>(column)] =
                pack({color.r * fall, color.g * fall, color.b * fall}, 0, fall > 0.004f ? noise(random) : 0);
        }
}

void lobby_pool(std::vector<uint32_t> &out, const ScreenLight &light)
{
    out.assign(static_cast<size_t>(POOL_SIZE) * POOL_SIZE, 0);
    std::minstd_rand random(11);
    std::uniform_real_distribution<float> noise(-0.5f, 0.5f);
    for (int row = 0; row < POOL_SIZE; row++)
        for (int column = 0; column < POOL_SIZE; column++) {
            float x = (static_cast<float>(column) + 0.5f) / POOL_SIZE, near = 1 - (static_cast<float>(row) + 0.5f) / POOL_SIZE;
            float side = (x - 0.5f) * 2, fall = std::max(1 - side * side, 0.0f) * smooth(0, 0.22f, near) * smooth(1, 0.15f, near);
            Color color = light_at(light, 0.15f + 0.7f * x, 1);
            fall *= 0.30f * std::max(1 - side * side, 0.0f);
            out[static_cast<size_t>(row) * POOL_SIZE + static_cast<size_t>(column)] =
                pack({color.r * fall, color.g * fall, color.b * fall}, 0, fall > 0.004f ? noise(random) : 0);
        }
}

void lobby_card(std::vector<uint32_t> &text, Mood mood)
{
    text.resize(static_cast<size_t>(CARD_WIDTH) * CARD_HEIGHT);
    Color ps5 = mood == Mood::Searching ? SOFT : TEXT, glasses = TEXT;
    for (int row = 0; row < CARD_HEIGHT; row++) {
        float y = static_cast<float>(CARD_HEIGHT - 1 - row) + 0.5f; // from the top
        for (int column = 0; column < CARD_WIDTH; column++) {
            float x = static_cast<float>(column) + 0.5f;
            uint32_t &at = text[static_cast<size_t>(row) * CARD_WIDTH + static_cast<size_t>(column)];
            float edge = box(x - CARD_WIDTH / 2.0f, y - CARD_HEIGHT / 2.0f, CARD_WIDTH / 2.0f - 2,
                             CARD_HEIGHT / 2.0f - 2, 56);
            Color color = mix(AREA, NIGHT, y / CARD_HEIGHT);
            color = mix(color, SOFT, 0.35f * cover(line(edge + 1, 2)));
            color = mix(color, ps5, cover(console(x - 364, y - WIRE_Y)));
            color = mix(color, glasses, cover(headset(x - 916, y - WIRE_Y)));
            float under = 1 - static_cast<float>(at >> 24) / 255;
            color = {color.r * under + static_cast<float>(at & 255),
                     color.g * under + static_cast<float>(at >> 8 & 255),
                     color.b * under + static_cast<float>(at >> 16 & 255)};
            at = pack(color, cover(edge) * 0.96f);
        }
    }
}

void lobby_wire(std::vector<uint32_t> &out, float seconds, Mood mood)
{
    out.resize(static_cast<size_t>(WIRE_WIDTH) * WIRE_HEIGHT);
    constexpr int DOTS = 13;
    constexpr float STEP = static_cast<float>(WIRE_WIDTH) / DOTS;
    for (int row = 0; row < WIRE_HEIGHT; row++)
        for (int column = 0; column < WIRE_WIDTH; column++) {
            float x = static_cast<float>(column) + 0.5f, y = static_cast<float>(row) + 0.5f - WIRE_HEIGHT / 2.0f;
            float dot = std::floor(x / STEP), at = (dot + 0.5f) / DOTS, heat;
            if (mood == Mood::Searching) { // a pulse that leaves the headset and searches
                float where = 1.25f - std::fmod(seconds / 1.8f, 1.0f) * 1.5f;
                heat = std::exp(-std::pow((at - where) / 0.13f, 2.0f));
            } else if (mood == Mood::Asking) { // stops halfway: someone still has to answer
                heat = at > 0.5f ? 0.55f + 0.45f * std::sin(seconds * 3) : 0;
            } else { // the console sending to the headset
                float phase = at * 2 - seconds * 1.1f;
                heat = 0.45f + 0.55f * std::pow(0.5f + 0.5f * std::cos(phase * 6.2831853f), 3.0f);
            }
            float ink = cover(circle(x - (dot + 0.5f) * STEP, y, 4 + 4 * heat));
            out[static_cast<size_t>(row) * WIRE_WIDTH + static_cast<size_t>(column)] =
                pack(mix(SOFT, ACCENT, std::min(heat * 1.6f, 1.0f)), ink * (0.4f + 0.6f * heat));
        }
}
