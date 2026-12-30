#pragma once

#include "pdf_view/page_paint.h"
#include <array>
#include <cstdint>

namespace pdf_page_paint {

// Only the page layer is reusable. The caller composites all document and
// screen overlays afterwards, including the current selection and page HUD.
struct ScrollFrame {
    struct Entry {
        int index;
        Bounds bounds;
        uint64_t ticket;
    };
    std::array<Entry, 16> pages{};
    size_t count = 0;
    HWND owner = nullptr;
    RECT client{};
    COLORREF background{}, paper{}, line{}, accent{};
    int current = -1;
    bool filter = false;

    // Require an identical scene translated along one axis. Compare each
    // rounded page origin: fractional scroll can move adjacent pages by
    // different integer distances. A new worker result has a unique ticket.
    [[nodiscard]] bool CopyOverlap(HDC dest, HDC source, const ScrollFrame& old, RECT& exposed) const {
        if (!count || count != old.count || owner != old.owner || !EqualRect(&client, &old.client) ||
            background != old.background || paper != old.paper || line != old.line ||
            accent != old.accent || current != old.current || filter != old.filter) return false;
        const auto& first = pages[0].bounds.page;
        const auto& before = old.pages[0].bounds.page;
        const int64_t dx = int64_t(first.left) - before.left;
        const int64_t dy = int64_t(first.top) - before.top;
        const int width = client.right - client.left, height = client.bottom - client.top;
        if ((dx != 0 && dy != 0) || dx <= -width || dx >= width || dy <= -height || dy >= height)
            return false;
        for (size_t i = 0; i < count; ++i) {
            const auto& a = pages[i];
            const auto& b = old.pages[i];
            const auto& r = a.bounds.page;
            const auto& s = b.bounds.page;
            if (a.index != b.index || !a.ticket || a.ticket != b.ticket ||
                r.left != s.left + dx || r.right != s.right + dx ||
                r.top != s.top + dy || r.bottom != s.bottom + dy) return false;
        }
        const int x = static_cast<int>(dx), y = static_cast<int>(dy);
        const int left = client.left + (x > 0 ? x : 0);
        const int top = client.top + (y > 0 ? y : 0);
        if (!BitBlt(dest, left, top, width - std::abs(x), height - std::abs(y),
                    source, left - x, top - y, SRCCOPY)) return false;
        exposed = client;
        if (x > 0) exposed.right = left;
        else if (x < 0) exposed.left = client.right + x;
        else if (y > 0) exposed.bottom = top;
        else exposed.top = client.bottom + y;
        return true;
    }
};
} // namespace pdf_page_paint
