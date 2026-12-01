/**
 * @file probe_runner.cpp
 * @brief Async hardware/software encoder probing on an isolated D3D11 adapter device.
 *
 * Key Mechanisms:
 * - Selects game or CUDA adapter by LUID and caches probed encoder capabilities under probeCacheMutex.
 * - Uses an RAII guard in the worker thread so probeInFlight clears even on failure or exception.
 */
#include "recorder/engine/probe/probe_runner.hpp"

#include "../../common/util/log.hpp"
#include "recorder/engine/encode/ffmpeg/d3d11_hwcontext.hpp"
#include "recorder/engine/probe/encoder_probe.hpp"
#include "recorder/engine/encode/ffmpeg/ffmpeg_loader.hpp"
#include "recorder/engine/encode/ffmpeg/cuda_bridge.hpp"

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/pixfmt.h>
}

#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace record::encode {

namespace {

// ==================== Constants & Internal State ====================

constexpr bool kLog = true;

std::vector<EncoderInfo> cachedEncoders;
bool hardwareEncodersProbed = false;

std::mutex probeCacheMutex;
std::atomic probeInFlight{false};
std::function<void()> probeDoneCallback;

// ==================== Implementation & Slices ====================

ComPtr<IDXGIAdapter> FindAdapterByLuid(const char luid[8]) {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.GetAddressOf())))) {
        return nullptr;
    }
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> candidate;
        if (factory->EnumAdapters1(i, candidate.GetAddressOf()) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(candidate->GetDesc1(&desc)) || std::memcmp(&desc.AdapterLuid, luid, 8) != 0) {
            continue;
        }
        ComPtr<IDXGIAdapter> adapter;
        if (SUCCEEDED(candidate.As(&adapter))) return adapter;
        return nullptr;
    }
    return nullptr;
}

std::vector<EncoderInfo> RunEncoderProbe(ID3D11Device* device) {
    const ULONGLONG probeStart = GetTickCount64();

    AVBufferRef* deviceRef = nullptr;
    AVBufferRef* nv12FramesRef = nullptr;
    AVBufferRef* p010FramesRef = nullptr;

    const bool cuda444 = device && cuda::InitializeFor(device);
    if (device) {
        deviceRef = CreateD3d11DeviceContext(device);
        if (deviceRef) {
            nv12FramesRef = CreateD3d11FramesContext(deviceRef, AV_PIX_FMT_NV12, 256, 256);
            p010FramesRef = CreateD3d11FramesContext(deviceRef, AV_PIX_FMT_P010, 256, 256);
        }
    }

    ProbeInputs inputs;
    inputs.nv12Frames = nv12FramesRef;
    inputs.p010Frames = p010FramesRef;
    inputs.cuda444 = cuda444;
    const auto result = ProbeAllEncoders(inputs);

    if (p010FramesRef) av_buffer_unref(&p010FramesRef);
    if (nv12FramesRef) av_buffer_unref(&nv12FramesRef);
    if (deviceRef) av_buffer_unref(&deviceRef);

    log_write<kLog>(
        L"[record] avcodec: encoder probe took {}ms ({} encoders, ffmpeg delay-load "
        L"included, cuda444={})\n",
        GetTickCount64() - probeStart, static_cast<int>(result.size()), cuda444
    );
    return result;
}

} // namespace

// ==================== Public API ====================

std::vector<EncoderInfo> ProbedEncoders() {
    std::scoped_lock lock(probeCacheMutex);
    return cachedEncoders;
}

void SetProbeCompletionCallback(std::function<void()> callback) {
    std::scoped_lock lock(probeCacheMutex);
    probeDoneCallback = std::move(callback);
}

bool RequestEncoderProbeAsync(ProbeRequest request) {
    if (!FfmpegAvailable()) return false;
    {
        std::scoped_lock lock(probeCacheMutex);
        if (hardwareEncodersProbed) return false;
    }
    if (probeInFlight.exchange(true)) return false;

    ComPtr<IDXGIAdapter> adapter;
    if (request.sourceTexture) {
        ComPtr<ID3D11Device> device;
        static_cast<ID3D11Texture2D*>(request.sourceTexture)->GetDevice(&device);
        if (device) {
            ComPtr<IDXGIDevice> dxgiDevice;
            if (SUCCEEDED(device.As(&dxgiDevice)) && dxgiDevice) {
                dxgiDevice->GetAdapter(&adapter);
            }
        }
    } else if (request.adapterLuid) {
        adapter = FindAdapterByLuid(request.adapterLuid);
        log_write<kLog>(
            L"[record] avcodec: catalog probe on the game adapter ({})\n",
            adapter ? L"found" : L"not enumerated, using the default adapter"
        );
    } else {
        char cudaLuid[8] = {};
        if (cuda::PreferredAdapterLuid(cudaLuid)) {
            adapter = FindAdapterByLuid(cudaLuid);
            log_write<kLog>(
                L"[record] avcodec: catalog probe on the CUDA adapter ({})\n",
                adapter ? L"found" : L"not enumerated, using the default adapter"
            );
        } else {
            log_write<kLog>(L"[record] avcodec: catalog probe on the default adapter (game "
                            L"adapter unknown, no CUDA adapter)\n");
        }
    }

    log_write<kLog>(L"[record] avcodec: encoder probe started on a worker thread\n");
    try {
        std::thread([adapter, runScoped = std::move(request.runScoped)]() {
            std::function<void()> callback;
            {
                std::vector<EncoderInfo> result;
                bool probed = false;
                struct ProbeInFlightGuard {
                    bool* succeededFlag = nullptr;
                    std::function<void()>* callbackOut = nullptr;
                    std::vector<EncoderInfo>* resultIn = nullptr;
                    ProbeInFlightGuard(bool* ok, std::function<void()>* cb, std::vector<EncoderInfo>* res)
                        : succeededFlag(ok), callbackOut(cb), resultIn(res) {}
                    ~ProbeInFlightGuard() {
                        {
                            std::scoped_lock lock(probeCacheMutex);
                            if (*succeededFlag) {
                                cachedEncoders = std::move(*resultIn);
                                hardwareEncodersProbed = true;
                            }
                            *callbackOut = probeDoneCallback;
                        }
                        probeInFlight = false;
                    }
                    ProbeInFlightGuard(const ProbeInFlightGuard&) = delete;
                    ProbeInFlightGuard& operator=(const ProbeInFlightGuard&) = delete;
                    ProbeInFlightGuard(ProbeInFlightGuard&&) = delete;
                    ProbeInFlightGuard& operator=(ProbeInFlightGuard&&) = delete;
                } guard{&probed, &callback, &result};

                auto probeOnWorker = [&]() {
                    ComPtr<ID3D11Device> device;
                    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
                    const HRESULT hr = D3D11CreateDevice(
                        adapter.Get(), adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                        nullptr, 0, D3D11_SDK_VERSION, &device, &level, nullptr
                    );

                    if (SUCCEEDED(hr) && device) {
                        result = RunEncoderProbe(device.Get());
                        probed = true;
                    } else {
                        log_write<kLog>(
                            L"[record] avcodec: async probe could not create a D3D11 "
                            L"device (hr=0x{:08X})\n",
                            static_cast<unsigned>(hr)
                        );
                    }
                };
                if (runScoped) {
                    runScoped(probeOnWorker);
                } else {
                    probeOnWorker();
                }
            }
            if (callback) callback();
        }).detach();
    } catch (...) {
        probeInFlight = false;
        return false;
    }
    return true;
}

} // namespace record::encode
