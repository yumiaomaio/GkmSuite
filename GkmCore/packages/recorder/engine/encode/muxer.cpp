/**
 * @file muxer.cpp
 * @brief MP4/Matroska container setup, optional CRT-buffered AVIO, and packet muxing.
 * Key Mechanisms:
 * - Validates container format before mutating muxer state and tracks written bytes/errors via atomics for telemetry.
 * - FinalizeMuxer flushes AVIO, checks buffered I/O and descriptor close status, and CloseMuxer clears per-session
 * state.
 */
#include "recorder/engine/encode/muxer.hpp"

#include "../../common/util/log.hpp"
#include "recorder/common/record_limits.hpp"

#include <windows.h>

#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>

#include <atomic>
#include <cerrno>
#include <mutex>
#include <string>

namespace record::encode {

namespace {

constexpr bool kLog = true;

struct MuxerState {
    AVFormatContext* formatContext = nullptr;
    AVStream* stream = nullptr;
    std::mutex outputPathMutex;
    std::wstring outputPath;
    std::string movflags;
    int ioFd = -1;
    bool customIo = false;
    int ioBufferMb = 0;
    std::atomic<int> writeErrors{0};
    std::atomic<std::int64_t> bytesWritten{0};
};

MuxerState muxerState;

std::wstring WithExtension(const std::wstring& path, const wchar_t* extension) {
    const size_t dot = path.find_last_of(L'.');
    const size_t slash = path.find_last_of(L"\\/");
    if (dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash)) {
        return path.substr(0, dot) + extension;
    }
    return path + extension;
}

struct ContainerFormat {
    const char* name = "mp4";
    const wchar_t* extension = L".mp4";
};

bool ResolveContainer(const std::string& container, ContainerFormat& out) {
    if (container.empty() || container == "mp4") {
        out = {.name = "mp4", .extension = L".mp4"};
        return true;
    }
    if (record::IsMatroska(container)) {
        out = {.name = "matroska", .extension = L".mkv"};
        return true;
    }
    log_write<kLog>(L"[record] muxer: unsupported container '{}' (mp4 / matroska)\n", record::utf8_to_wstr(container));
    return false;
}

int IoWritePacket(void* opaque, const uint8_t* buffer, int size) {
    const int fd = static_cast<int>(reinterpret_cast<intptr_t>(opaque));
    int written = 0;
    while (written < size) {
        errno = 0;
        const int chunk = _write(fd, buffer + written, static_cast<unsigned>(size - written));
        if (chunk <= 0) return AVERROR(errno ? errno : EIO);
        written += chunk;
    }
    return written;
}

int64_t IoSeek(void* opaque, int64_t offset, int whence) {
    const int fd = static_cast<int>(reinterpret_cast<intptr_t>(opaque));
    if (whence == AVSEEK_SIZE) {
        errno = 0;
        const int64_t size = _filelengthi64(fd);
        return size < 0 ? AVERROR(errno ? errno : EIO) : size;
    }
    whence &= ~AVSEEK_FORCE;

    int origin = SEEK_SET;
    if (whence == SEEK_CUR)
        origin = SEEK_CUR;
    else if (whence == SEEK_END)
        origin = SEEK_END;
    else if (whence != SEEK_SET)
        return AVERROR(EINVAL);

    errno = 0;
    const int64_t pos = _lseeki64(fd, offset, origin);
    if (pos < 0) return AVERROR(errno ? errno : EIO);
    return pos;
}

bool OpenBufferedFile(const std::wstring& outputPath, size_t bufferBytes) {
    int fd = -1;
    const errno_t opened = _wsopen_s(
        &fd, outputPath.c_str(), _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY, _SH_DENYWR, _S_IREAD | _S_IWRITE
    );
    if (opened != 0 || fd < 0) {
        log_write<kLog>(L"[record] muxer: cannot create '{}' (errno {})\n", outputPath, opened != 0 ? opened : errno);
        return false;
    }

    auto* buffer = static_cast<uint8_t*>(av_malloc(bufferBytes));
    if (!buffer) {
        _close(fd);
        log_write<kLog>(
            L"[record] muxer: could not allocate a {} MB buffer, using the default\n",
            bufferBytes / (size_t{1024} * 1024)
        );
        return false;
    }

    AVIOContext* context = avio_alloc_context(
        buffer, static_cast<int>(bufferBytes), 1 /*write*/, reinterpret_cast<void*>(static_cast<intptr_t>(fd)), nullptr,
        &IoWritePacket, &IoSeek
    );
    if (!context) {
        av_free(buffer);
        _close(fd);
        return false;
    }

    muxerState.formatContext->pb = context;
    // The muxer must not close or free this context for us.
    muxerState.formatContext->flags |= AVFMT_FLAG_CUSTOM_IO;
    muxerState.ioFd = fd;
    muxerState.customIo = true;
    log_write<kLog>(L"[record] muxer: write buffer {} MB\n", bufferBytes / (size_t{1024} * 1024));
    return true;
}

} // namespace

bool OpenMuxer(const std::wstring& path, const std::string& container, const MuxerOptions& options) {
    ContainerFormat format;
    if (!ResolveContainer(container, format)) return false;

    CloseMuxer();

    muxerState.movflags = options.movflags;
    muxerState.ioBufferMb = options.ioBufferMb < 0
        ? 0
        : (options.ioBufferMb > record::kMaxIoBufferMb ? record::kMaxIoBufferMb : options.ioBufferMb);
    const std::wstring resolvedPath = WithExtension(path, format.extension);
    {
        std::scoped_lock lock(muxerState.outputPathMutex);
        muxerState.outputPath = resolvedPath;
    }
    log_write<kLog>(
        L"[record] muxer: container='{}' movflags='{}' io_buffer={}MB -> '{}'\n", record::utf8_to_wstr(format.name),
        record::utf8_to_wstr(options.movflags), muxerState.ioBufferMb, resolvedPath
    );

    const int status = avformat_alloc_output_context2(
        &muxerState.formatContext, nullptr, format.name, record::wstr_to_utf8(resolvedPath).c_str()
    );
    if (status < 0 || !muxerState.formatContext) {
        log_write<kLog>(L"[record] avcodec: output context failed ({})\n", status);
        CloseMuxer();
        return false;
    }

    muxerState.stream = avformat_new_stream(muxerState.formatContext, nullptr);
    if (!muxerState.stream) {
        log_write<kLog>(L"[record] avcodec: avformat_new_stream failed\n");
        CloseMuxer();
        return false;
    }
    return true;
}

bool GlobalHeaderRequired() {
    return muxerState.formatContext && muxerState.formatContext->oformat &&
        (muxerState.formatContext->oformat->flags & AVFMT_GLOBALHEADER) != 0;
}

bool OpenOutput(const AVCodecContext* codecContext, bool& headerFailed) {
    headerFailed = false;
    if (!muxerState.formatContext || !muxerState.stream || !codecContext) return false;

    if (avcodec_parameters_from_context(muxerState.stream->codecpar, codecContext) < 0) {
        log_write<kLog>(L"[record] avcodec: avcodec_parameters_from_context failed\n");
        return false;
    }
    muxerState.stream->time_base = codecContext->time_base;
    muxerState.stream->avg_frame_rate = (codecContext->framerate.num > 0 && codecContext->framerate.den > 0)
        ? codecContext->framerate
        : av_inv_q(codecContext->time_base);

    const std::wstring outputPath = MuxerOutputPath();
    int status = 0;
    if (!(muxerState.formatContext->oformat->flags & AVFMT_NOFILE)) {
        // faststart rewrites and reads back the MP4 file, which conflicts with our write-only custom buffer.
        const bool needsFaststart = muxerState.movflags.find("faststart") != std::string::npos;
        bool opened = false;
        if (muxerState.ioBufferMb > 0 && !needsFaststart) {
            opened = OpenBufferedFile(outputPath, static_cast<size_t>(muxerState.ioBufferMb) * 1024 * 1024);
        } else if (muxerState.ioBufferMb > 0 && needsFaststart) {
            log_write<kLog>(L"[record] muxer: bypassing custom write buffer for movflags=faststart\n");
        }
        if (!opened) {
            status =
                avio_open(&muxerState.formatContext->pb, record::wstr_to_utf8(outputPath).c_str(), AVIO_FLAG_WRITE);
        }
    }
    if (status < 0 || !muxerState.formatContext->pb) {
        log_write<kLog>(L"[record] avcodec: avio_open failed ({})\n", status);
        return false;
    }

    AVDictionary* muxOptions = nullptr;
    if (!muxerState.movflags.empty()) {
        av_dict_set(&muxOptions, "movflags", muxerState.movflags.c_str(), 0);
    }
    status = avformat_write_header(muxerState.formatContext, &muxOptions);
    if (muxOptions) {
        AVDictionaryEntry* entry = nullptr;
        while ((entry = av_dict_get(muxOptions, "", entry, AV_DICT_IGNORE_SUFFIX))) {
            log_write<kLog>(
                L"[record] muxer: unsupported option '{}={}'\n", record::utf8_to_wstr(entry->key),
                record::utf8_to_wstr(entry->value)
            );
        }
        av_dict_free(&muxOptions);
    }
    if (status < 0) {
        log_write<kLog>(L"[record] avcodec: write_header failed ({})\n", status);
        headerFailed = true;
        return false;
    }
    return true;
}

bool WritePacket(AVPacket* packet, AVRational codecTimeBase) {
    if (!muxerState.formatContext || !muxerState.stream || !packet) return false;

    // Some hardware encoders omit duration; without it the last sample loses one frame of timing.
    if (packet->duration <= 0) packet->duration = 1;
    const int packetSize = packet->size;
    av_packet_rescale_ts(packet, codecTimeBase, muxerState.stream->time_base);
    packet->stream_index = muxerState.stream->index;

    const int written = av_interleaved_write_frame(muxerState.formatContext, packet);
    const int pbError = muxerState.formatContext->pb ? muxerState.formatContext->pb->error : 0;
    if (written < 0 || pbError < 0) {
        // Already unreferenced by the muxer call; kept so a switch to av_write_frame stays safe.
        av_packet_unref(packet);
        const int errCode = written < 0 ? written : pbError;
        const int previous = muxerState.writeErrors.fetch_add(1, std::memory_order_relaxed);
        if (previous == 0) {
            log_write<kLog>(L"[record] avcodec: muxer write failed ({})\n", errCode);
        }
        return false;
    }

    // avio_tell includes the container overhead; fall back to the payload size.
    const std::int64_t position = muxerState.formatContext->pb ? avio_tell(muxerState.formatContext->pb) : -1;
    const std::int64_t total =
        position >= 0 ? position : muxerState.bytesWritten.load(std::memory_order_relaxed) + packetSize;
    muxerState.bytesWritten.store(total, std::memory_order_relaxed);
    return true;
}

bool FinalizeMuxer() {
    if (!muxerState.formatContext) return false;

    bool ok = true;
    AVIOContext* pb = muxerState.formatContext->pb;
    if (pb) {
        avio_flush(pb);
        const int pbError = pb->error;
        if (pbError >= 0) {
            const std::int64_t position = avio_tell(pb);
            if (position >= 0) {
                muxerState.bytesWritten.store(position, std::memory_order_relaxed);
            }
        }
        if (muxerState.customIo) {
            av_freep(static_cast<void*>(&pb->buffer));
            avio_context_free(&pb);
            muxerState.formatContext->pb = nullptr;
        } else {
            const int closeStatus = avio_closep(&pb);
            muxerState.formatContext->pb = nullptr;
            if (closeStatus < 0) {
                log_write<kLog>(L"[record] muxer: avio_closep failed ({})\n", closeStatus);
                ok = false;
            }
        }
        if (pbError < 0) {
            log_write<kLog>(L"[record] muxer: AVIO flush error ({})\n", pbError);
            ok = false;
        }
    }

    if (muxerState.ioFd >= 0) {
        errno = 0;
        const int closeRes = _close(muxerState.ioFd);
        muxerState.ioFd = -1;
        if (closeRes != 0) {
            log_write<kLog>(L"[record] muxer: _close failed (errno {})\n", errno);
            ok = false;
        }
    }

    if (!ok) {
        muxerState.writeErrors.fetch_add(1, std::memory_order_relaxed);
    }
    return ok;
}

bool WriteTrailer() {
    if (!muxerState.formatContext) return false;
    const int status = av_write_trailer(muxerState.formatContext);
    if (status < 0) {
        log_write<kLog>(L"[record] avcodec: write_trailer failed ({})\n", status);
    }
    const bool finalized = FinalizeMuxer();
    return status >= 0 && finalized;
}

void CloseMuxer() {
    if (muxerState.formatContext) {
        AVIOContext* pb = muxerState.formatContext->pb;
        if (pb) {
            avio_flush(pb);
            if (muxerState.customIo) {
                av_freep(static_cast<void*>(&pb->buffer));
                avio_context_free(&pb);
            } else {
                avio_closep(&pb);
            }
            muxerState.formatContext->pb = nullptr;
        }
        avformat_free_context(muxerState.formatContext);
        muxerState.formatContext = nullptr;
    }
    if (muxerState.ioFd >= 0) {
        _close(muxerState.ioFd);
        muxerState.ioFd = -1;
    }
    muxerState.customIo = false;
    muxerState.ioBufferMb = 0;
    muxerState.movflags.clear();
    {
        std::scoped_lock lock(muxerState.outputPathMutex);
        muxerState.outputPath.clear();
    }
    muxerState.stream = nullptr;
    muxerState.writeErrors.store(0, std::memory_order_relaxed);
    muxerState.bytesWritten.store(0, std::memory_order_relaxed);
}

std::wstring MuxerOutputPath() {
    std::scoped_lock lock(muxerState.outputPathMutex);
    return muxerState.outputPath;
}

int MuxerWriteErrors() {
    return muxerState.writeErrors.load(std::memory_order_relaxed);
}

std::int64_t MuxerBytesWritten() {
    return muxerState.bytesWritten.load(std::memory_order_relaxed);
}

} // namespace record::encode
