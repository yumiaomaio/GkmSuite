// Separable Lanczos-3 scaler with central-lobe anti-ringing for the recorder's GPU up/downscale.
//
// One pass per axis: the horizontal pass renders dstW x srcH into an FP16 intermediate texture,
// and the vertical pass renders dstW x dstH from it. SDR passes decode sRGB to linear light before
// filtering and re-encode linear to sRGB on the final output; HDR passes stay in linear FP16.

#include "common.hlsl"

cbuffer ScaleParams : register(b0) {
    float2 axis;       // (1, 0) for horizontal pass, (0, 1) for vertical pass
    float srcSize;     // source dimension along the active axis
    float scale;       // filter scale: max(1.0, srcSize / dstSize)
    float clampMin;    // -65504.0 for horizontal pass, 0.0 for final output
    float clampMax;    // 1.0 for SDR final, 65504.0 for horizontal / HDR FP16
    float decodeSrgb;  // 1.0 = decode sRGB input to linear before filtering
    float encodeSrgb;  // 1.0 = encode linear output back to sRGB after clamping
};

float Lanczos3(float x) {
    x = abs(x);
    if (x < 1e-5) return 1.0;
    if (x >= 3.0) return 0.0;
    float px = 3.14159265359 * x;
    return (sin(px) / px) * (sin(px / 3.0) / (px / 3.0));
}

float3 SanitizeRgb(float3 color) {
    // Drop NaN/Inf before kernel accumulation so a single corrupt HDR texel cannot poison the
    // filter window or clamp to -65504.0 horizontally and ring into bright streaks vertically.
    return isfinite(color) ? clamp(color, -65504.0, 65504.0) : 0.0;
}

float3 SrgbToLinear(float3 c) {
    c = saturate(c);
    float3 low = c / 12.92;
    float3 high = pow(max((c + 0.055) / 1.055, 0.0), 2.4);
    return (c <= 0.04045) ? low : high;
}

float3 LinearToSrgb(float3 c) {
    c = saturate(c);
    float3 low = c * 12.92;
    float3 high = 1.055 * pow(max(c, 0.0), 1.0 / 2.4) - 0.055;
    return (c <= 0.0031308) ? low : high;
}

float4 PSScale(VSOut input) : SV_Target {
    float coord = dot(input.uv, axis) * srcSize - 0.5;
    float support = 3.0 * scale;
    int start = (int)ceil(coord - support);
    int end = (int)floor(coord + support);

    int2 dstPos = int2(input.position.xy);
    int2 axisInt = int2(axis);
    int2 fixedPos = dstPos * (1 - axisInt);
    int maxIndex = max((int)srcSize - 1, 0);
    bool doDecode = decodeSrgb > 0.5;

    float3 sum = float3(0.0, 0.0, 0.0);
    float3 coreMin = float3(65504.0, 65504.0, 65504.0);
    float3 coreMax = float3(-65504.0, -65504.0, -65504.0);
    bool hasCore = false;
    float weightSum = 0.0;
    [loop]
    for (int k = start; k <= end; ++k) {
        float dist = ((float)k - coord) / scale;
        float w = Lanczos3(dist);
        if (w == 0.0) continue;
        int2 samplePos = fixedPos + axisInt * clamp(k, 0, maxIndex);
        float3 sampleRgb = SanitizeRgb(Source.Load(int3(samplePos, 0)).rgb);
        if (doDecode) {
            sampleRgb = SrgbToLinear(sampleRgb);
        }
        sum += w * sampleRgb;
        weightSum += w;
        if (abs(dist) < 1.0) {
            coreMin = min(coreMin, sampleRgb);
            coreMax = max(coreMax, sampleRgb);
            hasCore = true;
        }
    }
    float3 result = weightSum > 1e-6 ? sum / weightSum : float3(0.0, 0.0, 0.0);
    result = SanitizeRgb(result);
    if (hasCore) {
        // Clamp negative-lobe ringing to the central positive lobe's [min, max] range.
        result = clamp(result, coreMin, coreMax);
    }
    result = clamp(result, clampMin, clampMax);
    if (encodeSrgb > 0.5) {
        result = LinearToSrgb(result);
    }
    return float4(result, 1.0);
}
