// SPDX-License-Identifier: GPL-3.0-or-later
#include "draw.hpp"

#include "log.hpp"

#include <EGL/eglext.h>
#define GL_GLEXT_PROTOTYPES
#include <GLES2/gl2ext.h>
#include <cmath>

namespace {
constexpr int GRID = 48; // squares per side: the distortion is smooth

const char VERTEX[] = R"(#version 300 es
layout(location = 0) in vec4 at; // position on screen, position in the video
out vec2 uv;
void main() { uv = at.zw; gl_Position = vec4(at.xy, 0.0, 1.0); }
)";

// The screen is sRGB and OpenGL converts when writing: the colour has to come out linear.
const char FRAGMENT[] = R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision mediump float;
uniform samplerExternalOES video;
in highp vec2 uv;
out vec4 color;
void main() {
    vec3 c = texture(video, uv).rgb;
    color = vec4(mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c)), 1.0);
}
)";

const char GRAY[] = R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision mediump float;
uniform samplerExternalOES video;
in highp vec2 uv;
out vec4 color;
void main() { color = vec4(vec3(dot(texture(video, uv).rgb, vec3(0.2126, 0.7152, 0.0722))), 1.0); }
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
} // namespace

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

    program_ = glCreateProgram();
    glAttachShader(program_, compile(GL_VERTEX_SHADER, VERTEX));
    glAttachShader(program_, compile(GL_FRAGMENT_SHADER, FRAGMENT));
    glLinkProgram(program_);
    GLint ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);

    gray_ = glCreateProgram();
    glAttachShader(gray_, compile(GL_VERTEX_SHADER, VERTEX));
    glAttachShader(gray_, compile(GL_FRAGMENT_SHADER, GRAY));
    glLinkProgram(gray_);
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
    glGenBuffers(1, &indices_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * 2),
                 indices.data(), GL_STATIC_DRAW);
    return ok;
}

void Draw::stop()
{
    if (display_ == EGL_NO_DISPLAY)
        return;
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
    float eyes = info.layout == AVR_STEREO ? 2.0f : 1.0f;
    // Half a point inwards: interpolation must not bring colour from the other eye.
    float inset = eyes > 1 ? 0.5f * eyes / static_cast<float>(info.width) : 0;
    for (int y = 0; y <= GRID; y++)
        for (int x = 0; x <= GRID; x++) {
            float u = static_cast<float>(x) / GRID, v = static_cast<float>(y) / GRID;
            *vertices++ = avr_warp(u, middle_x, center) * 2 - 1;
            *vertices++ = 1 - avr_warp(v, middle_y, center) * 2;
            float inside = u < inset ? inset : u > 1 - inset ? 1 - inset : u;
            *vertices++ = (static_cast<float>(eye) + inside) / eyes;
            *vertices++ = v;
        }
}

// The video texture and its two buffers are bound when this is called.
void Draw::copy_patch(const avr_frame &info, float scale_x, float scale_y)
{
    const float *t = info.tangents[0];
    if (!(t[0] > 0.1f && t[1] > 0.1f && t[2] > 0.1f && t[3] > 0.1f))
        return;
    float width = static_cast<float>(info.width), height = static_cast<float>(info.height);
    float left = std::floor(t[0] / (t[0] + t[1]) * width / 2) - PATCH / 2;
    float top = std::floor(t[2] / (t[2] + t[3]) * height) - PATCH / 2;
    if (left < 0 || top < 0 || left + PATCH > width / 2 || top + PATCH > height)
        return;
    float x0 = left / width * scale_x, x1 = (left + PATCH) / width * scale_x;
    float y0 = top / height * scale_y, y1 = (top + PATCH) / height * scale_y;
    // The first line read back is the lowest of the picture: the top of the video goes there.
    const float corners[] = {-1, -1, x0, y0, 1, -1, x1, y0, -1, 1, x0, y1, 1, 1, x1, y1};
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, patch_target_, 0);
    glUseProgram(gray_);
    glViewport(0, 0, PATCH, PATCH);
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

bool Draw::video(GLuint target, int width, int height, AHardwareBuffer *buffer, int crop_width,
                 int crop_height, const avr_frame &info)
{
    static auto client_buffer = reinterpret_cast<PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC>(
        eglGetProcAddress("eglGetNativeClientBufferANDROID"));
    static auto create = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
    static auto destroy = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
    static auto bind = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
        eglGetProcAddress("glEGLImageTargetTexture2DOES"));
    const EGLint keep[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
    EGLImageKHR image = create(display_, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID,
                               client_buffer(buffer), keep);
    if (image == EGL_NO_IMAGE_KHR)
        return false;
    AHardwareBuffer_Desc size{};
    AHardwareBuffer_describe(buffer, &size);
    float scale_x = size.width ? static_cast<float>(crop_width) / static_cast<float>(size.width) : 1;
    float scale_y = size.height ? static_cast<float>(crop_height) / static_cast<float>(size.height) : 1;

    int eyes = info.layout == AVR_STEREO ? 2 : 1;
    constexpr int POINTS = (GRID + 1) * (GRID + 1);
    static float vertices[POINTS * 4 * 2];
    for (int eye = 0; eye < eyes; eye++)
        mesh(vertices + eye * POINTS * 4, info, eye);
    for (int i = 0; i < POINTS * eyes; i++) {
        vertices[i * 4 + 2] *= scale_x;
        vertices[i * 4 + 3] *= scale_y;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glUseProgram(program_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, texture_);
    bind(GL_TEXTURE_EXTERNAL_OES, image);
    glBindBuffer(GL_ARRAY_BUFFER, vertices_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STREAM_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices_);
    glEnableVertexAttribArray(0);
    for (int eye = 0; eye < eyes; eye++) {
        glViewport(eye * width / eyes, 0, width / eyes, height);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16,
                              reinterpret_cast<void *>(static_cast<uintptr_t>(eye * POINTS * 16)));
        glDrawElements(GL_TRIANGLES, GRID * GRID * 6, GL_UNSIGNED_SHORT, nullptr);
    }
    if (info.layout == AVR_STEREO && info.drawn)
        copy_patch(info, scale_x, scale_y);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    destroy(display_, image);
    glFlush();
    GLenum error = glGetError();
    if (error)
        LOG("video: OpenGL 0x%x", error);
    return !error;
}

void Draw::panel(GLuint target, int width, int height, const void *pixels, int first_row)
{
    glBindTexture(GL_TEXTURE_2D, target);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, first_row, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glBindTexture(GL_TEXTURE_2D, 0);
    glFlush();
}
