#include "text_search_marks.h"
#include <richole.h>
#include <tom.h>
#include <algorithm>
#include <vector>

namespace reader_next {
namespace {
// {8CC497C0-A1DF-11CE-8098-00AA0047BE5D}; defined here so no extra import library is needed.
constexpr GUID kIidTextDocument = {0x8CC497C0, 0xA1DF, 0x11CE, {0x80, 0x98, 0x00, 0xAA, 0x00, 0x47, 0xBE, 0x5D}};
// TOM GetPoint flags (tom.h enumerators, spelled out for older headers).
constexpr long kTomStart = 32, kTomEnd = 0, kTomClientCoord = 256, kTomAllowOffClient = 512;
constexpr int kMaxVisibleMarks = 2000;
constexpr COLORREF kMarkFill = RGB(255, 210, 0);
constexpr COLORREF kCurrentFill = RGB(255, 150, 0);
constexpr COLORREF kCurrentFrame = RGB(214, 90, 0);
// Same clear blue as the PDF text selection, whether or not the text has focus.
constexpr COLORREF kSelectionFill = RGB(0, 120, 215);

HWND g_documentOwner = nullptr;
ITextDocument* g_document = nullptr;

ITextDocument* Document(HWND edit) {
    if (g_documentOwner == edit && g_document) return g_document;
    ReleaseTextSearchMarks();
    IRichEditOle* ole = nullptr;
    if (!SendMessageW(edit, EM_GETOLEINTERFACE, 0, reinterpret_cast<LPARAM>(&ole)) || !ole) return nullptr;
    void* document = nullptr;
    const HRESULT hr = ole->QueryInterface(kIidTextDocument, &document);
    ole->Release();
    if (FAILED(hr) || !document) return nullptr;
    g_document = static_cast<ITextDocument*>(document);
    g_documentOwner = edit;
    return g_document;
}

// Client-coordinate boxes of one range, one per displayed line it spans.
std::vector<RECT> HitRects(HWND edit, CHARRANGE hit, LONG maxLines = 16) {
    std::vector<RECT> rects;
    ITextDocument* document = Document(edit);
    if (!document || hit.cpMax <= hit.cpMin) return rects;
    const LONG firstLine = static_cast<LONG>(SendMessageW(edit, EM_EXLINEFROMCHAR, 0, hit.cpMin));
    const LONG lastLine = static_cast<LONG>(SendMessageW(edit, EM_EXLINEFROMCHAR, 0, hit.cpMax - 1));
    for (LONG line = firstLine; line <= lastLine && line - firstLine < maxLines; ++line) {
        const LONG lineStart = static_cast<LONG>(SendMessageW(edit, EM_LINEINDEX, line, 0));
        const LONG nextStart = static_cast<LONG>(SendMessageW(edit, EM_LINEINDEX, line + 1, 0));
        const LONG a = std::max(hit.cpMin, lineStart);
        const LONG b = nextStart > lineStart ? std::min(hit.cpMax, nextStart) : hit.cpMax;
        if (b <= a) continue;
        // A range running into the next line ends at that line's start, so measure
        // up to the line's last character and add a short tail for the break itself.
        const bool throughBreak = nextStart > lineStart && b == nextStart;
        const LONG measuredEnd = throughBreak && b - 1 > a ? b - 1 : b;
        ITextRange* range = nullptr;
        if (FAILED(document->Range(a, measuredEnd, &range)) || !range) continue;
        long left = 0, top = 0, right = 0, bottom = 0;
        const long common = kTomClientCoord | kTomAllowOffClient;
        const bool start = range->GetPoint(kTomStart | TA_TOP | TA_LEFT | common, &left, &top) == S_OK;
        const bool end = range->GetPoint(kTomEnd | TA_BOTTOM | TA_LEFT | common, &right, &bottom) == S_OK;
        range->Release();
        if (!start || !end) continue;
        if (bottom <= top) bottom = top + 16;
        if (throughBreak && right > left) right += std::max<long>(4, (bottom - top) / 3);
        // A match cut by a soft wrap ends at the next line's start; keep a visible width.
        if (right <= left) right = left + std::max<long>(6, (bottom - top) / 2);
        rects.push_back({left, top, right, bottom});
    }
    return rects;
}

void FillAlpha(HDC dc, const RECT& rect, COLORREF color, BYTE alpha) {
    if (rect.right <= rect.left || rect.bottom <= rect.top) return;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = 1;
    info.bmiHeader.biHeight = 1;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP pixel = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!pixel || !bits) { if (pixel) DeleteObject(pixel); return; }
    *static_cast<DWORD*>(bits) = (static_cast<DWORD>(GetRValue(color)) << 16) |
                                 (static_cast<DWORD>(GetGValue(color)) << 8) | GetBValue(color);
    HDC memory = CreateCompatibleDC(dc);
    if (memory) {
        HGDIOBJ old = SelectObject(memory, pixel);
        const BLENDFUNCTION blend{AC_SRC_OVER, 0, alpha, 0};
        AlphaBlend(dc, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, memory, 0, 0, 1, 1, blend);
        SelectObject(memory, old);
        DeleteDC(memory);
    }
    DeleteObject(pixel);
}

RECT Clipped(RECT rect, const RECT& view) {
    RECT out{};
    IntersectRect(&out, &rect, &view);
    return out;
}
}

void ReleaseTextSearchMarks() {
    if (g_document) g_document->Release();
    g_document = nullptr;
    g_documentOwner = nullptr;
}

bool IsTextSearchHit(HWND edit, const std::wstring& query, CHARRANGE hit) {
    if (!edit || query.empty() || hit.cpMin < 0 || hit.cpMax <= hit.cpMin) return false;
    FINDTEXTEXW find{};
    find.lpstrText = const_cast<wchar_t*>(query.c_str());
    find.chrg = hit;
    return SendMessageW(edit, EM_FINDTEXTEXW, FR_DOWN, reinterpret_cast<LPARAM>(&find)) == hit.cpMin &&
           find.chrgText.cpMax == hit.cpMax;
}

void PaintTextSearchMarks(HWND edit, HRGN clip, const std::wstring& query, CHARRANGE current) {
    if (!edit || query.empty() || !IsWindowVisible(edit)) return;
    RECT client{}, view{};
    GetClientRect(edit, &client);
    SendMessageW(edit, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&view));
    if (IsRectEmpty(&view)) view = client;
    // Search only the displayed lines; a huge document costs no more than a page.
    const LONG firstLine = static_cast<LONG>(SendMessageW(edit, EM_GETFIRSTVISIBLELINE, 0, 0));
    POINTL corner{client.right, client.bottom};
    const LONG lastChar = static_cast<LONG>(SendMessageW(edit, EM_CHARFROMPOS, 0, reinterpret_cast<LPARAM>(&corner)));
    const LONG lastLine = static_cast<LONG>(SendMessageW(edit, EM_EXLINEFROMCHAR, 0, std::max<LONG>(0, lastChar)));
    const LONG from = std::max<LONG>(0, static_cast<LONG>(SendMessageW(edit, EM_LINEINDEX, firstLine, 0)) -
                                           static_cast<LONG>(query.size()));
    LONG to = static_cast<LONG>(SendMessageW(edit, EM_LINEINDEX, lastLine + 1, 0));
    if (to < 0) to = -1;
    else to += static_cast<LONG>(query.size());

    HDC dc = GetDC(edit);
    if (!dc) return;
    const int saved = SaveDC(dc);
    if (clip) ExtSelectClipRgn(dc, clip, RGN_COPY);
    bool currentShown = false;
    RECT currentBox{};
    FINDTEXTEXW find{};
    find.lpstrText = const_cast<wchar_t*>(query.c_str());
    find.chrg = {from, to};
    for (int count = 0; count < kMaxVisibleMarks; ++count) {
        if (SendMessageW(edit, EM_FINDTEXTEXW, FR_DOWN, reinterpret_cast<LPARAM>(&find)) < 0) break;
        const CHARRANGE hit = find.chrgText;
        if (hit.cpMax <= find.chrg.cpMin) break;
        const bool isCurrent = hit.cpMin == current.cpMin && hit.cpMax == current.cpMax;
        for (RECT box : HitRects(edit, hit)) {
            if (isCurrent) {
                InflateRect(&box, 2, 1);
                if (!currentShown) currentBox = box; else UnionRect(&currentBox, &currentBox, &box);
                FillAlpha(dc, Clipped(box, view), kCurrentFill, 120);
                currentShown = true;
            } else {
                FillAlpha(dc, Clipped(box, view), kMarkFill, 105);
            }
        }
        find.chrg.cpMin = hit.cpMax;
        if (to >= 0 && find.chrg.cpMin >= to) break;
    }
    if (currentShown) {
        // Frame plus an arrow in the left margin: visible even on a full page of matches.
        HPEN pen = CreatePen(PS_SOLID, 2, kCurrentFrame);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        HRGN frameClip = CreateRectRgnIndirect(&view);
        if (frameClip) {
            ExtSelectClipRgn(dc, frameClip, clip ? RGN_AND : RGN_COPY);
            DeleteObject(frameClip);
        }
        Rectangle(dc, currentBox.left - 1, currentBox.top - 1, currentBox.right + 1, currentBox.bottom + 1);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
        const int middle = (currentBox.top + currentBox.bottom) / 2;
        if (middle >= view.top && middle < view.bottom) {
            if (clip) ExtSelectClipRgn(dc, clip, RGN_COPY); else SelectClipRgn(dc, nullptr);
            const int tip = std::max<int>(client.left + 14, view.left - 4);
            const POINT arrow[3] = {{tip - 12, middle - 7}, {tip, middle}, {tip - 12, middle + 7}};
            HBRUSH fill = CreateSolidBrush(kCurrentFrame);
            HGDIOBJ previousBrush = SelectObject(dc, fill);
            HGDIOBJ previousPen = SelectObject(dc, GetStockObject(NULL_PEN));
            Polygon(dc, arrow, 3);
            SelectObject(dc, previousPen);
            SelectObject(dc, previousBrush);
            DeleteObject(fill);
        }
    }
    RestoreDC(dc, saved);
    ReleaseDC(edit, dc);
}

void PaintTextSelection(HWND edit, HRGN clip) {
    if (!edit || !IsWindowVisible(edit)) return;
    CHARRANGE selected{};
    SendMessageW(edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selected));
    if (selected.cpMax <= selected.cpMin) return;
    RECT client{}, view{};
    GetClientRect(edit, &client);
    SendMessageW(edit, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&view));
    if (IsRectEmpty(&view)) view = client;
    // Only the displayed lines are measured, however long the selection is.
    const LONG firstLine = static_cast<LONG>(SendMessageW(edit, EM_GETFIRSTVISIBLELINE, 0, 0));
    POINTL corner{client.right, client.bottom};
    const LONG lastChar = static_cast<LONG>(SendMessageW(edit, EM_CHARFROMPOS, 0, reinterpret_cast<LPARAM>(&corner)));
    const LONG lastLine = static_cast<LONG>(SendMessageW(edit, EM_EXLINEFROMCHAR, 0, std::max<LONG>(0, lastChar)));
    const LONG from = static_cast<LONG>(SendMessageW(edit, EM_LINEINDEX, firstLine, 0));
    LONG to = static_cast<LONG>(SendMessageW(edit, EM_LINEINDEX, lastLine + 1, 0));
    if (to < 0) to = static_cast<LONG>(SendMessageW(edit, WM_GETTEXTLENGTH, 0, 0)) + 1;
    const CHARRANGE visible{std::max(selected.cpMin, from), std::min(selected.cpMax, to)};
    if (visible.cpMax <= visible.cpMin) return;
    HDC dc = GetDC(edit);
    if (!dc) return;
    const int saved = SaveDC(dc);
    if (clip) ExtSelectClipRgn(dc, clip, RGN_COPY);
    for (const RECT& box : HitRects(edit, visible, lastLine - firstLine + 2))
        FillAlpha(dc, Clipped(box, view), kSelectionFill, 80);
    RestoreDC(dc, saved);
    ReleaseDC(edit, dc);
}

void PositionTextSearchHit(HWND edit, CHARRANGE hit, bool wrapped, POINT before) {
    const auto rects = HitRects(edit, hit);
    if (rects.empty()) return;
    RECT box = rects.front();
    for (const auto& rect : rects) UnionRect(&box, &box, &rect);
    RECT view{};
    SendMessageW(edit, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&view));
    const LONG width = view.right - view.left, height = view.bottom - view.top;
    if (width <= 0 || height <= 0) return;
    POINT scroll{};
    SendMessageW(edit, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
    // Judge against the view the reader had before RichEdit's own minimal scroll:
    // stay put while the match was already comfortably visible there.
    const LONG topBefore = box.top + scroll.y - before.y, bottomBefore = box.bottom + scroll.y - before.y;
    POINT target = before;
    if (topBefore < view.top + height / 8 || bottomBefore > view.top + height * 7 / 8)
        target.y = scroll.y + box.top - (view.top + height / 3);
    if (wrapped) target.x = scroll.x;
    else {
        const LONG margin = std::min<LONG>(48, width / 10);
        const LONG leftBefore = box.left + scroll.x - before.x, rightBefore = box.right + scroll.x - before.x;
        const LONG fromLineStart = box.right + scroll.x - view.left;
        if (fromLineStart <= width - margin) target.x = 0; // whole match visible from the line start
        else if (leftBefore < view.left + margin || rightBefore > view.right - margin)
            target.x = scroll.x + box.left - (view.left + width * 3 / 10);
    }
    target.x = std::max<LONG>(0, target.x);
    target.y = std::max<LONG>(0, target.y);
    if (target.x != scroll.x || target.y != scroll.y)
        SendMessageW(edit, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&target));
}
}
