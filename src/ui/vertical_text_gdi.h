#pragma once
#include "core/vertical_text.h"
#include <windows.h>
#include <string>

namespace vertical_text {
inline wchar_t Presentation(wchar_t ch) {
    switch (ch) {
    case L'、': return 0xfe11; case L'。': return 0xfe12;
    case L'「': return 0xfe41; case L'」': return 0xfe42;
    case L'『': return 0xfe43; case L'』': return 0xfe44;
    case L'（': case L'(': return 0xfe35; case L'）': case L')': return 0xfe36;
    case L'ー': case L'—': return 0xfe31;
    default: return ch;
    }
}
// rowPitch runs down a column; columnPitch is the distance between columns
// (wider than a row on the manuscript-paper grid, the same otherwise).
inline RECT Cell(const RECT& inner, int rowPitch, int columnPitch, Position p) {
    const int right = inner.right - p.column * columnPitch;
    return {right - columnPitch, inner.top + p.row * rowPitch, right, inner.top + (p.row + 1) * rowPitch};
}
inline RECT Cell(const RECT& inner, int pitch, Position p) { return Cell(inner, pitch, pitch, p); }
// Full-width characters take the font's vertical alternates (the OpenType vert feature GDI applies
// to "@" faces): punctuation sits at the upper right, brackets, the prolonged sound mark, wave dash
// and ellipsis turn, and small kana shift toward the upper right. Half-width Latin, digits and
// half-width katakana stay upright in their cell, as on manuscript paper.
inline bool UsesVerticalFace(std::wstring_view cluster) {
    const wchar_t ch = cluster.empty() ? 0 : cluster[0];
    return (ch >= 0x2010 && ch <= 0xd7ff) || (ch >= 0xf900 && ch <= 0xff60) ||
        (ch >= 0xffe0 && ch <= 0xffee);
}
// Creates the "@" twin of the selected font turned to run downward, or null when the face has no
// vertical twin (GDI would substitute an unrelated face).
inline HFONT CreateVerticalFace(HDC dc) {
    LOGFONTW description{};
    const auto current = static_cast<HFONT>(GetCurrentObject(dc, OBJ_FONT));
    if (!current || !GetObjectW(current, sizeof(description), &description) ||
        description.lfFaceName[0] == L'@' || description.lfFaceName[0] == 0) return nullptr;
    wchar_t face[LF_FACESIZE]{};
    face[0] = L'@';
    if (wcsncpy_s(face + 1, LF_FACESIZE - 1, description.lfFaceName, _TRUNCATE) != 0) return nullptr;
    wcsncpy_s(description.lfFaceName, face, _TRUNCATE);
    description.lfEscapement = description.lfOrientation = 2700;
    HFONT vertical = CreateFontIndirectW(&description);
    if (!vertical) return nullptr;
    const auto previous = SelectObject(dc, vertical);
    wchar_t selected[LF_FACESIZE]{};
    const bool matched = previous && GetTextFaceW(dc, LF_FACESIZE, selected) > 0 && selected[0] == L'@';
    if (previous) SelectObject(dc, previous);
    if (!matched) { DeleteObject(vertical); return nullptr; }
    return vertical;
}
// Uses the caller's selected font/color and preserves its clipping state.
inline void Draw(HDC dc, const RECT& inner, std::wstring_view text, int pitch, int columnPitch = 0) {
    pitch = std::max(1, pitch);
    columnPitch = columnPitch > 0 ? columnPitch : pitch;
    const int capacity = std::max(1, static_cast<int>((inner.bottom - inner.top) / pitch));
    auto layout = Build(text, capacity);
    // A box sized before the hanging cell was reserved may be a column short for
    // the current breaks; fill every cell instead so none of its text is clipped.
    const int columnsFit = std::max(1, static_cast<int>((inner.right - inner.left + 1) / columnPitch));
    if (static_cast<int>(layout.columns.size()) > columnsFit) layout = Build(text, capacity, false);
    const int saved = SaveDC(dc);
    if (!saved) return;
    IntersectClipRect(dc, inner.left, inner.top, inner.right, inner.bottom);
    const HGDIOBJ upright = GetCurrentObject(dc, OBJ_FONT);
    const HFONT vertical = CreateVerticalFace(dc);
    TEXTMETRICW verticalMetrics{};
    if (vertical) {
        SelectObject(dc, vertical);
        GetTextMetricsW(dc, &verticalMetrics);
        SelectObject(dc, upright);
    }
    bool verticalSelected = false;
    TEXTMETRICW uprightMetrics{};
    GetTextMetricsW(dc, &uprightMetrics);
    for (const auto& glyph : layout.glyphs) {
        const auto cell = Cell(inner, pitch, columnPitch, glyph.position);
        if (cell.right <= inner.left) break;
        std::wstring display(text.substr(glyph.start, glyph.length));
        const bool turn = vertical && UsesVerticalFace(display);
        if (turn != verticalSelected) {
            SelectObject(dc, turn ? static_cast<HGDIOBJ>(vertical) : upright);
            verticalSelected = turn;
        }
        if (!vertical && display.size() == 1) {
            const wchar_t alternate = Presentation(display[0]);
            WORD index = 0xffff;
            if (alternate != display[0] && GetGlyphIndicesW(dc, &alternate, 1, &index,
                    GGI_MARK_NONEXISTING_GLYPHS) != GDI_ERROR && index != 0xffff) display[0] = alternate;
        }
        SIZE size{};
        if (!GetTextExtentPoint32W(dc, display.data(), static_cast<int>(display.size()), &size)) continue;
        // A downward run's reference point is its upper right corner: centre the em box across the
        // column and the advance along it.
        if (turn)
            TextOutW(dc, cell.left + (columnPitch + verticalMetrics.tmHeight) / 2, cell.top + (pitch - size.cx) / 2,
                     display.data(), static_cast<int>(display.size()));
        else
            TextOutW(dc, cell.left + (columnPitch - size.cx) / 2, cell.top + (pitch - uprightMetrics.tmHeight) / 2,
                     display.data(), static_cast<int>(display.size()));
    }
    if (verticalSelected) SelectObject(dc, upright);
    RestoreDC(dc, saved);
    if (vertical) DeleteObject(vertical);
}
} // namespace vertical_text
