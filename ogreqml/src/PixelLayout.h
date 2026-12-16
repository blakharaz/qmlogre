#pragma once

#include <cstddef>
#include <utility>

/// In-place R/B swap turning RGBA rows (the ES guaranteed read format) into the
/// B,G,R,A byte order the premultiplied A8R8G8B8 upload convention uses (issues
/// #3/#87). Kept free of OpenGL types so the pixel layout can be tested headless.
inline void swapRedBlueInPlace(unsigned char* dst, size_t dstRowBytes, int w, int h)
{
    for (int row = 0; row < h; ++row)
    {
        unsigned char* p = dst + size_t(row) * dstRowBytes;
        for (int col = 0; col < w; ++col, p += 4)
            std::swap(p[0], p[2]);
    }
}
