// SPDX-License-Identifier: GPL-3.0-or-later
//
// Goes before every file when the app is built for a computer (quest/build.py --desktop): what the headers of the
// NDK expect from Android's own libc, and the few names of OpenGL that a computer does not have.
#pragma once

#define __ANDROID_API__ 34
#define __INTRODUCED_IN(...)
#define __INTRODUCED_IN_32(...)
#define __INTRODUCED_IN_64(...)
#define __DEPRECATED_IN(...)
#define __REMOVED_IN(...)
#define __RENAME(...)
#define __BIONIC_AVAILABILITY_GUARD(level) 1
#define __unused
#define __ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__ 1
#define EGL_NO_X11 1
#define EGL_NO_PLATFORM_SPECIFIC_TYPES 1

#ifdef __cplusplus
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <cstdarg>
#include <cstring>

// The pictures of the decoder are common textures here.
#undef GL_TEXTURE_EXTERNAL_OES
#define GL_TEXTURE_EXTERNAL_OES GL_TEXTURE_2D
using DesktopFunction = void (*)();
DesktopFunction desktop_function(const char *name);
void desktop_shader(GLuint shader, GLsizei count, const char *const *source, const GLint *length);
#define eglGetProcAddress desktop_function // desktop.hpp takes these two back
#define glShaderSource desktop_shader
#endif
