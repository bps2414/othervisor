// SPDX-License-Identifier: GPL-3.0-or-later
#include "client.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cstring>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

namespace {
constexpr uint64_t ALIVE_US = 3000000;
constexpr uint64_t FRAME_LIMIT_US = 40000; // after this a lost frame is no longer worth waiting for
constexpr uint64_t ASK_AGAIN_US = 10000;
constexpr uint64_t QUIET_US = 12000; // no new packet for the frame: Wi-Fi often pauses for a few ms
constexpr uint64_t LATE_US = 3000;  // Wi-Fi swaps packets around: a gap this young is not a loss
constexpr uint64_t KEY_AGAIN_US = 100000;
constexpr size_t QUEUE_LIMIT = 8;
constexpr size_t PLAIN_BYTES = 400; // a black picture takes 30 to 130; any scene, with the head moving, thousands
constexpr uint32_t AHEAD_LIMIT = 120; // frames; more than this is another run
constexpr size_t PENDING_MAX_FRAMES = 32;
constexpr size_t PENDING_MAX_BYTES = 64u << 20;

template <class T> bool is(const avr_header *head, uint8_t type, size_t size)
{
    return head->type == type && size == sizeof(T);
}
} // namespace

uint64_t local_us()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000000 + static_cast<uint64_t>(now.tv_nsec) / 1000;
}

bool Client::start(uint64_t device, const std::string &name, const std::vector<uint16_t> &rates,
                   bool hevc, uint16_t port)
{
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return false;
    int on = 1, buffer = 4 << 20;
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on));
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buffer, sizeof(buffer));
    int service = 5 << 5; // the Wi-Fi queue of video, ahead of downloads
    setsockopt(fd, IPPROTO_IP, IP_TOS, &service, sizeof(service));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    if (bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address))) {
        close(fd);
        return false;
    }
    socket_.store(fd, std::memory_order_release);
    identity_ = {};
    identity_.device = device;
    strncpy(identity_.name, name.c_str(), sizeof(identity_.name) - 1);
    for (size_t i = 0; i < rates.size() && i < 8; i++)
        identity_.hz[i] = rates[i];
    identity_.hevc = hevc;
    identity_.depth = hevc ? 10 : 8;
    running_ = true;
    thread_ = std::thread([this] { run(); });
    return true;
}

void Client::stop()
{
    if (!running_.exchange(false))
        return;
    if (link_ == Link::Connected) {
        avr_header bye = header(AVR_BYE, sizeof(bye));
        send(&bye, sizeof(bye));
    }
    queue_ready_.notify_all();
    thread_.join();
    int fd = socket_.exchange(-1, std::memory_order_acq_rel);
    if (fd >= 0)
        close(fd);
    disconnect();
}

avr_session Client::session()
{
    std::lock_guard lock(info_mutex_);
    return session_;
}

std::string Client::title()
{
    std::lock_guard lock(info_mutex_);
    return title_;
}

// ---- sending ----

avr_header Client::header(uint8_t type, size_t size) const
{
    return {AVR_MAGIC, AVR_VERSION, type, static_cast<uint16_t>(size), session_id_.load()};
}

void Client::send_to(const void *data, size_t size, uint32_t address, uint16_t port)
{
    int fd = socket_.load(std::memory_order_acquire);
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = address;
    to.sin_port = port;
    if (fd >= 0 && address)
        sendto(fd, data, size, MSG_DONTWAIT | MSG_NOSIGNAL, reinterpret_cast<sockaddr *>(&to),
               sizeof(to));
}

void Client::send(const void *data, size_t size)
{
    send_to(data, size, peer_, peer_port_);
}

void Client::send_join(uint32_t address, uint16_t port, uint8_t type)
{
    avr_join join = identity_;
    join.header = header(type, sizeof(join));
    join.header.session = 0;
    send_to(&join, sizeof(join), address, port);
}

// Grows even when the app opens again: it may take up the session it had, where the PS5 ignores old numbers.
uint32_t Client::next_sequence()
{
    return sequence_ = std::max(sequence_ + 1, static_cast<uint32_t>(local_us() / 1000));
}

void Client::send_state(avr_state &state)
{
    if (link_ != Link::Connected)
        return;
    state.header = header(AVR_STATE, sizeof(state));
    state.sequence = next_sequence();
    send(&state, sizeof(state));
}

void Client::send_pad(avr_pad &pad)
{
    if (link_ != Link::Connected)
        return;
    pad.header = header(AVR_PAD, sizeof(pad));
    pad.sequence = next_sequence();
    send(&pad, sizeof(pad));
}

void Client::send_device(avr_device &device)
{
    if (link_ != Link::Connected)
        return;
    device.header = header(AVR_DEVICE, sizeof(device));
    send(&device, sizeof(device));
}

void Client::send_view(const float tangents[4])
{
    avr_view view{header(AVR_VIEW, sizeof(view)), {tangents[0], tangents[1], tangents[2], tangents[3]}};
    if (link_ == Link::Connected)
        send(&view, sizeof(view));
    view.header.session = 0;
    send_to(&view, sizeof(view), ps5_, htons(AVR_PORT_DAEMON));
}

void Client::send_pace(int32_t later_us)
{
    avr_pace pace{header(AVR_PACE, sizeof(pace)), later_us};
    if (link_ == Link::Connected)
        send(&pace, sizeof(pace));
}

void Client::send_mark(avr_mark &mark)
{
    if (link_ != Link::Connected)
        return;
    mark.header = header(AVR_MARK, sizeof(mark));
    send(&mark, sizeof(mark));
}

void Client::only_8_bits()
{
    refused_10_ = true;
}

void Client::send_hub(uint32_t buttons, bool screen)
{
    screen_only_ = screen;
    avr_hub hub{header(AVR_HUB, sizeof(hub)), identity_.device, 0, buttons, screen, {}};
    hub.header.session = 0;
    // Grows even when the app opens again: the service ignores old numbers.
    hub.sequence = hub_sequence_ = std::max(hub_sequence_ + 1, static_cast<uint32_t>(local_us() / 1000));
    send_to(&hub, sizeof(hub), ps5_, htons(AVR_PORT_DAEMON));
}

Traffic Client::traffic()
{
    std::lock_guard lock(info_mutex_);
    return traffic_;
}

void Client::start_probe(uint32_t kbits, uint32_t milliseconds)
{
    avr_ask_probe ask{header(AVR_ASK_PROBE, sizeof(ask)), identity_.device, 0, kbits, milliseconds};
    ask.header.session = 0;
    {
        std::lock_guard lock(info_mutex_);
        ask.id = ++probe_id_;
        probe_ = {};
        probe_sent_ = probe_first_ = 0;
    }
    send_to(&ask, sizeof(ask), ps5_, htons(AVR_PORT_DAEMON));
}

ProbeResult Client::probe()
{
    std::lock_guard lock(info_mutex_);
    return probe_;
}

void Client::report(uint32_t latency_us, uint32_t decode_us)
{
    latency_ = latency_us;
    decode_ = decode_us;
}

void Client::stalled(bool game, uint32_t wait_us)
{
    stalls_[game]++;
    longest_stall_ = std::max(longest_stall_.load(), wait_us);
}

// ---- network thread ----

void Client::run()
{
    uint8_t data[2048];
    uint64_t announced = 0, clocked = 0, reported = local_us();
    while (running_) {
        int fd = socket_.load(std::memory_order_acquire);
        if (fd < 0)
            break;
        pollfd wait{fd, POLLIN, 0};
        poll(&wait, 1, 2);
        uint64_t now = local_us();
        for (int i = 0; i < 256; i++) {
            sockaddr_in from{};
            socklen_t length = sizeof(from);
            ssize_t size = recvfrom(fd, data, sizeof(data), MSG_DONTWAIT,
                                    reinterpret_cast<sockaddr *>(&from), &length);
            if (size < 0)
                break;
            if (!size)
                continue;
            now = local_us();
            receive(data, static_cast<size_t>(size), from.sin_addr.s_addr, from.sin_port, now);
        }
        bool connected = link_ == Link::Connected;
        if (refused_10_.exchange(false) && identity_.depth != 8) {
            identity_.depth = 8;
            if (connected) {
                avr_header bye = header(AVR_BYE, sizeof(bye));
                send(&bye, sizeof(bye));
                disconnect();
                connected = false;
            }
        }
        if (connected && now - heard_ > ALIVE_US) {
            disconnect();
            connected = false;
        }
        if (connected)
            check_frames(now);
        if (now - announced > (connected ? 10000000 : 2000000)) {
            announced = now;
            send_join(INADDR_BROADCAST, htons(AVR_PORT_DAEMON), AVR_ANNOUNCE);
            send_join(ps5_, htons(AVR_PORT_DAEMON), AVR_ANNOUNCE); // some routers drop broadcasts
        }
        if (connected && now - clocked > (samples_.size() < 8 ? 50000 : 500000)) {
            clocked = now;
            avr_clock ask{header(AVR_ASK_CLOCK, sizeof(ask)), now, 0};
            send(&ask, sizeof(ask));
        }
        if (connected && now - reported > 500000) {
            {
                std::lock_guard lock(info_mutex_);
                double part = static_cast<double>(now - reported) / 1e6;
                traffic_ = {static_cast<uint32_t>(stats_.frames / part + 0.5), std::max(missed_, stats_.lost_frames),
                            stats_.lost_packets, static_cast<uint32_t>(bytes_ * 8 / 1000 / part)};
                bytes_ = missed_ = 0;
            }
            reported = now;
            uint32_t late = stalls_[0].exchange(0), game = stalls_[1].exchange(0), longest = longest_stall_.exchange(0);
            if (late || game) {
                avr_stall stall{header(AVR_STALL, sizeof(stall)),
                                static_cast<uint16_t>(std::min<uint32_t>(late, 0xFFFFu)),
                                static_cast<uint16_t>(std::min<uint32_t>(game, 0xFFFFu)), longest};
                send(&stall, sizeof(stall));
            }
            stats_.header = header(AVR_STATS, sizeof(stats_));
            stats_.latency_us = latency_;
            stats_.decode_us = decode_;
            send(&stats_, sizeof(stats_));
            stats_ = {};
        }
    }
}

void Client::receive(const uint8_t *data, size_t size, uint32_t address, uint16_t port, uint64_t now)
{
    auto *head = reinterpret_cast<const avr_header *>(data);
    if (size < sizeof(*head) || head->magic != AVR_MAGIC || head->version != AVR_VERSION ||
        head->size != size)
        return;
    bool connected = link_ == Link::Connected, from_peer = connected && address == peer_;
    if (screen_only_ && address == ps5_) {
        // Someone asked for the PS5 screen. The game has the same address and keeps calling: while it has
        // a session it holds the only encoder, so it gets a goodbye and no more answers.
        bool offer = is<avr_session>(head, AVR_SESSION, size), of_game;
        {
            std::lock_guard lock(info_mutex_);
            of_game = offer ? reinterpret_cast<const avr_session *>(data)->source == AVR_FROM_GAME
                            : from_peer && port == peer_port_ && session_.source == AVR_FROM_GAME;
        }
        if (of_game && head->session) {
            game_port_ = port;
            avr_header bye = header(AVR_BYE, sizeof(bye));
            bye.session = head->session;
            send_to(&bye, sizeof(bye), address, port);
            if (from_peer && port == peer_port_)
                disconnect();
            return;
        }
        if (port == game_port_)
            return;
    }
    if (is<avr_hello>(head, AVR_HELLO, size)) {
        // One already in a session only calls again when it has lost us.
        if (!connected || from_peer) {
            char title[17] = {};
            memcpy(title, reinterpret_cast<const avr_hello *>(data)->title, 16);
            {
                std::lock_guard lock(info_mutex_);
                title_ = title;
            }
            send_join(address, port, AVR_JOIN);
        }
        return;
    }
    if (is<avr_session>(head, AVR_SESSION, size)) {
        if (!connected || from_peer)
            on_session(*reinterpret_cast<const avr_session *>(data), address, port, now);
        return;
    }
    if (is<avr_probe>(head, AVR_PROBE, size) && address == ps5_) {
        auto *packet = reinterpret_cast<const avr_probe *>(data);
        std::lock_guard lock(info_mutex_);
        if (!probe_id_ || packet->id != probe_id_)
            return;
        if (!probe_.received++) {
            probe_first_ = now;
            probe_sent_ = packet->sent;
        }
        probe_.sent = packet->count;
        probe_.arriving = now - probe_first_;
        if (packet->sent > probe_sent_)
            probe_.sending = std::max(probe_.sending, packet->sent - probe_sent_);
        return;
    }
    if (!from_peer || head->session != session_id_)
        return;
    heard_ = now;
    if (head->type == AVR_VIDEO && size > sizeof(avr_video)) {
        on_video(*reinterpret_cast<const avr_video *>(data), data + sizeof(avr_video),
                 size - sizeof(avr_video), now);
    } else if (is<avr_sound>(head, AVR_SOUND, size)) {
        if (on_sound)
            on_sound(*reinterpret_cast<const avr_sound *>(data));
    } else if (is<avr_rumble>(head, AVR_RUMBLE, size)) {
        if (on_rumble)
            on_rumble(reinterpret_cast<const avr_rumble *>(data)->strength);
    } else if (is<avr_clock>(head, AVR_CLOCK, size)) {
        on_clock(*reinterpret_cast<const avr_clock *>(data), now);
    } else if (is<avr_header>(head, AVR_BYE, size)) {
        said_bye_ = true;
        disconnect();
    }
}

void Client::on_session(const avr_session &session, uint32_t address, uint16_t port, uint64_t now)
{
    if (session.state != AVR_ACCEPTED || !session.header.session) {
        if (link_ != Link::Connected) {
            refused_by_ = address;
            link_ = Link::Refused;
        }
        return;
    }
    {
        std::lock_guard lock(info_mutex_);
        session_ = session;
    }
    heard_ = now;
    peer_ = ps5_ = address;
    peer_port_ = port;
    if (link_ == Link::Connected && session_id_ == session.header.session)
        return;
    session_id_ = session.header.session;
    said_bye_ = false;
    samples_.clear();
    clock_known_ = false;
    pending_.clear();
    plain_since_ = 0;
    expected_ = last_seen_ = 0;
    has_expected_ = has_last_seen_ = false;
    stats_ = {};
    waiting_key_ = true;
    key_asked_ = now; // the PS5 starts the session with a whole frame
    link_ = Link::Connected;
}

void Client::disconnect()
{
    link_ = Link::Searching;
    session_id_ = 0;
    peer_ = 0;
    clock_known_ = false;
    pending_.clear();
    expected_ = last_seen_ = 0;
    has_expected_ = has_last_seen_ = false;
    std::lock_guard lock(queue_mutex_);
    queue_.clear();
}

size_t Client::pending_bytes() const
{
    size_t total = 0;
    for (const auto &entry : pending_)
        total += entry.second.data.size();
    return total;
}

// ---- clock: the sample with the shortest round trip among the last ones counts ----

void Client::on_clock(const avr_clock &clock, uint64_t now)
{
    if (clock.asked > now || now - clock.asked > 1000000)
        return;
    uint32_t trip = static_cast<uint32_t>(now - clock.asked);
    samples_.push_back({trip, static_cast<int64_t>(clock.now - (clock.asked + trip / 2))});
    if (samples_.size() > 16)
        samples_.pop_front();
    const Sample *best = &samples_.front();
    for (const Sample &sample : samples_)
        if (sample.round_trip <= best->round_trip)
            best = &sample;
    clock_offset_ = best->offset;
    round_trip_ = best->round_trip;
    clock_known_ = true;
}

bool Client::to_ps5(uint64_t local, uint64_t &out) const
{
    out = local + static_cast<uint64_t>(clock_offset_.load());
    return clock_known_;
}

// ---- frames ----

void Client::on_video(const avr_video &video, const uint8_t *chunk, size_t size, uint64_t now)
{
    stats_.packets++;
    bytes_ += size;
    uint32_t number = video.frame, offset = static_cast<uint32_t>(video.index) * AVR_CHUNK;
    if (!video.count || video.count > AVR_MAX_CHUNKS || video.index >= video.count ||
        video.bytes <= static_cast<uint32_t>(video.count - 1) * AVR_CHUNK ||
        video.bytes > static_cast<uint32_t>(video.count) * AVR_CHUNK || video.bytes <= sizeof(avr_frame) ||
        offset >= video.bytes ||
        size != std::min<size_t>(AVR_CHUNK, video.bytes - offset))
        return;
    // Asked again and then both copies came: it was late, not lost.
    auto late = [&] { stats_.lost_packets -= stats_.lost_packets > 0; };
    if (has_expected_ && static_cast<int32_t>(number - expected_) < 0) {
        late();
        return; // already delivered or given up
    }
    if (has_last_seen_) {
        int32_t delta = static_cast<int32_t>(number - last_seen_);
        if (delta < -static_cast<int32_t>(AHEAD_LIMIT)) {
            late();
            return;
        }
        if (delta > static_cast<int32_t>(AHEAD_LIMIT)) {
            pending_.clear();
            has_expected_ = false;
            lose_sync(now);
        }
    }
    if (!has_last_seen_ || static_cast<int32_t>(number - last_seen_) > 0) {
        last_seen_ = number;
        has_last_seen_ = true;
    }
    if (pending_.find(number) == pending_.end()) {
        size_t held = pending_bytes();
        while (!pending_.empty() &&
               (pending_.size() >= PENDING_MAX_FRAMES || held + video.bytes > PENDING_MAX_BYTES)) {
            auto oldest = pending_.begin();
            for (auto it = std::next(oldest); it != pending_.end(); ++it)
                if (static_cast<int32_t>(it->first - oldest->first) < 0)
                    oldest = it;
            if (static_cast<int32_t>(number - oldest->first) < 0)
                return;
            if (!waiting_key_ && has_expected_ && oldest->first == expected_) {
                has_expected_ = false;
                lose_sync(now);
            }
            held -= oldest->second.data.size();
            pending_.erase(oldest);
        }
        if (video.bytes > PENDING_MAX_BYTES)
            return;
    }
    Pending &pending = pending_[number];
    if (!pending.count) {
        pending.count = video.count;
        pending.bytes = video.bytes;
        if (!pending.first)
            pending.first = now;
        pending.data.resize(video.bytes);
        pending.have.assign(video.count, 0);
        pending.requested.assign(video.count, 0);
    }
    if (pending.count != video.count || pending.bytes != video.bytes)
        return;
    if (pending.have[video.index]) {
        late();
        return;
    }
    memcpy(pending.data.data() + offset, chunk, size);
    pending.have[video.index] = 1;
    pending.received++;
    pending.last = now;
    if (video.index > pending.next && !pending.gap_since)
        pending.gap_since = now;
    pending.next = std::max<uint32_t>(pending.next, video.index + 1u);
    if (pending.received == pending.next)
        pending.gap_since = 0;
    if (pending.received == pending.count)
        check_frames(now);
}

void Client::ask_missing(uint32_t number, Pending &pending, uint64_t now)
{
    if (now - pending.asked < ASK_AGAIN_US)
        return;
    avr_lost lost{header(AVR_LOST, sizeof(lost)), number, 0, {}};
    if (!pending.count) {
        // None of its packets arrived: asks for the start blindly, the PS5 ignores what does not exist.
        for (; lost.count < 64; lost.count++)
            lost.index[lost.count] = lost.count;
    }
    uint32_t end = 0; // with the frame still arriving, only the gaps before the last packet
    // Frames are sent one after the other: once a newer one starts, the rest of this one is missing.
    bool whole = now - pending.last > (last_seen_ == number ? QUIET_US : LATE_US);
    if (pending.count && !whole && (!pending.gap_since || now - pending.gap_since < LATE_US))
        return;
    for (uint32_t i = 0; i < pending.count; i++)
        if (pending.have[i] || whole)
            end = i + 1;
    for (uint32_t i = 0; i < end && lost.count < 64; i++)
        if (!pending.have[i]) {
            lost.index[lost.count++] = static_cast<uint16_t>(i);
            stats_.lost_packets += !pending.requested[i];
            pending.requested[i] = 1;
        }
    if (!lost.count)
        return;
    pending.asked = now;
    send(&lost, sizeof(lost));
}

void Client::lose_sync(uint64_t now)
{
    waiting_key_ = true;
    avr_key key{header(AVR_KEY, sizeof(key)), last_seen_};
    send(&key, sizeof(key));
    key_asked_ = now;
}

void Client::need_key()
{
    waiting_key_ = true;
}

uint64_t Client::plain_us() const
{
    uint64_t since = plain_since_;
    return since ? local_us() - since : 0;
}

void Client::deliver(uint32_t number, Pending &pending)
{
    VideoFrame frame;
    memcpy(&frame.info, pending.data.data(), sizeof(frame.info));
    if (pending.bytes - sizeof(avr_frame) < PLAIN_BYTES) {
        if (!plain_since_)
            plain_since_ = pending.last;
    } else if (!frame.info.key) { // a whole picture is larger, even a black one
        plain_since_ = 0;
    }
    frame.info.frame = number;
    frame.data.assign(pending.data.begin() + sizeof(avr_frame), pending.data.end());
    frame.arrived = pending.last;
    stats_.frames++;
    if (has_expected_ && static_cast<int32_t>(number - expected_) > 0)
        missed_ += number - expected_;
    expected_ = number + 1;
    has_expected_ = true;
    std::lock_guard lock(queue_mutex_);
    if (queue_.size() >= QUEUE_LIMIT) { // the decoder does not keep up: starts over from the current one
        missed_ += static_cast<uint32_t>(queue_.size());
        queue_.clear();
        if (!frame.info.key) {
            missed_++;
            waiting_key_ = true;
            return;
        }
    }
    queue_.push_back(std::move(frame));
    queue_ready_.notify_one();
}

void Client::check_frames(uint64_t now)
{
    auto complete = [](const Pending &p) { return p.count && p.received == p.count; };
    auto is_key = [](const Pending &p) {
        return reinterpret_cast<const avr_frame *>(p.data.data())->key != 0;
    };
    for (;;) {
        if (waiting_key_) {
            // Only a whole frame restarts the decoder; the newest one that is complete.
            auto found = pending_.end();
            for (auto it = pending_.begin(); it != pending_.end(); ++it)
                if (complete(it->second) && is_key(it->second))
                    if (found == pending_.end() || static_cast<int32_t>(it->first - found->first) > 0)
                        found = it;
            if (found != pending_.end()) {
                uint32_t delivered = found->first;
                waiting_key_ = false;
                deliver(delivered, found->second);
                for (auto it = pending_.begin(); it != pending_.end();)
                    it = static_cast<int32_t>(it->first - delivered) <= 0 ? pending_.erase(it) : std::next(it);
                continue;
            }
            for (auto it = pending_.begin(); it != pending_.end();) {
                bool old = now - it->second.first > 4 * FRAME_LIMIT_US;
                bool useless = complete(it->second) || old;
                if (!useless && it->second.count)
                    ask_missing(it->first, it->second, now);
                it = useless ? pending_.erase(it) : std::next(it);
            }
            if (now - key_asked_ > KEY_AGAIN_US)
                lose_sync(now);
            return;
        }
        if (pending_.empty())
            return;
        auto it = pending_.find(expected_);
        if (it != pending_.end() && complete(it->second)) {
            deliver(expected_, it->second);
            pending_.erase(it);
            continue;
        }
        // The frame whose turn it is is missing. A newer one has started = all of it was lost.
        if (it == pending_.end()) {
            Pending &missing = pending_[expected_];
            missing.first = now;
            missing.last = now;
            ask_missing(expected_, missing, now);
            return;
        }
        if (now - it->second.first > FRAME_LIMIT_US) {
            stats_.lost_frames++;
            pending_.erase(it);
            lose_sync(now);
            continue;
        }
        for (auto &[number, pending] : pending_)
            if (!complete(pending))
                ask_missing(number, pending, now);
        return;
    }
}

bool Client::next_frame(VideoFrame &out, int timeout_ms)
{
    std::unique_lock lock(queue_mutex_);
    queue_ready_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                          [this] { return !queue_.empty() || !running_; });
    if (queue_.empty())
        return false;
    out = std::move(queue_.front());
    queue_.pop_front();
    return true;
}
