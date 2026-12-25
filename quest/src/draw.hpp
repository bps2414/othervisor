// SPDX-License-Identifier: GPL-3.0-or-later
//
// OpenGL ES: from the decoder's picture to the OpenXR screens.
#pragma once

#include "../../protocol/stream_proto.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#define GL_GLEXT_PROTOTYPES
#include <GLES2/gl2ext.h>
#include <android/hardware_buffer.h>
#include <vector>

// GL_QCOM_motion_estimation, which the headers of the NDK do not have.
using EstimateMotion = void(GL_APIENTRYP)(GLuint reference, GLuint target, GLuint output);

struct Area { // of the picture of one eye, from 0 to 1, from the top left
    float left = 0, top = 0, width = 1, height = 1;
};

GLuint make_program(const char *vertex, const char *fragment); // 0 = did not build, and the log says why

class Draw {
public:
    bool start(); // creates the context and makes it current on this thread
    void stop();

    EGLDisplay display() const { return display_; }
    EGLConfig config() const { return config_; }
    EGLContext context() const { return context_; }

    // The picture the calls below draw, until the next one. crop = the useful part of the buffer, in points.
    bool open(AHardwareBuffer *buffer, int crop_width, int crop_height, const avr_frame &info);
    void close();
    // That part of each eye, side by side. soft = fades out at the edges, to lie over another one. ahead = how
    // much of the last movement to add, 1 = as much as between two pictures; only after search said yes.
    bool video(GLuint target, int width, int height, const Area area[2], bool soft = false, float ahead = 0);
    // Looks for what moved since the picture before. turn (by columns) takes a direction seen by the head of
    // this one to what the head of the one before saw there; follows = that one was right before this.
    // shake = how far to the right and up the game moved this picture and the one before, in tangents (Jitter).
    bool search(const float turn[9], const float shake[4], bool follows);
    bool searches() const { return estimate_ != nullptr; }
    void panel(GLuint target, int width, int height, const void *pixels, int first_row = 0);

    // The brightness around the middle of the left eye, point by point of the video, from the picture
    // before the last one drawn: the GPU gets that long to deliver it. False when there is none.
    static constexpr int PATCH = 128;
    bool patch(std::vector<uint8_t> &pixels, avr_frame &info);

    // Looks at the whole open picture; answers with the brightest point of the one of the call before, 0 to 255, or -1.
    int brightest();
    // That same picture, small, from the top left: 4 bytes a point, the brightest of it and then its mean red, green and
    // blue. Both eyes, or the whole PS5 screen.
    static constexpr int LOOK_WIDTH = 64, LOOK_HEIGHT = 32;
    const std::vector<uint8_t> &looked() const { return looked_; }

private:
    void mesh(float *vertices, const avr_frame &info, int eye);
    void copy_patch(const avr_frame &info);
    void use(GLuint program, int eye, const Area &area, float flip, bool soft = false, float ahead = 0);
    void eye_mesh(int eye);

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

    std::vector<uint8_t> looked_;
    GLuint look_ = 0, look_target_ = 0;
    struct {
        GLuint buffer = 0;
        bool full = false;
    } looks_[2];
    int look_next_ = 0;

    EGLImageKHR image_ = EGL_NO_IMAGE_KHR;
    avr_frame info_{};
    float crop_[2] = {1, 1};
    // The search runs on a small gray copy, both eyes side by side; its sides are multiples of the blocks. On a
    // Quest 2 it takes 1.7 ms at this size and 7 ms at 1280x720.
    static constexpr int GRAY_WIDTH = 640, GRAY_HEIGHT = 360;
    EstimateMotion estimate_ = nullptr;
    GLuint turned_ = 0, calm_ = 0, corners_ = 0, grays_[2] = {}, seen_ = 0, motion_ = 0, calmed_ = 0;
    int blocks_[2] = {};
    int gray_next_ = 0;
    bool moving_ = false;
};
