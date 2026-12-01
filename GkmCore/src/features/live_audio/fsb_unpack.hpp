#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace LiveAudio::FsbUnpack {

inline constexpr size_t kUnityFsMinHeaderBytes = 34;

struct Fsb5Header {
    uint32_t totalSize = 0;
    uint32_t samples = 0;
    uint32_t channels = 0;
    uint32_t sampleRate = 0;
};

struct ExtractedContainer {
    size_t offset = 0;
    Fsb5Header header{};
    std::vector<uint8_t> data;
};

bool ReadFsb5Header(const uint8_t* header, size_t available, Fsb5Header& out);
bool DecodeUnityFsBundle(const std::vector<uint8_t>& bundle, std::vector<uint8_t>& out);
void ScanFsb5Containers(const std::vector<uint8_t>& data, size_t maxContainers,
                        std::vector<ExtractedContainer>& found);

}  // namespace LiveAudio::FsbUnpack
