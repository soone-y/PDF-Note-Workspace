#include "core/text_selection_geometry.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace text_selection;
int checks = 0;
void Check(bool value, const char* message) { ++checks; if (!value) throw std::runtime_error(message); }
bool Near(double a, double b) { return std::abs(a - b) < 1e-4; }

CharBox Box(float left, float bottom, float right, float top, uint32_t run, Axis axis) {
    CharBox b; b.left = left; b.bottom = bottom; b.right = right; b.top = top; b.run = run; b.axis = axis;
    return b;
}
std::vector<Span> Marker(const std::vector<CharBox>& boxes, bool underline = false) {
    return Build(boxes, [](size_t, const CharBox&) { return true; }, 1.0, underline, true, 600, 800);
}
std::vector<Span> Selection(const std::vector<CharBox>& boxes) {
    return Build(boxes, [](size_t, const CharBox&) { return true; }, 0.0, false, false, 600, 800);
}
}

int main() {
    try {
        // A horizontal run, then characters without direction evidence right beside it.
        const std::vector<CharBox> line{
            Box(100, 500, 110, 512, 1, Axis::Horizontal), Box(110, 500, 120, 512, 1, Axis::Horizontal),
            Box(123, 500, 133, 512, 0, Axis::Unknown), Box(133, 500, 143, 512, 0, Axis::Unknown)};
        Check(Selection(line).size() == 3, "selection display keeps the classifier's spans");
        auto bands = Marker(line);
        Check(bands.size() == 1, "one marker gesture gives one band per line");
        Check(Near(bands[0].left, 98) && Near(bands[0].right, 145), "the joined band keeps the end padding");
        Check(Near(bands[0].top, 513) && Near(bands[0].bottom, 499), "the joined band keeps the line padding");
        Check(bands[0].axis == Axis::Horizontal, "the joined band takes the known direction");

        // A new text run right beside the previous one on the same line.
        const std::vector<CharBox> runs{
            Box(100, 500, 110, 512, 1, Axis::Horizontal), Box(110, 500, 120, 512, 1, Axis::Horizontal),
            Box(126, 500, 136, 512, 2, Axis::Horizontal), Box(136, 500, 146, 512, 2, Axis::Horizontal)};
        Check(Marker(runs).size() == 1, "two runs within one glyph thickness are one band");
        const std::vector<CharBox> farRuns{
            Box(100, 500, 110, 512, 1, Axis::Horizontal), Box(110, 500, 120, 512, 1, Axis::Horizontal),
            Box(145, 500, 155, 512, 2, Axis::Horizontal), Box(155, 500, 165, 512, 2, Axis::Horizontal)};
        Check(Marker(farRuns).size() == 2, "runs farther apart than 1.5 glyph thicknesses stay apart (columns)");
        const std::vector<CharBox> wideRuns{
            Box(100, 500, 110, 512, 1, Axis::Horizontal), Box(110, 500, 120, 512, 1, Axis::Horizontal),
            Box(136, 500, 146, 512, 2, Axis::Horizontal)};
        Check(Marker(wideRuns).size() == 1, "a wider break on the same line still joins (generous on purpose)");

        // Different lines, ruby and different directions are not joined.
        const std::vector<CharBox> twoLines{
            Box(100, 500, 110, 512, 1, Axis::Horizontal), Box(110, 500, 120, 512, 1, Axis::Horizontal),
            Box(100, 486, 110, 498, 2, Axis::Horizontal), Box(110, 486, 120, 498, 2, Axis::Horizontal)};
        Check(Marker(twoLines).size() == 2, "the next line stays a separate band");
        const std::vector<CharBox> ruby{
            Box(100, 500, 110, 512, 1, Axis::Horizontal), Box(110, 500, 120, 512, 1, Axis::Horizontal),
            Box(103, 514, 109, 519, 0, Axis::Unknown), Box(109, 514, 115, 519, 0, Axis::Unknown)};
        Check(Marker(ruby).size() == 2, "ruby over the text stays a separate band");

        // Superscripts, subscripts and small marks beside the text join the band.
        // Glyph boxes are tight: "x" is short, the raised "2" barely overlaps it.
        const std::vector<CharBox> superscript{
            Box(100, 500, 106, 506, 1, Axis::Horizontal), Box(106.5f, 505, 110, 510, 0, Axis::Unknown)};
        auto sup = Marker(superscript);
        Check(sup.size() == 1 && Near(sup[0].top, 511) && Near(sup[0].bottom, 499),
              "a superscript beside the text is inside the band");
        const std::vector<CharBox> subscript{
            Box(100, 500, 108, 509, 1, Axis::Horizontal), Box(108, 500, 116, 509, 1, Axis::Horizontal),
            Box(116.5f, 497, 120, 502, 0, Axis::Unknown), Box(121, 500, 129, 509, 2, Axis::Horizontal)};
        auto sub = Marker(subscript);
        Check(sub.size() == 1 && Near(sub[0].bottom, 496) && Near(sub[0].right, 131),
              "a subscript and the text after it are one band (H2O)");
        const std::vector<CharBox> period{
            Box(100, 500, 110, 509, 1, Axis::Horizontal), Box(110.5f, 500, 112, 501.5f, 0, Axis::Unknown)};
        Check(Marker(period).size() == 1, "a small mark on the baseline joins");
        const std::vector<CharBox> farSuper{
            Box(100, 500, 106, 506, 1, Axis::Horizontal), Box(106, 520, 110, 525, 0, Axis::Unknown)};
        Check(Marker(farSuper).size() == 2, "a small glyph well above the line is not a superscript");
        const std::vector<CharBox> mixed{
            Box(100, 500, 112, 512, 1, Axis::Horizontal), Box(112, 500, 124, 512, 1, Axis::Horizontal),
            Box(125, 488, 137, 500, 2, Axis::Vertical), Box(125, 476, 137, 488, 2, Axis::Vertical)};
        Check(Marker(mixed).size() == 2, "horizontal and vertical text are never joined");

        // Vertical text: the column continues downward; the next column is apart.
        const std::vector<CharBox> column{
            Box(300, 500, 312, 512, 1, Axis::Vertical), Box(300, 488, 312, 500, 1, Axis::Vertical),
            Box(300, 474, 312, 486, 0, Axis::Unknown)};
        auto col = Marker(column);
        Check(col.size() == 1 && col[0].axis == Axis::Vertical, "a vertical column is one band");
        const std::vector<CharBox> twoColumns{
            Box(300, 500, 312, 512, 1, Axis::Vertical), Box(300, 488, 312, 500, 1, Axis::Vertical),
            Box(282, 500, 294, 512, 2, Axis::Vertical), Box(282, 488, 294, 500, 2, Axis::Vertical)};
        Check(Marker(twoColumns).size() == 2, "the neighbouring vertical column stays apart");

        // Underline uses the same joining before it becomes a thin line.
        auto under = Marker(line, true);
        Check(under.size() == 1 && under[0].top - under[0].bottom < 4, "an underline is one thin line per text line");

        // Hit testing still sees the classifier's spans.
        Check(Hit(line, 125, 506, 0.0) == 2, "hit testing is unchanged");
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << '\n';
        return 1;
    }
    std::cout << "text_selection_join_tests: " << checks << " checks passed\n";
    return 0;
}
