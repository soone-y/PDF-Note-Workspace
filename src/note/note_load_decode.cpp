#include "note/note_load_decode.h"

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <string_view>
#include <utility>

namespace note_load_decode {
namespace {

// Characters that WM_SETTEXT/WM_GETTEXT of RICHEDIT50W does not return as
// they were set. Measured over the whole BMP; line endings are handled apart.
constexpr wchar_t kPlaceholderCount = 44;

// Index of ch among the unsupported characters, or -1.
int UnsupportedIndex(wchar_t ch) {
    if (ch == 0x0000) return 0;
    if (ch == 0x0007) return 1;
    if (ch == 0x000B) return 2;
    if (ch == 0x2028) return 3;
    if (ch == 0x2029) return 4;
    if (ch >= 0xFDD0 && ch <= 0xFDEF) return 5 + (ch - 0xFDD0);
    if (ch >= 0xFFF9) return 37 + (ch - 0xFFF9);
    return -1;
}

wchar_t UnsupportedAt(int index) {
    constexpr wchar_t first[] = {0x0000, 0x0007, 0x000B, 0x2028, 0x2029};
    if (index < 5) return first[index];
    if (index < 37) return static_cast<wchar_t>(0xFDD0 + index - 5);
    return static_cast<wchar_t>(0xFFF9 + index - 37);
}

wchar_t FreePlaceholderBase(std::wstring_view text) {
    for (int base = 0xF800; base >= 0xE000; base -= 0x40) {
        if (std::none_of(text.begin(), text.end(), [base](wchar_t ch) {
                return ch >= base && ch < base + kPlaceholderCount;
            })) return static_cast<wchar_t>(base);
    }
    return 0;
}

} // namespace

bool ToEditorText(std::wstring_view stored, std::wstring* editor, StorageForm* form) {
    if (!editor || !form) return false;
    StorageForm result;
    if (std::any_of(stored.begin(), stored.end(), [](wchar_t ch) { return UnsupportedIndex(ch) >= 0; })) {
        result.placeholderBase = FreePlaceholderBase(stored);
        if (!result.placeholderBase) return false;
    }
    size_t crlf = 0, lf = 0, cr = 0;
    std::wstring text;
    text.reserve(stored.size());
    for (size_t i = 0; i < stored.size(); ++i) {
        const wchar_t ch = stored[i];
        if (ch == L'\r' || ch == L'\n') {
            if (ch == L'\n') ++lf;
            else if (i + 1 < stored.size() && stored[i + 1] == L'\n') { ++crlf; ++i; }
            else ++cr;
            // CR CR LF must arrive as two breaks: the editor would drop it.
            text += L"\r\n";
        } else if (const int index = UnsupportedIndex(ch); index >= 0) {
            text.push_back(static_cast<wchar_t>(result.placeholderBase + index));
        } else {
            text.push_back(ch);
        }
    }
    if (lf > crlf && lf >= cr) result.newline = StorageForm::Newline::Lf;
    else if (cr > crlf) result.newline = StorageForm::Newline::Cr;
    *editor = std::move(text);
    *form = result;
    return true;
}

std::wstring ToStorageText(std::wstring_view editor, const StorageForm& form) {
    const wchar_t* newline = form.newline == StorageForm::Newline::Lf ? L"\n"
        : form.newline == StorageForm::Newline::Cr ? L"\r" : L"\r\n";
    std::wstring stored;
    stored.reserve(editor.size());
    for (size_t i = 0; i < editor.size(); ++i) {
        const wchar_t ch = editor[i];
        if (ch == L'\r' || ch == L'\n') {
            if (ch == L'\r' && i + 1 < editor.size() && editor[i + 1] == L'\n') ++i;
            stored += newline;
        } else if (form.placeholderBase && ch >= form.placeholderBase &&
                   ch < form.placeholderBase + kPlaceholderCount) {
            stored.push_back(UnsupportedAt(ch - form.placeholderBase));
        } else {
            stored.push_back(ch);
        }
    }
    return stored;
}

bool IsAppManagedUtf8NotePath(const std::wstring& path) {
    std::wstring extension = std::filesystem::path(path).extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return extension == L".clro";
}

bool Decode(const std::wstring& path, const std::string& bytes,
            text_encoding::DecodedText* out, std::wstring* outError,
            const wchar_t** errorTextId) {
    if (errorTextId) *errorTextId = nullptr;
    if (IsAppManagedUtf8NotePath(path)) {
        const bool hasBom = bytes.size() >= 3 &&
            static_cast<unsigned char>(bytes[0]) == 0xEF &&
            static_cast<unsigned char>(bytes[1]) == 0xBB &&
            static_cast<unsigned char>(bytes[2]) == 0xBF;
        const auto decoded = text_encoding::DecodeUtf8Strict(
            hasBom ? std::string_view(bytes).substr(3) : std::string_view(bytes));
        if (!decoded.has_value()) {
            if (errorTextId) *errorTextId = L"note.encoding.managed_utf8_invalid";
            return false;
        }
        if (out) {
            out->text = *decoded;
            out->encoding = hasBom ? text_encoding::Encoding::Utf8Bom : text_encoding::Encoding::Utf8;
        }
        return true;
    }
    text_encoding::ErrorCode code = text_encoding::ErrorCode::None;
    if (text_encoding::DecodeExternalText(bytes, out, outError, &code)) return true;
    if (errorTextId) *errorTextId = text_encoding::ErrorTextId(code);
    return false;
}

} // namespace note_load_decode
