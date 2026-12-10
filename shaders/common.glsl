// Shared declarations for all AFG compute passes. Mirrors core/src/framegen.cpp.
// One descriptor set for everything; per-pass data arrives in push constants.

#define AFG_RING 3
#define BLOCK 8

layout(set = 0, binding = 0) uniform sampler2DArray ring;              // captured frames, one layer per slot
layout(std430, set = 0, binding = 1) buffer Pyr { float pyr[]; };     // luma pyramids of all ring slots
layout(std430, set = 0, binding = 2) buffer Flow { vec4 flow[]; };    // (ux, uy, cost, zcost) per block
layout(std430, set = 0, binding = 3) buffer Stats { uint stats[]; };  // per pair: [0]=sum cost*1e5 [1]=sum ratio*1e4 [2]=blocks [3]=sum zcost*1e5 [4]=max zcost*1e5

float plane_at(int off, int w, int h, int x, int y) {
    x = clamp(x, 0, w - 1);
    y = clamp(y, 0, h - 1);
    return pyr[off + y * w + x];
}

float plane_bilinear(int off, int w, int h, float x, float y) {
    float fx0 = floor(x), fy0 = floor(y);
    int x0 = int(fx0), y0 = int(fy0);
    float fx = x - fx0, fy = y - fy0;
    float a = plane_at(off, w, h, x0, y0), b = plane_at(off, w, h, x0 + 1, y0);
    float c = plane_at(off, w, h, x0, y0 + 1), d = plane_at(off, w, h, x0 + 1, y0 + 1);
    float top = a + (b - a) * fx;
    float bot = c + (d - c) * fx;
    return top + (bot - top) * fy;
}

float block_cost_int(int offA, int offB, int w, int h, int bx, int by, int ux, int uy) {
    float s = 0.0;
    for (int j = 0; j < BLOCK; ++j)
        for (int i = 0; i < BLOCK; ++i) {
            int qx = bx * BLOCK + i, qy = by * BLOCK + j;
            s += abs(plane_at(offA, w, h, qx - ux, qy - uy) - plane_at(offB, w, h, qx + ux, qy + uy));
        }
    return s * (1.0 / float(BLOCK * BLOCK));
}

float block_cost_bilinear(int offA, int offB, int w, int h, int bx, int by, float ux, float uy) {
    float s = 0.0;
    for (int j = 0; j < BLOCK; ++j)
        for (int i = 0; i < BLOCK; ++i) {
            float qx = float(bx * BLOCK + i), qy = float(by * BLOCK + j);
            s += abs(plane_bilinear(offA, w, h, qx - ux, qy - uy) - plane_bilinear(offB, w, h, qx + ux, qy + uy));
        }
    return s * (1.0 / float(BLOCK * BLOCK));
}

vec4 flow_at(int off, int gw, int gh, int x, int y) {
    x = clamp(x, 0, gw - 1);
    y = clamp(y, 0, gh - 1);
    return flow[off + y * gw + x];
}

float l1(vec2 a, vec2 b) { return abs(a.x - b.x) + abs(a.y - b.y); }

float luma8(vec3 c255) { return (0.299 * c255.r + 0.587 * c255.g + 0.114 * c255.b) * (1.0 / 255.0); }
