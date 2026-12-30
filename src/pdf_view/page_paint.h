#pragma once
#include <windows.h>
#include <cmath>
#include <limits>
#include <optional>
#include <cstddef>

namespace pdf_page_paint {
// Passed only from a viewport update to its immediately following paint.
// Without a complete layout, fall back to considering all pages.
struct Range {
    size_t first = 0;
    size_t end = (std::numeric_limits<size_t>::max)();
    int current = -1;

    void Include(size_t index, double start, double finish, double anchor) noexcept {
        if (index < first) first = index;
        if (index >= end) end = index + 1;
        if (current < 0 && start <= anchor && anchor < finish) current = static_cast<int>(index);
    }
};

[[nodiscard]] inline double ReadingPosition(bool vertical, double origin, int extent) noexcept {
    return origin + extent * (vertical ? 0.22 : 0.5);
}

[[nodiscard]] constexpr bool WaitingForBitmap(bool pdf, bool empty, int width, int height) noexcept {
    return pdf && (empty || width <= 0 || height <= 0);
}

inline constexpr int frameOffset = 2;
inline constexpr int penWidth = 3;
// Include the outer half of the centered GDI pen, rounding outwards.
inline constexpr int margin = frameOffset + (penWidth + 1) / 2;

struct Bounds {
    RECT page;
    [[nodiscard]] RECT Expanded(int pixels) const noexcept {
        return {page.left - pixels, page.top - pixels, page.right + pixels, page.bottom + pixels};
    }
    [[nodiscard]] bool Intersects(const RECT& paint, bool current) const noexcept {
        const RECT area = current ? Expanded(margin) : page;
        RECT intersection{};
        return IntersectRect(&intersection, &area, &paint) != FALSE;
    }
};

// Round the origin exactly as for annotations. Check before conversion and
// leave room for both the far edge and its outline in signed RECT coordinates.
[[nodiscard]] inline std::optional<Bounds> Make(double x, double y, int w, int h) noexcept {
    constexpr double low = (std::numeric_limits<LONG>::min)() + margin;
    constexpr double high = (std::numeric_limits<LONG>::max)() - margin;
    x = std::round(x);
    y = std::round(y);
    if (w <= 0 || h <= 0 || !(x >= low && y >= low && x + w <= high && y + h <= high))
        return std::nullopt;
    const auto left = static_cast<LONG>(x), top = static_cast<LONG>(y);
    return Bounds{{left, top, left + w, top + h}};
}
} // namespace pdf_page_paint
