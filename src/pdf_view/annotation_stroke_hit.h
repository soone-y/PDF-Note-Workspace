#pragma once

#include "core/annot_types.h"
#include "core/gdi_alpha_draw.h"

namespace annotation_stroke_hit {

// Coordinates are in displayed PDF points, after the page's rotation.
// A wider tool extends the hit area. A narrow tool can still touch the
// visible edge of a thick stroke. Dash gaps keep the line's hit area.
[[nodiscard]] inline bool Hit(const Annotation& ann, double px, double py,
                              double tolerance, double scale, double pageHeight) {
    if (!(scale > 0.0)) return false;
    const int penW = static_cast<int>(std::round(std::max(1.0, ann.width * scale)));
    const double radius = std::max(tolerance, penW * 0.5 / scale);
    const auto nearSegment = [](double x, double y, double ax, double ay, double bx, double by, double r) {
        const double dx = bx - ax, dy = by - ay;
        const double length2 = dx * dx + dy * dy;
        const double t = length2 > 0 ? std::clamp(((x-ax)*dx + (y-ay)*dy) / length2, 0.0, 1.0) : 0.0;
        const double ex = x - (ax + t*dx), ey = y - (ay + t*dy);
        return ex*ex + ey*ey <= r*r;
    };
    if (ann.type == Annotation::Type::Freehand || ann.type == Annotation::Type::MarkerFree) {
        for (size_t i = 1; i < ann.path.size(); ++i) {
            const auto& a = ann.path[i-1];
            const auto& b = ann.path[i];
            if (nearSegment(px, py, a.x, a.y, b.x, b.y, radius)) return true;
        }
        return false;
    }
    const auto nearAxis = [&](double r) {
        return nearSegment(px, py, ann.x1, ann.y1, ann.x2, ann.y2, r);
    };
    if (ann.type == Annotation::Type::Line) return nearAxis(radius);
    // Arrowheads and wave amplitude are sized in pixels by the painter.
    const auto point = [&](double x, double y) -> POINT {
        return {std::lround(x * scale), std::lround((pageHeight - y) * scale)};
    };
    const auto touches = [&](POINT a, POINT b) {
        return nearSegment(px * scale, (pageHeight - py) * scale, a.x, a.y, b.x, b.y, radius * scale);
    };
    const POINT a = point(ann.x1, ann.y1), b = point(ann.x2, ann.y2);
    if (ann.type == Annotation::Type::Arrow) {
        if (nearAxis(radius)) return true;
        bool hit = false;
        gdi_alpha::ForEachArrowWing(a, b, penW, ann.arrowHead == ArrowHead::Double,
            [&](POINT from, POINT to) { hit = hit || touches(from, to); });
        return hit;
    }
    if (ann.type == Annotation::Type::Wave && nearAxis(radius + (penW * 0.45 + 2.0) / scale)) {
        const auto wave = gdi_alpha::WaveStrokePx(a, b, penW);
        for (size_t i = 1; i < wave.size(); ++i)
            if (touches(wave[i-1], wave[i])) return true;
    }
    return false;
}

} // namespace annotation_stroke_hit
