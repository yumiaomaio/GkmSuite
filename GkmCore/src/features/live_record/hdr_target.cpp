/**
 * @file hdr_target.cpp
 * @brief Double-buffered ARGBHalf consumer for HDR10 Live video recording.
 *
 * Key Mechanisms:
 * - Shared Substrate Consumer: Subscribes to Render::UberHdr's continuous UberPost slot so
 *   all render-pass hooks live in a single shared layer.
 * - Double Buffering: Writes the current frame into captureSlots[writeIndex] while publishing
 *   captureSlots[writeIndex ^ 1] so the main-thread encoder never reads an in-flight blit target.
 */

#include "features/live_record/hdr_target.hpp"

#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "render/uber_hdr.hpp"
#include "state/lifecycle_state.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>

namespace LiveRecord::HdrTarget {
namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;

using Render::UberHdr::CaptureSlot;
using Render::UberHdr::RenderTargetInfo;

// ==================== Internal State ====================

CaptureSlot captureSlots[2];
int captureWriteIndex = 0;
std::atomic captureRequested{false};
std::mutex publishedMutex;
void* publishedRenderTexture = nullptr;
void* publishedNativeTexture = nullptr;
int publishedWidth = 0;
int publishedHeight = 0;
uint64_t publishedFrameCount = 0;
int lastArmedWidth = 0;
int lastArmedHeight = 0;

// ==================== Implementation & Slices ====================

// -------------------- Double-Buffered Recording Slot --------------------

void ClearPublishedIfMatching(const void* renderTexture) {
    if (!renderTexture) return;
    std::scoped_lock lock(publishedMutex);
    if (publishedRenderTexture == renderTexture) {
        publishedRenderTexture = nullptr;
        publishedNativeTexture = nullptr;
        publishedWidth = 0;
        publishedHeight = 0;
    }
}

void PublishCaptureSlot(void* renderTexture, void* nativeTexture, int width, int height) {
    std::scoped_lock lock(publishedMutex);
    publishedRenderTexture = renderTexture;
    publishedNativeTexture = nativeTexture;
    publishedWidth = width;
    publishedHeight = height;
    ++publishedFrameCount;
}

bool ShouldCaptureRecordingFrame() {
    return LifecycleState::IsLiveActive() && IsRequested();
}

void OnRecordingUberPost(void* cmd, void* sourceHandle, void* material, int32_t passIndex,
                         const RenderTargetInfo& sourceInfo, int width, int height) {
    const int writeIndex = captureWriteIndex;
    const int prevIndex = writeIndex ^ 1;
    CaptureSlot& slot = captureSlots[writeIndex];
    const CaptureSlot& prevSlot = captureSlots[prevIndex];

    if (slot.renderTexture && (slot.width != width || slot.height != height)) {
        ClearPublishedIfMatching(slot.renderTexture);
    }
    if (!Render::UberHdr::EnsureCaptureSlot(slot, width, height) || !slot.nativeTexture) return;

    if (!Render::UberHdr::ReplayBlit(cmd, sourceHandle, slot.rtHandle, material, passIndex)) return;

    slot.ready = true;
    if (prevSlot.ready && prevSlot.renderTexture && prevSlot.nativeTexture &&
        prevSlot.width == width && prevSlot.height == height) {
        PublishCaptureSlot(prevSlot.renderTexture, prevSlot.nativeTexture, width, height);
    }
    captureWriteIndex = prevIndex;
    if (lastArmedWidth != width || lastArmedHeight != height) {
        lastArmedWidth = width;
        lastArmedHeight = height;
        log_write<kLog>(L"[record] HDR capture target armed ({}x{}, srcFmt={})\n", width, height,
                        sourceInfo.dxgiFormat);
    }
}

constexpr Render::UberHdr::UberConsumer kRecordingConsumer{
    .shouldCaptureFrame = ShouldCaptureRecordingFrame,
    .onUberPost = OnRecordingUberPost,
    .onFrameTick = nullptr,
};

AutoInit _initHdrTarget{[] {
    Render::UberHdr::SetContinuousConsumer(&kRecordingConsumer);
}};

}  // namespace

// ==================== Public API ====================

void SetRequested(bool requested) {
    if (!requested) {
        captureRequested.store(false, std::memory_order_release);
    }
    {
        std::scoped_lock lock(publishedMutex);
        publishedRenderTexture = nullptr;
        publishedNativeTexture = nullptr;
        publishedWidth = 0;
        publishedHeight = 0;
        publishedFrameCount = 0;
    }
    lastArmedWidth = 0;
    lastArmedHeight = 0;
    captureWriteIndex = 0;

    for (CaptureSlot& slot : captureSlots) {
        slot.ready = false;
    }
    if (requested) {
        captureRequested.store(true, std::memory_order_release);
    }
}

bool IsRequested() {
    return captureRequested.load(std::memory_order_acquire);
}

bool TryGetTarget(Snapshot& out) {
    std::scoped_lock lock(publishedMutex);
    if (!publishedRenderTexture || !publishedNativeTexture || publishedFrameCount == 0) {
        return false;
    }
    out.renderTexture = publishedRenderTexture;
    out.nativeTexture = publishedNativeTexture;
    out.width = publishedWidth;
    out.height = publishedHeight;
    out.frameCount = publishedFrameCount;
    return true;
}

}  // namespace LiveRecord::HdrTarget
