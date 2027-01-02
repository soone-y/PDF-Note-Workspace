#include "note/note_link_markup.h"
#include "note/note_markdown_escape.h"
#include "note/note_parser.h"
#include "note/note_clro_markdown.h"

#include <algorithm>
#include <cwctype>
#include <utility>

namespace note {
namespace {

static bool IsHighSurrogateW(wchar_t ch) {
    return (ch >= 0xD800 && ch <= 0xDBFF);
}

static bool IsLowSurrogateW(wchar_t ch) {
    return (ch >= 0xDC00 && ch <= 0xDFFF);
}

static bool IsSafeLinkIdForMarkupAttr(const std::wstring& linkId) {
    if (linkId.empty()) return false;
    for (wchar_t ch : linkId) {
        if (!ch || iswspace(ch) || ClroMarkdownCharacter(ch) != ch) return false;
        if (ch == L',' || ch == L'<' || ch == L'>' || ch == L'\"' || ch == L'\'' || ch == L'=') return false;
    }
    return true;
}

size_t NormalizeInsertPosForEditControlText(const std::wstring& text, size_t pos) {
    pos = std::min(pos, text.size());
    // Keep CRLF together.
    if (pos > 0 && pos < text.size() && text[pos - 1] == L'\r' && text[pos] == L'\n') {
        pos -= 1;
    }
    // Avoid splitting surrogate pairs (defensive: edit controls should not place caret here, but we normalize anyway).
    if (pos > 0 && pos < text.size() && IsHighSurrogateW(text[pos - 1]) && IsLowSurrogateW(text[pos])) {
        pos = std::min(text.size(), pos + 1);
    }
    return pos;
}

bool IsLinkTokenBoundaryForInsert(wchar_t ch) {
    return iswspace(ch) || ch == L',' || ch == L';' || ch == L'(' || ch == L')' ||
           ch == L'[' || ch == L']' || ch == L'<' || ch == L'>';
}

// A new </l> alias can change which frame a later closing tag pops.
// Check the whole scope only for raw tag edits, before touching RichEdit.
bool PreservesStyleRanges(const std::wstring& text, const NoteMetadata& metadata,
                          const PendingLinkEdit& edit, const std::wstring& id) {
    const auto original = ParseNoteDocument(MakeNoteTextModel(metadata, text));
    if (NoteDocumentHasFatalParseFailure(original)) return false;
    auto updated = text;
    updated.insert(edit.position, edit.attribute);
    const auto candidate = ParseNoteDocument(MakeNoteTextModel(metadata, std::move(updated)));
    if (NoteDocumentHasFatalParseFailure(candidate) ||
        candidate.style_spans.size() != original.style_spans.size() + 1) return false;

    const auto shifted = [&](size_t p) { return p > edit.position ? p + edit.attribute.size() : p; };
    auto old = original.style_spans.begin();
    const StyleSpan* added = nullptr;
    for (const auto& span : candidate.style_spans) {
        if (!added && span.kind == StyleKind::LinkId && span.value == id &&
            span.span.start.value == edit.anchor) {
            added = &span;
            continue;
        }
        if (old == original.style_spans.end() || old->kind != span.kind || old->value != span.value ||
            shifted(old->span.start.value) != span.span.start.value ||
            shifted(old->span.end.value) != span.span.end.value) return false;
        ++old;
    }
    // Reject literals (code/math) and empty tags with no styled body.
    return added && std::any_of(original.style_spans.begin(), original.style_spans.end(),
        [&](const StyleSpan& span) {
            return shifted(span.span.start.value) == edit.anchor &&
                shifted(span.span.end.value) == added->span.end.value;
        });
}

} // namespace

std::optional<PendingLinkEdit> PlanPendingLinkEdit(
    const std::wstring& text, size_t start, size_t end, const std::wstring& id,
    bool rawMode, const NoteMetadata& metadata) {
    const bool clro = IsClroMarkdownFile(metadata.file_name);
    const bool asciiOnly = metadata.clro_ascii_only;
    if (!IsSafeLinkIdForMarkupAttr(id) || std::max(start, end) > text.size()) return std::nullopt;
    size_t pos = NormalizeInsertPosForEditControlText(text, std::min(start, end));
    const bool wide = clro && !asciiOnly;
    const auto syntax = [wide](wchar_t ch) { return wide ? ClroMarkdownCharacter(ch) : ch; };
    const size_t open = text.find_last_of(wide ? L"<＜" : L"<", pos);
    if (open != std::wstring::npos && !IsMarkdownDelimiterEscaped(text, open, clro)) {
        const size_t close = text.find_first_of(wide ? L"<>＜＞\r\n" : L"<>\r\n", open + 1);
        if (close != std::wstring::npos && pos <= close && syntax(text[close]) == L'>') {
            size_t first = open + 1;
            while (first < close && iswspace(syntax(text[first]))) ++first;
            if (first < close && syntax(text[first]) == L'/') {
                pos = open; // stay in scope
            } else if (!rawMode) {
                pos = close + 1;
            } else {
                size_t at = close;
                while (at > first && iswspace(syntax(text[at - 1]))) --at;
                const bool comma = at > first && syntax(text[at - 1]) == L',';
                const std::wstring addition = (comma ? L" l=" : L", l=") + id;
                const auto original = text.substr(open, close + 1 - open);
                auto candidate = original;
                candidate.insert(at - open, addition);
                if ((clro && asciiOnly && !IsAsciiClroTagSyntax(original)) ||
                    !CanAppendLinkToStyleTag(original, candidate, id, wide)) return std::nullopt;
                PendingLinkEdit edit{at, close + 1 + addition.size(), addition, false};
                if (!PreservesStyleRanges(text, metadata, edit, id)) return std::nullopt;
                return edit;
            }
        }
    }
    const bool space = pos > 0 && !IsLinkTokenBoundaryForInsert(text[pos - 1]);
    return PendingLinkEdit{pos, pos + (space ? 1 : 0), {}, space};
}

} // namespace note
