// SPDX-License-Identifier: GPL-3.0-or-later
#include "console.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {
constexpr uint16_t PORT = 9780;
constexpr auto LIMIT = std::chrono::seconds(3);
constexpr auto EVERY = std::chrono::milliseconds(2500);
constexpr size_t LARGEST = 64 << 10;
constexpr int QUIET_AFTER = 3; // failures in a row before the summary is no longer trusted

bool wait_socket(int fd, short what, std::chrono::steady_clock::time_point until)
{
    for (;;) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now());
        if (left.count() <= 0)
            return false;
        pollfd wait{fd, what, 0};
        int ready = poll(&wait, 1, static_cast<int>(left.count()));
        if (ready > 0)
            return true;
        if (ready == 0 || errno != EINTR)
            return false;
    }
}
} // namespace

void Console::start(const std::atomic<bool> *awake)
{
    awake_ = awake;
    running_ = true;
    thread_ = std::thread([this] { run(); });
}

void Console::stop()
{
    if (!running_.exchange(false))
        return;
    wake_.notify_all();
    thread_.join();
}

Console::Values Console::summary()
{
    std::lock_guard lock(mutex_);
    return summary_;
}

void Console::post(const std::string &path, const std::string &body)
{
    {
        std::lock_guard lock(mutex_);
        queue_.emplace_back(path, body);
    }
    wake_.notify_all();
}

bool Console::request(const char *method, const std::string &path, const std::string &body, std::string &answer)
{
    auto until = std::chrono::steady_clock::now() + LIMIT;
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(PORT);
    to.sin_addr.s_addr = address_;
    if (!to.sin_addr.s_addr)
        return false;
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
        return false;
    int error = connect(fd, reinterpret_cast<sockaddr *>(&to), sizeof(to)) ? errno : 0;
    socklen_t length = sizeof(error);
    bool fine = !error || (error == EINPROGRESS && wait_socket(fd, POLLOUT, until) &&
                           !getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) && !error);
    std::string out = std::string(method) + " " + path + " HTTP/1.1\r\nHost: " + inet_ntoa(to.sin_addr) +
                      "\r\nX-Othervisor: 1\r\nContent-Length: " + std::to_string(body.size()) +
                      "\r\nConnection: close\r\n\r\n" + body;
    for (size_t sent = 0; fine && sent < out.size();) {
        ssize_t done = send(fd, out.data() + sent, out.size() - sent, MSG_NOSIGNAL);
        if (done > 0)
            sent += static_cast<size_t>(done);
        else
            fine = (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) && wait_socket(fd, POLLOUT, until);
    }
    std::string in;
    while (fine && in.size() < LARGEST) {
        char data[4096];
        ssize_t got = recv(fd, data, sizeof(data), 0);
        if (got > 0)
            in.append(data, static_cast<size_t>(got));
        else if (!got)
            break;
        else
            fine = (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) && wait_socket(fd, POLLIN, until);
    }
    close(fd);
    size_t start = in.find("\r\n\r\n");
    if (!fine || in.compare(0, 9, "HTTP/1.1 ") || in.compare(9, 3, "200") || start == std::string::npos)
        return false;
    answer = in.substr(start + 4);
    return true;
}

bool Console::refresh()
{
    std::string text;
    if (!request("GET", "/api/summary?app=1", "", text))
        return false;
    Values values;
    for (size_t at = 0; at < text.size();) {
        size_t end = std::min(text.find('\n', at), text.size()), equal = text.find('=', at);
        if (equal < end)
            values[text.substr(at, equal - at)] = text.substr(equal + 1, end - equal - 1);
        at = end + 1;
    }
    if (values["test"] == "1")
        test_requested_ = true;
    if (values["guide"] == "1")
        visit_requested_ = true;
    std::lock_guard lock(mutex_);
    summary_ = std::move(values);
    return true;
}

void Console::run()
{
    int failures = 0;
    while (running_) {
        std::pair<std::string, std::string> next;
        {
            std::unique_lock lock(mutex_);
            if (queue_.empty())
                wake_.wait_for(lock, EVERY, [this] { return !queue_.empty() || !running_; });
            if (!queue_.empty()) {
                next = std::move(queue_.front());
                queue_.pop_front();
            }
        }
        if (!running_)
            break;
        std::string answer;
        if (!next.first.empty())
            request("POST", next.first, next.second, answer);
        else if ((awake_ && !*awake_) || !address_)
            continue;
        if (refresh()) {
            failures = 0;
        } else if (++failures == QUIET_AFTER) {
            std::lock_guard lock(mutex_);
            summary_.clear();
        }
    }
}
