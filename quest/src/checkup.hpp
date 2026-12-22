// SPDX-License-Identifier: GPL-3.0-or-later
//
// "Test and set up": looks at the PS5, the headset and the network between them, and picks the
// quality that fits. Nothing here depends on Android.
#pragma once

#include "client.hpp"
#include "console.hpp"

struct DeviceFacts {
    bool wifi = false;
    int megahertz = 0, signal = 0; // dBm
    int battery = -1;              // %
    bool charging = false;
    std::vector<uint16_t> rates;
};

struct Check {
    enum class State { Good, Warn, Bad };
    std::string key; // texts: test.<key>.<good|warn|bad> and, when not good, the same with _d
    State state;
    std::string value; // goes in {v}
};

class Checkup {
public:
    ~Checkup() { stop(); }
    void start(Client &client, Console &console, const DeviceFacts &facts);
    void stop();

    bool running() const { return running_; }
    float progress() const { return progress_; } // 0 to 1
    std::vector<Check> results();
    static std::string text(const std::vector<Check> &checks); // for the web page

private:
    void run(DeviceFacts facts);
    void add(const char *key, Check::State state, const std::string &value = "");
    uint32_t fastest(); // kbit/s without loss, 0 = nothing arrived

    Client *client_ = nullptr;
    Console *console_ = nullptr;
    std::thread thread_;
    std::atomic<bool> running_{false}, cancel_{false};
    std::atomic<float> progress_{0};
    std::mutex mutex_;
    std::vector<Check> checks_;
};
