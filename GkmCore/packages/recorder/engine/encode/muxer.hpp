#pragma once

#include <cstdint>
#include <string>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

namespace record::encode {

struct MuxerOptions {
    std::string movflags;
    int ioBufferMb = 0; // 0 = libavformat default; max 512
};

bool OpenMuxer(const std::wstring& path, const std::string& container, const MuxerOptions& options = {});
bool GlobalHeaderRequired();
bool OpenOutput(const AVCodecContext* codecContext, bool& headerFailed);
bool WritePacket(AVPacket* packet, AVRational codecTimeBase);
bool WriteTrailer();
bool FinalizeMuxer();
void CloseMuxer();
std::wstring MuxerOutputPath();
int MuxerWriteErrors();
std::int64_t MuxerBytesWritten();

} // namespace record::encode
