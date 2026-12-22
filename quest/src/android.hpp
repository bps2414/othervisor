// SPDX-License-Identifier: GPL-3.0-or-later
//
// What only exists in Java: the Wi-Fi lock, text drawn into a picture and installing an app.
#pragma once

#include <jni.h>

#include <cstdint>
#include <string>
#include <vector>

struct android_app;

struct TextLine {
    std::string text;
    float y, size; // baseline of the line, from the top
    int weight;
    uint32_t color; // ARGB
};

struct TextMask { // one line, coverage only, top row first
    int width = 0, height = 0;
    float baseline = 0; // from the top
    std::vector<uint8_t> pixels;
};

struct WifiFacts {
    bool connected = false;
    int megahertz = 0, signal = 0; // dBm
};

class Java {
public:
    void start(android_app *app);
    void stop();
    // While it holds, Wi-Fi does not sleep and delivers broadcast packets.
    void hold_wifi(bool on);
    // Centred lines in RGBA, bottom to top, as OpenGL expects; empty background.
    std::vector<uint32_t> text(const std::vector<TextLine> &lines, int width, int height);
    float measure(const std::string &text, float size, int weight);
    TextMask mask(const std::string &text, float size, int weight);
    WifiFacts wifi();
    int battery(bool &charging); // %, -1 = unknown
    std::string language(); // "pt-BR"

    enum class Update { Idle, Getting, Confirm, Failed }; // as in Updater.java
    void update(const std::string &url); // downloads the app and asks Android to install it
    Update updating();

private:
    bool failed(const char *where);
    bool font();
    jobject painter(float size, int weight); // the shared Paint, set up; null = no Java
    jobject service(const char *name);
    jclass updater();

    android_app *app_ = nullptr;
    JNIEnv *env_ = nullptr;
    jobject multicast_ = nullptr, wifi_ = nullptr, font_ = nullptr, paint_ = nullptr;
    jclass updater_ = nullptr;
};
