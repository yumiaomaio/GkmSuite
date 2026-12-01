// Shared fullscreen-triangle vertex shaders and helpers for recorder GPU passes.
// Compiled at build time with fxc and embedded into the DLL as RCDATA resources.

Texture2D<float4> Source : register(t0);
SamplerState LinearSampler : register(s0);

struct VSOut {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

VSOut VSMain(uint id : SV_VertexID) {
    VSOut output;
    float2 uv = float2((id << 1) & 2, id & 2);
    output.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    output.uv = uv;
    return output;
}

// Fullscreen triangle with vertically flipped UV. Unity's camera target is bottom-up;
// the GPU encoder path performs the flip in the vertex shader.
VSOut VSMainFlip(uint id : SV_VertexID) {
    VSOut output = VSMain(id);
    output.uv.y = 1.0 - output.uv.y;
    return output;
}

float Luma(float3 color) {
    return dot(color, float3(0.2126, 0.7152, 0.0722));
}
