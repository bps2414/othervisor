// SPDX-License-Identifier: GPL-3.0-or-later
//
// Talks to the PS5 (protocol/stream_proto.h). Nothing here depends on Android or OpenXR: the tests run this
// same file on a PC against the network module of the PS5.
#pragma once

#include "../../protocol/stream_proto.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

uint64_t local_us(); // CLOCK_MONOTONIC

struct VideoFrame {
    avr_frame info;
    std::vector<uint8_t> data; // Annex B
    uint64_t arrived;          // local clock, last packet
};

enum class Link { Searching, Refused, Connected };

struct ProbeResult {
    uint32_t sent = 0, received = 0;  // packets
    uint64_t sending = 0, arriving = 0; // us between the first and the last one, on each side
};

struct Traffic { // the last half second
    uint32_t frames = 0, lost_frames = 0, lost_packets = 0, kbits = 0;
};

class Client {
public:
    // Called on the network thread.
    std::function<void(const avr_sound &)> on_sound;
    std::function<void(const uint8_t strength[2])> on_rumble;

    bool start(uint64_t device, const std::string &name, const std::vector<uint16_t> &rates,
               bool hevc, uint16_t port = AVR_PORT_HEADSET);
    void stop();

    Link link() const { return link_.load(); }
    bool said_bye() const { return said_bye_.load(); } // the last session ended on purpose, not by itself
    uint32_t refused_by() const { return refused_by_; } // the last PS5 that did not accept this headset, 0 = none
    avr_session session();
    std::string title();

    // The next frame the decoder can take, in order. false = nothing in time.
    bool next_frame(VideoFrame &out, int timeout_ms);
    void need_key(); // the decoder lost track
    uint64_t plain_us() const; // for how long the pictures have had nothing in them: a game still loading

    void send_state(avr_state &state); // fills in header and sequence
    void send_pad(avr_pad &pad);     // the same, for the PS5 screen
    // To the service, in any session: buttons held on the virtual DualSense and which picture to show.
    void send_hub(uint32_t buttons, bool screen);
    void send_device(avr_device &device); // battery and the like, for the TV
    void send_view(const float tangents[4]); // see avr_view; also to the service, for the next game
    void send_pace(int32_t later_us);
    void send_mark(avr_mark &mark); // fills in the header
    void only_8_bits(); // the decoder refused the other: starts the session again without it
    void report(uint32_t latency_us, uint32_t decode_us);
    void stalled(bool game, uint32_t wait_us); // a picture stayed too long, by the game or by coming late

    // The PS5 of the last session, or the one remembered from another day. Network order, 0 = none.
    uint32_t ps5() const { return ps5_.load(); }
    void remember(uint32_t address) { ps5_ = address; }
    uint32_t session_id() const { return session_id_.load(); } // changes when game and screen swap
    Traffic traffic();

    void start_probe(uint32_t kbits, uint32_t milliseconds);
    ProbeResult probe();

    // The PS5 clock for a local instant. false = not measured yet.
    bool to_ps5(uint64_t local, uint64_t &out) const;
    uint32_t round_trip_us() const { return round_trip_.load(); }

private:
    struct Pending {
        uint32_t count = 0, received = 0, bytes = 0;
        uint64_t first = 0, last = 0, asked = 0;
        uint32_t next = 0;      // one past the highest index seen
        uint64_t gap_since = 0; // when the oldest open gap showed up; 0 = none
        std::vector<uint8_t> data;
        std::vector<uint8_t> have, requested;
    };

    void run();
    void receive(const uint8_t *data, size_t size, uint32_t address, uint16_t port, uint64_t now);
    void on_session(const avr_session &session, uint32_t address, uint16_t port, uint64_t now);
    void on_video(const avr_video &video, const uint8_t *chunk, size_t size, uint64_t now);
    void on_clock(const avr_clock &clock, uint64_t now);
    void check_frames(uint64_t now);
    void ask_missing(uint32_t number, Pending &pending, uint64_t now);
    void deliver(uint32_t number, Pending &pending);
    void lose_sync(uint64_t now);
    void disconnect();
    size_t pending_bytes() const;
    void send_join(uint32_t address, uint16_t port, uint8_t type);
    uint32_t next_sequence();
    void send(const void *data, size_t size);
    void send_to(const void *data, size_t size, uint32_t address, uint16_t port);
    avr_header header(uint8_t type, size_t size) const;

    std::atomic<int> socket_{-1};
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<Link> link_{Link::Searching};
    std::atomic<bool> said_bye_{false};
    std::atomic<uint32_t> refused_by_{0};
    std::atomic<uint32_t> session_id_{0}, peer_{0};
    std::atomic<uint16_t> peer_port_{0};
    std::atomic<uint32_t> ps5_{0};
    std::atomic<bool> refused_10_{false};
    std::atomic<bool> screen_only_{false}; // the last send_hub() asked for the PS5 screen
    uint16_t game_port_ = 0;               // where the game calls from
    uint64_t heard_ = 0;
    avr_join identity_{};

    std::mutex info_mutex_;
    avr_session session_{};
    std::string title_;

    std::map<uint32_t, Pending> pending_;
    uint32_t expected_ = 0; // next frame the decoder expects
    bool has_expected_ = false;
    std::atomic<bool> waiting_key_{true};
    uint64_t key_asked_ = 0;
    uint32_t last_seen_ = 0;
    bool has_last_seen_ = false;

    std::mutex queue_mutex_;
    std::condition_variable queue_ready_;
    std::deque<VideoFrame> queue_;

    std::atomic<uint32_t> sequence_{0}, hub_sequence_{0};
    std::atomic<int64_t> clock_offset_{0};
    std::atomic<bool> clock_known_{false};
    std::atomic<uint32_t> round_trip_{0};
    struct Sample { uint32_t round_trip; int64_t offset; };
    std::deque<Sample> samples_;

    std::atomic<uint32_t> stalls_[2] = {}, longest_stall_{0}; // since the last report: late, game
    avr_stats stats_{};
    std::atomic<uint64_t> plain_since_{0}; // 0 = there is something to see
    uint32_t missed_ = 0; // pictures that never reached the decoder; stats_ only has what caused it
    uint64_t bytes_ = 0;       // of video since the last report
    Traffic traffic_;          // under info_mutex_, like the next ones
    ProbeResult probe_;
    uint32_t probe_id_ = 0;
    uint64_t probe_sent_ = 0, probe_first_ = 0;
    std::atomic<uint32_t> latency_{0}, decode_{0};
};
