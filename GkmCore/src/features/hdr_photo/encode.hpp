#pragma once

#include "core/util/log.hpp"

#include <wincodec.h>
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace HdrPhoto::Encode {

inline constexpr bool kLog = true;
constexpr float kPaperWhiteNits = 203.0f;

inline float HalfBitsToFloat(uint16_t h) {
    const uint32_t sign = (h & 0x8000u) << 16;
    const uint32_t exp = (h >> 10) & 0x1Fu;
    const uint32_t frac = h & 0x3FFu;
    uint32_t bits = 0;
    if (exp == 0) {
        if (frac == 0) {
            bits = sign;
        } else {
            const float v = std::ldexp(static_cast<float>(frac), -24);
            return sign ? -v : v;
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (frac << 13);
    } else {
        bits = sign | ((exp + 112u) << 23) | (frac << 13);
    }
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

inline float SafePositiveHalf(uint16_t h) {
    const float v = HalfBitsToFloat(h);
    if (!std::isfinite(v) || v <= 0.0f) return 0.0f;
    return std::min(v, 65504.0f);
}

// Keep <= 9000 nits 1:1 untouched while gently compressing extreme >9000 nit peaks under the
// 10000 nit ST.2084 ceiling proportionally across BT.2020 RGB to avoid per-channel hue shifts.
inline void ProtectPqCeiling(float& r, float& g, float& b) {
    constexpr float kKneeNits = 9000.0f;
    constexpr float kCeilingNits = 10000.0f;
    const float peak = std::max({r, g, b});
    if (peak <= kKneeNits) return;
    const float t = (peak - kKneeNits) / (kCeilingNits - kKneeNits);
    const float compressed = kKneeNits + (kCeilingNits - kKneeNits) * (t / (1.0f + t));
    const float scale = compressed / peak;
    r *= scale;
    g *= scale;
    b *= scale;
}

inline float LinearNitsToPq(float nits) {
    const float y = std::clamp(nits / 10000.0f, 0.0f, 1.0f);
    if (y <= 0.0f) return 0.0f;
    constexpr float m1 = 2610.0f / 16384.0f;
    constexpr float m2 = (2523.0f / 4096.0f) * 128.0f;
    constexpr float c1 = 3424.0f / 4096.0f;
    constexpr float c2 = (2413.0f / 4096.0f) * 32.0f;
    constexpr float c3 = (2392.0f / 4096.0f) * 32.0f;
    const float ym1 = std::pow(y, m1);
    const float ratio = (c1 + c2 * ym1) / (1.0f + c3 * ym1);
    return ratio > 0.0f ? std::pow(ratio, m2) : 0.0f;
}

inline uint32_t ReadBe32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

inline void WriteBe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<uint8_t>(v & 0xFFu);
}

inline uint32_t PngCrc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            const uint32_t mask = static_cast<uint32_t>(-static_cast<int32_t>(crc & 1u));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

inline bool EncodeWicPngToMemory(IWICImagingFactory* factory, int w, int h,
                                 const WICPixelFormatGUID& fmt, UINT stride, BYTE* pixels,
                                 size_t pixelBytes, std::vector<uint8_t>& outPng, HRESULT& outHr) {
    IStream* memStream = nullptr;
    outHr = CreateStreamOnHGlobal(nullptr, TRUE, &memStream);
    if (FAILED(outHr)) return false;

    bool ok = false;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IPropertyBag2* props = nullptr;

    auto step = [&](HRESULT hr) -> bool {
        if (SUCCEEDED(hr)) return true;
        outHr = hr;
        return false;
    };

    if (step(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
        step(encoder->Initialize(memStream, WICBitmapEncoderNoCache)) &&
        step(encoder->CreateNewFrame(&frame, &props))) {
        WICPixelFormatGUID dstFmt = fmt;
        if (step(frame->Initialize(props)) &&
            step(frame->SetSize(static_cast<UINT>(w), static_cast<UINT>(h))) &&
            step(frame->SetPixelFormat(&dstFmt))) {
            if (!IsEqualGUID(dstFmt, fmt)) {
                outHr = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
            } else if (step(frame->WritePixels(static_cast<UINT>(h), stride,
                                               static_cast<UINT>(pixelBytes), pixels)) &&
                       step(frame->Commit()) && step(encoder->Commit())) {
                STATSTG st{};
                LARGE_INTEGER zero{};
                if (step(memStream->Stat(&st, STATFLAG_NONAME)) &&
                    step(memStream->Seek(zero, STREAM_SEEK_SET, nullptr))) {
                    const size_t size = st.cbSize.QuadPart;
                    outPng.resize(size);
                    ULONG read = 0;
                    if (step(memStream->Read(outPng.data(), static_cast<ULONG>(size), &read))) {
                        ok = (read == size);
                        if (!ok) outHr = E_FAIL;
                    }
                }
            }
        }
    }

    if (props) props->Release();
    if (frame) frame->Release();
    if (encoder) encoder->Release();
    memStream->Release();
    return ok;
}

inline bool WriteBytesToFile(const std::filesystem::path& path, const void* data, size_t size) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    bool ok = false;
    if (f) {
        f.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        ok = f.good();
    }
    if (!ok) {
        log_write<kLog>(L"[hdr_photo] failed writing file: {}\n", path.wstring());
    }
    return ok;
}

inline void AppendPngChunk(std::vector<uint8_t>& out, const char type[4], const uint8_t* payload,
                           uint32_t len) {
    uint8_t hdr[4];
    WriteBe32(hdr, len);
    std::vector<uint8_t> body(4 + len);
    std::memcpy(body.data(), type, 4);
    if (len > 0 && payload) {
        std::memcpy(body.data() + 4, payload, len);
    }
    uint8_t crcBuf[4];
    WriteBe32(crcBuf, PngCrc32(body.data(), body.size()));
    out.insert(out.end(), hdr, hdr + 4);
    out.insert(out.end(), body.begin(), body.end());
    out.insert(out.end(), crcBuf, crcBuf + 4);
}

// Inject PNG cICP (Rec.2020 primaries=9, ST.2084 PQ transfer=16, identity RGB=0, full=1) and
// PNG 3rd Ed cLLI (MaxCLL/MaxFALL in 0.0001 cd/m^2) before IDAT, stripping conflicting chunks.
inline bool InjectHdrChunks(const std::vector<uint8_t>& rawPng, uint32_t maxCllScaled,
                            uint32_t maxFallScaled, std::vector<uint8_t>& outPng) {
    static constexpr uint8_t kSig[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    if (rawPng.size() < 8 || std::memcmp(rawPng.data(), kSig, 8) != 0) return false;

    outPng.clear();
    outPng.reserve(rawPng.size() + 64);
    outPng.insert(outPng.end(), kSig, kSig + 8);

    bool hdrInserted = false;
    size_t pos = 8;
    while (pos + 12 <= rawPng.size()) {
        const uint32_t chunkLen = ReadBe32(rawPng.data() + pos);
        const size_t totalChunk = 12ULL + chunkLen;
        if (pos + totalChunk > rawPng.size()) return false;

        const char* type = reinterpret_cast<const char*>(rawPng.data() + pos + 4);
        const bool isIdat = std::memcmp(type, "IDAT", 4) == 0;
        const bool isConflictingColor =
            std::memcmp(type, "sRGB", 4) == 0 || std::memcmp(type, "gAMA", 4) == 0 ||
            std::memcmp(type, "cHRM", 4) == 0;

        if (isIdat && !hdrInserted) {
            const uint8_t cicp[4] = {9, 16, 0, 1};
            AppendPngChunk(outPng, "cICP", cicp, sizeof(cicp));

            uint8_t clli[8];
            WriteBe32(clli + 0, maxCllScaled);
            WriteBe32(clli + 4, maxFallScaled);
            AppendPngChunk(outPng, "cLLI", clli, sizeof(clli));
            hdrInserted = true;
        }

        if (!isConflictingColor) {
            outPng.insert(outPng.end(), rawPng.data() + pos, rawPng.data() + pos + totalChunk);
        }
        pos += totalChunk;
    }

    return hdrInserted;
}

inline bool ValidateImageBuffer(const std::filesystem::path& outPath, int w, int h,
                                const uint16_t* halfRgba) {
    if (w > 0 && h > 0 && halfRgba) return true;
    log_write<kLog>(L"[hdr_photo] invalid image buffer ({}x{}) for {}\n", w, h,
                    outPath.wstring());
    return false;
}

inline bool WriteHdrPqPng(const std::filesystem::path& outPath, int w, int h,
                          const uint16_t* halfRgba) {
    if (!ValidateImageBuffer(outPath, w, h, halfRgba)) return false;

    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* factory = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory));
    if (FAILED(hr) || !factory) {
        log_write<kLog>(L"[hdr_photo] PQ PNG encode failed: {} (hr=0x{:08x})\n",
                        outPath.wstring(), static_cast<uint32_t>(hr));
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return false;
    }

    const size_t pixelCount = static_cast<size_t>(w) * static_cast<size_t>(h);
    std::vector<uint16_t> pq48(pixelCount * 3);
    float maxCllNits = 0.0f;
    double lumaSumNits = 0.0;

    for (int y = 0; y < h; ++y) {
        // Unity D3D11 offscreen RenderTextures store row 0 at the bottom in memory.
        const int srcY = h - 1 - y;
        for (int x = 0; x < w; ++x) {
            const size_t si =
                (static_cast<size_t>(srcY) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4;
            const size_t di =
                (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;

            const float rNits = SafePositiveHalf(halfRgba[si + 0]) * kPaperWhiteNits;
            const float gNits = SafePositiveHalf(halfRgba[si + 1]) * kPaperWhiteNits;
            const float bNits = SafePositiveHalf(halfRgba[si + 2]) * kPaperWhiteNits;

            float r2020 = std::max(0.0f, 0.6274040f * rNits + 0.3292830f * gNits + 0.0433130f * bNits);
            float g2020 = std::max(0.0f, 0.0690973f * rNits + 0.9195404f * gNits + 0.0113623f * bNits);
            float b2020 = std::max(0.0f, 0.0163914f * rNits + 0.0880133f * gNits + 0.8955953f * bNits);
            ProtectPqCeiling(r2020, g2020, b2020);

            maxCllNits = std::max(maxCllNits, std::max({r2020, g2020, b2020}));
            lumaSumNits += 0.2627 * r2020 + 0.6780 * g2020 + 0.0593 * b2020;

            pq48[di + 0] = static_cast<uint16_t>(
                std::clamp(std::lround(LinearNitsToPq(r2020) * 65535.0f), 0L, 65535L));
            pq48[di + 1] = static_cast<uint16_t>(
                std::clamp(std::lround(LinearNitsToPq(g2020) * 65535.0f), 0L, 65535L));
            pq48[di + 2] = static_cast<uint16_t>(
                std::clamp(std::lround(LinearNitsToPq(b2020) * 65535.0f), 0L, 65535L));
        }
    }

    auto toClliUnits = [](double nits) -> uint32_t {
        return static_cast<uint32_t>(std::clamp(std::llround(nits * 10000.0), 0LL, 100000000LL));
    };
    const uint32_t maxCllScaled = toClliUnits(maxCllNits);
    const uint32_t maxFallScaled =
        toClliUnits(pixelCount > 0 ? lumaSumNits / static_cast<double>(pixelCount) : 0.0);

    std::vector<uint8_t> rawPng;
    std::vector<uint8_t> finalPng;
    const bool encoded =
        EncodeWicPngToMemory(factory, w, h, GUID_WICPixelFormat48bppRGB, static_cast<UINT>(w * 6),
                             reinterpret_cast<BYTE*>(pq48.data()), pq48.size() * 2, rawPng, hr) &&
        InjectHdrChunks(rawPng, maxCllScaled, maxFallScaled, finalPng);

    factory->Release();
    if (SUCCEEDED(hrCo)) CoUninitialize();

    if (!encoded) {
        log_write<kLog>(L"[hdr_photo] PQ PNG encode failed: {} (hr=0x{:08x})\n",
                        outPath.wstring(), static_cast<uint32_t>(hr));
        return false;
    }
    return WriteBytesToFile(outPath, finalPng.data(), finalPng.size());
}

inline bool WriteUncompressedHalfExr(const std::filesystem::path& outPath, int w, int h,
                                     const uint16_t* halfRgba) {
    if (!ValidateImageBuffer(outPath, w, h, halfRgba)) return false;

    std::vector<uint8_t> buf;
    auto pushBytes = [&](const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        buf.insert(buf.end(), b, b + n);
    };
    auto pushU32 = [&](uint32_t v) { pushBytes(&v, 4); };
    auto pushI32 = [&](int32_t v) { pushBytes(&v, 4); };
    auto pushU64 = [&](uint64_t v) { pushBytes(&v, 8); };
    auto pushCStr = [&](const char* s) { pushBytes(s, std::strlen(s) + 1); };

    pushU32(20000630u);
    pushU32(2u);

    // OpenEXR channels attribute requires alphabetical channel order (B, G, R).
    pushCStr("channels");
    pushCStr("chlist");
    std::vector<uint8_t> chlist;
    for (char name : {'B', 'G', 'R'}) {
        chlist.push_back(static_cast<uint8_t>(name));
        chlist.push_back(0);
        const int32_t pixelType = 1;  // HALF
        const uint8_t pLinear = 0;
        const uint8_t reserved[3] = {0, 0, 0};
        const int32_t sampling = 1;
        auto append = [&](const void* p, size_t n) {
            const auto* b = static_cast<const uint8_t*>(p);
            chlist.insert(chlist.end(), b, b + n);
        };
        append(&pixelType, 4);
        append(&pLinear, 1);
        append(reserved, 3);
        append(&sampling, 4);
        append(&sampling, 4);
    }
    chlist.push_back(0);
    pushI32(static_cast<int32_t>(chlist.size()));
    pushBytes(chlist.data(), chlist.size());

    pushCStr("compression");
    pushCStr("compression");
    pushI32(1);
    uint8_t comp = 0;  // NO_COMPRESSION
    pushBytes(&comp, 1);

    int32_t box[4] = {0, 0, w - 1, h - 1};
    pushCStr("dataWindow");
    pushCStr("box2i");
    pushI32(16);
    pushBytes(box, 16);

    pushCStr("displayWindow");
    pushCStr("box2i");
    pushI32(16);
    pushBytes(box, 16);

    pushCStr("lineOrder");
    pushCStr("lineOrder");
    pushI32(1);
    uint8_t lineOrder = 0;  // INCREASING_Y
    pushBytes(&lineOrder, 1);

    pushCStr("pixelAspectRatio");
    pushCStr("float");
    pushI32(4);
    float aspect = 1.0f;
    pushBytes(&aspect, 4);

    pushCStr("screenWindowCenter");
    pushCStr("v2f");
    pushI32(8);
    float swCenter[2] = {0.0f, 0.0f};
    pushBytes(swCenter, 8);

    pushCStr("screenWindowWidth");
    pushCStr("float");
    pushI32(4);
    float swWidth = 1.0f;
    pushBytes(&swWidth, 4);

    uint8_t zero = 0;
    pushBytes(&zero, 1);

    const uint64_t offsetTableStart = buf.size();
    const uint64_t scanlineHeaderBytes = 8ULL;
    const uint64_t scanlinePixelBytes = static_cast<uint64_t>(w) * 3ULL * 2ULL;
    const uint64_t scanlineStride = scanlineHeaderBytes + scanlinePixelBytes;
    const uint64_t dataStart = offsetTableStart + static_cast<uint64_t>(h) * 8ULL;
    for (int y = 0; y < h; ++y) {
        pushU64(dataStart + static_cast<uint64_t>(y) * scanlineStride);
    }

    std::vector<uint16_t> bRow(w), gRow(w), rRow(w);
    for (int y = 0; y < h; ++y) {
        pushI32(y);
        pushI32(static_cast<int32_t>(scanlinePixelBytes));
        const int srcY = h - 1 - y;
        const uint16_t* srcRow = halfRgba + static_cast<size_t>(srcY) * static_cast<size_t>(w) * 4;
        for (int x = 0; x < w; ++x) {
            rRow[x] = srcRow[x * 4 + 0];
            gRow[x] = srcRow[x * 4 + 1];
            bRow[x] = srcRow[x * 4 + 2];
        }
        pushBytes(bRow.data(), static_cast<size_t>(w) * 2);
        pushBytes(gRow.data(), static_cast<size_t>(w) * 2);
        pushBytes(rRow.data(), static_cast<size_t>(w) * 2);
    }

    return WriteBytesToFile(outPath, buf.data(), buf.size());
}

}  // namespace HdrPhoto::Encode
