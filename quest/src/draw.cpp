// SPDX-License-Identifier: GPL-3.0-or-later
#include "draw.hpp"

#include "log.hpp"

#include <EGL/eglext.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace {
constexpr int GRID = 48; // squares per side: the distortion is smooth
constexpr int POINTS = (GRID + 1) * (GRID + 1);
constexpr Area WHOLE = {0, 0, 1, 1};
constexpr GLenum SEARCH_BLOCK_X = 0x8C90, SEARCH_BLOCK_Y = 0x8C91; // of GL_QCOM_motion_estimation

// at = a point of the picture and the point of the video it comes from, both from 0 to 1 in one eye. area = the
// part of the picture that fills the target. Up is the first row, or the last one, for flip -1 or 1.
const char VERTEX[] = R"(#version 300 es
layout(location = 0) in vec4 at;
uniform vec4 area;
uniform float flip;
out highp vec2 inside, point, place;
void main() {
    point = at.xy;
    inside = at.zw;
    place = (at.xy - area.xy) / area.zw;
    gl_Position = vec4(place.x * 2.0 - 1.0, (1.0 - place.y * 2.0) * flip, 0.0, 1.0);
}
)";

// The screen is sRGB and OpenGL converts when writing: the colour has to come out linear. It has 8 bits, the
// video up to 10: half a step of noise, different in each point, hides the bands that would show.
// ahead = how much of the movement since the picture before to add, for a picture that never came.
const char FRAGMENT[] = R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision highp float;
uniform samplerExternalOES video;
uniform sampler2D motion;
uniform vec4 eye;      // which one, how many, half a point of the video, 1 = soft edges
uniform vec2 crop;
uniform vec3 warp;     // the optical axis and the center of avr_warp
uniform vec3 ahead;    // how much, and a point of the motion search in the picture
in vec2 inside, point, place;
out vec4 color;
void main() {
    vec2 at = inside;
    if (ahead.x != 0.0) {
        vec2 side = mix(1.0 - warp.xy, warp.xy, step(at, warp.xy)), t = (at - warp.xy) / side;
        vec2 moved = texture(motion, vec2((point.x + eye.x) * 0.5, point.y)).xy * ahead.yz;
        at -= ahead.x * moved / (1.0 - warp.z + 3.0 * warp.z * t * t);
    }
    // Half a point inwards: interpolation must not bring colour from the other eye.
    at = vec2((clamp(at.x, eye.z, 1.0 - eye.z) + eye.x) / eye.y, clamp(at.y, 0.0, 1.0)) * crop;
    vec3 c = texture(video, at).rgb;
    float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    c = clamp(c + (noise - 0.5) / 255.0, 0.0, 1.0);
    c = mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c));
    vec2 edge = smoothstep(vec2(0.0), vec2(0.06), min(place, 1.0 - place));
    float there = eye.w > 0.0 ? edge.x * edge.y : 1.0;
    color = vec4(c * there, there);
}
)";

const char GRAY[] = R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision highp float;
uniform samplerExternalOES video;
uniform vec4 eye;
uniform vec2 crop;
in vec2 inside;
out vec4 color;
void main() {
    vec2 at = vec2((clamp(inside.x, eye.z, 1.0 - eye.z) + eye.x) / eye.y, inside.y) * crop;
    color = vec4(vec3(dot(texture(video, at).rgb, vec3(0.2126, 0.7152, 0.0722))), 1.0);
}
)";

// The brightest of 8 by 8 places of each piece of the video, and their mean colour; both eyes at once.
const char BRIGHTEST[] = R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision highp float;
uniform samplerExternalOES video;
uniform vec2 crop;
in vec2 inside;
out vec4 color;
void main() {
    vec2 piece = 1.0 / vec2(LOOK_WIDTH, LOOK_HEIGHT), from = inside - piece * 0.5;
    float most = 0.0;
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 64; i++) {
        vec3 c = texture(video, (from + piece * (vec2(i & 7, i >> 3) + 0.5) / 8.0) * crop).rgb;
        most = max(most, max(c.r, max(c.g, c.b)));
        sum += c;
    }
    color = vec4(most, sum / 64.0);
}
)";

// The picture before as the head of now would have seen it: what still moves is the game.
const char TURNED[] = R"(#version 300 es
precision highp float;
uniform sampler2D before;
uniform vec4 sides;    // tangents: left, right, up, down
uniform mat3 turn;
uniform vec4 shake;    // what the game moved each picture for its antialiasing: this one, the one before
uniform vec4 eye;
in vec2 point;
out vec4 color;
void main() {
    vec2 all = vec2(sides.x + sides.y, sides.z + sides.w);
    vec3 way = turn * vec3(vec2(point.x * all.x - sides.x, sides.z - point.y * all.y) - shake.xy, -1.0);
    vec2 at = way.xy / max(-way.z, 0.1) + shake.zw;
    at = clamp(vec2(at.x + sides.x, sides.z - at.y) / all, 0.002, 0.998);
    color = vec4(texture(before, vec2((at.x + eye.x) * 0.5, at.y)).rrr, 1.0);
}
)";

// The search is wrong here and there: each block takes the middle value of itself and the four around it.
// Where those do not agree there is no movement to trust, and one of about a point is the step of the search itself:
// following either makes still things wobble like jelly.
const char CALM[] = R"(#version 300 es
precision highp float;
uniform sampler2D motion;
in vec2 point;
out vec4 color;
void main() {
    ivec2 last = textureSize(motion, 0) - 1, at = ivec2(point * vec2(last + 1));
    vec2 a = texelFetch(motion, at, 0).xy;
    vec2 b = texelFetch(motion, ivec2(max(at.x - 1, 0), at.y), 0).xy;
    vec2 c = texelFetch(motion, ivec2(min(at.x + 1, last.x), at.y), 0).xy;
    vec2 d = texelFetch(motion, ivec2(at.x, max(at.y - 1, 0)), 0).xy;
    vec2 e = texelFetch(motion, ivec2(at.x, min(at.y + 1, last.y)), 0).xy;
    vec2 low = max(min(b, c), min(d, e)), high = min(max(b, c), max(d, e));
    vec2 v = max(min(low, high), min(max(low, high), a));
    v *= 1.0 - smoothstep(8.0, 12.0, length(v)); // farther than that it is another scene
    v *= 1.0 - smoothstep(1.5, 4.0, length(high - low));
    v *= smoothstep(0.75, 2.0, length(v));
    color = vec4(v, 0.0, 1.0);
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
        LOG("shader: %s", text);
    }
    return shader;
}

GLuint plain_texture(GLenum format, int width, int height)
{
    GLuint made = 0;
    glGenTextures(1, &made);
    glBindTexture(GL_TEXTURE_2D, made);
    glTexStorage2D(GL_TEXTURE_2D, 1, format, width, height);
    for (GLenum name : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER})
        glTexParameteri(GL_TEXTURE_2D, name, GL_LINEAR);
    for (GLenum name : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T})
        glTexParameteri(GL_TEXTURE_2D, name, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    return made;
}
} // namespace

GLuint make_program(const char *vertex, const char *fragment)
{
    GLuint made = glCreateProgram();
    glAttachShader(made, compile(GL_VERTEX_SHADER, vertex));
    glAttachShader(made, compile(GL_FRAGMENT_SHADER, fragment));
    glLinkProgram(made);
    GLint ok = 0;
    glGetProgramiv(made, GL_LINK_STATUS, &ok);
    return ok ? made : 0;
}

bool Draw::start()
{
    display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(display_, nullptr, nullptr))
        return false;
    const EGLint wanted[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE,
                             EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                             EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLint count = 0;
    if (!eglChooseConfig(display_, wanted, &config_, 1, &count) || !count)
        return false;
    const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    context_ = eglCreateContext(display_, config_, EGL_NO_CONTEXT, version);
    const EGLint size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    surface_ = eglCreatePbufferSurface(display_, config_, size);
    if (!eglMakeCurrent(display_, surface_, surface_, context_))
        return false;

    program_ = make_program(VERTEX, FRAGMENT);
    gray_ = make_program(VERTEX, GRAY);
    turned_ = make_program(VERTEX, TURNED);
    calm_ = make_program(VERTEX, CALM);
    std::string brightest = BRIGHTEST;
    for (const auto &[name, value] : {std::pair<std::string, int>{"LOOK_WIDTH", LOOK_WIDTH}, {"LOOK_HEIGHT", LOOK_HEIGHT}})
        brightest.replace(brightest.find(name), name.size(), std::to_string(value) + ".0");
    look_ = make_program(VERTEX, brightest.c_str());
    look_target_ = plain_texture(GL_RGBA8, LOOK_WIDTH, LOOK_HEIGHT);
    for (auto &look : looks_) {
        glGenBuffers(1, &look.buffer);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, look.buffer);
        glBufferData(GL_PIXEL_PACK_BUFFER, LOOK_WIDTH * LOOK_HEIGHT * 4, nullptr, GL_STREAM_READ);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    const char *offered = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
    if (offered && strstr(offered, "GL_QCOM_motion_estimation"))
        estimate_ = reinterpret_cast<EstimateMotion>(eglGetProcAddress("glTexEstimateMotionQCOM"));
    GLint block[2] = {};
    glGetIntegerv(SEARCH_BLOCK_X, &block[0]);
    glGetIntegerv(SEARCH_BLOCK_Y, &block[1]);
    glGetError(); // from a device that knows neither
    if (!turned_ || !calm_ || block[0] <= 0 || block[1] <= 0 || GRAY_WIDTH % block[0] || GRAY_HEIGHT % block[1])
        estimate_ = nullptr;
    if (estimate_) {
        for (GLuint &gray : grays_)
            gray = plain_texture(GL_R8, GRAY_WIDTH, GRAY_HEIGHT);
        seen_ = plain_texture(GL_R8, GRAY_WIDTH, GRAY_HEIGHT);
        blocks_[0] = GRAY_WIDTH / block[0], blocks_[1] = GRAY_HEIGHT / block[1];
        motion_ = plain_texture(GL_RGBA16F, blocks_[0], blocks_[1]);
        calmed_ = plain_texture(GL_RGBA16F, blocks_[0], blocks_[1]);
    }
    LOG("motion search: %s, blocks of %dx%d", estimate_ ? "yes" : "no", block[0], block[1]);
    glGenTextures(1, &patch_target_);
    glBindTexture(GL_TEXTURE_2D, patch_target_);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, PATCH, PATCH);
    glBindTexture(GL_TEXTURE_2D, 0);
    for (auto &patch : patches_) {
        glGenBuffers(1, &patch.buffer);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, patch.buffer);
        glBufferData(GL_PIXEL_PACK_BUFFER, PATCH * PATCH * 4, nullptr, GL_STREAM_READ);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glGenFramebuffers(1, &framebuffer_);
    glGenTextures(1, &texture_);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, texture_);
    for (GLenum name : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER})
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, name, GL_LINEAR);
    for (GLenum name : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T})
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, name, GL_CLAMP_TO_EDGE);

    std::vector<uint16_t> indices;
    for (int y = 0; y < GRID; y++)
        for (int x = 0; x < GRID; x++) {
            uint16_t a = static_cast<uint16_t>(y * (GRID + 1) + x), b = a + 1, c = a + GRID + 1,
                     d = c + 1;
            indices.insert(indices.end(), {a, c, b, b, c, d});
        }
    glGenBuffers(1, &vertices_);
    glGenBuffers(1, &corners_);
    glGenBuffers(1, &indices_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * 2),
                 indices.data(), GL_STATIC_DRAW);
    return program_ && gray_;
}

void Draw::stop()
{
    if (display_ == EGL_NO_DISPLAY)
        return;
    close();
    eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(display_, surface_);
    eglDestroyContext(display_, context_);
    eglTerminate(display_);
    display_ = EGL_NO_DISPLAY;
}

// avr_warp takes a point of the video to a point of the picture: stretching the mesh by the same formula does it.
void Draw::mesh(float *vertices, const avr_frame &info, int eye)
{
    const float *t = info.tangents[eye];
    bool known = info.layout == AVR_STEREO && t[0] > 0.1f && t[1] > 0.1f && t[2] > 0.1f && t[3] > 0.1f;
    float middle_x = known ? t[0] / (t[0] + t[1]) : 0.5f, middle_y = known ? t[2] / (t[2] + t[3]) : 0.5f;
    float center = static_cast<float>(info.center) / 100.0f;
    for (int y = 0; y <= GRID; y++)
        for (int x = 0; x <= GRID; x++) {
            float u = static_cast<float>(x) / GRID, v = static_cast<float>(y) / GRID;
            *vertices++ = avr_warp(u, middle_x, center);
            *vertices++ = avr_warp(v, middle_y, center);
            *vertices++ = u;
            *vertices++ = v;
        }
}

// The video texture and its two buffers are bound when this is called.
void Draw::copy_patch(const avr_frame &info)
{
    const float *t = info.tangents[0];
    if (!(t[0] > 0.1f && t[1] > 0.1f && t[2] > 0.1f && t[3] > 0.1f))
        return;
    float width = static_cast<float>(info.width), height = static_cast<float>(info.height);
    float left = std::floor(t[0] / (t[0] + t[1]) * width / 2) - PATCH / 2;
    float top = std::floor(t[2] / (t[2] + t[3]) * height) - PATCH / 2;
    if (left < 0 || top < 0 || left + PATCH > width / 2 || top + PATCH > height)
        return;
    float x0 = left / width * 2, x1 = (left + PATCH) / width * 2, y0 = top / height, y1 = (top + PATCH) / height;
    // The first line read back is the lowest of the picture: the top of the video goes there.
    const float corners[] = {0, 0, x0, y0, 1, 0, x1, y0, 0, 1, x0, y1, 1, 1, x1, y1};
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, patch_target_, 0);
    use(gray_, 0, WHOLE, -1);
    glViewport(0, 0, PATCH, PATCH);
    glBindBuffer(GL_ARRAY_BUFFER, corners_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(corners), corners, GL_STREAM_DRAW);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, nullptr);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    auto &patch = patches_[patch_next_];
    glBindBuffer(GL_PIXEL_PACK_BUFFER, patch.buffer);
    glReadPixels(0, 0, PATCH, PATCH, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    patch.info = info;
    patch.full = true;
    patch_next_ ^= 1;
}

bool Draw::patch(std::vector<uint8_t> &pixels, avr_frame &info)
{
    auto &patch = patches_[patch_next_]; // the older one
    if (!patch.full)
        return false;
    patch.full = false;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, patch.buffer);
    auto *data = static_cast<const uint8_t *>(
        glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, PATCH * PATCH * 4, GL_MAP_READ_BIT));
    if (data) {
        pixels.resize(PATCH * PATCH);
        for (size_t i = 0; i < pixels.size(); i++)
            pixels[i] = data[i * 4];
        info = patch.info;
        glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    return data != nullptr;
}

int Draw::brightest()
{
    if (image_ == EGL_NO_IMAGE_KHR || !look_)
        return -1;
    const float corners[] = {0, 0, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 1, 1, 1, 1};
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, look_target_, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, texture_);
    use(look_, 0, WHOLE, -1);
    glViewport(0, 0, LOOK_WIDTH, LOOK_HEIGHT);
    glBindBuffer(GL_ARRAY_BUFFER, corners_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(corners), corners, GL_STREAM_DRAW);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, nullptr);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, looks_[look_next_].buffer);
    glReadPixels(0, 0, LOOK_WIDTH, LOOK_HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    looks_[look_next_].full = true;
    look_next_ ^= 1;
    int most = -1;
    if (auto &older = looks_[look_next_]; older.full) {
        constexpr int SIZE = LOOK_WIDTH * LOOK_HEIGHT * 4;
        glBindBuffer(GL_PIXEL_PACK_BUFFER, older.buffer);
        if (auto *data = static_cast<const uint8_t *>(glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, SIZE, GL_MAP_READ_BIT))) {
            for (int i = 0; i < SIZE; i += 4)
                most = std::max<int>(most, data[i]);
            looked_.assign(data, data + SIZE);
            glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
        }
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    return most;
}

void Draw::close()
{
    static auto destroy = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
    if (image_ != EGL_NO_IMAGE_KHR)
        destroy(display_, image_);
    image_ = EGL_NO_IMAGE_KHR;
}

bool Draw::open(AHardwareBuffer *buffer, int crop_width, int crop_height, const avr_frame &info)
{
    static auto client_buffer = reinterpret_cast<PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC>(
        eglGetProcAddress("eglGetNativeClientBufferANDROID"));
    static auto create = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
    static auto bind = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
        eglGetProcAddress("glEGLImageTargetTexture2DOES"));
    const EGLint keep[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
    close();
    image_ = create(display_, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, client_buffer(buffer), keep);
    if (image_ == EGL_NO_IMAGE_KHR)
        return false;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, texture_);
    bind(GL_TEXTURE_EXTERNAL_OES, image_);
    AHardwareBuffer_Desc size{};
    AHardwareBuffer_describe(buffer, &size);
    crop_[0] = size.width ? static_cast<float>(crop_width) / static_cast<float>(size.width) : 1;
    crop_[1] = size.height ? static_cast<float>(crop_height) / static_cast<float>(size.height) : 1;
    info_ = info;
    moving_ = false;

    static float vertices[POINTS * 4 * 2];
    int eyes = info.layout == AVR_STEREO ? 2 : 1;
    for (int eye = 0; eye < eyes; eye++)
        mesh(vertices + eye * POINTS * 4, info, eye);
    glBindBuffer(GL_ARRAY_BUFFER, vertices_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    if (info.layout == AVR_STEREO && info.drawn) {
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
        copy_patch(info);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    return true;
}

// Everything the programs share. A name a program does not have is ignored by OpenGL.
void Draw::use(GLuint program, int eye, const Area &area, float flip, bool soft, float ahead)
{
    const float *t = info_.tangents[eye];
    bool stereo = info_.layout == AVR_STEREO, known = stereo && t[0] > 0.1f && t[1] > 0.1f && t[2] > 0.1f && t[3] > 0.1f;
    auto at = [program](const char *name) { return glGetUniformLocation(program, name); };
    glUseProgram(program);
    glUniform1i(at("video"), 0);
    glUniform1i(at("motion"), 1);
    glUniform1i(at("before"), 1);
    glUniform4f(at("area"), area.left, area.top, area.width, area.height);
    glUniform1f(at("flip"), flip);
    glUniform4f(at("eye"), static_cast<float>(eye), stereo ? 2 : 1,
                stereo ? 1.0f / static_cast<float>(info_.width) : 0, soft ? 1 : 0);
    glUniform2f(at("crop"), crop_[0], crop_[1]);
    glUniform3f(at("warp"), known ? t[0] / (t[0] + t[1]) : 0.5f, known ? t[2] / (t[2] + t[3]) : 0.5f,
                static_cast<float>(info_.center) / 100.0f);
    glUniform3f(at("ahead"), ahead, 2.0f / GRAY_WIDTH, 1.0f / GRAY_HEIGHT);
    glUniform4f(at("sides"), t[0], t[1], t[2], t[3]);
}

void Draw::eye_mesh(int eye)
{
    glBindBuffer(GL_ARRAY_BUFFER, vertices_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices_);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, reinterpret_cast<void *>(static_cast<uintptr_t>(eye * POINTS * 16)));
    glDrawElements(GL_TRIANGLES, GRID * GRID * 6, GL_UNSIGNED_SHORT, nullptr);
}

bool Draw::video(GLuint target, int width, int height, const Area area[2], bool soft, float ahead)
{
    if (image_ == EGL_NO_IMAGE_KHR)
        return false;
    int eyes = info_.layout == AVR_STEREO ? 2 : 1;
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, moving_ ? calmed_ : 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, texture_);
    for (int eye = 0; eye < eyes; eye++) {
        use(program_, eye, area[eye], 1, soft, moving_ ? ahead : 0);
        glViewport(eye * width / eyes, 0, width / eyes, height);
        eye_mesh(eye);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glFlush();
    GLenum error = glGetError();
    if (error)
        LOG("video: OpenGL 0x%x", error);
    return !error;
}

bool Draw::search(const float turn[9], const float shake[4], bool follows)
{
    if (!estimate_ || image_ == EGL_NO_IMAGE_KHR || info_.layout != AVR_STEREO)
        return false;
    GLuint now = grays_[gray_next_], before = grays_[gray_next_ ^ 1];
    gray_next_ ^= 1;
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    auto both = [&](GLuint target, GLuint with) {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
        for (int eye = 0; eye < 2; eye++) {
            use(with, eye, WHOLE, -1);
            if (with == turned_) {
                glUniformMatrix3fv(glGetUniformLocation(with, "turn"), 1, GL_FALSE, turn);
                glUniform4fv(glGetUniformLocation(with, "shake"), 1, shake);
            }
            glViewport(eye * GRAY_WIDTH / 2, 0, GRAY_WIDTH / 2, GRAY_HEIGHT);
            eye_mesh(eye);
        }
    };
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, texture_);
    both(now, gray_);
    if (follows) {
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, before);
        both(seen_, turned_);
        estimate_(seen_, now, motion_);
        const float corners[] = {0, 0, 0, 0, 1, 0, 1, 0, 0, 1, 0, 1, 1, 1, 1, 1};
        glBindTexture(GL_TEXTURE_2D, motion_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, calmed_, 0);
        use(calm_, 0, WHOLE, -1);
        glViewport(0, 0, blocks_[0], blocks_[1]);
        glBindBuffer(GL_ARRAY_BUFFER, corners_);
        glBufferData(GL_ARRAY_BUFFER, sizeof(corners), corners, GL_STREAM_DRAW);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, nullptr);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    GLenum error = glGetError();
    if (error) {
        LOG("motion search: OpenGL 0x%x, off", error);
        estimate_ = nullptr;
    }
    return moving_ = follows && !error;
}

void Draw::panel(GLuint target, int width, int height, const void *pixels, int first_row)
{
    glBindTexture(GL_TEXTURE_2D, target);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, first_row, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glBindTexture(GL_TEXTURE_2D, 0);
    glFlush();
}
