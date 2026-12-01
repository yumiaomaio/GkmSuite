/**
 * @file fsb_unpack.cpp
 * @brief Pure binary UnityFS (LZ4/stored) archive decoder and FSB5 container scanner.
 *
 * Key Mechanisms:
 * - Zero Engine Dependencies: Operates purely on raw byte buffers using standard C++ only.
 * - UnityFS Block Reconstruction: Parses big-endian UnityFS headers, handles optional 4-byte
 *   post-flag padding, and decodes stored or LZ4/LZ4HC compressed data blocks.
 * - FSB5 Validation & Slicing: Scans decoded payloads for valid FSB5 magic headers, validates
 *   sample mode bitfields, and extracts exact container slices.
 */

#include "features/live_audio/fsb_unpack.hpp"

#include <cstring>
#include <string_view>
#include <utility>

namespace LiveAudio::FsbUnpack {
namespace {

// ==================== Constants & Types ====================

constexpr size_t kMaxDecodedBytes = static_cast<size_t>(256) << 20;
constexpr size_t kFsb5MinHeaderBytes = 64 + sizeof(uint64_t);

struct FsBlock {
    uint32_t uncompressed = 0;
    uint32_t compressed = 0;
    uint16_t flags = 0;
};

// ==================== Implementation & Slices ====================

// -------------------- Endian & Cursor Helpers --------------------

uint32_t ReadU32LE(const uint8_t* bytes) {
    uint32_t value{};
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

uint64_t ReadU64LE(const uint8_t* bytes) {
    uint64_t value{};
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

bool HasBytes(const uint8_t* cursor, const uint8_t* end, size_t count) {
    return count <= static_cast<size_t>(end - cursor);
}

uint32_t ReadU32BE(const uint8_t* bytes) {
    return (static_cast<uint32_t>(bytes[0]) << 24) | (static_cast<uint32_t>(bytes[1]) << 16) |
           (static_cast<uint32_t>(bytes[2]) << 8) | static_cast<uint32_t>(bytes[3]);
}

uint16_t ReadU16BE(const uint8_t* bytes) {
    return static_cast<uint16_t>((static_cast<uint16_t>(bytes[0]) << 8) | bytes[1]);
}

size_t Align16(size_t value) {
    return (value + 15) & ~static_cast<size_t>(15);
}

const uint8_t* SkipCString(const uint8_t* cursor, const uint8_t* end) {
    while (cursor < end && *cursor) ++cursor;
    return cursor < end ? cursor + 1 : nullptr;
}

// -------------------- LZ4 Block Decoder --------------------

bool ReadExtendedLength(const uint8_t* src, size_t srcSize, size_t& srcPos, size_t& value) {
    uint8_t extra = 0;
    do {
        if (srcPos >= srcSize) return false;
        extra = src[srcPos++];
        value += extra;
    } while (extra == 255);
    return true;
}

// Worst-case compressed size for incompressible input: size + size/255 + 16.
size_t Lz4MaxCompressedSize(size_t size) {
    return size + size / 255 + 16;
}

bool Lz4Decompress(const uint8_t* src, size_t srcSize, uint8_t* dst, size_t dstSize) {
    size_t srcPos = 0;
    size_t dstPos = 0;

    while (srcPos < srcSize && dstPos < dstSize) {
        const uint8_t token = src[srcPos++];

        size_t literals = token >> 4;
        if (literals == 15 && !ReadExtendedLength(src, srcSize, srcPos, literals)) {
            return false;
        }
        if (srcPos + literals > srcSize || dstPos + literals > dstSize) return false;
        std::memcpy(dst + dstPos, src + srcPos, literals);
        srcPos += literals;
        dstPos += literals;

        if (srcPos >= srcSize) break;
        if (srcPos + 2 > srcSize) return false;

        const size_t offset = static_cast<size_t>(src[srcPos]) | (static_cast<size_t>(src[srcPos + 1]) << 8);
        srcPos += 2;
        if (offset == 0 || offset > dstPos) return false;

        size_t match = token & 0x0F;
        if (match == 15 && !ReadExtendedLength(src, srcSize, srcPos, match)) {
            return false;
        }
        match += 4;
        if (dstPos + match > dstSize) return false;

        const uint8_t* matchStart = dst + dstPos - offset;
        for (size_t index = 0; index < match; ++index) {
            dst[dstPos++] = matchStart[index];
        }
    }

    return dstPos == dstSize;
}

} // namespace

// ==================== Public API ====================

bool ReadFsb5Header(const uint8_t* header, size_t available, Fsb5Header& out) {
    constexpr uint32_t kFsb5Magic = 0x35425346;  // 'FSB5' little-endian
    constexpr uint32_t kFreqTable[] = {
        4000, 8000, 11000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 96000
    };
    constexpr uint32_t kChannelTable[4] = {1, 2, 6, 8};

    if (!header || available < kFsb5MinHeaderBytes) return false;
    if (ReadU32LE(header) != kFsb5Magic) return false;

    const uint32_t version = ReadU32LE(header + 4);
    if (version > 1) return false;

    const size_t baseHeaderSize = (version == 1) ? 60 : 64;
    if (available < baseHeaderSize + sizeof(uint64_t)) return false;

    const uint32_t numSamples = ReadU32LE(header + 8);
    const uint32_t sampleHeaderSize = ReadU32LE(header + 12);
    const uint32_t nameTableSize = ReadU32LE(header + 16);
    const uint32_t dataSize = ReadU32LE(header + 20);
    if (numSamples == 0 || sampleHeaderSize == 0 || dataSize == 0) return false;

    // Sample mode packs sample count [34..63], channel index [5..6], and rate index [1..4].
    const uint64_t sampleMode = ReadU64LE(header + baseHeaderSize);
    const uint32_t samples = static_cast<uint32_t>((sampleMode >> 34) & 0x3FFFFFFF);
    const uint32_t channelBits = static_cast<uint32_t>((sampleMode >> 5) & 0x03);
    const uint32_t sampleRateIndex = static_cast<uint32_t>((sampleMode >> 1) & 0x0F);
    if (samples == 0 || sampleRateIndex >= std::size(kFreqTable)) return false;

    const uint64_t total = static_cast<uint64_t>(baseHeaderSize) + sampleHeaderSize + nameTableSize + dataSize;
    if (total > available) return false;

    out.totalSize = static_cast<uint32_t>(total);
    out.samples = samples;
    out.channels = kChannelTable[channelBits];
    out.sampleRate = kFreqTable[sampleRateIndex];
    return true;
}

bool DecodeUnityFsBundle(const std::vector<uint8_t>& bundle, std::vector<uint8_t>& out) {
    constexpr std::string_view kUnityFsMagic = "UnityFS";
    constexpr uint32_t kCompressionMask = 0x3F;
    constexpr uint32_t kCompressionNone = 0;
    constexpr uint32_t kCompressionLz4 = 2;
    constexpr uint32_t kCompressionLz4Hc = 3;
    constexpr uint32_t kMaxBlockCount = 4096;
    constexpr size_t kBlockInfoTableOffset = 20;  // 16-byte MD4 hash + 4-byte block count
    constexpr size_t kBlockEntryBytes = 10;       // u32 uncompressed + u32 compressed + u16 flags
    constexpr size_t kHeaderExtraCandidates[] = {0, 4};

    const uint8_t* archive = bundle.data();
    const uint8_t* archiveEnd = archive + bundle.size();
    if (bundle.size() < kUnityFsMinHeaderBytes ||
        std::memcmp(archive, kUnityFsMagic.data(), kUnityFsMagic.size()) != 0) {
        return false;
    }

    const uint8_t* cursor = archive + 8;
    if (!HasBytes(cursor, archiveEnd, sizeof(uint32_t))) return false;
    cursor += sizeof(uint32_t);  // version

    cursor = SkipCString(cursor, archiveEnd);  // unity version
    if (!cursor) return false;
    cursor = SkipCString(cursor, archiveEnd);  // unity revision
    if (!cursor) return false;

    if (!HasBytes(cursor, archiveEnd, sizeof(uint64_t) + 3 * sizeof(uint32_t))) return false;
    cursor += sizeof(uint64_t);  // archive size
    const uint32_t blocksInfoCompressedSize = ReadU32BE(cursor); cursor += sizeof(uint32_t);
    const uint32_t blocksInfoSize = ReadU32BE(cursor); cursor += sizeof(uint32_t);
    const uint32_t flags = ReadU32BE(cursor); cursor += sizeof(uint32_t);

    if (blocksInfoSize == 0 || blocksInfoSize > kMaxDecodedBytes) return false;
    if (blocksInfoCompressedSize == 0 || !HasBytes(cursor, archiveEnd, blocksInfoCompressedSize)) return false;

    const uint32_t compression = flags & kCompressionMask;
    if (compression != kCompressionNone && compression != kCompressionLz4 && compression != kCompressionLz4Hc) {
        return false;
    }

    // Some archives insert 4 padding bytes between flags and block info; accept the first valid layout.
    for (const size_t extraBytes : kHeaderExtraCandidates) {
        const uint8_t* blocksInfo = cursor + extraBytes;
        if (!HasBytes(blocksInfo, archiveEnd, blocksInfoCompressedSize)) continue;

        std::vector<uint8_t> blockInfoBytes(blocksInfoSize);
        if (compression == kCompressionNone) {
            if (blocksInfoCompressedSize != blocksInfoSize) continue;
            std::memcpy(blockInfoBytes.data(), blocksInfo, blocksInfoSize);
        } else if (!Lz4Decompress(blocksInfo, blocksInfoCompressedSize, blockInfoBytes.data(), blocksInfoSize)) {
            continue;
        }

        if (blockInfoBytes.size() < kBlockInfoTableOffset) continue;
        const uint32_t blockCount = ReadU32BE(blockInfoBytes.data() + 16);
        if (blockCount == 0 || blockCount > kMaxBlockCount) continue;

        std::vector<FsBlock> blocks;
        blocks.reserve(blockCount);
        size_t blockInfoPos = kBlockInfoTableOffset;
        uint64_t decodedTotal = 0;
        bool tableValid = true;
        for (uint32_t index = 0; index < blockCount; ++index) {
            if (blockInfoPos + kBlockEntryBytes > blockInfoBytes.size()) {
                tableValid = false;
                break;
            }
            FsBlock block;
            block.uncompressed = ReadU32BE(blockInfoBytes.data() + blockInfoPos);
            block.compressed = ReadU32BE(blockInfoBytes.data() + blockInfoPos + 4);
            block.flags = ReadU16BE(blockInfoBytes.data() + blockInfoPos + 8);
            blockInfoPos += kBlockEntryBytes;
            decodedTotal += block.uncompressed;
            blocks.push_back(block);
        }
        if (!tableValid || decodedTotal > kMaxDecodedBytes) continue;

        const size_t dataStart = Align16(static_cast<size_t>(blocksInfo - archive) + blocksInfoCompressedSize);
        if (dataStart > bundle.size()) continue;

        std::vector<uint8_t> decoded(static_cast<size_t>(decodedTotal));
        size_t blockOffset = dataStart;
        size_t blockStart = 0;
        bool decodeOk = true;

        for (uint32_t index = 0; index < blockCount; ++index) {
            const FsBlock& block = blocks[index];
            const uint8_t* blockData = archive + blockOffset;
            if (!HasBytes(blockData, archiveEnd, block.compressed)) {
                decodeOk = false;
                break;
            }

            const uint32_t blockCompression = block.flags & kCompressionMask;
            if (blockCompression == kCompressionNone) {
                if (block.compressed != block.uncompressed) {
                    decodeOk = false;
                    break;
                }
                std::memcpy(decoded.data() + blockStart, blockData, block.uncompressed);
            } else if (blockCompression == kCompressionLz4 || blockCompression == kCompressionLz4Hc) {
                if (block.compressed > Lz4MaxCompressedSize(block.uncompressed) ||
                    !Lz4Decompress(blockData, block.compressed, decoded.data() + blockStart, block.uncompressed)) {
                    decodeOk = false;
                    break;
                }
            } else {
                decodeOk = false;
                break;
            }

            blockStart += block.uncompressed;
            blockOffset += block.compressed;
        }

        if (decodeOk && blockStart == decodedTotal) {
            out = std::move(decoded);
            return true;
        }
    }

    return false;
}

void ScanFsb5Containers(const std::vector<uint8_t>& data, size_t maxContainers,
                        std::vector<ExtractedContainer>& found) {
    constexpr size_t kMagicScanAdvance = 4;

    size_t scanPos = 0;
    while (scanPos + kFsb5MinHeaderBytes <= data.size() && found.size() < maxContainers) {
        const auto* hit = static_cast<const uint8_t*>(std::memchr(data.data() + scanPos, 'F', data.size() - scanPos));
        if (!hit) break;

        const size_t offset = static_cast<size_t>(hit - data.data());
        Fsb5Header header{};
        if (ReadFsb5Header(hit, data.size() - offset, header)) {
            ExtractedContainer item;
            item.offset = offset;
            item.header = header;
            item.data.assign(hit, hit + header.totalSize);
            found.push_back(std::move(item));
            scanPos = offset + header.totalSize;
        } else {
            scanPos = offset + kMagicScanAdvance;
        }
    }
}

} // namespace LiveAudio::FsbUnpack
