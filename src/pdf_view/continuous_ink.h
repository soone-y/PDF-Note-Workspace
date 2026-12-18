#pragma once

#include "core/annot_types.h"
#include <cmath>
#include <optional>

// A temporary, gapless sheet in display points (right/down). Pages are
// supplied in physical order, independent of their document numbers.
namespace continuous_ink {
using Point = Annotation::Pt;

struct Page {
    int index;
    double left, top, right, bottom; // client pixels, including the layout offsets
    double width, height;            // displayed PDF points
    double offset = 0;               // primary axis in the gapless sheet
};

struct Sheet {
    bool vertical;
    double pixelsPerPoint;
    std::vector<Page> pages;

    void append(Page page) {
        if (!pages.empty()) {
            const auto& previous = pages.back();
            page.offset = previous.offset + (vertical ? previous.height : previous.width);
        }
        pages.push_back(page);
    }

    // Ignore samples inside a display gap. A pointer released there finishes
    // at the seam. Interpolate using the real, unrounded page extent.
    [[nodiscard]] std::optional<Point> map(POINT p, bool endpoint) const {
        if (pages.empty() || !(pixelsPerPoint > 0)) return std::nullopt;
        const double axis = vertical ? p.y : p.x;
        auto it = std::lower_bound(pages.begin(), pages.end(), axis, [&](const Page& page, double value) {
            return (vertical ? page.bottom : page.right) < value;
        });
        if (it == pages.end()) --it;
        const double begin = vertical ? it->top : it->left;
        const double end = vertical ? it->bottom : it->right;
        if (axis < begin && it != pages.begin() && !endpoint) return std::nullopt;
        if (!(end > begin)) return std::nullopt;
        const double along = it->offset + std::clamp((axis - begin) / (end - begin), 0.0, 1.0)
            * (vertical ? it->height : it->width);
        return vertical ? Point{(p.x - it->left) / pixelsPerPoint, along}
                        : Point{along, (p.y - it->top) / pixelsPerPoint};
    }

    [[nodiscard]] Point local(const Page& page, Point p) const {
        if (vertical) p.y -= page.offset;
        else p.x -= page.offset;
        return {p.x, page.height - p.y};
    }
};

// Clip a segment in local page coordinates, retaining exact shared
// vertices when consecutive samples are both on the page.
[[nodiscard]] inline bool clip(const Page& page, Point& a, Point& b) {
    double enter = 0, leave = 1;
    const auto axis = [&](double from, double to, double limit) {
        if (from == to) return from >= 0 && from <= limit;
        double first = -from / (to - from), last = (limit - from) / (to - from);
        if (first > last) std::swap(first, last);
        enter = std::max(enter, first);
        leave = std::min(leave, last);
        return enter < leave;
    };
    if (!axis(a.x, b.x, page.width) || !axis(a.y, b.y, page.height)) return false;
    const auto at = [&](double t) {
        return Point{std::clamp(a.x + t * (b.x - a.x), 0.0, page.width),
                     std::clamp(a.y + t * (b.y - a.y), 0.0, page.height)};
    };
    const Point start = enter == 0 ? a : at(enter);
    if (leave != 1) b = at(leave);
    a = start;
    return a.x != b.x || a.y != b.y;
}

inline void appendStroke(const Sheet& sheet, const Page& page, const Annotation& style,
                         const std::vector<Point>& samples, std::vector<Annotation>& result) {
    bool connected = false;
    for (size_t i = 1; i < samples.size(); ++i) {
        Point a = sheet.local(page, samples[i - 1]), b = sheet.local(page, samples[i]);
        if (a.x == b.x && a.y == b.y) continue;
        if (!clip(page, a, b)) {
            connected = false;
            continue;
        }
        // Never join separate visits to a page by a line along its edge.
        if (!connected || result.back().x2 != a.x || result.back().y2 != a.y) {
            result.push_back(style);
            auto& item = result.back();
            item.pageIndex = page.index;
            item.x1 = a.x; item.y1 = a.y;
            item.path.push_back(a);
        }
        auto& item = result.back();
        item.x2 = b.x; item.y2 = b.y;
        item.path.push_back(b);
        connected = true;
    }
}

// Keep the full primitive on each intersected page. Painting clips it to
// the paper, so arrowheads, dash phase, curves and filled outlines continue
// across a seam without inventing a new edge or a second arrowhead.
inline void appendPrimitive(const Sheet& sheet, const Page& page, const Annotation& style,
                            Point from, Point to, std::vector<Annotation>& result) {
    Point a = sheet.local(page, from), b = sheet.local(page, to);
    if (style.type == Annotation::Type::Shape) {
        if (std::max(a.x,b.x) <= 0 || std::min(a.x,b.x) >= page.width ||
            std::max(a.y,b.y) <= 0 || std::min(a.y,b.y) >= page.height) return;
    } else {
        Point start = a, end = b;
        if (!clip(page, start, end)) return;
    }
    result.push_back(style);
    auto& item = result.back();
    item.pageIndex = page.index;
    item.x1 = a.x; item.y1 = a.y;
    item.x2 = b.x; item.y2 = b.y;
}
} // namespace continuous_ink
