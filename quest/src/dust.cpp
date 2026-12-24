// SPDX-License-Identifier: GPL-3.0-or-later
#include "dust.hpp"

#include "draw.hpp"
#include "log.hpp"

#include <string>

namespace {
// The grains by number: a stream in three ribbons around the person, dust everywhere, a few large ones out of focus
// near the face, and the ones that leave the stream to make the sun.
constexpr int STREAM = 9000, DUST = 11400, NEAR = 11424, ALL = 16424;
constexpr int CALM_STREAM = 4200;

const char COMMON[] = R"(#version 300 es
precision highp float;
uniform float time, open, sun, gone, calm, fade, cover;
uniform vec4 sides;  // tangents: left, right, down, up
uniform mat3 turn;   // from here to the eye
uniform vec3 eye;
const vec3 SUN = vec3(0.0, 0.28, -4.7);
)";

// Sizes and light are in tangents and in sRGB; the fragments turn the colour into what the screen adds up.
const char GRAINS[] = R"(
uniform float points;     // of the target, per unit of tangent
uniform int hands;
uniform vec3 hand[2], way[2];
uniform float push[2];
out vec4 tint;
out float soft;
float chance(uint n) {
    n = (n << 13u) ^ n;
    n = n * (n * n * 15731u + 789221u) + 1376312589u;
    return float(n & 0x7fffffffu) / 2147483648.0;
}
void main() {
    int id = gl_VertexID;
    uint i = uint(id) * 7u + 11u;
    float a = chance(i), b = chance(i + 1u), c = chance(i + 2u), d = chance(i + 3u), e = chance(i + 4u), f = chance(i + 5u),
          g = chance(i + 6u);
    vec3 p, colour;
    float size, light;
    bool near = id >= DUST && id < NEAR;
    if (id < STREAM || id >= NEAR) {
        float ribbon = floor(f * 3.0), s = fract(a + time * (0.006 + 0.004 * e)) * 2.0 - 1.0, x = s * 6.5;
        float across = (b + c - 1.0) * (0.75 + 0.35 * sin(x * 0.5 + ribbon * 2.0 + time * 0.06));
        float twist = x * 0.55 + time * 0.09 + ribbon * 2.1;
        p = vec3(x, 0.5 * sin(x * 0.55 + time * 0.10 + ribbon * 0.8) + 0.22 * sin(x * 1.2 - time * 0.07 + ribbon * 2.0)
                    + (ribbon - 1.0) * 0.28, -3.7 + 1.35 * sin(x * 0.42 + time * 0.07 + ribbon * 1.3));
        p += across * vec3(0.15, cos(twist), sin(twist) * 1.1) + (vec3(d, e, g) - 0.5) * 0.10;
        p.y -= 0.38 * max(sun, calm);
        float away = calm - p.z;
        p = vec3(away * sin(p.x / 3.7), p.y, -away * cos(p.x / 3.7)); // bent around the person
        colour = mix(vec3(1.0, 0.50, 0.27), vec3(1.0, 0.80, 0.55), smoothstep(0.1, 0.9, d));
        colour = mix(colour, vec3(0.36, 0.66, 0.78), smoothstep(0.35, 0.9, abs(across)) * 0.55);
        size = 0.0058 + 0.011 * e * e * e * e;
        light = 1.5 * (1.0 - smoothstep(0.55, 1.0, abs(s)));
        if (id >= NEAR) { // on its way from the stream to its place in the sun, which comes apart below
            float form = clamp(sun * 1.7 - 0.7 * g, 0.0, 1.0);
            form = form * form * (3.0 - 2.0 * form);
            float up = b * 2.0 - 1.0, ring = sqrt(1.0 - up * up), around = 6.2831853 * c + time * 0.05;
            float low = 1.0 - smoothstep(-1.0, 0.1, up);
            float wide = 1.22 * (1.0 + 0.012 * sin(time * 0.6)) * (f > 0.88 ? 1.0 + 0.45 * d * d : 0.97 + 0.05 * d);
            vec3 q = SUN + wide * vec3(ring * cos(around), up, ring * sin(around));
            q.x += low * low * (sin(time * 0.12 + d * 6.2831853) * 0.5 + (a - 0.5) * 2.6);
            q.y += low * 0.16 * sin(q.x * 1.4 + time * 0.2);
            q.xy += form * (1.0 - form) * 2.2 * vec2(sin(e * 6.2831853 + form * 3.0), cos(e * 6.2831853 + form * 3.0));
            p = mix(p, q, form);
            colour = mix(colour, mix(vec3(0.96, 0.42, 0.22), vec3(1.0, 0.72, 0.48), smoothstep(-0.7, 0.9, up)), form);
            size = mix(size, 0.0062 + 0.007 * e * e * e, form);
            light = 1.45 * (1.0 - 0.5 * low) * form;
        }
    } else if (!near) {
        float around = a * 6.2831853 + time * 0.004 * (c - 0.5), away = 1.8 + 5.5 * c;
        p = vec3(away * sin(around), (fract(b + time * 0.003 * d) * 2.0 - 1.0) * 3.6, -away * cos(around));
        p.xy += 0.12 * vec2(sin(time * 0.13 + d * 40.0), cos(time * 0.11 + e * 40.0));
        colour = mix(vec3(0.42, 0.68, 0.78), vec3(1.0, 0.78, 0.58), step(0.7, e));
        size = 0.005 + 0.004 * d;
        light = 0.7;
    } else {
        p = vec3((fract(a + time * 0.004 * (0.4 + c)) * 2.0 - 1.0) * 1.7,
                 (b * 2.0 - 1.0) * 0.85 + 0.08 * sin(time * 0.12 + d * 30.0), -0.75 - 0.7 * c);
        colour = mix(vec3(1.0, 0.62, 0.36), vec3(0.45, 0.72, 0.82), step(0.65, e));
        size = 0.006;
        light = 0.34;
    }
    // Each shines in its own time, never all together.
    float glint = near ? 0.0 : pow(0.5 + 0.5 * sin(time * (0.5 + 0.9 * d) + e * 60.0), 14.0) * (1.0 - calm);
    light *= 0.45 + 0.35 * sin(time * 0.4 * (0.5 + c) + a * 50.0) + 2.6 * glint * step(0.55, f * fract(a * 7.0) + 0.45);
    light *= mix(1.0, id < STREAM ? 1.25 : 1.4, calm);
    colour = mix(colour, vec3(1.0, 0.95, 0.88), 0.6 * glint);
    for (int n = 0; n < hands; n++) {
        vec3 from = p - hand[n];
        float along = dot(from, way[n]);
        vec3 off = from - way[n] * along;
        p += normalize(off + 0.0001) * 0.34 * push[n] * exp(-dot(off, off) * 2.2) * smoothstep(0.0, 0.5, along);
    }
    float grown = clamp(open * 1.6 - 0.6 * f, 0.0, 1.0);
    grown = 1.0 - pow(1.0 - grown, 3.0);
    const vec3 SEED = vec3(0.0, 0.0, -3.7);
    p = mix(SEED + (p - SEED) * 0.02, p, grown);
    p += (p - SUN) * vec3(0.9, 0.9, 0.0) * gone * gone;
    p.z += gone * 2.2;
    light *= fade * (1.0 - gone) * grown * grown;

    p = turn * (p - eye);
    float far = max(-p.z, 0.05);
    float sharp = size / far, blur = abs(1.0 / far - 1.0 / 3.9) * (near ? 0.075 : 0.026), whole = max(sharp + blur, 0.68 / points);
    soft = smoothstep(0.004, 0.016, blur); // a lens in focus on the stream
    light = min(light, mix(4.0, 0.9, soft));
    tint = vec4(colour, light * clamp(sharp * sharp / (whole * whole) * mix(1.0, near ? 40.0 : 3.0, soft), 0.0, 1.0)
                            * smoothstep(0.25, 0.6, far));
    gl_Position = vec4((2.0 * p.x - (sides.x + sides.y) * far) / (sides.y - sides.x),
                       (2.0 * p.y - (sides.z + sides.w) * far) / (sides.w - sides.z), 0.0, far);
    gl_PointSize = -p.z < 0.1 ? 0.0 : 2.0 * whole * points * mix(2.6, 1.0, soft);
}
)";

// Light only: alpha 0 adds it to what is behind.
const char SPARK[] = R"(#version 300 es
precision highp float;
in vec4 tint;
in float soft;
out vec4 color;
void main() {
    float d = length(gl_PointCoord * 2.0 - 1.0);
    float star = exp(-d * d * 22.0) + 0.22 * exp(-d * d * 5.0) * (1.0 - smoothstep(0.7, 1.0, d));
    float disc = (1.0 - smoothstep(0.55, 1.0, d)) * (0.8 + 0.2 * smoothstep(0.2, 0.7, d));
    color = vec4(pow(tint.rgb * tint.a * mix(star, disc, soft), vec3(1.8)), 0.0); // not 2.2: the screen adds light, and halos over halos came out dim
}
)";

const char EVERYWHERE[] = R"(#version 300 es
out highp vec2 at;
void main() {
    at = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(at * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Almost black, a little lighter behind the stream, and the light around the sun.
const char BEHIND[] = R"(
in vec2 at;
out vec4 color;
void main() {
    vec3 way = normalize(vec3(mix(sides.xz, sides.yw, at), -1.0)) * turn;
    vec2 p = vec2(atan(way.x, -way.z), asin(clamp(way.y, -1.0, 1.0))) * 1.05, corner = p - vec2(-1.1, 0.7);
    float line = p.y - 0.13 * sin(p.x * 1.7 + time * 0.10);
    vec3 c = vec3(0.010, 0.022, 0.030);
    c += exp(-line * line * 2.25 - p.x * p.x * 0.28)
         * mix(vec3(0.075, 0.040, 0.026), vec3(0.030, 0.052, 0.062), 0.5 + 0.5 * sin(p.x * 1.1 + time * 0.05));
    c += exp(-dot(corner, corner) * 0.7) * vec3(0.008, 0.026, 0.034);
    c *= mix(1.0, 0.7, calm);
    vec3 to = SUN - eye, off = way * dot(to, way) - to; // from its middle to where this line passes nearest
    float far = length(off), ahead = smoothstep(0.0, 1.0, dot(to, way));
    float body = (1.0 - smoothstep(1.14, 1.27, far)) * smoothstep(-1.07, 0.54, off.y);
    c += ahead * sun * sun * vec3(1.0, 0.50, 0.28) * (0.20 * exp(-far * far * 0.25) + 0.07 * exp(-far * 0.36));
    c += ahead * pow(sun, 4.0) * (1.0 - gone) * (1.0 - gone) * body
         * mix(vec3(0.17, 0.055, 0.024), vec3(0.25, 0.115, 0.058), smoothstep(-0.9, 1.25, off.y));
    c *= smoothstep(0.0, 1.0, open) * (1.0 - gone) * fade;
    // Half a step of noise, different in each point, hides the bands.
    c += (fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5) / 255.0 * cover;
    color = vec4(pow(max(c, 0.0), vec3(2.2)), cover);
}
)";
} // namespace

bool DustDrawing::start()
{
    std::string numbers = "const int STREAM = " + std::to_string(STREAM) + ", DUST = " + std::to_string(DUST) + ", NEAR = " +
                          std::to_string(NEAR) + ";\n";
    grains_ = make_program((COMMON + numbers + GRAINS).c_str(), SPARK);
    behind_ = make_program(EVERYWHERE, (std::string(COMMON) + BEHIND).c_str());
    glGenFramebuffers(1, &framebuffer_);
    glGenVertexArrays(1, &nothing_);
    if (!grains_ || !behind_)
        LOG("dust: the shaders did not build, loading stays black");
    return grains_ && behind_;
}

bool DustDrawing::draw(GLuint target, int width, int height, const Dust &dust, const DustEye eyes[2], const DustHand *hands,
                       int hand_count, float share)
{
    if (!grains_ || !behind_)
        return false;
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    glBindVertexArray(nothing_);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    int half = width / 2;
    for (GLuint program : {behind_, grains_}) {
        auto at = [program](const char *name) { return glGetUniformLocation(program, name); };
        glUseProgram(program);
        glUniform1f(at("time"), dust.time);
        glUniform1f(at("open"), dust.open);
        glUniform1f(at("sun"), dust.sun);
        glUniform1f(at("gone"), dust.gone);
        glUniform1f(at("calm"), dust.calm ? 1 : 0);
        glUniform1f(at("fade"), dust.fade);
        glUniform1f(at("cover"), dust.cover);
        if (program == grains_) {
            hand_count = dust.calm ? 0 : hand_count;
            glUniform1i(at("hands"), hand_count);
            for (int i = 0; i < hand_count; i++) {
                glUniform3fv(at(i ? "hand[1]" : "hand[0]"), 1, hands[i].from);
                glUniform3fv(at(i ? "way[1]" : "way[0]"), 1, hands[i].to);
                glUniform1f(at(i ? "push[1]" : "push[0]"), hands[i].push);
            }
            glEnable(GL_BLEND);
            glBlendFunc(GL_ONE, GL_ONE);
        } else {
            glDisable(GL_BLEND);
        }
        for (int eye = 0; eye < 2; eye++) {
            const DustEye &from = eyes[eye];
            glViewport(eye * half, 0, half, height);
            glUniform4fv(at("sides"), 1, from.sides);
            glUniformMatrix3fv(at("turn"), 1, GL_FALSE, from.turn);
            glUniform3fv(at("eye"), 1, from.at);
            if (program == behind_) {
                glDrawArrays(GL_TRIANGLES, 0, 3);
                continue;
            }
            glUniform1f(at("points"), static_cast<float>(height) / (from.sides[3] - from.sides[2]));
            auto some = [share](int first, int last) {
                glDrawArrays(GL_POINTS, first, static_cast<int>(static_cast<float>(last - first) * share));
            };
            some(0, dust.calm ? CALM_STREAM : STREAM);
            some(STREAM, DUST);
            if (!dust.calm) {
                glDrawArrays(GL_POINTS, DUST, NEAR - DUST);
                if (dust.sun > 0)
                    some(NEAR, ALL);
            }
        }
    }
    glDisable(GL_BLEND);
    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glFlush();
    GLenum error = glGetError();
    if (error)
        LOG("dust: OpenGL 0x%x", error);
    return !error;
}
