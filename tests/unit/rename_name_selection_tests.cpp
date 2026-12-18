#include "ui/dialogs/rename_name_selection.h"

#include <cstdio>
#include <string>

namespace {

int g_failures = 0;
int g_cases = 0;

void Expect(bool ok, const char* what) {
    ++g_cases;
    if (!ok) {
        ++g_failures;
        std::printf("[FAIL] %s\n", what);
    }
}

using rename_name_selection::Initial;
using rename_name_selection::Next;
using rename_name_selection::Range;

bool Is(Range r, int start, int end) { return r.start == start && r.end == end; }

}  // namespace

int main() {
    // Files open with the stem selected, so typing keeps the extension.
    Expect(Is(Initial(L"lecture.pdf", true), 0, 7), "file selects stem");
    Expect(Is(Initial(L"report.v2.clro", true), 0, 9), "only the last extension is kept");
    Expect(Is(Initial(L"第1回.pdf", true), 0, 3), "Japanese stem in UTF-16 units");
    // No extension: the whole name.
    Expect(Is(Initial(L"no_extension", true), 0, 12), "file without extension selects all");
    Expect(Is(Initial(L".clro", true), 0, 5), "leading dot is not an extension");
    Expect(Is(Initial(L"name.", true), 0, 5), "trailing dot is not an extension");
    Expect(Is(Initial(L"", true), 0, 0), "empty name");
    // Folders (lectures and sessions) always select the whole name, dots included.
    Expect(Is(Initial(L"第1.5回", false), 0, 5), "folder with a dot selects all");

    // F2 cycle: stem -> whole -> extension -> stem.
    const std::wstring name = L"lecture.pdf";
    Range r = Initial(name, true);
    r = Next(name, true, r);
    Expect(Is(r, 0, 11), "cycle to whole");
    r = Next(name, true, r);
    Expect(Is(r, 8, 11), "cycle to extension");
    r = Next(name, true, r);
    Expect(Is(r, 0, 7), "cycle back to stem");
    Expect(Is(Next(name, true, Range{2, 4}), 0, 7), "other selection restarts at stem");
    Expect(Is(Next(name, true, Range{11, 11}), 0, 7), "caret restarts at stem");
    Expect(Is(Next(L"no_extension", true, Range{0, 12}), 0, 12), "no extension stays whole");
    Expect(Is(Next(L"a.b", false, Range{0, 1}), 0, 3), "folder cycle stays whole");

    std::printf("rename_name_selection: cases=%d failures=%d\n", g_cases, g_failures);
    if (g_failures == 0) std::printf("[PASS] rename_name_selection\n");
    return g_failures == 0 ? 0 : 1;
}
