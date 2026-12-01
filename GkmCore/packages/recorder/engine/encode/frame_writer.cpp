/**
 * @file frame_writer.cpp
 * @brief Asynchronous encode-and-mux worker with bounded queue backpressure.
 * Key Mechanisms:
 * - Synchronizes queue, EOF, and running_ state under mutex_ while draining encoder packets off the game thread.
 * - Enforces progress-aware stop timeouts; detach-and-abandon marks abandoned_ to block unsafe session restarts.
 */
#include "recorder/engine/encode/frame_writer.hpp"

#include "recorder/engine/session.hpp"
#include "../../common/util/log.hpp"
#include "recorder/engine/encode/muxer.hpp"
#include "recorder/engine/encode/ffmpeg/cuda_bridge.hpp"

#include <algorithm>
#include <chrono>

extern "C" {
#include <libavutil/error.h>
}

namespace record::encode {

namespace {

constexpr bool kLog = true;

// 4:4:4 CUDA frames carry roughly double the pixel footprint per frame, so use a shallower queue.
constexpr size_t kWriterQueueDepth = 8;
constexpr size_t kWriterQueueDepth444 = 4;

// Bounds keep a wedged driver from freezing the game thread on Stop() while allowing slow SW flushes.
constexpr int kEncoderDrainTimeoutMs = 5000;
constexpr int kWriterIdleTimeoutMs = 15000;
constexpr int kWriterMaxStopTimeoutMs = 120000;
constexpr int kWriterPollSliceMs = 250;
constexpr int kSlowWriterStopMs = 3000;

int64_t NowSteadyNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

size_t FrameWriter::QueueDepth() const {
    return cudaPath_ ? kWriterQueueDepth444 : kWriterQueueDepth;
}

void FrameWriter::TouchProgress() {
    lastProgressNs_.store(NowSteadyNs(), std::memory_order_release);
}

int FrameWriter::DrainPackets() {
    if (!codecContext_ || !packet_) return 0;
    for (;;) {
        const int status = avcodec_receive_packet(codecContext_, packet_);
        if (status == 0) {
            if (!WritePacket(packet_, codecContext_->time_base)) {
                SetLastEncodeError({
                    .kind = EncodeErrorKind::InternalError,
                    .statusCode = kStatusIoOpen,
                    .details = "muxer write failed",
                });
                return AVERROR(EIO);
            }
            TouchProgress();
            continue;
        }
        if (status == AVERROR(EAGAIN) || status == AVERROR_EOF) return 0;
        return status;
    }
}

int FrameWriter::SendFrameOnWriter(AVFrame* frame) {
    int status = avcodec_send_frame(codecContext_, frame);
    if (!frame && status == AVERROR_EOF) return 0;
    if (status == 0) {
        TouchProgress();
        return 0;
    }
    if (status != AVERROR(EAGAIN)) return status;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kEncoderDrainTimeoutMs);
    while (status == AVERROR(EAGAIN)) {
        const int drainStatus = DrainPackets();
        if (drainStatus < 0) return drainStatus;
        status = avcodec_send_frame(codecContext_, frame);
        if (!frame && status == AVERROR_EOF) return 0;
        if (status == 0) {
            TouchProgress();
            return 0;
        }
        if (status != AVERROR(EAGAIN)) break;
        if (std::chrono::steady_clock::now() >= deadline) {
            log_write<kLog>(L"[record] avcodec: encoder did not accept a frame within {} ms\n", kEncoderDrainTimeoutMs);
            return AVERROR(ETIMEDOUT);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return status;
}

void FrameWriter::Fail(int status, const wchar_t* what) {
    log_write<kLog>(L"[record] avcodec: writer {} failed ({})\n", what, status);
    {
        std::scoped_lock lock(mutex_);
        failed_ = true;
    }
    spaceCv_.notify_all();
}

void FrameWriter::Loop() {
    for (;;) {
        AVFrame* frame = nullptr;
        {
            std::unique_lock lock(mutex_);
            spaceCv_.wait(lock, [this] { return !queue_.empty() || eof_; });
            if (queue_.empty()) break;
            frame = queue_.front();
            queue_.pop_front();
        }
        spaceCv_.notify_all();

        if (failed_) {
            av_frame_free(&frame);
            continue;
        }

        TouchProgress();
        if (cudaPath_) cuda::PushContext();
        const int sendStatus = SendFrameOnWriter(frame);
        av_frame_free(&frame);
        if (sendStatus < 0) {
            Fail(sendStatus, L"send_frame");
        } else {
            const int drainStatus = DrainPackets();
            if (drainStatus < 0) Fail(drainStatus, L"receive_packet");
        }
        if (cudaPath_) cuda::PopContext();
    }

    if (!failed_) {
        if (cudaPath_) cuda::PushContext();
        const int flushStatus = SendFrameOnWriter(nullptr);
        if (flushStatus < 0 && flushStatus != AVERROR_EOF) {
            Fail(flushStatus, L"flush");
        } else {
            const int drainStatus = DrainPackets();
            if (drainStatus < 0) Fail(drainStatus, L"final receive_packet");
        }
        if (cudaPath_) cuda::PopContext();
    }

    {
        std::scoped_lock lock(mutex_);
        finished_ = true;
    }
    doneCv_.notify_all();
}

bool FrameWriter::Start(AVCodecContext* codecContext, AVPacket* packet, bool cudaPath) {
    if (IsAbandoned()) return false;
    {
        std::scoped_lock lock(mutex_);
        if (running_) return true;
        codecContext_ = codecContext;
        packet_ = packet;
        cudaPath_ = cudaPath;
        queue_.clear();
        eof_.store(false, std::memory_order_release);
        finished_ = false;
        stopping_.store(false, std::memory_order_release);
        failed_.store(false, std::memory_order_release);
        TouchProgress();
        running_ = true;
    }
    try {
        thread_ = std::thread(&FrameWriter::Loop, this);
    } catch (...) {
        {
            std::scoped_lock lock(mutex_);
            running_ = false;
            codecContext_ = nullptr;
            packet_ = nullptr;
            cudaPath_ = false;
        }
        return false;
    }
    return true;
}

void FrameWriter::Stop() {
    {
        std::scoped_lock lock(mutex_);
        if (!running_) return;
        stopping_.store(true, std::memory_order_release);
        eof_.store(true, std::memory_order_release);
    }
    TouchProgress();
    spaceCv_.notify_all();

    const auto waitStart = std::chrono::steady_clock::now();
    const auto maxDeadline = waitStart + std::chrono::milliseconds(kWriterMaxStopTimeoutMs);
    bool completed = false;
    {
        std::unique_lock lock(mutex_);
        for (;;) {
            if (finished_) {
                completed = true;
                break;
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= maxDeadline) break;

            const auto lastProgress = std::chrono::steady_clock::time_point(
                std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::nanoseconds(lastProgressNs_.load(std::memory_order_acquire))
                )
            );
            const auto idleDeadline = lastProgress + std::chrono::milliseconds(kWriterIdleTimeoutMs);
            if (now >= idleDeadline) break;

            const auto sliceDeadline = std::min({
                maxDeadline,
                idleDeadline,
                now + std::chrono::milliseconds(kWriterPollSliceMs),
            });
            if (doneCv_.wait_until(lock, sliceDeadline, [this] { return finished_; })) {
                completed = true;
                break;
            }
        }
    }

    if (!completed) {
        // Detach and leak encoder/muxer objects intentionally; abandoned_ blocks future starts.
        log_write<kLog>(
            L"[record] avcodec: writer still busy (idle>{}ms or total>{}ms); "
            L"abandoning it (encoder context leaked, further recordings refused)\n",
            kWriterIdleTimeoutMs, kWriterMaxStopTimeoutMs
        );
        abandoned_.store(true, std::memory_order_release);
        {
            std::scoped_lock lock(mutex_);
            failed_.store(true, std::memory_order_release);
            running_ = false;
        }
        spaceCv_.notify_all();
        if (thread_.joinable()) thread_.detach();
        return;
    }

    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - waitStart).count();
    if (elapsedMs >= kSlowWriterStopMs) {
        log_write<kLog>(L"[record] avcodec: slow stop, the writer drained for {} ms\n", elapsedMs);
    }

    if (thread_.joinable()) thread_.join();
    {
        std::scoped_lock lock(mutex_);
        running_ = false;
        stopping_.store(false, std::memory_order_release);
        codecContext_ = nullptr;
        packet_ = nullptr;
        cudaPath_ = false;
        finished_ = false;
    }
}

bool FrameWriter::Enqueue(AVFrame* frame) {
    std::unique_lock lock(mutex_);
    if (!running_) {
        lock.unlock();
        av_frame_free(&frame);
        return false;
    }

    spaceCv_.wait(lock, [this] { return queue_.size() < QueueDepth() || !running_ || failed_ || eof_; });
    if (!running_ || failed_ || eof_) {
        lock.unlock();
        av_frame_free(&frame);
        return false;
    }

    queue_.push_back(frame);
    lock.unlock();
    spaceCv_.notify_all();
    return true;
}

} // namespace record::encode
