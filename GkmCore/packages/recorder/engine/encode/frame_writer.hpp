#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>

extern "C" {
#include <libavcodec/avcodec.h>
}

namespace record::encode {

// Dedicated encode + mux worker using frame-following backpressure so frames are not dropped.
class FrameWriter {
public:
    bool Start(AVCodecContext* codecContext, AVPacket* packet, bool cudaPath);
    void Stop();
    bool Enqueue(AVFrame* frame);

    bool IsStopping() const { return stopping_.load(std::memory_order_acquire); }
    bool IsFailed() const { return failed_.load(std::memory_order_acquire); }
    bool IsAbandoned() const { return abandoned_.load(std::memory_order_acquire); }

private:
    size_t QueueDepth() const;
    void TouchProgress();
    int DrainPackets();
    int SendFrameOnWriter(AVFrame* frame);
    void Fail(int status, const wchar_t* what);
    void Loop();

    AVCodecContext* codecContext_ = nullptr;
    AVPacket* packet_ = nullptr;
    bool cudaPath_ = false;

    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable spaceCv_;
    std::condition_variable doneCv_;
    std::deque<AVFrame*> queue_;
    bool running_ = false;
    bool finished_ = false;
    std::atomic<int64_t> lastProgressNs_{0};
    std::atomic<bool> eof_{false};
    std::atomic<bool> stopping_{false};
    std::atomic<bool> failed_{false};
    std::atomic<bool> abandoned_{false};
};

} // namespace record::encode
