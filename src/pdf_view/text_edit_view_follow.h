#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>

namespace pdf_text_edit {

struct AxisSpan {
    long start;
    long end;
};

// Positive deltas move the document toward the start of the viewport.
[[nodiscard]] inline long RevealAxisDelta(AxisSpan viewport, AxisSpan box,
                                          std::optional<AxisSpan> caret, bool revealBox) {
    const long extent = viewport.end - viewport.start;
    if (extent <= 0) return 0;
    const bool useBox = (revealBox || !caret) && box.end - box.start <= extent;
    if (!useBox && !caret) return 0;
    const AxisSpan target = useBox ? box : *caret;
    const long spare = extent - (target.end - target.start);
    // A very large caret can itself span the viewport at high zoom. If it
    // already covers both edges, neither edge needs to move.
    if (spare < 0) {
        if (target.start > viewport.start) return target.start - viewport.start;
        if (target.end < viewport.end) return target.end - viewport.end;
        return 0;
    }
    constexpr long kCaretEdgePx = 4;
    constexpr long kRevealMarginPx = 24;
    const long margin = std::min(kRevealMarginPx, spare / 2);
    const long edge = useBox ? margin : std::min(kCaretEdgePx, margin);
    if (target.start < viewport.start + edge) return target.start - (viewport.start + margin);
    if (target.end > viewport.end - edge) return target.end - (viewport.end - margin);
    return 0;
}

// UI-thread owned. Keeps the edit alive while a viewing gesture temporarily
// owns the viewport. No timer, document mutation or deferred focus change.
class ViewFollow {
public:
    void Reset() noexcept { *this = {}; }
    void Input(std::uint64_t now) noexcept {
        lastInput_ = now;
        active_ = true;
        suspended_ = false;
        pdfZoomLatched_ = false;
    }
    void Suspend() noexcept { suspended_ = true; }
    // Once Ctrl+Plus/Minus has zoomed the PDF, later presses keep zooming it
    // even if the edit box comes fully into view; resumed input releases it.
    void LatchPdfZoom() noexcept { pdfZoomLatched_ = true; }
    [[nodiscard]] bool PdfZoomLatched() const noexcept { return pdfZoomLatched_; }
    [[nodiscard]] bool Following(std::uint64_t now) const noexcept {
        return active_ && !suspended_ && now - lastInput_ < 10000;
    }
private:
    std::uint64_t lastInput_ = 0;
    bool active_ = false;
    bool suspended_ = false;
    bool pdfZoomLatched_ = false;
};

} // namespace pdf_text_edit
