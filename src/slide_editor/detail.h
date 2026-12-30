#pragma once
#include "slides.h"

namespace slides {
// The same point-to-screen mapping drives painted handles and pointer input.
struct Mapping {
    double x = 0, y = 0, sx = 1, sy = 1;
    [[nodiscard]] Box pixels(Box box) const {
        return {x + sx * box.l, y + sy * box.t, x + sx * box.r, y + sy * box.b};
    }
    [[nodiscard]] int hit(Box box, double u, double v) const {
        auto a = pixels(box);
        if (u < a.l - 7 || u > a.r + 7 || v < a.t - 7 || v > a.b + 7)
            return 0;
        int edges = (std::abs(u - a.l) <= 7   ? 1
                     : std::abs(u - a.r) <= 7 ? 4
                                              : 0) |
                    (std::abs(v - a.t) <= 7   ? 2
                     : std::abs(v - a.b) <= 7 ? 8
                                              : 0);
        return edges ? edges : 15;
    }
};

// Preserve the relative center across slide changes, even for different page sizes.
struct PreviewCamera {
    double zoom = 1, cx = .5, cy = .5;
    bool moving = false;
    POINT last{};
    Box viewport{}, paper{};

    void layout(double w, double h, double iw, double ih) {
        viewport = {0, 52, w, 52 + h};
        double scale = std::min(w / iw, h / ih) * zoom;
        double pw = iw * scale, ph = ih * scale;
        double dx = std::min(.5, w / (2 * pw)), dy = std::min(.5, h / (2 * ph));
        cx = std::clamp(cx, dx, 1 - dx);
        cy = std::clamp(cy, dy, 1 - dy);
        double x = w / 2 - cx * pw, y = 52 + h / 2 - cy * ph;
        paper = {x, y, x + pw, y + ph};
    }
    [[nodiscard]] bool contains(POINT p) const {
        return p.x >= viewport.l && p.x < viewport.r && p.y >= viewport.t && p.y < viewport.b;
    }
    void wheel(POINT p, int delta) {
        double next = std::clamp(zoom * std::pow(1.25, delta / double(WHEEL_DELTA)), 1., 8.);
        double ratio = 1 - zoom / next;
        cx += (p.x - viewport.width() / 2) * ratio / paper.width();
        cy += (p.y - viewport.t - viewport.height() / 2) * ratio / paper.height();
        zoom = next;
    }
    void move(POINT p) {
        cx -= (p.x - last.x) / paper.width();
        cy -= (p.y - last.y) / paper.height();
        last = p;
    }
    [[nodiscard]] Box visible(double iw, double ih) const {
        double dx = std::min(.5, viewport.width() / (2 * paper.width()));
        double dy = std::min(.5, viewport.height() / (2 * paper.height()));
        return {std::max(0., (cx - dx) * iw), std::max(0., (cy - dy) * ih),
                std::min(iw, (cx + dx) * iw), std::min(ih, (cy + dy) * ih)};
    }
};

// Render only a padded region at high resolution. Cache coordinates include
// PDFium's integer rounding of the full virtual page, even on fractional boxes.
struct DetailTile {
    Bitmap bitmap;
    int page = -1;
    Mapping raster;
    [[nodiscard]] bool covers(int index, Box box) const {
        if (!bitmap || index != page)
            return false;
        auto a = raster.pixels(box);
        return a.l >= -1e-5 && a.t >= -1e-5 && a.r <= FPDFBitmap_GetWidth(bitmap.get()) + 1e-5 &&
               a.b <= FPDFBitmap_GetHeight(bitmap.get()) + 1e-5;
    }
    void ensure(const Pdf &pdf, int index, const Sheet &sheet, Box box) {
        if (covers(index, box))
            return;
        require(sheet.valid(box));
        double z =
            std::min(2048. / std::max(box.width(), box.height()), 100000. / std::max(sheet.w, sheet.h));
        int w = std::max(1, int(std::round(sheet.w * z))), h = std::max(1, int(std::round(sheet.h * z)));
        Mapping map{0, 0, w / sheet.w, h / sheet.h};
        auto a = map.pixels(box);
        int mx = int(a.width() * .13) + 2, my = int(a.height() * .17) + 2;
        int x = std::max(0, int(a.l) - mx), y = std::max(0, int(a.t) - my);
        int tw = std::min(w, int(std::ceil(a.r)) + mx) - x, th = std::min(h, int(std::ceil(a.b)) + my) - y;
        Bitmap next(FPDFBitmap_Create(tw, th, 0));
        require(next && FPDFBitmap_FillRect(next.get(), 0, 0, tw, th, 0xffffffff));
        auto src = pdf.page(index);
        FPDF_RenderPageBitmap(next.get(), src.get(), -x, -y, w, h, 0, 0);
        map.x = -x;
        map.y = -y;
        raster = map;
        page = index;
        bitmap = std::move(next);
    }
};
} // namespace slides
