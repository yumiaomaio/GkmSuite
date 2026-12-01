/**
 * @file capture.cpp
 * @brief Independent and shutter-synchronized single-frame HDR photo capture.
 *
 * Key Mechanisms:
 * - Same-Frame Pre-Arm: Hooks VLSRPCameraController.CaptureRequest (with non-null onCapture)
 *   so Live Photo and 3D Photography arm the shared UberPost one-shot consumer before Frame N
 *   renders, while F11 provides an independent manual capture trigger in any 3D scene.
 * - Deferred Lockless Readback: Enqueues UberPost replay into a 3-slot ARGBHalf ring, waits
 *   across frames, copies to a D3D11 staging texture under ID3D11Multithread, maps with
 *   DO_NOT_WAIT, and encodes HDR PQ PNG / Linear EXR on a background worker thread.
 */

#include "features/hdr_photo/capture.hpp"

#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "il2cpp/types.hpp"
#include "render/uber_hdr.hpp"
#include "features/hdr_photo/encode.hpp"
#include "features/hdr_photo/uhdr_encode.hpp"
#include "state/lifecycle_state.hpp"
#include "state/state_core.hpp"
#include "view/toast/toast_overlay.hpp"

#include <d3d11.h>
#include <d3d11_4.h>
#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace HdrPhoto {
namespace {

namespace fs = std::filesystem;

// ==================== Constants & Types ====================

constexpr bool kLog = true;
constexpr int kPhotoSlotCount = 3;
constexpr int kRenderDelayFrames = 3;
constexpr int kMapDelayFrames = 2;
constexpr int kMaxMapRetries = 12;

enum class TriggerKind : uint8_t { Hotkey, Shutter };

enum class SlotState : uint8_t { Idle, WaitRender, WaitMap };

struct PhotoSlot {
    Render::UberHdr::CaptureSlot target;
    SlotState state = SlotState::Idle;
    int waitFrames = 0;
    int mapRetries = 0;
    TriggerKind trigger = TriggerKind::Hotkey;
    bool isLiveScene = false;
    int width = 0;
    int height = 0;
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
};

using Format = Config::Enums::HdrPhotoFormat;

struct EncodeTask {
    std::vector<uint16_t> halfRgba;
    int width = 0;
    int height = 0;
    Format formatMode = Format::HdrPqPng;
    TriggerKind trigger = TriggerKind::Hotkey;
    bool isLiveScene = false;
    SYSTEMTIME captureTime{};
};

// ==================== IL2CPP Metadata Reflection ====================

il2cpp::AutoClass _clsVlsrpCamCtrl{"VLSRPCameraController", "VL.Rendering", "vl-unity.Runtime"};

// ==================== Internal State ====================

PhotoSlot photoSlots[kPhotoSlotCount];
int nextSlotIndex = 0;

std::atomic<uint32_t> pendingShutterShots{0};
std::atomic<uint32_t> pendingHotkeyShots{0};
std::atomic hasActiveSlots{false};

std::mutex encodeMutex;
std::condition_variable encodeCv;
std::deque<EncodeTask> encodeQueue;
bool workerStop = false;
std::thread encodeWorker;

// ==================== Hook Declarations & Orig ====================

void VLSRPCam_CaptureRequest3_Hook(
    void* self, void* target, int32_t renderPassEvent, void* onCapture, const MethodInfo* method
);
decltype(&VLSRPCam_CaptureRequest3_Hook) VLSRPCam_CaptureRequest3_Orig = nullptr;

// ==================== Auto Registration ====================

AutoHookMethod _regVLSRPCamCaptureReq{
    &_clsVlsrpCamCtrl, "CaptureRequest", 3, VLSRPCam_CaptureRequest3_Hook, &VLSRPCam_CaptureRequest3_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Output Naming & Background Encoder --------------------

void ShowHdrToast(
    std::wstring_view msgZh, std::wstring_view msgEn, GlobalToast::Tone tone = GlobalToast::Tone::Warning,
    uint32_t durationMs = 1800
) {
    GlobalToast::ShowWithTag(L"HDR", Lang::IsChinese() ? msgZh : msgEn, tone, durationMs);
}

fs::path GetPhotoOutputDir() {
    const auto dllDir = DllDir();
    if (dllDir.empty()) return {};
    return fs::path(dllDir) / CONFIG_DIR / L"hdr_photos";
}

std::wstring BuildBaseFilename(const EncodeTask& task) {
    const wchar_t* triggerStr =
        (task.trigger == TriggerKind::Shutter) ? (task.isLiveScene ? L"live" : L"photo") : L"f11";
    return std::format(
        L"{:04d}{:02d}{:02d}_{:02d}{:02d}{:02d}_{:03d}_{}_{}x{}", task.captureTime.wYear, task.captureTime.wMonth,
        task.captureTime.wDay, task.captureTime.wHour, task.captureTime.wMinute, task.captureTime.wSecond,
        task.captureTime.wMilliseconds, triggerStr, task.width, task.height
    );
}

void RunEncodeTask(const EncodeTask& task) {
    const fs::path outDir = GetPhotoOutputDir();
    if (outDir.empty()) return;

    std::error_code ec;
    fs::create_directories(outDir, ec);
    const std::wstring baseName = BuildBaseFilename(task);

    bool writePq = false;
    bool writeExr = false;
    bool writeUhdr = false;
    switch (task.formatMode) {
    case Format::HdrPqPng:
        writePq = true;
        break;
    case Format::LinearExr:
        writeExr = true;
        break;
    case Format::Both:
        writePq = true;
        writeExr = true;
        break;
    case Format::UltraHdrJpeg:
        writeUhdr = true;
        break;
    case Format::All:
        writePq = true;
        writeExr = true;
        writeUhdr = true;
        break;
    }

    std::wstring writtenList;
    auto appendWritten = [&](const wchar_t* label) {
        if (!writtenList.empty()) writtenList += L" + ";
        writtenList += label;
    };

    bool uhdrMissingDll = false;
    bool uhdrFallbackToPq = false;
    if (writeUhdr) {
        if (!Uhdr::Ready()) {
            uhdrMissingDll = true;
            if (task.formatMode == Format::UltraHdrJpeg) {
                uhdrFallbackToPq = true;
                writePq = true;
                log_write<kLog>(L"[hdr_photo] Ultra HDR unavailable (uhdr.dll missing); falling back to HDR PQ PNG\n");
            } else {
                log_write<kLog>(L"[hdr_photo] Ultra HDR skipped: uhdr.dll unavailable\n");
            }
        } else if (
            Encode::WriteUltraHdrJpeg(
                outDir / (baseName + L"_ultrahdr.jpg"), task.width, task.height, task.halfRgba.data()
            )
        ) {
            appendWritten(L"UltraHDR");
        }
    }

    if (writePq &&
        Encode::WriteHdrPqPng(outDir / (baseName + L"_hdr_pq.png"), task.width, task.height, task.halfRgba.data())) {
        appendWritten(uhdrFallbackToPq ? L"PQ PNG (fallback)" : L"PQ PNG");
    }
    if (writeExr &&
        Encode::WriteUncompressedHalfExr(
            outDir / (baseName + L"_linear.exr"), task.width, task.height, task.halfRgba.data()
        )) {
        appendWritten(L"EXR");
    }

    if (!writtenList.empty()) {
        if (task.trigger == TriggerKind::Hotkey) {
            ShowHdrToast(
                std::format(L"已保存 {} ({}x{})", writtenList, task.width, task.height),
                std::format(L"Saved {} ({}x{})", writtenList, task.width, task.height), GlobalToast::Tone::Success
            );
        }
        return;
    }

    if (uhdrMissingDll && !writePq && !writeExr) {
        ShowHdrToast(L"Ultra HDR 需要 uhdr.dll", L"Ultra HDR requires uhdr.dll", GlobalToast::Tone::Warning, 2000);
    } else {
        ShowHdrToast(L"HDR 照片导出失败", L"HDR photo export failed", GlobalToast::Tone::Warning, 2000);
    }
}

void EncodeWorkerLoop() {
    for (;;) {
        EncodeTask task;
        {
            std::unique_lock lock(encodeMutex);
            encodeCv.wait(lock, [] { return workerStop || !encodeQueue.empty(); });
            if (workerStop && encodeQueue.empty()) return;
            task = std::move(encodeQueue.front());
            encodeQueue.pop_front();
        }
        RunEncodeTask(task);
    }
}

void EnqueueEncodeTask(EncodeTask&& task) {
    std::scoped_lock lock(encodeMutex);
    if (workerStop) return;
    if (!encodeWorker.joinable()) {
        encodeWorker = std::thread(EncodeWorkerLoop);
    }
    encodeQueue.push_back(std::move(task));
    encodeCv.notify_one();
}

void StopEncodeWorker() {
    std::thread workerToJoin;
    {
        std::scoped_lock lock(encodeMutex);
        workerStop = true;
        workerToJoin = std::move(encodeWorker);
    }
    encodeCv.notify_all();
    if (workerToJoin.joinable()) {
        workerToJoin.join();
    }
}

// -------------------- D3D11 Multithread Staging Readback --------------------

class MultithreadGuard {
public:
    explicit MultithreadGuard(ID3D11Device* device) {
        if (!device) return;
        if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&mt_))) && mt_) {
            mt_->SetMultithreadProtected(TRUE);
            mt_->Enter();
        }
    }

    ~MultithreadGuard() {
        if (mt_) {
            mt_->Leave();
        }
    }

    MultithreadGuard(const MultithreadGuard&) = delete;
    MultithreadGuard& operator=(const MultithreadGuard&) = delete;
    MultithreadGuard(MultithreadGuard&&) = delete;
    MultithreadGuard& operator=(MultithreadGuard&&) = delete;

private:
    Microsoft::WRL::ComPtr<ID3D11Multithread> mt_;
};

void ResetSlotReadback(PhotoSlot& slot) {
    slot.state = SlotState::Idle;
    slot.waitFrames = 0;
    slot.mapRetries = 0;
    slot.staging.Reset();
    slot.context.Reset();
    slot.device.Reset();
}

void UpdateHasActiveFlag() {
    bool anyActive = false;
    for (const PhotoSlot& slot : photoSlots) {
        if (slot.state != SlotState::Idle) {
            anyActive = true;
            break;
        }
    }
    hasActiveSlots.store(anyActive, std::memory_order_release);
}

bool BeginStagingCopy(PhotoSlot& slot) {
    auto* const srcTex = static_cast<ID3D11Texture2D*>(slot.target.nativeTexture);
    if (!srcTex) return false;

    D3D11_TEXTURE2D_DESC desc{};
    if (!Render::UberHdr::TryReadTextureDesc(slot.target.nativeTexture, desc)) {
        log_write<kLog>(L"[hdr_photo] slot texture unreadable (already released)\n");
        return false;
    }
    if (desc.Width == 0 || desc.Height == 0) return false;
    if (desc.Format != DXGI_FORMAT_R16G16B16A16_FLOAT && desc.Format != DXGI_FORMAT_R16G16B16A16_TYPELESS) {
        log_write<kLog>(L"[hdr_photo] unexpected ARGBHalf format dxgi={}\n", static_cast<uint32_t>(desc.Format));
        return false;
    }

    srcTex->GetDevice(&slot.device);
    if (!slot.device) return false;
    slot.device->GetImmediateContext(&slot.context);
    if (!slot.context) return false;

    D3D11_TEXTURE2D_DESC stagingDesc = desc;
    stagingDesc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stagingDesc.MiscFlags = 0;

    const HRESULT hrCreate = slot.device->CreateTexture2D(&stagingDesc, nullptr, &slot.staging);
    if (FAILED(hrCreate) || !slot.staging) {
        log_write<kLog>(L"[hdr_photo] CreateTexture2D staging failed (hr=0x{:08x})\n", static_cast<uint32_t>(hrCreate));
        return false;
    }

    {
        const MultithreadGuard guard(slot.device.Get());
        slot.context->CopyResource(slot.staging.Get(), srcTex);
    }

    slot.width = static_cast<int>(desc.Width);
    slot.height = static_cast<int>(desc.Height);
    slot.state = SlotState::WaitMap;
    slot.waitFrames = kMapDelayFrames;
    slot.mapRetries = 0;
    return true;
}

HRESULT TryCompleteReadback(PhotoSlot& slot) {
    if (!slot.device || !slot.context || !slot.staging) return S_OK;

    D3D11_MAPPED_SUBRESOURCE mapped{};
    HRESULT hr = E_FAIL;
    {
        const MultithreadGuard guard(slot.device.Get());
        hr = slot.context->Map(slot.staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
            return hr;
        }
        if (SUCCEEDED(hr) && mapped.pData) {
            const size_t rowHalfs = static_cast<size_t>(slot.width) * 4;
            std::vector<uint16_t> pixels(rowHalfs * static_cast<size_t>(slot.height));
            for (int y = 0; y < slot.height; ++y) {
                const auto* row = static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch;
                std::memcpy(pixels.data() + static_cast<size_t>(y) * rowHalfs, row, rowHalfs * sizeof(uint16_t));
            }
            slot.context->Unmap(slot.staging.Get(), 0);

            EncodeTask task;
            task.halfRgba = std::move(pixels);
            task.width = slot.width;
            task.height = slot.height;
            task.formatMode = Config::HdrPhotoFormat;
            task.trigger = slot.trigger;
            task.isLiveScene = slot.isLiveScene;
            GetLocalTime(&task.captureTime);
            EnqueueEncodeTask(std::move(task));
            return S_OK;
        }
    }

    return FAILED(hr) ? hr : E_FAIL;
}

// -------------------- UberHdr One-Shot Consumer --------------------

bool ShouldCapturePhotoFrame() {
    if (!State::IsD3D11()) return false;
    return pendingShutterShots.load(std::memory_order_acquire) > 0 ||
        pendingHotkeyShots.load(std::memory_order_acquire) > 0;
}

PhotoSlot* AcquireFreeSlot() {
    for (int offset = 0; offset < kPhotoSlotCount; ++offset) {
        const int idx = (nextSlotIndex + offset) % kPhotoSlotCount;
        if (photoSlots[idx].state == SlotState::Idle) {
            nextSlotIndex = (idx + 1) % kPhotoSlotCount;
            return &photoSlots[idx];
        }
    }
    return nullptr;
}

std::optional<TriggerKind> TryConsumePendingTrigger() {
    uint32_t shutter = pendingShutterShots.load(std::memory_order_acquire);
    while (shutter > 0) {
        if (pendingShutterShots.compare_exchange_weak(shutter, shutter - 1, std::memory_order_acq_rel)) {
            return TriggerKind::Shutter;
        }
    }
    uint32_t hotkey = pendingHotkeyShots.load(std::memory_order_acquire);
    while (hotkey > 0) {
        if (pendingHotkeyShots.compare_exchange_weak(hotkey, hotkey - 1, std::memory_order_acq_rel)) {
            return TriggerKind::Hotkey;
        }
    }
    return std::nullopt;
}

void OnPhotoUberPost(
    void* cmd, void* sourceHandle, void* material, int32_t passIndex, const Render::UberHdr::RenderTargetInfo&,
    int width, int height
) {
    const auto trigger = TryConsumePendingTrigger();
    if (!trigger) return;

    PhotoSlot* const slot = AcquireFreeSlot();
    if (!slot || !Render::UberHdr::EnsureCaptureSlot(slot->target, width, height) || !slot->target.nativeTexture) {
        log_write<kLog>(
            L"[hdr_photo] skipped capture: {} ({}x{})\n", slot ? L"CaptureSlot alloc failed" : L"readback slots busy",
            width, height
        );
        return;
    }

    if (!Render::UberHdr::ReplayBlit(cmd, sourceHandle, slot->target.rtHandle, material, passIndex)) {
        return;
    }

    slot->state = SlotState::WaitRender;
    slot->waitFrames = kRenderDelayFrames;
    slot->mapRetries = 0;
    slot->trigger = *trigger;
    slot->isLiveScene = LifecycleState::IsLiveActive();
    hasActiveSlots.store(true, std::memory_order_release);
}

void OnPhotoFrameTick() {
    if (!hasActiveSlots.load(std::memory_order_acquire)) return;

    for (PhotoSlot& slot : photoSlots) {
        if (slot.state == SlotState::WaitRender) {
            if (--slot.waitFrames <= 0 && !BeginStagingCopy(slot)) {
                if (slot.trigger == TriggerKind::Hotkey) {
                    ShowHdrToast(L"HDR 抓拍读取失败", L"HDR capture failed");
                }
                ResetSlotReadback(slot);
            }
        } else if (slot.state == SlotState::WaitMap) {
            if (slot.waitFrames > 0) {
                --slot.waitFrames;
                continue;
            }
            const HRESULT hrMap = TryCompleteReadback(slot);
            const bool timedOut = (hrMap == DXGI_ERROR_WAS_STILL_DRAWING) && (++slot.mapRetries >= kMaxMapRetries);
            if (hrMap != DXGI_ERROR_WAS_STILL_DRAWING || timedOut) {
                if (FAILED(hrMap)) {
                    log_write<kLog>(
                        L"[hdr_photo] GPU staging readback {} (hr=0x{:08x})\n", timedOut ? L"timed out" : L"failed",
                        static_cast<uint32_t>(hrMap)
                    );
                    if (slot.trigger == TriggerKind::Hotkey) {
                        ShowHdrToast(L"HDR 抓拍回读失败", L"HDR readback failed");
                    }
                }
                ResetSlotReadback(slot);
            }
        }
    }
    UpdateHasActiveFlag();
}

constexpr Render::UberHdr::UberConsumer kPhotoConsumer{
    .shouldCaptureFrame = ShouldCapturePhotoFrame,
    .onUberPost = OnPhotoUberPost,
    .onFrameTick = OnPhotoFrameTick,
};

// -------------------- Trigger Hook & Hotkey --------------------

// VL.Rendering.VLSRPCameraController.CaptureRequest
void VLSRPCam_CaptureRequest3_Hook(
    void* self, void* target, int32_t renderPassEvent, void* onCapture, const MethodInfo* method
) {
    VLSRPCam_CaptureRequest3_Orig(self, target, renderPassEvent, onCapture, method);

    // Internal UpdateCapturedTexture passes onCapture == nullptr; MultiCapturePresenter photo
    // shutters (Live & Photography) always supply a completion callback.
    if (onCapture && Config::enabled && Config::HdrPhotoOnShutter) {
        if (!State::IsD3D11()) {
            static bool loggedUnsupported = false;
            if (!loggedUnsupported) {
                loggedUnsupported = true;
                log_write<kLog>(
                    L"[hdr_photo] shutter capture disabled on {} (D3D11 only)\n", State::GetGraphicsDeviceName()
                );
            }
            return;
        }
        pendingShutterShots.fetch_add(1, std::memory_order_acq_rel);
    }
}

AutoInit _initHdrPhoto{[] {
    Render::UberHdr::SetOneShotConsumer(&kPhotoConsumer);
    Uhdr::Load(DllDir());

    HookEngine::KeyDown.subscribe([](const KeyEvent& e) {
        if (e.isRepeat || !Config::enabled) return;
        if (e.key == VK_F11 && !e.ctrl && !e.shift && !e.alt) {
            TriggerCapture();
        }
    });

    HookEngine::ShutdownRequested.subscribe([](bool isProcessTerminate) {
        Render::UberHdr::SetOneShotConsumer(nullptr);
        if (isProcessTerminate) {
            std::scoped_lock lock(encodeMutex);
            workerStop = true;
            if (encodeWorker.joinable()) {
                encodeWorker.detach();
            }
            return;
        }
        StopEncodeWorker();
        Uhdr::Unload();
    });
}};

} // namespace

// ==================== Public API ====================

void TriggerCapture() {
    if (!State::IsD3D11()) {
        log_write<kLog>(
            L"[hdr_photo] skipped capture: unsupported on {} (D3D11 only)\n", State::GetGraphicsDeviceName()
        );
        ShowHdrToast(L"HDR 抓拍仅支持 Direct3D 11", L"HDR capture requires Direct3D 11");
        return;
    }
    pendingHotkeyShots.fetch_add(1, std::memory_order_acq_rel);
}

} // namespace HdrPhoto
