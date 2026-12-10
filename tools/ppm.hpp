// Binary PPM (P6) read/write. Convert PNG<->PPM with: python3 tools/png2ppm.py
#pragma once
#include <cstdio>
#include <string>

#include "afg/image.hpp"

namespace afg {

inline bool write_ppm(const std::string& path, const ImageRGBA8& img) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "P6\n%d %d\n255\n", img.w, img.h);
    for (size_t i = 0; i < size_t(img.w) * img.h; ++i) std::fwrite(&img.px[i * 4], 1, 3, f);
    return std::fclose(f) == 0;
}

inline bool read_ppm(const std::string& path, ImageRGBA8& img) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    int w = 0, h = 0, mx = 0;
    char magic[3] = {};
    bool ok = std::fscanf(f, "%2s %d %d %d", magic, &w, &h, &mx) == 4 && std::string(magic) == "P6" && mx == 255 &&
              w > 0 && h > 0 && w <= 16384 && h <= 16384;
    if (ok) {
        std::fgetc(f);  // single whitespace after header
        img = ImageRGBA8(w, h);
        for (size_t i = 0; ok && i < size_t(w) * h; ++i) {
            ok = std::fread(&img.px[i * 4], 1, 3, f) == 3;
            img.px[i * 4 + 3] = 255;
        }
    }
    std::fclose(f);
    return ok;
}

}  // namespace afg
