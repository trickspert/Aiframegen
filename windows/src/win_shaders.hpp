// Hand-written HLSL for the Windows-only passes (the frame generation passes
// themselves come from shaders/*.comp via SPIRV-Cross).
#pragma once

namespace afgw {

// Crop the game's client area out of the desktop image and scale it to the
// engine resolution. 4 bilinear taps = 4x4 box filter at 50 %, i.e. no
// aliasing when downscaling. Output is RGBA8 (BGRA input is swizzled by the view).
inline const char kPrepHlsl[] = R"(
Texture2D<float4> desk : register(t0);
SamplerState lin : register(s0);
RWTexture2D<unorm float4> dst : register(u0);
cbuffer C : register(b0) { float2 origin; float2 scale; float2 invDesk; int2 size; };
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= uint(size.x) || id.y >= uint(size.y)) return;
    float2 p = origin + (float2(id.xy) + 0.5) * scale;
    float2 o = max(scale * 0.25, 0.0);
    float4 c = desk.SampleLevel(lin, (p + float2(-o.x, -o.y)) * invDesk, 0) +
               desk.SampleLevel(lin, (p + float2( o.x, -o.y)) * invDesk, 0) +
               desk.SampleLevel(lin, (p + float2(-o.x,  o.y)) * invDesk, 0) +
               desk.SampleLevel(lin, (p + float2( o.x,  o.y)) * invDesk, 0);
    dst[id.xy] = float4(c.rgb * 0.25, 1.0);
}
)";

// Full-screen triangle that scales the chosen frame to the overlay, with an
// optional contrast-limited sharpen (helps when the engine runs below native).
inline const char kPresentHlsl[] = R"(
Texture2D<float4> outTex : register(t0);
Texture2DArray<float4> ringTex : register(t1);
SamplerState lin : register(s0);
cbuffer C : register(b0) { int useRing; int slice; float sharpen; float pad0; float2 texel; float2 pad1; };
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V vs(uint id : SV_VertexID) {
    V o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = uv;
    return o;
}
float3 fetch(float2 uv) {
    return useRing ? ringTex.SampleLevel(lin, float3(uv, slice), 0).rgb : outTex.SampleLevel(lin, uv, 0).rgb;
}
float4 ps(V i) : SV_Target {
    float3 c = fetch(i.uv);
    if (sharpen > 0) {
        float3 n = fetch(i.uv + float2(0, -texel.y)), s = fetch(i.uv + float2(0, texel.y));
        float3 e = fetch(i.uv + float2(texel.x, 0)), w = fetch(i.uv + float2(-texel.x, 0));
        float3 mn = min(c, min(min(n, s), min(e, w))), mx = max(c, max(max(n, s), max(e, w)));
        c = clamp(c + sharpen * (4.0 * c - n - s - e - w) * 0.25, mn, mx);
    }
    return float4(c, 1.0);
}
)";

}  // namespace afgw
