#pragma once

#include "core/text_grid.h"
#include "ui/quarter_turn_bitmap.h"
#include "ui/vertical_text_gdi.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

// The editor and reader supply immutable text and paper dimensions. This
// boundary creates one owned grayscale coverage DIB; it never reads application
// settings or changes annotation geometry. The caller owns the returned bitmap.
namespace annotation_text {
inline constexpr double kRasterDpi = 576.0;
inline constexpr int kPad = 24; // Main editor's 4 px at 96 DPI: full padding from 12 pt up.
inline constexpr int kMinPad = 8; // 1 pt: the smallest padding of very small text.
inline constexpr int kWrapEpsilon = 1;
inline constexpr int kGlyphOverhangPad = 2;

// Same manuscript-paper rule as vertical text: these marks stay at the line end.
[[nodiscard]] inline bool IsHangingPunctuation(wchar_t ch) {
    return vertical_text::HangsAtLineEnd(ch);
}

// Japanese breaks between any two characters, so it never backs up to a space.
[[nodiscard]] inline bool BreaksAnywhere(wchar_t ch) {
    return (ch >= 0x2e80 && ch <= 0x9fff) || (ch >= 0xf900 && ch <= 0xfaff) ||
        (ch >= 0xff00 && ch <= 0xffef) || (ch >= 0xd800 && ch <= 0xdfff);
}

[[nodiscard]] inline size_t MeasuredLineEnd(std::wstring_view text, const std::vector<int>& widths,
    size_t start, int width) {
    const int base = start ? widths[start - 1] : 0;
    size_t end = start;
    size_t lastSpace = start;
    for (size_t i = start; i < text.size(); ++i) {
        if (widths[i] - base > width + kWrapEpsilon) {
            // Keep punctuation on the line it immediately follows, even if an earlier space
            // would normally be preferred as a wrap point. Japanese breaks right here too;
            // only Latin words back up to the last space.
            const bool japanese = BreaksAnywhere(text[i]) || (i > start && BreaksAnywhere(text[i - 1]));
            if (!IsHangingPunctuation(text[i]) && !japanese && lastSpace > start) end = lastSpace;
            break;
        }
        end = i + 1;
        if (text[i] == L' ' || text[i] == L'\t') lastSpace = end;
    }
    end = std::max(start + 1, end);
    size_t next = end;
    while (next < text.size() && (text[next] == L' ' || text[next] == L'\t')) ++next;
    for (size_t hung = 0; hung < vertical_text::kMaxHangingMarks && next < text.size() &&
         IsHangingPunctuation(text[next]); ++hung) end = ++next;
    return end;
}

[[nodiscard]] inline int FittedLineWidth(std::wstring_view text, int width, int available) {
    return !text.empty() && IsHangingPunctuation(text.back()) ? std::min(width, std::max(1, available)) : width;
}

[[nodiscard]] inline int FontHeight(double pt) {
    if (!std::isfinite(pt) || pt<=0 || pt*kRasterDpi/72.0>100000) return 0;
    return std::max(1, static_cast<int>(std::lround(pt * kRasterDpi / 72.0)));
}

// Inner padding in raster px for a font height in raster px. Text from 12 pt up
// keeps kPad; smaller text gets a quarter of its height (at least kMinPad), so
// the frame stays tight around it. The editor, the reader and export all use
// this, so every surface places the text at the same position.
[[nodiscard]] inline int PadForFontHeight(int fontPx) {
    if (fontPx <= 0) return kPad;
    return std::clamp((fontPx + 2) / 4, kMinPad, kPad);
}

[[nodiscard]] inline int PadForFontPt(double pt) {
    return PadForFontHeight(FontHeight(pt));
}

[[nodiscard]] inline double PadPtForFontPt(double pt) {
    return PadForFontPt(pt) * 72.0 / kRasterDpi;
}

using text_grid::GridLinePitch; using text_grid::LinePitch;
using text_grid::RowPitch; using text_grid::GlyphTopInLine;
// Full-width characters take one grid square; a half-width space takes half.
[[nodiscard]] inline bool IsGridCell(wchar_t ch) {
    return (ch >= 0x1100 && ch <= 0x115f) || (ch >= 0x2e80 && ch <= 0x303e) ||
        (ch >= 0x3041 && ch <= 0x33ff) || (ch >= 0x3400 && ch <= 0x4dbf) ||
        (ch >= 0x4e00 && ch <= 0x9fff) || (ch >= 0xa000 && ch <= 0xa4cf) ||
        (ch >= 0xac00 && ch <= 0xd7a3) || (ch >= 0xd800 && ch <= 0xdbff) ||
        (ch >= 0xf900 && ch <= 0xfaff) || (ch >= 0xfe30 && ch <= 0xfe4f) ||
        (ch >= 0xff00 && ch <= 0xff60) || (ch >= 0xffe0 && ch <= 0xffe6);
}
// Turns cumulative natural advances into grid cells. With offsets, also gives
// how far each glyph sits inside its cell so that it is centred there.
inline void ApplyGrid(std::wstring_view text, std::vector<int>& cumulative, int em,
                      std::vector<int>* offsets = nullptr) {
    if (em <= 0 || cumulative.size() != text.size()) return;
    if (offsets) offsets->assign(text.size(), 0);
    int natural = 0, cells = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const int own = cumulative[i] - natural;
        natural = cumulative[i];
        const bool pair = text[i] >= 0xd800 && text[i] <= 0xdbff && i + 1 < text.size() &&
            text[i + 1] >= 0xdc00 && text[i + 1] <= 0xdfff;
        if (IsGridCell(text[i])) {
            const int width = pair ? own + (cumulative[i + 1] - cumulative[i]) : own;
            if (offsets) (*offsets)[i] = (em - width) / 2;
            cells += em;
            cumulative[i] = cells;
            if (pair) { natural = cumulative[i + 1]; cumulative[++i] = cells; }
        } else if (text[i] == L' ') {
            // Two half-width spaces fill one square, as on manuscript paper.
            cells += em / 2;
            cumulative[i] = cells;
        } else {
            cells += own;
            cumulative[i] = cells;
        }
    }
}

inline int IdeographicWidth(HDC dc) {
    SIZE size{}; const wchar_t sample = 0x4e00;
    if (GetTextExtentPoint32W(dc, &sample, 1, &size) && size.cx > 0) return size.cx;
    TEXTMETRICW metrics{};
    if (!GetTextMetricsW(dc, &metrics)) return 0;
    return metrics.tmMaxCharWidth > 0 ? metrics.tmMaxCharWidth : metrics.tmAveCharWidth;
}

inline void AdjustSpaces(std::wstring_view text, std::vector<int>& widths, int ideographic) {
    int extra = 0, previous = 0;
    for (size_t i=0; i<widths.size(); ++i) {
        const int original = widths[i];
        if (text[i] == 0x3000 && original-previous < ideographic) extra += ideographic-(original-previous);
        widths[i] = original+extra; previous = original;
    }
}

inline void DrawLine(HDC dc, int x, int y, std::wstring_view line, int ideographic, int available,
                     int gridEm = 0) {
    if (line.empty()) return;
    std::vector<int> advances(line.size()); SIZE size{};
    if (GetTextExtentExPointW(dc, line.data(), static_cast<int>(line.size()),
                             std::numeric_limits<int>::max(), nullptr, advances.data(), &size)) {
        std::vector<int> offsets;
        if (gridEm > 0) ApplyGrid(line, advances, gridEm, &offsets);
        else AdjustSpaces(line, advances, ideographic);
        const int naturalWidth = advances.back();
        const int fittedWidth = FittedLineWidth(line, naturalWidth, available);
        int saved = 0;
        if (fittedWidth < naturalWidth) {
            // If the right padding is exhausted, fit the entire line without changing its breaks.
            saved = SaveDC(dc);
            if (saved && SetGraphicsMode(dc, GM_ADVANCED)) {
                const FLOAT scale = static_cast<FLOAT>(fittedWidth) / naturalWidth;
                const XFORM transform{scale, 0, 0, 1, x * (1 - scale), 0};
                if (!SetWorldTransform(dc, &transform)) {
                    RestoreDC(dc, saved);
                    saved = 0;
                }
            }
        }
        // Each glyph starts at its cell plus its offset inside the cell (zero
        // without the grid); ExtTextOut takes the distances between those origins.
        std::vector<int> origins(advances.size());
        for (size_t i = 0; i < advances.size(); ++i)
            origins[i] = (i ? advances[i - 1] : 0) + (offsets.empty() ? 0 : offsets[i]);
        for (size_t i = 0; i < advances.size(); ++i)
            advances[i] = (i + 1 < origins.size() ? origins[i + 1] : advances.back()) - origins[i];
        ExtTextOutW(dc, x + origins.front(), y, 0, nullptr, line.data(), static_cast<UINT>(line.size()), advances.data());
        if (saved) RestoreDC(dc, saved);
    } else TextOutW(dc, x, y, line.data(), static_cast<int>(line.size()));
}

// Legacy sidecars can omit saved lines. Match the editor's measured wrapping,
// including its one-pixel tolerance and full-width space advances.
[[nodiscard]] inline std::wstring Wrap(HDC dc, const std::wstring& text, int width, int gridEm = 0) {
    std::wstring result;
    const int ideographic = IdeographicWidth(dc);
    size_t paragraph = 0;
    bool first = true;
    const auto append = [&](std::wstring_view line) {
        if (!first) result += L'\n';
        result.append(line); first = false;
    };
    while (paragraph <= text.size()) {
        const size_t newline = text.find(L'\n', paragraph);
        const size_t end = newline == std::wstring::npos ? text.size() : newline;
        const auto line = std::wstring_view(text).substr(paragraph, end-paragraph);
        if (line.empty()) append(line);
        else {
            std::vector<int> widths(line.size()); SIZE size{};
            if (!GetTextExtentExPointW(dc,line.data(),static_cast<int>(line.size()),
                    std::numeric_limits<int>::max(),nullptr,widths.data(),&size)) return text;
            if (gridEm > 0) ApplyGrid(line,widths,gridEm);
            else AdjustSpaces(line,widths,ideographic);
            size_t start=0;
            while (start<line.size()) {
                const size_t best = MeasuredLineEnd(line, widths, start, width);
                append(line.substr(start,best-start)); start=best;
                while (start<line.size() && (line[start]==L' ' || line[start]==L'\t')) ++start;
            }
        }
        if (newline==std::wstring::npos) break;
        paragraph=newline+1;
    }
    return result;
}

[[nodiscard]] inline HBITMAP BuildMask(HDC reference, double widthPt, double heightPt,
    int fontPx, const std::wstring& face, const std::wstring& text,
    int turns, bool vertical, bool savedLines, int* outputWidth, int* outputHeight, bool grid = false) {
    if (!reference || !outputWidth || !outputHeight || fontPx<=0 || fontPx>100000 ||
        !std::isfinite(widthPt) || !std::isfinite(heightPt) || widthPt<=0 || heightPt<=0) return nullptr;
    const double scaledW=widthPt*kRasterDpi/72.0, scaledH=heightPt*kRasterDpi/72.0;
    if (scaledW>16384 || scaledH>16384 || scaledW*scaledH>64'000'000) return nullptr;
    int width=std::max(1,static_cast<int>(std::lround(scaledW)));
    int height=std::max(1,static_cast<int>(std::lround(scaledH)));
    BITMAPINFO info{}; info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=width; info.bmiHeader.biHeight=-height;
    info.bmiHeader.biPlanes=1; info.bmiHeader.biBitCount=32; info.bmiHeader.biCompression=BI_RGB;
    void* bits=nullptr;
    HBITMAP bitmap=CreateDIBSection(reference,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if (!bitmap || !bits) { if (bitmap) DeleteObject(bitmap); return nullptr; }
    HDC dc=CreateCompatibleDC(reference);
    if (!dc) { DeleteObject(bitmap); return nullptr; }
    const auto oldBitmap=SelectObject(dc,bitmap);
    std::fill_n(static_cast<DWORD*>(bits),static_cast<size_t>(width)*height,0);
    LOGFONTW description{}; description.lfHeight=-fontPx;
    description.lfQuality=ANTIALIASED_QUALITY; description.lfCharSet=DEFAULT_CHARSET;
    wcsncpy_s(description.lfFaceName,face.c_str(),LF_FACESIZE-1);
    HFONT font=CreateFontIndirectW(&description);
    if (!font) { SelectObject(dc,oldBitmap); DeleteDC(dc); DeleteObject(bitmap); return nullptr; }
    const auto oldFont=SelectObject(dc,font);
    SetBkMode(dc,TRANSPARENT); SetTextColor(dc,RGB(255,255,255));
    TEXTMETRICW metrics{}; GetTextMetricsW(dc,&metrics);
    const int lineHeight=std::max(1,static_cast<int>(metrics.tmHeight));
    const int gridEm=grid ? fontPx : 0;
    const int linePitch=LinePitch(lineHeight,gridEm);
    const int pad=PadForFontHeight(fontPx);
    try {
    const auto renderText=vertical || savedLines ? text : Wrap(dc,text,std::max(1,width-pad*2),gridEm);
    if (vertical) {
        vertical_text::Draw(dc,RECT{pad,pad,width-pad,height-pad},renderText,
                            RowPitch(lineHeight,gridEm),linePitch);
    } else {
        const int ideographic=IdeographicWidth(dc);
        size_t start=0; int y=pad;
        while (start<=renderText.size() && y<height-pad) {
            const size_t newline=renderText.find(L'\n',start);
            const size_t end=newline==std::wstring::npos ? renderText.size() : newline;
            DrawLine(dc,pad,y+GlyphTopInLine(lineHeight,gridEm),
                     std::wstring_view(renderText).substr(start,end-start),ideographic,
                     width-pad-kGlyphOverhangPad,gridEm);
            y+=linePitch;
            if (newline==std::wstring::npos) break;
            start=newline+1;
        }
    }
    } catch (...) {
        SelectObject(dc,oldFont); DeleteObject(font); SelectObject(dc,oldBitmap); DeleteDC(dc); DeleteObject(bitmap);
        return nullptr;
    }
    SelectObject(dc,oldFont); DeleteObject(font); SelectObject(dc,oldBitmap); DeleteDC(dc);
    GdiFlush();
    auto* pixels=static_cast<DWORD*>(bits);
    for (size_t i=0;i<static_cast<size_t>(width)*height;++i) {
        const DWORD value=pixels[i];
        const DWORD coverage=std::max(static_cast<BYTE>(value),std::max(static_cast<BYTE>(value>>8),static_cast<BYTE>(value>>16)));
        pixels[i]=coverage*0x010101u;
    }
    if (page_rotation::Normalize(turns)) {
        HBITMAP rotated=ui::RotateTopDownDibQuarterTurns(reference,bitmap,turns,&width,&height);
        DeleteObject(bitmap); bitmap=rotated;
        if (!bitmap) return nullptr;
    }
    *outputWidth=width; *outputHeight=height;
    return bitmap;
}

[[nodiscard]] inline bool BlendMask(HDC target, const RECT& bounds, HDC source,
    int sourceWidth, int sourceHeight, COLORREF color, BYTE boost) noexcept {
    RECT clip{}, visible{};
    const int clipType = GetClipBox(target, &clip);
    if (clipType == ERROR) return false;
    if (clipType == NULLREGION || !IntersectRect(&visible, &clip, &bounds)) return true;
    const int width = visible.right - visible.left;
    const int height = visible.bottom - visible.top;
    const size_t pixelCount = static_cast<size_t>(width) * height;
    if (pixelCount > 64'000'000) return false;

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(target, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) { if (bitmap) DeleteObject(bitmap); return false; }
    HDC memory = CreateCompatibleDC(target);
    if (!memory) { DeleteObject(bitmap); return false; }
    const auto previous = SelectObject(memory, bitmap);
    if (!previous) { DeleteDC(memory); DeleteObject(bitmap); return false; }

    // AlphaBlend forces COLORONCOLOR when resizing. Filter grayscale coverage
    // first, then tint it and blend at 1:1 so narrow strokes keep their coverage.
    SetStretchBltMode(memory, HALFTONE);
    SetBrushOrgEx(memory, 0, 0, nullptr);
    bool painted = StretchBlt(memory, bounds.left - visible.left, bounds.top - visible.top,
        bounds.right - bounds.left, bounds.bottom - bounds.top,
        source, 0, 0, sourceWidth, sourceHeight, SRCCOPY) != 0;
    if (painted) {
        GdiFlush();
        auto* pixels = static_cast<DWORD*>(bits);
        for (size_t i = 0; i < pixelCount; ++i) {
            const DWORD alpha = pixels[i] & 0xFFu;
            pixels[i] = (alpha << 24) |
                (((GetRValue(color) * alpha + 127) / 255) << 16) |
                (((GetGValue(color) * alpha + 127) / 255) << 8) |
                ((GetBValue(color) * alpha + 127) / 255);
        }
        painted = AlphaBlend(target, visible.left, visible.top, width, height,
            memory, 0, 0, width, height, {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA}) != 0;
        if (painted && boost) {
            AlphaBlend(target, visible.left, visible.top, width, height,
                memory, 0, 0, width, height, {AC_SRC_OVER, 0, boost, AC_SRC_ALPHA});
        }
    }
    SelectObject(memory, previous);
    DeleteDC(memory);
    DeleteObject(bitmap);
    return painted;
}
} // namespace annotation_text
