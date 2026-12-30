#include "note/note_load_decode.h"
#include "note/note_load_policy.h"
#include "note/note_external_change.h"

#include <cstdio>
#include <string>

namespace {
int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s\n", what);
    }
}

bool SameId(const wchar_t* a, const wchar_t* b) {
    return a && b && std::wstring(a) == b;
}
} // namespace

int main() {
    using namespace note_load_decode;

    Check(IsAppManagedUtf8NotePath(L"C:\\w\\note.clro") && IsAppManagedUtf8NotePath(L"C:\\w\\NOTE.CLRO"),
          ".clro is managed regardless of case");
    Check(!IsAppManagedUtf8NotePath(L"C:\\w\\note.md") && !IsAppManagedUtf8NotePath(L"C:\\w\\note.clro.txt") &&
          !IsAppManagedUtf8NotePath(L"C:\\w\\note"), "other extensions are external text");

    text_encoding::DecodedText out;
    std::wstring error = L"preset";
    const wchar_t* id = L"x";
    Check(Decode(L"a.clro", "\xE3\x81\x82", &out, &error, &id) && out.text == L"\u3042" &&
          out.encoding == text_encoding::Encoding::Utf8 && id == nullptr, "managed strict UTF-8");
    Check(error == L"preset", "managed success leaves the error text untouched");
    Check(Decode(L"a.clro", "\xEF\xBB\xBF" "abc", &out, &error, &id) && out.text == L"abc" &&
          out.encoding == text_encoding::Encoding::Utf8Bom, "managed UTF-8 with BOM");
    Check(!Decode(L"a.clro", "\x82\xA0", &out, &error, &id) &&
          SameId(id, L"note.encoding.managed_utf8_invalid") && error == L"preset",
          "managed notes reject CP932 bytes and name the managed message");
    Check(!Decode(L"a.clro", "\xFF\xFE" "a\x00", &out, &error, &id) && SameId(id, L"note.encoding.managed_utf8_invalid"),
          "managed notes do not accept UTF-16");

    error = L"preset";
    Check(Decode(L"a.md", "\x82\xA0", &out, &error, &id) && out.text == L"\u3042" &&
          out.encoding == text_encoding::Encoding::Cp932 && error.empty(),
          "external CP932 is decoded and the error text is cleared");
    Check(Decode(L"a.txt", std::string("\xFF\xFE" "a\x00", 4), &out, &error, &id) && out.text == L"a" &&
          out.encoding == text_encoding::Encoding::Utf16Le, "external UTF-16 LE with BOM");
    text_encoding::ErrorCode code = text_encoding::ErrorCode::None;
    std::wstring expectedError;
    text_encoding::DecodedText scratch;
    const std::string bad = std::string("\xFF\xFE" "a", 3);
    Check(!text_encoding::DecodeExternalText(bad, &scratch, &expectedError, &code), "fixture: odd UTF-16 length is invalid");
    Check(!Decode(L"a.txt", bad, &out, &error, &id) && SameId(id, text_encoding::ErrorTextId(code)) &&
          error == expectedError, "external failure names the text_encoding message");
    Check(Decode(L"a.clro", "abc", nullptr, nullptr, nullptr), "null outputs are allowed for managed notes");

    using note::ChooseNoteLoadSource;
    using note::IsStaleNoteLoad;
    using note::NoteLoadChoice;
    Check(ChooseNoteLoadSource({true, false, false, false, false}) == NoteLoadChoice::Disk,
          "a missing or unreadable stage leaves the disk candidate available");
    Check(ChooseNoteLoadSource({false, false, false, true, false}) == NoteLoadChoice::Unavailable,
          "a cached editor cannot supply a stage that failed to resolve");
    Check(ChooseNoteLoadSource({true, true, true, true, true}) == NoteLoadChoice::DiscardRedundantStage,
          "a byte-identical stage is redundant even for an editor cached by this process");
    Check(ChooseNoteLoadSource({false, true, false, false, false}) == NoteLoadChoice::Stage,
          "a stage is used without prompting when it is the only readable candidate");
    {
        using note_load_decode::StorageForm;
        const auto roundTrip = [](const std::wstring& stored, StorageForm::Newline newline) {
            std::wstring editor;
            StorageForm form;
            return note_load_decode::ToEditorText(stored, &editor, &form) && form.newline == newline &&
                note_load_decode::ToStorageText(editor, form) == stored;
        };
        Check(roundTrip(L"a\nb\n", StorageForm::Newline::Lf), "LF notes keep LF");
        Check(roundTrip(L"a\rb\r", StorageForm::Newline::Cr), "CR notes keep CR");
        Check(roundTrip(L"a\r\nb", StorageForm::Newline::CrLf), "CRLF notes keep CRLF");
        Check(roundTrip(L"no break", StorageForm::Newline::CrLf), "a note without line breaks uses CRLF");
        const std::wstring special = std::wstring(L"one") + L'\0' + L"two\u2028\u2029\x0007\x000B\uFFFC\uFDD0\uFDEF\uFFF9\uFFFF";
        Check(roundTrip(special, StorageForm::Newline::CrLf), "characters the editor cannot hold survive");
        std::wstring editor;
        StorageForm form;
        Check(note_load_decode::ToEditorText(special + L"\uF800", &editor, &form) &&
              form.placeholderBase != 0xF800 && note_load_decode::ToStorageText(editor, form) == special + L"\uF800" &&
              editor.find(L'\0') == std::wstring::npos && editor.find(L'\u2028') == std::wstring::npos,
              "placeholders avoid private-use characters already in the note");
        Check(note_load_decode::ToEditorText(L"\uF800x", &editor, &form) && form.placeholderBase == 0 &&
              note_load_decode::ToStorageText(editor, form) == L"\uF800x",
              "private-use text alone is left as it is");
        Check(note_load_decode::ToEditorText(L"one\r\r\ntwo", &editor, &form) && editor == L"one\r\n\r\ntwo",
              "CR CR LF reaches the editor as line breaks instead of being dropped");
        std::wstring everyBlock(1, L'\0');
        for (wchar_t ch = 0xE000; ch < 0xF900; ch += 0x20) everyBlock += ch;
        Check(!note_load_decode::ToEditorText(everyBlock, &editor, &form), "no free placeholder block refuses the note");
    }
    Check(ChooseNoteLoadSource({true, true, false, true, false}) == NoteLoadChoice::Stage,
          "a cached editor uses a resolved stage without prompting");
    Check(ChooseNoteLoadSource({true, true, false, false, true}) == NoteLoadChoice::Stage,
          "a stage created during this process is used without prompting");
    Check(ChooseNoteLoadSource({true, true, false, false, false}) == NoteLoadChoice::AskAboutStage,
          "differing readable candidates from earlier processes require consent");

    Check(IsStaleNoteLoad(true, false, false, 0, 3), "normal disk reload cannot replace a newer edit");
    Check(!IsStaleNoteLoad(true, true, false, 0, 3), "committed move may reload the verified disk");
    Check(IsStaleNoteLoad(true, true, true, 2, 3), "a moved note still rejects an older stage");
    Check(!IsStaleNoteLoad(false, false, true, 2, 3), "revisions are comparable only for the current path");
    Check(!IsStaleNoteLoad(true, false, true, 3, 3), "equal revisions are accepted");
    Check(!IsStaleNoteLoad(true, false, true, 4, 3), "a newer stage is accepted");

    using note::NoteExternalChangeAction;
    using note::NoteFileStamp;
    note::NoteExternalChangeTracker changes;
    const NoteFileStamp original{10, 100};
    const NoteFileStamp modified{10, 101};
    Check(changes.Observe(modified) == NoteExternalChangeAction::Unchanged,
          "first observation requires a baseline for the current note");
    changes.SetBaseline(L"C:/notes/original", original);
    Check(changes.HasBaselineFor(L"C:/notes/original") &&
          changes.Observe(original) == NoteExternalChangeAction::Unchanged,
          "the baseline belongs to its normalized path");
    Check(changes.Observe(std::nullopt) == NoteExternalChangeAction::PromptMissing,
          "an unreadable file prompts once");
    changes.RecordMissingPrompt(true);
    Check(changes.Observe(std::nullopt) == NoteExternalChangeAction::PromptMissing,
          "a failed missing-file recovery can be retried");
    changes.RecordMissingPrompt(false);
    Check(changes.Observe(std::nullopt) == NoteExternalChangeAction::KnownChange,
          "an acknowledged missing file keeps its warning state without prompting again");
    Check(changes.Observe(modified) == NoteExternalChangeAction::PromptChanged &&
          changes.Observe(std::nullopt) == NoteExternalChangeAction::PromptMissing,
          "seeing the file again resets the missing-file acknowledgement");
    changes.RecordChangedPrompt(modified, false);
    Check(changes.Observe(modified) == NoteExternalChangeAction::KnownChange,
          "an observed modification with the same stamp is only acknowledged once");
    Check(changes.Observe(NoteFileStamp{11, 101}) == NoteExternalChangeAction::PromptChanged,
          "a distinct size at the same time needs another prompt");
    changes.RecordChangedPrompt(modified, true);
    Check(changes.Observe(modified) == NoteExternalChangeAction::PromptChanged,
          "a failed reload leaves the change eligible for another prompt");
    changes.RecordChangedPrompt(modified, false);
    changes.Retarget(L"C:/notes/moved");
    Check(!changes.HasBaselineFor(L"C:/notes/original") && changes.HasBaselineFor(L"C:/notes/moved") &&
          changes.Observe(modified) == NoteExternalChangeAction::KnownChange,
          "moving the document preserves its observation history");
    Check(changes.Observe(original) == NoteExternalChangeAction::Unchanged &&
          changes.Observe(modified) == NoteExternalChangeAction::PromptChanged,
          "restoring the baseline clears the previous acknowledgement");
    changes.Clear();
    Check(!changes.HasBaselineFor(L"C:/notes/moved") &&
          changes.Observe(modified) == NoteExternalChangeAction::Unchanged,
          "closing the note forgets the previous baseline");

    std::printf("%s note load and external changes: %d checks\n", g_failures ? "FAIL" : "PASS", g_checks);
    return g_failures ? 1 : 0;
}
