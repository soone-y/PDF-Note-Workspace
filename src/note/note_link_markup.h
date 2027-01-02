#pragma once

#include <cstddef>
#include <optional>
#include <string>

namespace note {

struct NoteMetadata;

// Both paths insert at a single UTF-16 boundary. A tag edit carries the
// exact new attribute, a standalone edit gets its body from the palette.
struct PendingLinkEdit {
    size_t position;
    size_t anchor;
    std::wstring attribute;
    bool prefixSpace;
};

[[nodiscard]] std::optional<PendingLinkEdit> PlanPendingLinkEdit(
    const std::wstring& text, size_t start, size_t end, const std::wstring& id,
    bool rawMode, const NoteMetadata& metadata);

// Implemented by the style parser. Both inputs include the angle brackets.
[[nodiscard]] bool CanAppendLinkToStyleTag(const std::wstring& original,
    const std::wstring& candidate, const std::wstring& id, bool fullwidth);

} // namespace note
