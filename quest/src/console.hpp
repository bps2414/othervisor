// SPDX-License-Identifier: GPL-3.0-or-later
//
// Talks to the PS5 service over HTTP (ps5/service/service.c): its summary, settings and test results.
// Nothing here depends on Android.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>

class Console {
public:
    using Values = std::map<std::string, std::string>;

    void start(const std::atomic<bool> *awake); // stays quiet while *awake is false
    void stop();
    void set_address(uint32_t address) { address_ = address; } // network order; 0 = none yet

    Values summary(); // the last one that arrived; empty = no answer lately
    void post(const std::string &path, const std::string &body = ""); // sends later, in order
    bool take_test_request() { return test_requested_.exchange(false); } // asked on the web page

    bool take_visit_request() { return visit_requested_.exchange(false); } // the same

    // Wait for the answer (up to 3 s): not for the drawing thread. false = no answer or an error.
    bool request(const char *method, const std::string &path, const std::string &body, std::string &answer);
    bool refresh();

private:
    void run();

    std::atomic<uint32_t> address_{0};
    std::atomic<bool> running_{false}, test_requested_{false}, visit_requested_{false};
    const std::atomic<bool> *awake_ = nullptr;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::pair<std::string, std::string>> queue_;
    Values summary_;
};
