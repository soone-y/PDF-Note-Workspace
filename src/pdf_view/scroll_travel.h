#pragma once

#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace pdf_scroll {

// Never let a large zoom turn a speculative preview into a full-page job.
// In fast motion reserve at most 1 MiB BGRA ahead and 2 MiB per visible
// preview. At reading speed retain up to 4 MiB. Final renders are unaffected.
inline void LimitPreview(int& width, int& height, bool fast, bool speculative) noexcept {
    const int cap = fast ? (speculative ? 256 : 512) * 1024 : 1024 * 1024;
    const auto pixels = static_cast<int64_t>(width) * height;
    if (pixels <= cap) return;
    const double ratio = std::sqrt(static_cast<double>(cap) / pixels);
    width = std::clamp(static_cast<int>(width * ratio), 1, cap);
    height = std::clamp(static_cast<int>(height * ratio), 1, cap / width);
}

// Physical document coordinates also work for reversed and horizontal flows.
[[nodiscard]] constexpr bool Ahead(int direction, double start, double end,
                                   double visibleStart, double visibleEnd) noexcept {
    return direction > 0 ? start > visibleEnd : direction < 0 && end < visibleStart;
}

// Keep the cheap first frame for jumps and zooms. At reading speed spend
// up to one megapixel on a preview, without lowering the existing floor.
[[nodiscard]] inline double PreviewScale(double renderScale, double pagePixelsAtOne,
                                         double travel) noexcept {
    const double fast = std::max(0.35, renderScale * 0.45);
    if (!(travel > 0 && travel < 1 && pagePixelsAtOne > 0)) return fast;
    const double limit = std::sqrt(1048576.0 / pagePixelsAtOne);
    return std::max(fast, std::min(renderScale * 0.80, limit));
}

[[nodiscard]] constexpr bool PreviewCovers(int width, int height, int targetW, int targetH) noexcept {
    return width >= targetW && height >= targetH;
}

// Keep roughly 200 ms of absolute travel, measured in viewport lengths.
// Time buckets bound the work and storage even for bursts of input messages.
class RecentTravel {
public:
    void Reset() noexcept { *this = {}; }

    void Observe(std::uint64_t now, double position, int extent, double scale, int flow) noexcept {
        if (extent <= 0) {
            Reset();
            return;
        }
        if (extent != extent_ || scale != scale_ || flow != flow_) {
            Reset();
            extent_ = extent;
            scale_ = scale;
            flow_ = flow;
            position_ = position;
            return;
        }
        const double delta = position - position_;
        const double distance = std::abs(delta);
        position_ = position;
        if (distance == 0.0) return;
        direction_ = delta > 0 ? 1 : -1;
        const auto tick = now / kBucketMs;
        auto& bucket = buckets_[tick % buckets_.size()];
        if (bucket.tick != tick) bucket = {tick, 0.0};
        bucket.travel += distance / extent;
    }

    // Use the last actual movement, not net travel over the window. Reversing
    // a wheel must redirect pending prefetch immediately.
    [[nodiscard]] int Direction() const noexcept { return direction_; }

    [[nodiscard]] double Viewports(std::uint64_t now) const noexcept {
        const auto tick = now / kBucketMs;
        double travel = 0.0;
        for (const auto& bucket : buckets_) {
            if (tick >= bucket.tick && tick - bucket.tick < buckets_.size()) {
                travel += bucket.travel;
            }
        }
        return travel;
    }

private:
    static constexpr std::uint64_t kBucketMs = 16;
    struct Bucket {
        std::uint64_t tick = 0;
        double travel = 0.0;
    };
    std::array<Bucket, 13> buckets_{};
    double position_ = 0.0;
    double scale_ = 0.0;
    int extent_ = 0;
    int flow_ = 0;
    int direction_ = 0;
};

} // namespace pdf_scroll
