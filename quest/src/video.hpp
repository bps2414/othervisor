// SPDX-License-Identifier: GPL-3.0-or-later
//
// The system decoder: takes the frames from the network and hands out images the GPU reads directly.
#pragma once

#include "client.hpp"

#include <media/NdkImageReader.h>
#include <media/NdkMediaCodec.h>

struct Picture {
    AImage *image = nullptr;
    avr_frame info{};
    uint64_t arrived = 0, decoded = 0; // our clock
};

class Decoder {
public:
    void start(Client &client, const std::string &folder);
    void stop();
    // The picture whose turn it is at display (PS5 clock, 0 = the newest), or image = nullptr. Pictures
    // come out at the pace they were drawn, not at the one the network delivered them. It stays valid
    // until the second next call that returns another.
    Picture next(uint64_t display, uint32_t refresh_us);
    uint32_t decode_us() const { return decode_us_.load(); }
    // How much later the pictures could leave the PS5 and still be in time for the same refresh; below 0 = they
    // have to leave earlier. What avr_pace carries.
    int32_t later_us(uint32_t refresh_us) const;

private:
    struct Codec {
        AMediaCodec *codec = nullptr;
        AImageReader *reader = nullptr;
        uint8_t kind = 0;
        uint16_t width = 0, height = 0;
    };
    struct Sent {
        avr_frame info;
        uint64_t when, arrived, decoded;
    };

    void feed();
    void drain();
    bool open(const avr_frame &info);
    void close();
    bool dump(const VideoFrame &frame);

    Client *client_ = nullptr;
    std::string folder_, dump_id_;
    FILE *dump_ = nullptr;
    int dump_left_ = 0;
    std::thread feeder_, drainer_;
    std::atomic<bool> running_{false}, failed_{false};
    // Replacing the decoder takes both locks.
    std::mutex codec_mutex_, reader_mutex_;
    std::atomic<bool> switching_{false};
    Codec codec_;
    std::deque<AImage *> held_;
    std::deque<Picture> waiting_; // decoded, not yet their turn
    float delay_ = 0; // from drawn to the soonest it can be shown, us: 19 in 20 pictures make it
    float age_ = 0;   // from drawn to shown, us: only changes when delay_ goes far from it
    std::mutex sent_mutex_;
    std::map<uint32_t, Sent> sent_; // frames inside the decoder or not shown yet
    std::atomic<uint32_t> decode_us_{0};
};
