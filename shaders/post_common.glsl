// Shared by post_reduce.comp and post.comp (mirrors core/src/post.cpp).
layout(set = 0, binding = 0) uniform sampler2DArray ring;  // captured frames
layout(set = 0, binding = 8) uniform sampler2D outTex;     // generated frame
layout(std430, set = 0, binding = 7) buffer PostBuf { vec4 post[]; };

// Source pixel in 0..1, clamped to the edge. layer < 0: generated frame.
vec3 post_fetch(int layer, int W, int H, int x, int y) {
    ivec2 q = ivec2(clamp(x, 0, W - 1), clamp(y, 0, H - 1));
    vec3 c = layer < 0 ? texelFetch(outTex, q, 0).rgb : texelFetch(ring, ivec3(q, layer), 0).rgb;
    return floor(c * 255.0 + 0.5) * (1.0 / 255.0);  // exact 8-bit values, as the CPU reads them
}

float post_lum(vec3 c) { return 0.299 * c.r + 0.587 * c.g + 0.114 * c.b; }
