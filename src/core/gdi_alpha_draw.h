#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

// Translucent GDI drawing shared by the PDF view and the annotated-PDF export.
// Both paths must stay pixel-identical, so they use one implementation.
namespace gdi_alpha {

inline COLORREF DarkenColor(COLORREF c, double factor = 0.85) {
    factor = std::clamp(factor, 0.0, 1.0);
    int r = static_cast<int>(std::round(GetRValue(c) * factor));
    int g = static_cast<int>(std::round(GetGValue(c) * factor));
    int b = static_cast<int>(std::round(GetBValue(c) * factor));
    return RGB(r, g, b);
}

inline void FillRectAlpha(HDC hdc, const RECT& r, COLORREF color, BYTE alpha) {
    int w = r.right - r.left;
    int h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    std::vector<DWORD> buf(static_cast<size_t>(w) * h, 0);
    // premultiply to avoid黒縁; AlphaBlend expects premultiplied colors when AC_SRC_ALPHA
    double a = alpha / 255.0;
    BYTE rC = static_cast<BYTE>(std::round(GetRValue(color) * a));
    BYTE gC = static_cast<BYTE>(std::round(GetGValue(color) * a));
    BYTE bC = static_cast<BYTE>(std::round(GetBValue(color) * a));
    DWORD premul = (static_cast<DWORD>(alpha) << 24) | (rC << 16) | (gC << 8) | bC;
    for (int y = 0; y < h; ++y) {
        DWORD* row = buf.data() + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            row[x] = premul;
        }
    }
    HDC mem = CreateCompatibleDC(hdc);
    void* bits = nullptr;
    HBITMAP hbmp = CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (hbmp) {
        memcpy(bits, buf.data(), buf.size() * sizeof(DWORD));
        HGDIOBJ old = SelectObject(mem, hbmp);
        BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA }; // use per-pixel alpha
        AlphaBlend(hdc, r.left, r.top, w, h, mem, 0, 0, w, h, bf);
        SelectObject(mem, old);
        DeleteObject(hbmp);
    }
    DeleteDC(mem);
}

inline std::vector<POINT> BuildWavePointsPx(const POINT& p1, const POINT& p2, double amplitude, double wavelength) {
    std::vector<POINT> pts;
    double dx = static_cast<double>(p2.x - p1.x);
    double dy = static_cast<double>(p2.y - p1.y);
    double len = std::hypot(dx, dy);
    if (len < 1e-3) {
        pts.push_back(p1);
        pts.push_back(p2);
        return pts;
    }
    double ux = dx / len;
    double uy = dy / len;
    double nx = -uy;
    double ny = ux;
    double wl = std::max(4.0, wavelength);
    double amp = std::max(1.0, amplitude);
    int steps = static_cast<int>(std::max(2.0, std::ceil(len / (wl / 4.0))));
    pts.reserve(static_cast<size_t>(steps) + 1);
    constexpr double kPi = 3.14159265358979323846;
    for (int i = 0; i <= steps; ++i) {
        double t = len * static_cast<double>(i) / static_cast<double>(steps);
        double phase = (2.0 * kPi * t) / wl;
        double offset = std::sin(phase) * amp;
        double x = static_cast<double>(p1.x) + ux * t + nx * offset;
        double y = static_cast<double>(p1.y) + uy * t + ny * offset;
        pts.push_back(POINT{ static_cast<LONG>(std::lround(x)), static_cast<LONG>(std::lround(y)) });
    }
    return pts;
}

inline void DrawPolylineAlphaPx(HDC hdc, const std::vector<POINT>& pts, int penW, COLORREF color, BYTE alpha) {
    if (pts.size() < 2 || penW <= 0 || alpha == 0) return;
    LONG minX = pts[0].x, maxX = pts[0].x;
    LONG minY = pts[0].y, maxY = pts[0].y;
    for (const auto& p : pts) {
        minX = std::min<LONG>(minX, p.x);
        maxX = std::max<LONG>(maxX, p.x);
        minY = std::min<LONG>(minY, p.y);
        maxY = std::max<LONG>(maxY, p.y);
    }
    int margin = penW / 2 + 2;
    int w = (maxX - minX + 1) + margin * 2;
    int h = (maxY - minY + 1) + margin * 2;
    if (w <= 0 || h <= 0) return;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP hbmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hbmp || !bits) {
        if (hbmp) DeleteObject(hbmp);
        return;
    }
    std::fill_n(static_cast<DWORD*>(bits), static_cast<size_t>(w) * h, 0);

    HDC mem = CreateCompatibleDC(hdc);
    HGDIOBJ oldBmp = SelectObject(mem, hbmp);
    // IMPORTANT: draw with a non-zero mask color so that black strokes are distinguishable
    // from the transparent background in the DIB (0x00000000).
    HPEN pen = CreatePen(PS_SOLID, penW, RGB(255, 255, 255));
    HGDIOBJ oldPen = SelectObject(mem, pen);
    std::vector<POINT> local;
    local.reserve(pts.size());
    for (const auto& p : pts) {
        POINT lp{};
        lp.x = p.x - minX + margin;
        lp.y = p.y - minY + margin;
        local.push_back(lp);
    }
    Polyline(mem, local.data(), static_cast<int>(local.size()));
    SelectObject(mem, oldPen);
    DeleteObject(pen);

    // convert drawn pixels to premultiplied alpha so背景は透明のまま
    DWORD* px = static_cast<DWORD*>(bits);
    double a = alpha / 255.0;
    BYTE rT = static_cast<BYTE>(std::round(GetRValue(color) * a));
    BYTE gT = static_cast<BYTE>(std::round(GetGValue(color) * a));
    BYTE bT = static_cast<BYTE>(std::round(GetBValue(color) * a));
    for (int i = 0; i < w * h; ++i) {
        if (px[i] == 0) {
            px[i] = 0; // keep transparent
            continue;
        }
        px[i] = (static_cast<DWORD>(alpha) << 24) | (static_cast<DWORD>(rT) << 16) | (static_cast<DWORD>(gT) << 8) | bT;
    }

    BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    AlphaBlend(hdc, minX - margin, minY - margin, w, h, mem, 0, 0, w, h, bf);

    SelectObject(mem, oldBmp);
    DeleteObject(hbmp);
    DeleteDC(mem);
}

inline void FillPolygonAlphaPx(HDC hdc, const std::vector<POINT>& pts, COLORREF color, BYTE alpha) {
    if (pts.size() < 3 || alpha == 0) return;
    LONG minX = pts[0].x;
    LONG maxX = pts[0].x;
    LONG minY = pts[0].y;
    LONG maxY = pts[0].y;
    for (const auto& p : pts) {
        minX = std::min(minX, p.x);
        maxX = std::max(maxX, p.x);
        minY = std::min(minY, p.y);
        maxY = std::max(maxY, p.y);
    }
    int w = static_cast<int>(maxX - minX + 1);
    int h = static_cast<int>(maxY - minY + 1);
    if (w <= 0 || h <= 0) return;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    std::vector<DWORD> buf(static_cast<size_t>(w) * h, 0);
    const double a = alpha / 255.0;
    const DWORD premul = (static_cast<DWORD>(alpha) << 24) |
                         (static_cast<DWORD>(std::lround(GetRValue(color) * a)) << 16) |
                         (static_cast<DWORD>(std::lround(GetGValue(color) * a)) << 8) |
                         static_cast<DWORD>(std::lround(GetBValue(color) * a));

    std::vector<POINT> local;
    local.reserve(pts.size());
    for (const auto& p : pts) {
        local.push_back(POINT{ p.x - minX, p.y - minY });
    }
    auto inside = [&](double x, double y) {
        bool hit = false;
        size_t j = local.size() - 1;
        for (size_t i = 0; i < local.size(); ++i) {
            const double xi = static_cast<double>(local[i].x);
            const double yi = static_cast<double>(local[i].y);
            const double xj = static_cast<double>(local[j].x);
            const double yj = static_cast<double>(local[j].y);
            const bool intersect = ((yi > y) != (yj > y)) &&
                                   (x < (xj - xi) * (y - yi) / ((yj - yi) == 0.0 ? 1.0 : (yj - yi)) + xi);
            if (intersect) hit = !hit;
            j = i;
        }
        return hit;
    };

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (inside(static_cast<double>(x) + 0.5, static_cast<double>(y) + 0.5)) {
                buf[static_cast<size_t>(y) * w + static_cast<size_t>(x)] = premul;
            }
        }
    }

    HDC mem = CreateCompatibleDC(hdc);
    void* bits = nullptr;
    HBITMAP hbmp = CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (hbmp) {
        memcpy(bits, buf.data(), buf.size() * sizeof(DWORD));
        HGDIOBJ old = SelectObject(mem, hbmp);
        BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        AlphaBlend(hdc, minX, minY, w, h, mem, 0, 0, w, h, bf);
        SelectObject(mem, old);
        DeleteObject(hbmp);
    }
    DeleteDC(mem);
}

} // namespace gdi_alpha
