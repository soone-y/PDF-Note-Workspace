#pragma once
#include <algorithm>
#include <cmath>

// Manuscript-paper grid for TextBoxes. Every full-width character takes one
// square of the font size; lines (or vertical columns) are kLinePitchRatio
// font sizes apart whatever the font's own line height. gridEm is the font
// size in pixels, or zero for the font's own spacing.
namespace text_grid {
inline constexpr double kLinePitchRatio = 1.5;
[[nodiscard]] inline int GridLinePitch(int gridEm) {
    return std::max(1, static_cast<int>(std::lround(gridEm * kLinePitchRatio)));
}
// Distance between lines (horizontal) or columns (vertical).
[[nodiscard]] inline int LinePitch(int lineHeight, int gridEm) {
    return gridEm > 0 ? GridLinePitch(gridEm) : std::max(1, lineHeight);
}
// Distance between the rows of a vertical column.
[[nodiscard]] inline int RowPitch(int lineHeight, int gridEm) {
    return gridEm > 0 ? gridEm : std::max(1, lineHeight);
}
// How far a horizontal line's glyphs sit below the top of its line, centring them.
[[nodiscard]] inline int GlyphTopInLine(int lineHeight, int gridEm) {
    return gridEm > 0 ? (GridLinePitch(gridEm) - lineHeight) / 2 : 0;
}
} // namespace text_grid
