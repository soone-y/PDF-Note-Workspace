from pathlib import Path
import tempfile
import unittest

import validate_codebase


ROOT = validate_codebase.REPO_ROOT

GATES = {
    "src/workspace/workspace_actions.cpp": """
bool TryCreateEmptyNoteFile(const std::filesystem::path& target, DWORD* outError) {
    return CreateFileW(target.c_str()) != nullptr;
}
void CreateNewNoteInSession(HWND hWnd, const std::wstring& ext, const std::wstring* name) {
    if (file_output::IsNotePathReservedByUnsavedWork(target)) return;
    TryCreateEmptyNoteFile(target, nullptr);
}
ImportOneResult ImportPreparedFileToDestination(HWND hWnd, const std::filesystem::path& source,
                                                const std::filesystem::path& root = {}) {
    if (file_output::IsNotePathReservedByUnsavedWork(dest)) return ImportOneResult::Failed;
    return ImportOneResult::Imported;
}
bool ImportDroppedFilesToCurrentSession(HWND hWnd, const std::vector<std::wstring>& paths) {
    for (const auto& d : destinations) { if (file_output::IsNotePathReservedByUnsavedWork(d)) return false; }
    return true;
}
""",
    "src/workspace/file_ops_move_rename.cppinc": """
namespace {
struct Move { int step; };
}
static bool ApplyOperationTransactionMoves(OperationTransaction* transaction, std::wstring* outErr) {
    for (auto& move : transaction->moves) {
        if (file_output::IsNotePathReservedByUnsavedWork(move.dest)) return false;
    }
    return true;
}
""",
    "src/file_output/file_output_stage.cpp": """
namespace {
std::filesystem::path ResolveDeferredCurrentNotePath(std::wstring *outErr = nullptr) {
    if (!exists && !NoteCandidateHasStageConflict(candidate)) { return candidate; }
    return {};
}
} // namespace
""",
}


class UnsavedNoteReservationTests(unittest.TestCase):
    def setUp(self):
        base = ROOT / "out/tests"
        base.mkdir(parents=True, exist_ok=True)
        self.temporary = tempfile.TemporaryDirectory(prefix="unsaved_note_reservation_", dir=base)
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        for relative, text in GATES.items():
            self.write(relative, text)

    def write(self, relative, text):
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def replace(self, relative, old, new):
        path = self.root / relative
        text = path.read_text(encoding="utf-8")
        self.assertIn(old, text)
        path.write_text(text.replace(old, new, 1), encoding="utf-8")

    def check(self):
        return validate_codebase.find_unsaved_note_reservation_regressions(self.root)

    def test_guarded_paths_pass(self):
        self.assertEqual(self.check(), [])

    def test_repository_passes(self):
        self.assertEqual(validate_codebase.find_unsaved_note_reservation_regressions(), [])

    def test_gate_without_reservation_fails(self):
        self.replace("src/workspace/file_ops_move_rename.cppinc",
                     "if (file_output::IsNotePathReservedByUnsavedWork(move.dest)) return false;", "")
        problems = self.check()
        self.assertEqual(len(problems), 1)
        self.assertIn("ApplyOperationTransactionMoves", problems[0])

    def test_default_argument_braces_do_not_hide_a_gate(self):
        self.replace("src/workspace/workspace_actions.cpp",
                     "if (file_output::IsNotePathReservedByUnsavedWork(dest)) return ImportOneResult::Failed;", "")
        problems = self.check()
        self.assertEqual(len(problems), 1)
        self.assertIn("ImportPreparedFileToDestination", problems[0])

    def test_reservation_only_in_a_comment_fails(self):
        self.replace("src/workspace/workspace_actions.cpp",
                     "for (const auto& d : destinations) { if (file_output::IsNotePathReservedByUnsavedWork(d)) return false; }",
                     "// IsNotePathReservedByUnsavedWork(d)")
        self.assertTrue(any("ImportDroppedFilesToCurrentSession" in p for p in self.check()))

    def test_missing_gate_is_reported(self):
        self.replace("src/workspace/workspace_actions.cpp",
                     "bool ImportDroppedFilesToCurrentSession(", "bool ImportDroppedFilesRenamed(")
        self.assertTrue(any("was not found" in p for p in self.check()))

    def test_new_creator_call_without_reservation_fails(self):
        self.write("src/workspace/new_feature.cpp", """
void MakeTemplateNote(const std::filesystem::path& target) {
    TryCreateEmptyNoteFile(target, nullptr);
}
""")
        problems = self.check()
        self.assertEqual(len(problems), 1)
        self.assertIn("src/workspace/new_feature.cpp:3", problems[0])

    def test_automatic_naming_must_skip_checkpoints(self):
        self.replace("src/file_output/file_output_stage.cpp",
                     "&& !NoteCandidateHasStageConflict(candidate)", "")
        self.assertTrue(any("automatic note naming" in p for p in self.check()))


if __name__ == "__main__":
    unittest.main()
