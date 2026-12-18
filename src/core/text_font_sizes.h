#pragma once

#include <array>

// Text box font sizes offered by the toolbar and the quick annotation menu,
// in tenths of a point, plus the range kept for the creation presets.
namespace text_font_sizes {
inline constexpr std::array<int, 13> kChoicesPt10 = {
    60, 70, 80, 90, 100, 120, 140, 160, 180, 200, 240, 280, 320};
// Matches the smallest Ctrl+Alt step and the annotation editor's lower bound.
inline constexpr double kMinPt = 4.0;
inline constexpr double kMaxPt = 96.0;
} // namespace text_font_sizes
