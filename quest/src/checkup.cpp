// SPDX-License-Identifier: GPL-3.0-or-later
#include "checkup.hpp"

#include <algorithm>
#include <chrono>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>

namespace {
constexpr uint32_t RATES[] = {20, 40, 60, 80, 100, 120}; // Mbit/s
constexpr uint32_t BURST_MS = 600;
constexpr uint32_t CEILING = 30000; // kbit/s: above it the Quest 2 decoder piles up delay
constexpr int WEAK_SIGNAL = -67, BAD_SIGNAL = -75; // dBm

bool same_network(uint32_t address)
{
    ifaddrs *list = nullptr;
    bool same = false;
    if (getifaddrs(&list))
        return true; // cannot tell: the other checks will
    for (ifaddrs *at = list; at; at = at->ifa_next) {
        if (!at->ifa_addr || !at->ifa_netmask || at->ifa_addr->sa_family != AF_INET ||
            at->ifa_flags & IFF_LOOPBACK)
            continue;
        uint32_t mine = reinterpret_cast<sockaddr_in *>(at->ifa_addr)->sin_addr.s_addr;
        uint32_t mask = reinterpret_cast<sockaddr_in *>(at->ifa_netmask)->sin_addr.s_addr;
        same |= mask && (mine & mask) == (address & mask);
    }
    freeifaddrs(list);
    return same;
}
} // namespace

void Checkup::start(Client &client, Console &console, const DeviceFacts &facts)
{
    if (running_)
        return;
    stop();
    client_ = &client;
    console_ = &console;
    cancel_ = false;
    progress_ = 0;
    {
        std::lock_guard lock(mutex_);
        checks_.clear();
    }
    running_ = true;
    thread_ = std::thread([this, facts] {
        run(facts);
        running_ = false;
    });
}

void Checkup::stop()
{
    cancel_ = true;
    if (thread_.joinable())
        thread_.join();
}

std::vector<Check> Checkup::results()
{
    std::lock_guard lock(mutex_);
    return checks_;
}

std::string Checkup::text(const std::vector<Check> &checks)
{
    static const char *const NAMES[] = {"good", "warn", "bad"};
    std::string out;
    for (const Check &check : checks)
        out += check.key + "=" + NAMES[static_cast<int>(check.state)] + "," + check.value + "\n";
    return out;
}

void Checkup::add(const char *key, Check::State state, const std::string &value)
{
    std::lock_guard lock(mutex_);
    checks_.push_back({key, state, value});
}

uint32_t Checkup::fastest()
{
    uint32_t best = 0;
    for (size_t i = 0; i < std::size(RATES) && !cancel_; i++) {
        bool clean = false;
        for (int attempt = 0; attempt < 2 && !clean && !cancel_; attempt++) { // Wi-Fi hiccups: try twice
            client_->start_probe(RATES[i] * 1000, BURST_MS);
            std::this_thread::sleep_for(std::chrono::milliseconds(BURST_MS + 250));
            ProbeResult result = client_->probe();
            // Lost packets, or a queue that grew while they travelled, both mean it is too much.
            clean = result.sent && result.received * 500 >= result.sent * 499 &&
                    result.arriving < result.sending + BURST_MS * 1000 / 10;
        }
        progress_ = 0.2f + 0.7f * static_cast<float>(i + 1) / static_cast<float>(std::size(RATES));
        if (!clean)
            break;
        best = RATES[i] * 1000;
    }
    return best;
}

void Checkup::run(DeviceFacts facts)
{
    using State = Check::State;
    progress_ = 0.05f;
    if (!facts.wifi)
        add("wifi", State::Bad);
    else if (facts.megahertz && facts.megahertz < 4900)
        add("band", State::Bad);
    else
        add("band", State::Good, facts.megahertz >= 5925 ? "6 GHz" : "5 GHz");
    if (facts.wifi && facts.signal < 0) {
        std::string signal = std::to_string(facts.signal) + " dBm";
        add("signal", facts.signal < BAD_SIGNAL ? State::Bad : facts.signal < WEAK_SIGNAL ? State::Warn : State::Good,
            signal);
    }
    bool answers = client_->ps5() && (console_->refresh() || console_->refresh());
    Console::Values summary = answers ? console_->summary() : Console::Values{};
    add("service", answers ? State::Good : State::Bad);
    progress_ = 0.15f;
    if (answers) {
        if (!same_network(client_->ps5()))
            add("network", State::Warn);
        bool libraries = summary["libraries"] == "1";
        add("libraries", libraries ? State::Good : State::Bad);
        uint32_t best = fastest();
        if (cancel_)
            return;
        std::string speed = std::to_string(best / 1000) + " Mbit/s";
        add("speed", best >= 60000 ? State::Good : best >= 40000 ? State::Warn : State::Bad, speed);
        if (best) {
            // Two thirds of what got through clean, in steps of 1 Mbit/s.
            uint32_t rate = std::min(best * 13 / 20 / 1000 * 1000, CEILING);
            std::string level = summary["level"];
            if (rate < 20000)
                level = "economy";
            else if (level != "maximum" || rate < CEILING)
                level = "recommended";
            rate = std::min(rate, level == "economy" ? 15000u : CEILING);
            std::string answer, number = std::to_string(rate);
            bool saved = console_->request("POST", "/api/level?name=" + level, "", answer) &&
                         console_->request("POST", "/api/adjust",
                                           "bitrate=" + number + "\nscreen_bitrate=" + number + "\n", answer);
            // The value is the level's name: whoever shows it translates it.
            add("setting", saved ? State::Good : State::Bad, level);
        }
    }
    uint16_t top = 0;
    for (uint16_t rate : facts.rates)
        if (rate % 60 == 0)
            top = std::max(top, rate);
    if (!facts.rates.empty())
        add("hz", top >= 120 ? State::Good : State::Warn, "120 Hz");
    if (facts.battery >= 0)
        add("battery", facts.battery >= 30 || facts.charging ? State::Good : State::Warn,
            std::to_string(facts.battery) + "%");
    if (answers) {
        std::string answer;
        console_->request("POST", "/api/result", text(results()), answer);
        console_->refresh();
    }
    progress_ = 1;
}
