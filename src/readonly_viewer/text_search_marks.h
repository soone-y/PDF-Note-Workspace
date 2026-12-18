#pragma once
#include <windows.h>
#include <richedit.h>
#include <string>

namespace reader_next {
// Display-only search marks over the reader's RichEdit. Nothing here changes
// the document, its formatting, the selection or any file; marks are painted
// after RichEdit paints and are recomputed from the live text every time.
//
// True when `hit` still covers a match of `query` (stale ranges are ignored).
[[nodiscard]] bool IsTextSearchHit(HWND edit, const std::wstring& query, CHARRANGE hit);
// Paints a light fill over visible matches and a strong frame plus a margin
// arrow on `current`. `clip` is the region RichEdit just painted (may be null).
void PaintTextSearchMarks(HWND edit, HRGN clip, const std::wstring& query, CHARRANGE current);
// Tints the selection in a clear blue over what RichEdit painted, so it stays
// easy to see even when focus is in the search field (display only).
void PaintTextSelection(HWND edit, HRGN clip);
// Call after selecting `hit` and EM_SCROLLCARET; `before` is EM_GETSCROLLPOS
// from before the selection. Keeps that view while the match was comfortably
// visible in it; otherwise puts the match about a third down. In unwrapped
// views the line start stays visible when the match fits there, else the
// match is brought in near the left third instead of hugging the edge.
void PositionTextSearchHit(HWND edit, CHARRANGE hit, bool wrapped, POINT before);
// Releases the cached text-object-model interface for the editor.
void ReleaseTextSearchMarks();
}
