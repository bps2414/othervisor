// SPDX-License-Identifier: GPL-3.0-or-later
//
// How hot Android says the headset is. Asking takes a trip to another process, so it has its own thread.
#pragma once

#include "log.hpp"

#include <dlfcn.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

class Heat {
public:
    ~Heat() { stop(); }

    void start()
    {
        running_ = true;
        thread_ = std::thread([this] { run(); });
    }

    void stop()
    {
        {
            std::lock_guard lock(mutex_);
            running_ = false;
        }
        wake_.notify_all();
        if (thread_.joinable())
            thread_.join();
    }

    int status() const { return status_; } // 0 fine, 2 moderate, 6 shutting down

private:
    void run()
    {
        // From Android 11 on; the app still opens on 10.
        void *library = dlopen("libandroid.so", RTLD_NOW);
        auto acquire = library ? reinterpret_cast<void *(*)()>(dlsym(library, "AThermal_acquireManager")) : nullptr;
        auto release = library ? reinterpret_cast<void (*)(void *)>(dlsym(library, "AThermal_releaseManager")) : nullptr;
        auto current = library ? reinterpret_cast<int (*)(void *)>(dlsym(library, "AThermal_getCurrentThermalStatus"))
                               : nullptr;
        void *manager = acquire && release && current ? acquire() : nullptr;
        if (!manager) {
            LOG("heat: this Android does not tell");
            return;
        }
        std::unique_lock lock(mutex_);
        while (running_) {
            lock.unlock();
            int now = current(manager);
            status_ = now > 0 ? now : 0; // -1 = error
            lock.lock();
            wake_.wait_for(lock, std::chrono::seconds(5), [this] { return !running_; });
        }
        release(manager);
    }

    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool running_ = false; // under mutex_
    std::atomic<int> status_{0};
};
