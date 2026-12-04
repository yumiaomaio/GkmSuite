/**
 * @file capture.cpp
 * @brief Live track extraction from the music bundle stream and optional WAV decoding.
 *
 * Key Mechanisms:
 * - Load-time identity: the Octo loader reports each bundle name, and Live tracks arrive as
 *   `sud_music_live_<song>-<singer>_true-001`, so song and singer are known without reflection
 *   and every singer has its own bundle.
 * - Stream rebuild: `AssetBundle.LoadFromStreamAsync` receives a seekable MaskedHeaderStream;
 *   it is read to the end and rewound, then unpacked via `LiveAudio::FsbUnpack`.
 * - Container hand-off: validated FSB5 containers are cached until Ctrl+Alt+A writes `.fsb`
 *   files; if `_GkmSuite/vgmstream/vgmstream-cli.exe` is present, a background worker spawns
 *   it out-of-process to emit 48kHz Stereo 32-bit Float `.wav` without loading extra codecs
 *   into the game process.
 */

#include "features/live_audio/capture.hpp"
#include "features/live_audio/fsb_unpack.hpp"

#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "il2cpp/api.hpp"
#include "il2cpp/registry.hpp"
#include "il2cpp/types.hpp"
#include "view/toast/toast_overlay.hpp"

#include <windows.h>
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace LiveAudio {
namespace {

namespace fs = std::filesystem;

// ==================== Constants & Types ====================

constexpr bool kLog = true;

// Live tracks are served as `sud_music_live_<song>-<singer>_true-001` bundles.
constexpr std::wstring_view kMusicBundlePrefix = L"sud_music_live_";

constexpr size_t kReadChunk = static_cast<size_t>(1) << 20;
constexpr int64_t kMaxBundleBytes = static_cast<int64_t>(64) << 20;
constexpr size_t kMaxCapturedTracks = 8;
constexpr size_t kMaxContainersPerBundle = 4;
constexpr size_t kStringPeekChars = 96;
constexpr size_t kMaxCliLogBytes = 2048;
constexpr uintmax_t kMinWavBytes = 44;
constexpr DWORD kVgmstreamTimeoutMs = 60000;

struct StringPeek {
    int length = -1;
    wchar_t text[kStringPeekChars] = {};
};

struct CapturedTrack {
    std::wstring name;
    std::vector<uint8_t> container;
    uint32_t samples = 0;
    uint32_t channels = 0;
    uint32_t sampleRate = 0;
    bool dirty = true;
};

struct DecodeBatch {
    fs::path cliPath;
    std::vector<fs::path> fsbPaths;
};

struct UniqueHandle {
    HANDLE handle = nullptr;

    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE h) : handle(h) {}
    ~UniqueHandle() { Reset(); }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    void Reset() {
        if (handle && handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
        }
        handle = nullptr;
    }
};

// ==================== IL2CPP Metadata Reflection ====================

il2cpp::AutoClass _clsByte{"Byte", "System", "mscorlib"};
il2cpp::AutoClass _clsMaskedStream{"MaskedHeaderStream", "Campus.Common", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsOctoBundleLoader{"OctoAssetBundleLoader", "Octo.Loader", "Octo"};
il2cpp::AutoClass _clsAssetBundle{"AssetBundle", "UnityEngine", "UnityEngine.AssetBundleModule"};

il2cpp::AutoMethod<bool (*)(void*, const MethodInfo*)> _fnCanSeek{&_clsMaskedStream, "get_CanSeek", 0};
il2cpp::AutoMethod<int64_t (*)(void*, const MethodInfo*)> _fnLength{&_clsMaskedStream, "get_Length", 0};
il2cpp::AutoMethod<int64_t (*)(void*, const MethodInfo*)> _fnGetPosition{&_clsMaskedStream, "get_Position", 0};
il2cpp::AutoMethod<void (*)(void*, int64_t, const MethodInfo*)> _fnSetPosition{&_clsMaskedStream, "set_Position", 1};
il2cpp::AutoMethod<int (*)(void*, void*, int, int, const MethodInfo*)> _fnRead{&_clsMaskedStream, "Read", 3};

// ==================== Internal State ====================

std::mutex stateMutex;
std::wstring pendingBundle; // bundle name reported by the Octo loader, consumed once
bool pendingIsMusic = false;
std::vector<CapturedTrack> tracks;

std::mutex decodeMutex;
std::condition_variable decodeCv;
std::deque<DecodeBatch> decodeQueue;
bool decodeWorkerStop = false;
std::thread decodeWorker;

// ==================== Hook Declarations & Orig ====================

void OctoBundleLoader_LoadFromCache_Hook(
    void* self, void* name, void* callback, void* progress, const MethodInfo* method
);
decltype(&OctoBundleLoader_LoadFromCache_Hook) OctoBundleLoader_LoadFromCache_Orig = nullptr;

void* AssetBundle_LoadFromStreamAsync_Hook(void* stream, const MethodInfo* method);
decltype(&AssetBundle_LoadFromStreamAsync_Hook) AssetBundle_LoadFromStreamAsync_Orig = nullptr;

// ==================== Auto Registration ====================

AutoHookMethod _regOctoBundleLoad{
    &_clsOctoBundleLoader, "LoadFromCacheOrDownload", 3, OctoBundleLoader_LoadFromCache_Hook,
    &OctoBundleLoader_LoadFromCache_Orig
};

AutoHookMethod _regAssetBundleStream{
    &_clsAssetBundle, "LoadFromStreamAsync", 1, AssetBundle_LoadFromStreamAsync_Hook,
    &AssetBundle_LoadFromStreamAsync_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Bundle Capture --------------------

StringPeek PeekString(const void* str) {
    StringPeek peek;
    __try {
        if (str) {
            const auto* managed = static_cast<const il2cpp::String*>(str);
            peek.length = managed->length;
            for (int index = 0; index < static_cast<int>(kStringPeekChars) - 1 && index < managed->length; ++index) {
                peek.text[index] = managed->chars[index];
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        peek.length = -1;
    }
    return peek;
}

// Reads the whole bundle stream, then hands it back exactly where Unity expects it.
bool ReadStreamPayload(void* stream, const std::wstring& name, std::vector<uint8_t>& bundle) {
    const bool canSeek = _fnCanSeek(stream, nullptr);
    const int64_t length = canSeek ? _fnLength(stream, nullptr) : -1;
    if (!canSeek || length <= 0 || length > kMaxBundleBytes) {
        log_write<kLog>(L"[live_audio] Capture skipped for '{}' (seek={}, length={})\n", name, canSeek, length);
        return false;
    }

    const int64_t savedPosition = _fnGetPosition(stream, nullptr);
    _fnSetPosition(stream, 0, nullptr);

    bundle.assign(static_cast<size_t>(length), 0);
    size_t total = 0;

    void* buffer = il2cpp::NewArray(_clsByte, kReadChunk);
    // IL2CPP's GC is conservative and non-moving, so this native local keeps the array alive
    // for the reads below; the volatile root makes that dependency visible to the optimizer.
    [[maybe_unused]] const volatile uintptr_t bufferKeepAlive = reinterpret_cast<uintptr_t>(buffer);

    const auto chunk = il2cpp::GetArraySpan<const uint8_t>(buffer);
    if (chunk.size() < kReadChunk) {
        _fnSetPosition(stream, savedPosition, nullptr);
        log_write<kLog>(L"[live_audio] Read buffer unavailable for '{}'\n", name);
        return false;
    }

    while (total < bundle.size()) {
        const int read = _fnRead(stream, buffer, 0, static_cast<int>(kReadChunk), nullptr);
        if (read <= 0) break;
        const size_t take = std::min<size_t>(static_cast<size_t>(read), bundle.size() - total);
        std::memcpy(bundle.data() + total, chunk.data(), take);
        total += take;
    }

    _fnSetPosition(stream, savedPosition, nullptr);
    bundle.resize(total);
    return !bundle.empty();
}

void StoreTracks(std::vector<CapturedTrack> found) {
    const std::scoped_lock lock(stateMutex);
    for (auto& track : found) {
        const auto existing = std::ranges::find_if(tracks, [&track](const CapturedTrack& candidate) {
            return candidate.name == track.name;
        });
        if (existing != tracks.end()) {
            *existing = std::move(track);
        } else {
            tracks.push_back(std::move(track));
        }
    }
    while (tracks.size() > kMaxCapturedTracks) {
        tracks.erase(tracks.begin());
    }
}

void CaptureMusicBundle(void* stream, const std::wstring& name) {
    if (!stream || !il2cpp::array_new || !_clsByte.klass) return;

    std::vector<uint8_t> bundle;
    if (!ReadStreamPayload(stream, name, bundle)) return;
    if (bundle.size() < FsbUnpack::kUnityFsMinHeaderBytes) {
        log_write<kLog>(L"[live_audio] Bundle '{}' yielded only {} bytes\n", name, bundle.size());
        return;
    }

    std::vector<uint8_t> data;
    if (!FsbUnpack::DecodeUnityFsBundle(bundle, data)) {
        log_write<kLog>(
            L"[live_audio] Could not decode bundle '{}' ({:.2f} MB)\n", name,
            static_cast<double>(bundle.size()) / (1024.0 * 1024.0)
        );
        return;
    }

    std::vector<FsbUnpack::ExtractedContainer> extracted;
    FsbUnpack::ScanFsb5Containers(data, kMaxContainersPerBundle, extracted);
    if (extracted.empty()) {
        log_write<kLog>(
            L"[live_audio] No FSB5 container inside '{}' ({:.2f} MB decoded)\n", name,
            static_cast<double>(data.size()) / (1024.0 * 1024.0)
        );
        return;
    }

    std::vector<CapturedTrack> found;
    found.reserve(extracted.size());
    for (size_t i = 0; i < extracted.size(); ++i) {
        auto& item = extracted[i];
        CapturedTrack track;
        track.name = (i == 0) ? name : (name + L"#" + std::to_wstring(i + 1));
        track.samples = item.header.samples;
        track.channels = item.header.channels;
        track.sampleRate = item.header.sampleRate;
        track.container = std::move(item.data);
        log_write<kLog>(
            L"[live_audio] Captured '{}': FSB5 at +0x{:X}, {} Hz, {} ch, {} samples, {:.2f} MB\n", track.name,
            item.offset, item.header.sampleRate, item.header.channels, item.header.samples,
            item.header.totalSize / (1024.0 * 1024.0)
        );
        found.push_back(std::move(track));
    }
    StoreTracks(std::move(found));
}

// -------------------- Hooks --------------------

// Octo.Loader.OctoAssetBundleLoader.LoadFromCacheOrDownload
void OctoBundleLoader_LoadFromCache_Hook(
    void* self, void* name, void* callback, void* progress, const MethodInfo* method
) {
    const StringPeek peek = PeekString(name);
    if (peek.length >= 0) {
        std::wstring bundleName(peek.text);
        const bool isMusic = std::wstring_view(bundleName).starts_with(kMusicBundlePrefix);
        {
            const std::scoped_lock lock(stateMutex);
            pendingBundle = bundleName;
            pendingIsMusic = isMusic;
        }
        if (isMusic) {
            log_write<kLog>(L"[live_audio] Music bundle: '{}'\n", bundleName);
        }
    } else {
        // Never attribute a later stream to a name we could not read.
        const std::scoped_lock lock(stateMutex);
        pendingBundle.clear();
        pendingIsMusic = false;
    }
    OctoBundleLoader_LoadFromCache_Orig(self, name, callback, progress, method);
}

// UnityEngine.AssetBundle.LoadFromStreamAsync
void* AssetBundle_LoadFromStreamAsync_Hook(void* stream, const MethodInfo* method) {
    std::wstring pendingName;
    bool isMusic = false;
    {
        const std::scoped_lock lock(stateMutex);
        pendingName.swap(pendingBundle);
        isMusic = std::exchange(pendingIsMusic, false);
    }
    if (isMusic && stream) {
        CaptureMusicBundle(stream, pendingName);
    }
    return AssetBundle_LoadFromStreamAsync_Orig(stream, method);
}

// -------------------- WAV Decode Worker --------------------

void ShowAudioToast(
    std::wstring_view msgZh, std::wstring_view msgEn, GlobalToast::Tone tone = GlobalToast::Tone::Warning,
    uint32_t durationMs = 1800
) {
    GlobalToast::ShowWithTag(L"AUDIO", Lang::IsChinese() ? msgZh : msgEn, tone, durationMs);
}

fs::path FindVgmstreamCli() {
    const fs::path baseDir = fs::path(DllDir());
    if (baseDir.empty()) return {};

    const fs::path candidates[] = {
        baseDir / CONFIG_DIR / L"vgmstream" / L"vgmstream-cli.exe",
        baseDir / L"vgmstream" / L"vgmstream-cli.exe",
    };
    std::error_code ec;
    for (const fs::path& candidate : candidates) {
        if (fs::is_regular_file(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

bool IsDecodeStopping() {
    std::scoped_lock lock(decodeMutex);
    return decodeWorkerStop;
}

bool DecodeFsbWithCli(const fs::path& cliPath, const fs::path& fsbPath, const fs::path& wavPath) {
    SECURITY_ATTRIBUTES sa{
        .nLength = sizeof(sa),
        .bInheritHandle = TRUE,
    };
    HANDLE rawReadPipe = nullptr;
    HANDLE rawWritePipe = nullptr;
    if (!CreatePipe(&rawReadPipe, &rawWritePipe, &sa, 0)) {
        log_write<kLog>(L"[live_audio] CreatePipe failed (err={})\n", GetLastError());
        return false;
    }
    UniqueHandle readPipe(rawReadPipe);
    UniqueHandle writePipe(rawWritePipe);
    SetHandleInformation(readPipe.handle, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{
        .cb = sizeof(si),
        .dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES,
        .wShowWindow = SW_HIDE,
        .hStdOutput = writePipe.handle,
        .hStdError = writePipe.handle,
    };
    PROCESS_INFORMATION pi{};

    std::wstring cmdLine =
        std::format(L"\"{}\" -W 4 -i -o \"{}\" \"{}\"", cliPath.wstring(), wavPath.wstring(), fsbPath.wstring());
    const std::wstring workDir = cliPath.parent_path().wstring();

    if (!CreateProcessW(
            cliPath.c_str(), cmdLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
            workDir.empty() ? nullptr : workDir.c_str(), &si, &pi
        )) {
        log_write<kLog>(L"[live_audio] CreateProcessW failed for {} (err={})\n", cliPath.wstring(), GetLastError());
        return false;
    }

    UniqueHandle procHandle(pi.hProcess);
    UniqueHandle threadHandle(pi.hThread);
    // Close parent's write handle immediately so ReadFile observes EOF on child exit.
    writePipe.Reset();

    std::string cliOutput;
    char buf[512];
    DWORD bytesRead = 0;
    while (ReadFile(readPipe.handle, buf, sizeof(buf), &bytesRead, nullptr) && bytesRead > 0) {
        if (cliOutput.size() < kMaxCliLogBytes) {
            const size_t take = std::min<size_t>(bytesRead, kMaxCliLogBytes - cliOutput.size());
            cliOutput.append(buf, take);
        }
    }

    const DWORD waitResult = WaitForSingleObject(procHandle.handle, kVgmstreamTimeoutMs);
    if (waitResult != WAIT_OBJECT_0) {
        TerminateProcess(procHandle.handle, 1);
        std::error_code ec;
        fs::remove(wavPath, ec);
        log_write<kLog>(L"[live_audio] vgmstream-cli timed out decoding {}\n", fsbPath.wstring());
        return false;
    }

    DWORD exitCode = 1;
    GetExitCodeProcess(procHandle.handle, &exitCode);

    std::error_code ec;
    const uintmax_t wavSize = fs::is_regular_file(wavPath, ec) ? fs::file_size(wavPath, ec) : 0;
    if (exitCode != 0 || wavSize <= kMinWavBytes) {
        fs::remove(wavPath, ec);
        log_write<kLog>(
            L"[live_audio] vgmstream-cli failed (code={}, wavSize={}) for {}: {}\n", exitCode, wavSize,
            fsbPath.wstring(), utf8_to_wstr(cliOutput)
        );
        return false;
    }

    log_write<kLog>(
        L"[live_audio] Decoded {} ({:.2f} MB)\n", wavPath.wstring(), static_cast<double>(wavSize) / (1024.0 * 1024.0)
    );
    return true;
}

void RunDecodeBatch(const DecodeBatch& batch) {
    int decodedCount = 0;
    int failedCount = 0;

    for (const fs::path& fsbPath : batch.fsbPaths) {
        if (IsDecodeStopping()) return;

        fs::path wavPath = fsbPath;
        wavPath.replace_extension(L".wav");
        if (DecodeFsbWithCli(batch.cliPath, fsbPath, wavPath)) {
            ++decodedCount;
        } else {
            ++failedCount;
        }
    }

    if (IsDecodeStopping()) return;

    if (decodedCount > 0 && failedCount == 0) {
        ShowAudioToast(
            std::format(L"已导出 {} 条音轨 (.fsb + .wav)", decodedCount),
            std::format(L"Exported {} track(s) (.fsb + .wav)", decodedCount), GlobalToast::Tone::Success
        );
    } else if (decodedCount > 0) {
        ShowAudioToast(
            std::format(L"已导出 .fsb（{} 条 .wav 成功，{} 条失败）", decodedCount, failedCount),
            std::format(L"Exported .fsb ({} .wav ok, {} failed)", decodedCount, failedCount),
            GlobalToast::Tone::Warning, 2400
        );
    } else if (failedCount > 0) {
        ShowAudioToast(
            L"已导出 .fsb（.wav 转码失败，请查看日志）", L"Exported .fsb (.wav decode failed; check log)",
            GlobalToast::Tone::Warning, 2400
        );
    }
}

void DecodeWorkerLoop() {
    for (;;) {
        DecodeBatch batch;
        {
            std::unique_lock lock(decodeMutex);
            decodeCv.wait(lock, [] { return decodeWorkerStop || !decodeQueue.empty(); });
            if (decodeWorkerStop) return;
            batch = std::move(decodeQueue.front());
            decodeQueue.pop_front();
        }
        RunDecodeBatch(batch);
    }
}

void EnqueueDecodeBatch(DecodeBatch&& batch) {
    std::scoped_lock lock(decodeMutex);
    if (decodeWorkerStop) return;
    if (!decodeWorker.joinable()) {
        decodeWorker = std::thread(DecodeWorkerLoop);
    }
    decodeQueue.push_back(std::move(batch));
    decodeCv.notify_one();
}

void StopDecodeWorker() {
    std::thread workerToJoin;
    {
        std::scoped_lock lock(decodeMutex);
        decodeWorkerStop = true;
        decodeQueue.clear();
        workerToJoin = std::move(decodeWorker);
    }
    decodeCv.notify_all();
    if (workerToJoin.joinable()) {
        workerToJoin.join();
    }
}

// -------------------- Subscriptions --------------------

AutoInit _subCtrlAltA{[] {
    if (!il2cpp::array_new || !_clsByte.klass) {
        log_write<kLog>(
            L"[live_audio] Capture unavailable: array_new={} byteClass={}\n", il2cpp::array_new != nullptr,
            _clsByte.klass != nullptr
        );
    }

    HookEngine::KeyDown.subscribe([](const KeyEvent& e) {
        if (e.isRepeat) return;
        if (e.ctrl && e.alt && !e.shift && (e.key == 'A' || e.key == 'a')) {
            log_write<kLog>(L"[live_audio] Ctrl+Alt+A pressed -> writing captured tracks...\n");
            DumpCapturedTracks();
        }
    });

    HookEngine::ShutdownRequested.subscribe([](bool isProcessTerminate) {
        if (isProcessTerminate) {
            std::scoped_lock lock(decodeMutex);
            decodeWorkerStop = true;
            decodeQueue.clear();
            if (decodeWorker.joinable()) {
                decodeWorker.detach();
            }
            return;
        }
        StopDecodeWorker();
    });

    log_write<kLog>(L"[live_audio] Music bundle capture armed\n");
}};

} // namespace

// ==================== Public API ====================

bool DumpCapturedTracks() {
    int pending = 0;
    std::vector<fs::path> writtenFsbPaths;

    {
        const std::scoped_lock lock(stateMutex);

        if (tracks.empty()) {
            log_write<kLog>(L"[live_audio] No music bundle captured yet; enter a Live first\n");
            ShowAudioToast(L"暂无可导出音轨，请先进入 Live", L"No audio captured yet; enter a Live first");
            return false;
        }

        for (const auto& track : tracks) {
            if (track.dirty) ++pending;
        }
        if (pending == 0) {
            log_write<kLog>(L"[live_audio] Nothing new since the last dump ({} cached track(s))\n", tracks.size());
            ShowAudioToast(L"本场音轨此前已导出", L"Tracks already exported", GlobalToast::Tone::Neutral);
            return false;
        }

        const fs::path dir = fs::path(DllDir()) / CONFIG_DIR / L"live_audio";
        std::error_code errorCode;
        fs::create_directories(dir, errorCode);

        for (auto& track : tracks) {
            if (!track.dirty) continue;

            const fs::path path = dir / (track.name + L".fsb");
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            if (!out) {
                log_write<kLog>(L"[live_audio] Failed to open {}\n", path.wstring());
                continue;
            }
            out.write(
                reinterpret_cast<const char*>(track.container.data()),
                static_cast<std::streamsize>(track.container.size())
            );
            if (!out) {
                log_write<kLog>(L"[live_audio] Failed to write {}\n", path.wstring());
                continue;
            }
            track.dirty = false;
            writtenFsbPaths.push_back(path);
            log_write<kLog>(
                L"[live_audio] Dumped {} ({:.2f} MB)\n", path.wstring(),
                static_cast<double>(track.container.size()) / (1024.0 * 1024.0)
            );

            track.container.clear();
            track.container.shrink_to_fit();
        }
    }

    if (writtenFsbPaths.empty()) {
        log_write<kLog>(L"[live_audio] Wrote 0/{} new track(s)\n", pending);
        ShowAudioToast(L"音轨文件写入失败", L"Failed to write audio track(s)");
        return false;
    }

    const size_t written = writtenFsbPaths.size();
    fs::path cliPath = FindVgmstreamCli();
    if (!cliPath.empty()) {
        log_write<kLog>(
            L"[live_audio] Wrote {}/{} .fsb track(s); queueing WAV decode via '{}'\n", written, pending,
            cliPath.wstring()
        );
        ShowAudioToast(
            std::format(L"已导出 {} 条 .fsb，正在转码 .wav...", written),
            std::format(L"Exported {} .fsb, decoding .wav...", written), GlobalToast::Tone::Neutral, 2400
        );
        EnqueueDecodeBatch(
            DecodeBatch{
                .cliPath = std::move(cliPath),
                .fsbPaths = std::move(writtenFsbPaths),
            }
        );
        return true;
    }

    log_write<kLog>(
        L"[live_audio] Wrote {}/{} .fsb track(s); vgmstream-cli.exe not found, convert via `convert_fsb.py`\n", written,
        pending
    );
    ShowAudioToast(
        std::format(L"已导出 {} 条音轨 (.fsb)", written), std::format(L"Exported {} track(s) (.fsb)", written),
        GlobalToast::Tone::Success
    );
    return true;
}

} // namespace LiveAudio
