#pragma once

#include <cstddef>
#include <limits>
#include <span>
#include <utility>

/// In-place R/B swap turning RGBA rows (the ES guaranteed read format) into the
/// B,G,R,A byte order the premultiplied A8R8G8B8 upload convention uses (issues
/// #3/#87). Kept free of OpenGL types so the pixel layout can be tested headless.
///
/// `locked` is the whole destination region the caller owns (the locked texture
/// buffer); frame rows sit `dstRowBytes` apart and the frame is `w` x `h`
/// pixels of 4 bytes each. The size contract is checked here, not assumed: the
/// function returns false - having touched nothing - when the dimensions are
/// negative, a frame row would overflow `size_t` (only reachable with a 32-bit
/// `size_t`; `int` widths cannot get there on 64-bit), the pitch is narrower
/// than one frame row, or the described extent does not fit in `locked`. Safe
/// C++ scope (issue #106): span indexing under the checked extent, no raw
/// pointer walks.
inline bool swapRedBlueInPlace(std::span<unsigned char> locked, std::size_t dstRowBytes, int w, int h)
{
    if (w < 0 || h < 0)
        return false;
    if (std::size_t(w) > std::numeric_limits<std::size_t>::max() / 4)
        return false; // a frame row would overflow size_t (32-bit guard)
    const std::size_t frameBytes = std::size_t(w) * 4;
    if (dstRowBytes < frameBytes)
        return false; // rows would overlap
    if (frameBytes == 0 || h == 0)
        return true; // nothing to touch, whatever the pitch

    // Extent of the last row plus one frame row, checked against the region
    // without adding: frameBytes <= locked.size() - lastRowStart. A pitch so
    // large that the product would wrap is rejected first.
    if (std::size_t(h - 1) > std::numeric_limits<std::size_t>::max() / dstRowBytes)
        return false;
    if (const std::size_t lastRowStart = dstRowBytes * std::size_t(h - 1);
        lastRowStart > locked.size() || frameBytes > locked.size() - lastRowStart)
        return false;

    for (int row = 0; row < h; ++row)
    {
        const std::size_t rowStart = dstRowBytes * std::size_t(row);
        for (int col = 0; col < w; ++col)
        {
            const std::size_t off = rowStart + std::size_t(col) * 4;
            // Unreachable after the extent validation above - these guards are
            // the local proofs Safe C++ (SCX0228) needs for the span accesses;
            // it proves each access only against a matching condition.
            if (off >= locked.size())
                return false;
            if (off + 2 >= locked.size())
                return false;
            std::swap(locked[off], locked[off + 2]);
        }
    }
    return true;
}
