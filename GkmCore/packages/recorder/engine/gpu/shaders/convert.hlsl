// RGBA -> YUV pixel shaders for the recorder's GPU conversion.
//
// Supports SDR (BT.709) and HDR (Linear Rec.709 -> BT.2408 203-nit scale -> Rec.2020 ->
// optional BT.2390 EETF roll-off -> ST.2084 PQ -> BT.2020 NCL) across Limited (TV) and Full (PC)
// color ranges, 8-bit (NV12 / YUV444P) and 10-bit MSB-aligned (P010 / YUV444P16), and 4:2:0 or
// 4:4:4 MRT.

#include "common.hlsl"

cbuffer ConvertParams : register(b0) {
    float paperWhiteNits;  // BT.2408 reference diffuse white in nits (default 203.0)
    float maxNits;         // Roll-off target peak / mastering luminance in nits (default 2000.0)
    float limitedRange;    // 1.0 = Limited (TV), 0.0 = Full (PC)
    float rollOffEnabled;  // 1.0 = BT.2390 EETF roll-off to maxNits, 0.0 = direct to 10000 nits
    float maxT;            // Precomputed ST.2084 PQ(maxNits)
    float ks;              // Precomputed BT.2390 knee start: max(1.5 * maxT - 0.5, 0.0)
    float flipY;           // 1.0 = vertically flip source rows in CSHdr10
    float _pad;
};

RWTexture2D<unorm float> OutY : register(u0);
RWTexture2D<unorm float2> OutUV : register(u1);

int2 SourceSize() {
    uint width = 0;
    uint height = 0;
    Source.GetDimensions(width, height);
    return int2(width, height);
}

float3 LoadSourceRgb(int2 coord, int2 size) {
    return Source.Load(int3(clamp(coord, int2(0, 0), size - 1), 0)).rgb;
}

float3 LoadSourceRgbAtUv(float2 uv) {
    int2 size = SourceSize();
    int2 coord = int2(floor(uv * float2(size)));
    return LoadSourceRgb(coord, size);
}

float3 SampleSdrRgb(float2 uv) {
    return saturate(Source.Sample(LinearSampler, uv).rgb);
}

float3 LoadSdrRgb(float2 uv) {
    return saturate(LoadSourceRgbAtUv(uv));
}

float3 SafePositive(float3 v) {
    return isfinite(v) ? clamp(v, 0.0, 65504.0) : 0.0;
}

float LinearNitsToPqScalar(float nits) {
    float y = clamp(nits / 10000.0, 0.0, 1.0);
    if (y <= 0.0) return 0.0;
    const float m1 = 2610.0 / 16384.0;
    const float m2 = (2523.0 / 4096.0) * 128.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = (2413.0 / 4096.0) * 32.0;
    const float c3 = (2392.0 / 4096.0) * 32.0;
    float yp = pow(y, m1);
    float ratio = (c1 + c2 * yp) / (1.0 + c3 * yp);
    return ratio > 0.0 ? pow(ratio, m2) : 0.0;
}

float PqToLinearNitsScalar(float pq) {
    float v = clamp(pq, 0.0, 1.0);
    if (v <= 0.0) return 0.0;
    const float m1 = 2610.0 / 16384.0;
    const float m2 = (2523.0 / 4096.0) * 128.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = (2413.0 / 4096.0) * 32.0;
    const float c3 = (2392.0 / 4096.0) * 32.0;
    float pm = pow(v, 1.0 / m2);
    float base = max(pm - c1, 0.0) / max(c2 - c3 * pm, 1e-6);
    return base > 0.0 ? 10000.0 * pow(base, 1.0 / m1) : 0.0;
}

// ITU-R BT.2390 EETF in PQ domain, scaling BT.2020 RGB uniformly by max channel to avoid hue shift.
float3 ApplyBt2390RollOff(float3 nits2020) {
    float peakNits = max(nits2020.r, max(nits2020.g, nits2020.b));
    if (peakNits <= 0.0 || maxNits >= 9999.0 || maxT <= 0.0) {
        return nits2020;
    }
    float e1 = LinearNitsToPqScalar(peakNits);
    if (e1 <= ks) {
        return nits2020;
    }
    float b = saturate((e1 - ks) / max(1.0 - ks, 1e-5));
    float b2 = b * b;
    float b3 = b2 * b;
    float e2 = (2.0 * b3 - 3.0 * b2 + 1.0) * ks + (b3 - 2.0 * b2 + b) * (1.0 - ks) +
               (-2.0 * b3 + 3.0 * b2) * maxT;
    float outPeakNits = PqToLinearNitsScalar(clamp(e2, 0.0, maxT));
    return nits2020 * (outPeakNits / peakNits);
}

float3 LinearNitsToPq(float3 nits) {
    float3 y = clamp(nits / 10000.0, 0.0, 1.0);
    const float m1 = 2610.0 / 16384.0;
    const float m2 = (2523.0 / 4096.0) * 128.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = (2413.0 / 4096.0) * 32.0;
    const float c3 = (2392.0 / 4096.0) * 32.0;
    float3 yp = pow(max(y, 1e-30), m1);
    float3 ratio = (c1 + c2 * yp) / (1.0 + c3 * yp);
    float3 pq = pow(max(ratio, 0.0), m2);
    return y > 0.0 ? pq : 0.0;
}

float3 HdrRgbToYuv(float3 linearRgb) {
    float3 nits709 = SafePositive(linearRgb) * paperWhiteNits;
    float3 nits2020 = float3(
        dot(nits709, float3(0.6274040, 0.3292830, 0.0433130)),
        dot(nits709, float3(0.0690973, 0.9195404, 0.0113623)),
        dot(nits709, float3(0.0163914, 0.0880133, 0.8955953)));
    nits2020 = max(nits2020, 0.0);
    if (rollOffEnabled > 0.5) {
        nits2020 = ApplyBt2390RollOff(nits2020);
    }
    float3 rgbPq = LinearNitsToPq(clamp(nits2020, 0.0, 10000.0));
    float y = dot(rgbPq, float3(0.2627, 0.6780, 0.0593));
    float u = 0.5 + (rgbPq.b - y) / 1.8814;
    float v = 0.5 + (rgbPq.r - y) / 1.4746;
    return saturate(float3(y, u, v));
}

float3 SdrRgbToYuv(float3 color) {
    float y = Luma(color);
    float u = 0.5 + (color.b - y) / 1.8556;
    float v = 0.5 + (color.r - y) / 1.5748;
    return saturate(float3(y, u, v));
}

float EncodeY8(float y) {
    return limitedRange > 0.5 ? (16.0 + 219.0 * y) / 255.0 : y;
}

float2 EncodeUV8(float2 uv) {
    // ITU-T H.273 full-range chroma centers neutral gray at 128 rather than 127.5.
    return limitedRange > 0.5 ? (16.0 + 224.0 * uv) / 255.0
                              : saturate((128.0 + 255.0 * (uv - 0.5)) / 255.0);
}

float EncodeY10(float y) {
    float code = limitedRange > 0.5 ? floor(64.0 + 876.0 * y + 0.5) : floor(y * 1023.0 + 0.5);
    return code * 64.0 / 65535.0;
}

float2 EncodeUV10(float2 uv) {
    // ITU-T H.273 full-range 10-bit chroma centers neutral gray at 512 rather than 511.5.
    float2 code = limitedRange > 0.5
                      ? floor(64.0 + 896.0 * uv + 0.5)
                      : clamp(floor(512.0 + 1023.0 * (uv - 0.5) + 0.5), 0.0, 1023.0);
    return code * 64.0 / 65535.0;
}

float4 PSY(VSOut input) : SV_Target {
    float y = Luma(LoadSdrRgb(input.uv));
    return float4(EncodeY8(saturate(y)), 0.0, 0.0, 1.0);
}

float4 PSUV(VSOut input) : SV_Target {
    float3 yuv = SdrRgbToYuv(SampleSdrRgb(input.uv));
    return float4(EncodeUV8(yuv.yz), 0.0, 1.0);
}

// 10-bit variants for P010: stores 10-bit code shifted into the high bits (code << 6).
float4 PSY10(VSOut input) : SV_Target {
    float y = Luma(LoadSdrRgb(input.uv));
    return float4(EncodeY10(saturate(y)), 0.0, 0.0, 1.0);
}

float4 PSUV10(VSOut input) : SV_Target {
    float3 yuv = SdrRgbToYuv(SampleSdrRgb(input.uv));
    return float4(EncodeUV10(yuv.yz), 0.0, 1.0);
}

float4 PSYHdr10(VSOut input) : SV_Target {
    float3 yuv = HdrRgbToYuv(LoadSourceRgbAtUv(input.uv));
    return float4(EncodeY10(yuv.x), 0.0, 0.0, 1.0);
}

// Average chroma in PQ Y'CbCr space across the 2x2 luma block (AVCHROMA_LOC_CENTER) rather than
// filtering linear RGB before roll-off and ST.2084 PQ, preventing highlight chroma bleed and
// pre-sanitization NaN/negative mixing across neighbors.
float4 PSUVHdr10(VSOut input) : SV_Target {
    int2 size = SourceSize();
    int2 base = int2(floor(input.uv * float2(size) - 0.5));
    float2 uvSum =
        HdrRgbToYuv(LoadSourceRgb(base + int2(0, 0), size)).yz +
        HdrRgbToYuv(LoadSourceRgb(base + int2(1, 0), size)).yz +
        HdrRgbToYuv(LoadSourceRgb(base + int2(0, 1), size)).yz +
        HdrRgbToYuv(LoadSourceRgb(base + int2(1, 1), size)).yz;
    return float4(EncodeUV10(uvSum * 0.25), 0.0, 1.0);
}

// 4:4:4 MRT: Y, U and V are written by a single pass into three render targets.
struct MrtOut {
    float4 y : SV_Target0;
    float4 u : SV_Target1;
    float4 v : SV_Target2;
};

MrtOut PSMrt(VSOut input) {
    float3 yuv = SdrRgbToYuv(LoadSdrRgb(input.uv));
    float2 uvEncoded = EncodeUV8(yuv.yz);
    MrtOut output;
    output.y = float4(EncodeY8(yuv.x), 0.0, 0.0, 1.0);
    output.u = float4(uvEncoded.x, 0.0, 0.0, 1.0);
    output.v = float4(uvEncoded.y, 0.0, 0.0, 1.0);
    return output;
}

MrtOut PSMrt10(VSOut input) {
    float3 yuv = SdrRgbToYuv(LoadSdrRgb(input.uv));
    float2 uvEncoded = EncodeUV10(yuv.yz);
    MrtOut output;
    output.y = float4(EncodeY10(yuv.x), 0.0, 0.0, 1.0);
    output.u = float4(uvEncoded.x, 0.0, 0.0, 1.0);
    output.v = float4(uvEncoded.y, 0.0, 0.0, 1.0);
    return output;
}

MrtOut PSMrtHdr10(VSOut input) {
    float3 yuv = HdrRgbToYuv(LoadSourceRgbAtUv(input.uv));
    float2 uvEncoded = EncodeUV10(yuv.yz);
    MrtOut output;
    output.y = float4(EncodeY10(yuv.x), 0.0, 0.0, 1.0);
    output.u = float4(uvEncoded.x, 0.0, 0.0, 1.0);
    output.v = float4(uvEncoded.y, 0.0, 0.0, 1.0);
    return output;
}

// Compute each 2x2 luma block once so HdrRgbToYuv runs 4x per block instead of 8x across PS passes.
[numthreads(8, 8, 1)]
void CSHdr10(uint3 dtid : SV_DispatchThreadID) {
    int2 size = SourceSize();
    int2 uvPos = int2(dtid.xy);
    int2 uvSize = size >> 1;
    if (uvPos.x >= uvSize.x || uvPos.y >= uvSize.y) return;

    int2 dstBase = uvPos * 2;
    bool doFlip = flipY > 0.5;
    int srcY0 = doFlip ? (size.y - 1 - dstBase.y) : dstBase.y;
    int srcY1 = doFlip ? (size.y - 2 - dstBase.y) : (dstBase.y + 1);
    int srcX0 = dstBase.x;
    int srcX1 = dstBase.x + 1;

    float3 yuv00 = HdrRgbToYuv(LoadSourceRgb(int2(srcX0, srcY0), size));
    float3 yuv10 = HdrRgbToYuv(LoadSourceRgb(int2(srcX1, srcY0), size));
    float3 yuv01 = HdrRgbToYuv(LoadSourceRgb(int2(srcX0, srcY1), size));
    float3 yuv11 = HdrRgbToYuv(LoadSourceRgb(int2(srcX1, srcY1), size));

    OutY[int2(srcX0, dstBase.y)] = EncodeY10(yuv00.x);
    OutY[int2(srcX1, dstBase.y)] = EncodeY10(yuv10.x);
    OutY[int2(srcX0, dstBase.y + 1)] = EncodeY10(yuv01.x);
    OutY[int2(srcX1, dstBase.y + 1)] = EncodeY10(yuv11.x);

    float2 uvAvg = (yuv00.yz + yuv10.yz + yuv01.yz + yuv11.yz) * 0.25;
    OutUV[uvPos] = EncodeUV10(uvAvg);
}

