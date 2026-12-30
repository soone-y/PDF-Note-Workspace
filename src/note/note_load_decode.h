#pragma once

#include "core/text_encoding.h"

#include <string>
#include <string_view>

// Chooses how the bytes of a note being loaded are decoded, from its path.
// Pure: reading the bytes (stage or disk), applying the text to the current
// document and showing failures stay with the note view.
namespace note_load_decode {

// .clro notes are written by the app and must be strict UTF-8 (BOM allowed).
[[nodiscard]] bool IsAppManagedUtf8NotePath(const std::wstring& path);

// Decodes bytes read for path. Managed notes accept only strict UTF-8; other
// text goes through text_encoding::DecodeExternalText (UTF-16 with BOM, UTF-8,
// CP932). On failure *errorTextId names the localized message to show.
// outError: untouched for managed notes; for external text it receives what
// DecodeExternalText writes (cleared on success), and the caller replaces it
// with the localized message on failure.
[[nodiscard]] bool Decode(const std::wstring& path, const std::string& bytes,
                          text_encoding::DecodedText* out, std::wstring* outError,
                          const wchar_t** errorTextId);

// How the text of one file differs from what the native editor can hold.
// The editor drops or rewrites some characters (NUL ends the text, U+2028
// becomes a line break, ...) and knows only one line ending. Loading records
// the difference and saving undoes it, so editing one character never changes
// the rest of the file.
struct StorageForm {
    enum class Newline { CrLf, Lf, Cr };
    Newline newline = Newline::CrLf; // the most frequent one; new notes use CRLF
    wchar_t placeholderBase = 0;     // 0: the text needed no placeholders
};

// Returns the text for the editor, with CRLF line endings and private-use
// placeholders that do not occur in the text. False when no placeholder block
// is free; the note must then not be opened for editing.
[[nodiscard]] bool ToEditorText(std::wstring_view stored, std::wstring* editor, StorageForm* form);

// Undoes ToEditorText for editor text with any line ending.
[[nodiscard]] std::wstring ToStorageText(std::wstring_view editor, const StorageForm& form);

} // namespace note_load_decode
