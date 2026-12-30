// file: core/gdi_polyline.h
#pragma once

#include <windows.h>

#include <algorithm>
#include <cstddef>

namespace gdi_polyline {

// GDI widens a whole polyline at once, and the time grows with the square of
// its length. Runs sharing an end point cover the same pixels with a solid
// round pen, so a long handwritten stroke is drawn in pieces. Use it only for
// an opaque mask or an opaque pen: overlapping run ends are painted twice.
inline bool Draw(HDC dc, const POINT* points, std::size_t count) noexcept {
    constexpr std::size_t kRun = 256;
    bool ok = true;
    for (std::size_t i = 0; i + 1 < count; i += kRun) {
        ok = Polyline(dc, points + i, static_cast<int>(std::min(kRun + 1, count - i))) != FALSE && ok;
    }
    return ok;
}

} // namespace gdi_polyline
