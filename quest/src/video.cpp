// SPDX-License-Identifier: GPL-3.0-or-later
#include "video.hpp"

#include "log.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sys/system_properties.h>
#include <unistd.h>

namespace {
constexpr int WAITING = 3; // more would only add delay
}

void Decoder::start(Client &client, const std::string &folder)
{
    client_ = &client;
    folder_ = folder;
    running_ = true;
    feeder_ = std::thread([this] { feed(); });
    drainer_ = std::thread([this] { drain(); });
}

void Decoder::stop()
{
    if (!running_.exchange(false))
        return;
    feeder_.join();
    drainer_.join();
    if (dump_)
        fclose(dump_);
    dump_ = nullptr;
    std::scoped_lock lock(codec_mutex_, reader_mutex_);
    close();
}

bool Decoder::open(const avr_frame &info)
{
    close();
    Codec next;
    next.kind = info.codec;
    next.width = info.width;
    next.height = info.height;
    const char *type = info.codec == AVR_H264 ? "video/avc" : "video/hevc";
    if (AImageReader_newWithUsage(info.width, info.height, AIMAGE_FORMAT_PRIVATE,
                                  AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE, WAITING + 4, &next.reader)) {
        LOG("video: no image reader");
        return false;
    }
    ANativeWindow *window = nullptr;
    AImageReader_getWindow(next.reader, &window);
    media_status_t status = AMEDIA_ERROR_UNKNOWN;
    // With the low latency options; if the decoder refuses, without them.
    for (int extras = 1; extras >= 0 && status != AMEDIA_OK; extras--) {
        next.codec = AMediaCodec_createDecoderByType(type);
        if (!next.codec)
            break;
        AMediaFormat *format = AMediaFormat_new();
        AMediaFormat_setString(format, AMEDIAFORMAT_KEY_MIME, type);
        AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_WIDTH, info.width);
        AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_HEIGHT, info.height);
        AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_MAX_INPUT_SIZE, AVR_MAX_CHUNKS * AVR_CHUNK);
        if (info.codec == AVR_H265_10)
            AMediaFormat_setInt32(format, "profile", 2);    // Main 10
        AMediaFormat_setInt32(format, "color-standard", 1); // BT.709
        AMediaFormat_setInt32(format, "color-range", 2);    // limited
        AMediaFormat_setInt32(format, "color-transfer", 3); // SDR
        if (extras) {
            AMediaFormat_setInt32(format, "priority", 0);
            AMediaFormat_setInt32(format, "low-latency", 1);
            AMediaFormat_setInt32(format, "vendor.qti-ext-dec-low-latency.enable", 1);
            AMediaFormat_setInt32(format, "vendor.qti-ext-dec-picture-order.enable", 1);
        }
        status = AMediaCodec_configure(next.codec, format, window, nullptr, 0);
        if (status == AMEDIA_OK)
            status = AMediaCodec_start(next.codec);
        AMediaFormat_delete(format);
        if (status != AMEDIA_OK) {
            AMediaCodec_delete(next.codec);
            next.codec = nullptr;
        }
    }
    LOG("video: decoder %s %ux%u, %d bits -> %d", type, info.width, info.height, info.codec == AVR_H265_10 ? 10 : 8, status);
    if (status != AMEDIA_OK) {
        AImageReader_delete(next.reader);
        return false;
    }
    codec_ = next;
    failed_ = false;
    return true;
}

void Decoder::close()
{
    if (codec_.codec) {
        AMediaCodec_stop(codec_.codec);
        AMediaCodec_delete(codec_.codec);
    }
    for (AImage *image : held_)
        AImage_delete(image);
    held_.clear();
    for (const Picture &picture : waiting_)
        AImage_delete(picture.image);
    waiting_.clear();
    if (codec_.reader)
        AImageReader_delete(codec_.reader);
    codec_ = {};
    std::lock_guard lock(sent_mutex_);
    sent_.clear();
}

// Keeps the video as it came, to measure it on a computer: setprop debug.othervisor.dump "id frames" saves that
// many frames to video.dump, each as size, avr_frame and data. Returns whether it needs a key frame.
bool Decoder::dump(const VideoFrame &frame)
{
    char line[PROP_VALUE_MAX] = "", id[32] = "";
    int count = 0;
    if (__system_property_get("debug.othervisor.dump", line) > 0 && sscanf(line, "%31s %d", id, &count) == 2 &&
        dump_id_ != id) {
        dump_id_ = id;
        if (dump_)
            fclose(dump_);
        dump_ = fopen((folder_ + "/video.dump").c_str(), "wb");
        dump_left_ = -count; // negative until the key frame it has to begin with
        LOG("dump: %d frames, %s", count, dump_ ? "open" : "cannot write");
    }
    if (!dump_)
        return false;
    if (dump_left_ < 0) {
        if (!frame.info.key)
            return true;
        dump_left_ = -dump_left_;
    }
    uint32_t size = static_cast<uint32_t>(frame.data.size());
    fwrite(&size, sizeof(size), 1, dump_);
    fwrite(&frame.info, sizeof(frame.info), 1, dump_);
    fwrite(frame.data.data(), 1, size, dump_);
    if (--dump_left_ <= 0) {
        fclose(dump_);
        dump_ = nullptr;
        LOG("dump: done");
    }
    return false;
}

void Decoder::feed()
{
    VideoFrame frame;
    bool lost = true;
    while (running_) {
        if (!client_->next_frame(frame, 50))
            continue;
        const avr_frame &info = frame.info;
        if (dump(frame))
            client_->need_key();
        if (failed_)
            lost = true;
        if (lost && !info.key) {
            client_->need_key();
            continue;
        }
        if (failed_ || !codec_.codec || info.codec != codec_.kind || info.width != codec_.width ||
            info.height != codec_.height) {
            bool opened;
            switching_ = true;
            {
                std::scoped_lock lock(codec_mutex_, reader_mutex_);
                opened = open(info);
            }
            switching_ = false;
            if (!opened) {
                lost = true;
                if (info.codec == AVR_H265_10)
                    client_->only_8_bits();
                usleep(500000);
                continue;
            }
        }
        lost = false;
        ssize_t index = AMediaCodec_dequeueInputBuffer(codec_.codec, 100000);
        size_t capacity = 0;
        uint8_t *buffer = index >= 0 ? AMediaCodec_getInputBuffer(codec_.codec, static_cast<size_t>(index), &capacity)
                                     : nullptr;
        if (!buffer || capacity < frame.data.size()) {
            LOG("video: frame %u did not get in (%zd, %zu bytes)", info.frame, index, frame.data.size());
            failed_ = true;
            continue;
        }
        memcpy(buffer, frame.data.data(), frame.data.size());
        {
            std::lock_guard lock(sent_mutex_);
            sent_[info.frame] = {info, local_us(), frame.arrived, 0};
            while (sent_.size() > 64)
                sent_.erase(sent_.begin());
        }
        // The frame number travels as the timestamp and comes back on the image.
        if (AMediaCodec_queueInputBuffer(codec_.codec, static_cast<size_t>(index), 0,
                                         frame.data.size(), info.frame, 0) != AMEDIA_OK)
            failed_ = true;
    }
}

void Decoder::drain()
{
    while (running_) {
        if (switching_ || failed_) {
            usleep(2000);
            continue;
        }
        std::unique_lock lock(codec_mutex_);
        if (!codec_.codec) {
            lock.unlock();
            usleep(5000);
            continue;
        }
        AMediaCodecBufferInfo info{};
        ssize_t index = AMediaCodec_dequeueOutputBuffer(codec_.codec, &info, 5000);
        if (index >= 0) {
            {
                std::lock_guard sent(sent_mutex_);
                auto found = sent_.find(static_cast<uint32_t>(info.presentationTimeUs));
                if (found != sent_.end()) {
                    found->second.decoded = local_us();
                    uint32_t took = static_cast<uint32_t>(local_us() - found->second.when);
                    decode_us_ = decode_us_ ? (decode_us_ * 15 + took) / 16 : took;
                }
            }
            AMediaCodec_releaseOutputBuffer(codec_.codec, static_cast<size_t>(index), info.size > 0);
        } else if (index != AMEDIACODEC_INFO_TRY_AGAIN_LATER &&
                   index != AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED &&
                   index != AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
            LOG("video: decoder stopped (%zd)", index);
            failed_ = true;
        }
    }
}

int32_t Decoder::later_us(uint32_t refresh_us) const
{
    // The wait sits between the two limits of age_ in next(): a quarter of a refresh is safe. From most of a
    // refresh on, it is shorter to go up to where age_ drops by one.
    float refresh = static_cast<float>(refresh_us), wait = age_ - delay_;
    return static_cast<int32_t>(wait - refresh * (wait > refresh * 0.7f ? 1.25f : 0.25f));
}

Picture Decoder::next(uint64_t display, uint32_t refresh_us)
{
    uint64_t now = local_us();
    std::unique_lock lock(reader_mutex_, std::try_to_lock);
    if (!lock.owns_lock() || !codec_.reader)
        return {};
    auto drop = [this] {
        AImage_delete(waiting_.front().image);
        waiting_.pop_front();
    };
    // How many of the pictures the wait is for, the others are late: less delay against steadier movement.
    // setprop debug.othervisor.wait 50 to 99, in %
    char value[PROP_VALUE_MAX] = "";
    float part = __system_property_get("debug.othervisor.wait", value) > 0 ? std::clamp(atoi(value), 50, 99) / 100.0f : 0.95f;
    Picture fresh;
    while (AImageReader_acquireNextImage(codec_.reader, &fresh.image) == AMEDIA_OK) {
        int64_t time = 0;
        AImage_getTimestamp(fresh.image, &time);
        std::lock_guard sent(sent_mutex_);
        auto found = sent_.find(static_cast<uint32_t>(time / 1000));
        if (found == sent_.end()) {
            AImage_delete(fresh.image);
            continue;
        }
        fresh.info = found->second.info;
        fresh.arrived = found->second.arrived;
        fresh.decoded = found->second.decoded;
        sent_.erase(sent_.begin(), found);
        waiting_.push_back(fresh);
        while (waiting_.size() > WAITING)
            drop();
        if (!display)
            continue;
        // As if it had been asked for the moment it left the decoder.
        int64_t waited = fresh.decoded && fresh.decoded < now ? static_cast<int64_t>(now - fresh.decoded) : 0;
        float took = static_cast<float>(static_cast<int64_t>(display - fresh.info.render_time) - waited);
        if (std::fabs(took - delay_) > 40000)
            delay_ = took; // first picture, or another game
        delay_ += took > delay_ ? 500.0f * part : -500.0f * (1 - part);
    }
    // Half a refresh of room to each side: a picture that comes a little early or late keeps its place.
    float refresh = static_cast<float>(refresh_us);
    auto age = [display](const Picture &picture) {
        return static_cast<float>(static_cast<int64_t>(display - picture.info.render_time));
    };
    if (std::fabs(age_ - delay_) > 3 * refresh)
        age_ = delay_ + refresh / 2;
    else if (age_ < delay_)
        age_ += refresh;
    else if (age_ > delay_ + refresh * 9 / 8)
        age_ -= refresh;
    auto due = [&](const Picture &picture) { return !display || age(picture) >= age_ - refresh / 2; };
    while (waiting_.size() > 1 && due(waiting_[1]))
        drop();
    if (waiting_.empty() || !due(waiting_.front()))
        return {};
    Picture out = waiting_.front();
    waiting_.pop_front();
    if (display) // the two clocks drift apart slowly
        age_ += std::clamp(age(out) - age_, -refresh, refresh) / 16;
    held_.push_back(out.image);
    while (held_.size() > 2) {
        AImage_delete(held_.front());
        held_.pop_front();
    }
    return out;
}
