#pragma once

#include "core/text_encoding.h"
#include "fpdf_doc.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>

namespace embedded_pdf_link {

// The same client origin, size and extra rotation used by PDF rendering.
struct PageView {
    int index = -1;
    LONG left = 0;
    LONG top = 0;
    int width = 0;
    int height = 0;
    int rotation = 0;

    [[nodiscard]] bool Contains(POINT point) const {
        return point.x >= left && point.x - left < width &&
               point.y >= top && point.y - top < height;
    }

    [[nodiscard]] bool operator==(const PageView& other) const {
        return index == other.index && left == other.left && top == other.top &&
               width == other.width && height == other.height && rotation == other.rotation;
    }
};

// The caller holds the PDFium lock and owns the document. Return only text,
// with no PDFium handles or actions retained after the page closes.
[[nodiscard]] inline std::wstring ReadUri(FPDF_DOCUMENT doc, const PageView& view,
                                         const POINT* points, size_t count) {
    if (!doc || view.index < 0 || count == 0) return {};
    struct Page {
        FPDF_PAGE handle;
        ~Page() { if (handle) FPDF_ClosePage(handle); }
    } page{FPDF_LoadPage(doc, view.index)};
    if (!page.handle) return {};

    FPDF_LINK target = nullptr;
    for (size_t i = 0; i < count; ++i) {
        const POINT point = points[i];
        if (!view.Contains(point)) return {};
        double x = 0, y = 0;
        if (!FPDF_DeviceToPage(page.handle, 0, 0, view.width, view.height, view.rotation,
                              point.x - view.left, point.y - view.top, &x, &y)) return {};
        const FPDF_LINK hit = FPDFLink_GetLinkAtPoint(page.handle, x, y);
        if (!hit || (target && target != hit)) return {};
        target = hit;
    }
    const FPDF_ACTION action = FPDFLink_GetAction(target);
    if (!action || FPDFAction_GetType(action) != PDFACTION_URI) return {};
    const auto length = FPDFAction_GetURIPath(doc, action, nullptr, 0);
    constexpr unsigned long kMaxUriBytes = 64 * 1024;
    if (length <= 1 || length > kMaxUriBytes) return {};
    std::string bytes(length, '\0');
    if (FPDFAction_GetURIPath(doc, action, bytes.data(), length) != length || bytes.back() != '\0')
        return {};
    const std::string_view uri(bytes.data(), bytes.size() - 1);
    for (unsigned char ch : uri) {
        if (ch < 0x20 || ch == 0x7f) return {};
    }
    auto text = text_encoding::DecodeUtf8Strict(uri);
    return text ? std::move(*text) : std::wstring{};
}

struct ClickSequence {
    PageView page;
    std::array<POINT, 6> points{};
    size_t count = 0;
    bool pressed = false;
    DWORD pressedAt = 0;
    DWORD lastRelease = 0;

    [[nodiscard]] static bool Nearby(POINT a, POINT b) {
        return std::abs(a.x - b.x) <= GetSystemMetrics(SM_CXDOUBLECLK) / 2 &&
               std::abs(a.y - b.y) <= GetSystemMetrics(SM_CYDOUBLECLK) / 2;
    }

    void Begin(const PageView& view, POINT point, DWORD tick, UINT limitMs) {
        if (pressed || count == points.size() || !(page == view) ||
            (count != 0 && (tick - lastRelease > limitMs || !Nearby(points[0], point)))) {
            *this = {};
        }
        if (!view.Contains(point)) return;
        page = view;
        points[count] = point;
        pressed = true;
        pressedAt = tick;
    }

    void Drag(POINT point) {
        if (pressed && !Nearby(points[count], point)) *this = {};
    }

    [[nodiscard]] bool End(const PageView& view, POINT point, DWORD tick, UINT limitMs) {
        if (!pressed || !(page == view) || !Nearby(points[count], point) ||
            tick - pressedAt > limitMs || (count != 0 && tick - lastRelease > limitMs)) {
            *this = {};
            return false;
        }
        pressed = false;
        points[count + 1] = point;
        count += 2;
        lastRelease = tick;
        return count == points.size();
    }
};

// The hover preview exists to reveal the actual link target, so it never shortens
// the URL: a long URL wraps at any character and the box grows to hold all of it.
constexpr UINT kPreviewTextFormat = DT_NOPREFIX | DT_WORDBREAK | DT_EDITCONTROL;

struct PreviewMetrics {
    LONG padX, padY, minHeight, gap, preferredWidth;
    explicit PreviewMetrics(int dpi)
        : padX(MulDiv(7, dpi, 96)), padY(MulDiv(4, dpi, 96)), minHeight(MulDiv(24, dpi, 96)),
          gap(MulDiv(18, dpi, 96)), preferredWidth(MulDiv(560, dpi, 96)) {}
};

struct PreviewScroll {
    LONG limit = 0;
    LONG offset = 0;
    int remainder = 0;

    void Wheel(int delta, LONG step) {
        const int pixels = remainder - delta * step;
        offset = (std::clamp)(offset + pixels / WHEEL_DELTA, 0L, limit);
        remainder = pixels % WHEEL_DELTA;
        if ((offset == 0 && remainder < 0) || (offset == limit && remainder > 0)) remainder = 0;
    }
};

struct Preview {
    PageView page;
    POINT anchor{};
    RECT area{};
    std::wstring text;
    PreviewScroll scroll;

    void Scroll(HWND hwnd, int dpi, int delta) {
        const LONG height = area.bottom - area.top;
        const LONG step = (std::min)(height / 2, static_cast<LONG>(MulDiv(60, dpi, 96)));
        scroll.Wheel(delta, step);
        InvalidateRect(hwnd, &area, FALSE);
    }
};

// Client rectangle for the preview of text near anchor; empty if the client cannot show it.
// font is the one PaintPreview later draws with.
[[nodiscard]] inline RECT PreviewArea(HWND hwnd, HFONT font, int dpi, const std::wstring& text,
                                      POINT anchor, PreviewScroll& scroll) {
    scroll = {};
    RECT client{};
    if (text.empty() || !GetClientRect(hwnd, &client)) return {};
    const PreviewMetrics m(dpi);
    if (client.right <= 2 * m.padX || client.bottom < m.minHeight) return {};
    HDC dc = GetDC(hwnd);
    if (!dc) return {};
    const int saved = SaveDC(dc);
    if (font) SelectObject(dc, font);
    const auto measure = [&](LONG maxWidth) {
        RECT measured{0, 0, maxWidth - 2 * m.padX, 0};
        DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &measured,
                  kPreviewTextFormat | DT_CALCRECT);
        return SIZE{(std::min)(maxWidth, measured.right + 2 * m.padX),
                    (std::max)(m.minHeight, measured.bottom + 2 * m.padY)};
    };
    SIZE size = measure((std::min)(client.right, m.preferredWidth));
    // Widen before running out of height, so even a very long URL stays whole.
    if (size.cy > client.bottom && client.right > m.preferredWidth) size = measure(client.right);
    if (saved) RestoreDC(dc, saved);
    ReleaseDC(hwnd, dc);
    scroll.limit = (std::max)(0L, size.cy - client.bottom);
    size.cy -= scroll.limit;
    const LONG left = (std::clamp)(anchor.x, 0L, client.right - size.cx);
    const LONG below = anchor.y + m.gap;
    const LONG top = (std::clamp)(below + size.cy <= client.bottom ? below : anchor.y - m.gap - size.cy,
                                  0L, client.bottom - size.cy);
    return {left, top, left + size.cx, top + size.cy};
}

inline void PaintPreview(HDC hdc, HFONT font, int dpi, const RECT& area, const std::wstring& text,
                         const PreviewScroll& scroll) {
    if (text.empty() || IsRectEmpty(&area)) return;
    const int saved = SaveDC(hdc);
    if (!saved) return;
    if (font) SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, GetSysColor(COLOR_INFOTEXT));
    FillRect(hdc, &area, GetSysColorBrush(COLOR_INFOBK));
    FrameRect(hdc, &area, GetSysColorBrush(COLOR_INFOTEXT));
    const PreviewMetrics m(dpi);
    RECT box{area.left + m.padX, area.top + m.padY, area.right - m.padX, area.bottom - m.padY};
    if (box.left < box.right && box.top < box.bottom) {
        if (scroll.limit > 0) {
            const LONG height = box.bottom - box.top;
            const LONG thumb = std::clamp<LONG>(MulDiv(height, height, height + scroll.limit), m.padY, height);
            const LONG top = box.top + MulDiv(height - thumb, scroll.offset, scroll.limit);
            const RECT marker{box.right + 1, top, area.right - 2, top + thumb};
            FillRect(hdc, &marker, GetSysColorBrush(COLOR_INFOTEXT));
            IntersectClipRect(hdc, box.left, box.top, box.right, box.bottom);
            box.top -= scroll.offset;
            box.bottom += scroll.limit - scroll.offset;
        }
        DrawTextW(hdc, text.c_str(), static_cast<int>(text.size()), &box, kPreviewTextFormat);
    }
    RestoreDC(hdc, saved);
}

} // namespace embedded_pdf_link
