// SPDX-License-Identifier: GPL-3.0-or-later
//
// OpenGL ES: from the decoder's picture to the OpenXR screens.
#pragma once

#include "../../protocol/stream_proto.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/hardware_buffer.h>
#include <vector>

class Draw {
public:
    bool start(); // creates the context and makes it current on this thread
    void stop();

    EGLDisplay display() const { return display_; }
    EGLConfig config() const { return config_; }
    EGLContext context() const { return context_; }

    // crop = the useful part of the buffer, in points.
    bool video(GLuint target, int width, int height, AHardwareBuffer *buffer, int crop_width,
               int crop_height, const avr_frame &info);
    void panel(GLuint target, int width, int height, const void *pixels, int first_row = 0);

    // The brightness around the middle of the left eye, point by point of the video, from the picture
    // before the last one drawn: the GPU gets that long to deliver it. False when there is none.
    static constexpr int PATCH = 128;
    bool patch(std::vector<uint8_t> &pixels, avr_frame &info);

private:
    void mesh(float *vertices, const avr_frame &info, int eye);
    void copy_patch(const avr_frame &info, float scale_x, float scale_y);

    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLConfig config_ = nullptr;
    EGLContext context_ = EGL_NO_CONTEXT;
    EGLSurface surface_ = EGL_NO_SURFACE;
    GLuint program_ = 0, framebuffer_ = 0, texture_ = 0, vertices_ = 0, indices_ = 0;
    GLuint gray_ = 0, patch_target_ = 0;
    struct {
        GLuint buffer = 0;
        avr_frame info{};
        bool full = false;
    } patches_[2];
    int patch_next_ = 0;
};
