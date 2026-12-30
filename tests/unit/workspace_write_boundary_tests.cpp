#include "core/workspace_write_boundary.h"
#include "diagnostics/normal_operations.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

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

bool MakeJunction(const fs::path& link, const fs::path& target) {
    const std::wstring command = L"cmd /c mklink /J \"" + link.wstring() + L"\" \"" + target.wstring() + L"\" >nul";
    return _wsystem(command.c_str()) == 0 && fs::exists(link);
}

bool Write(const fs::path& root, const fs::path& dest, const fs::path& temp, const fs::path& quarantine,
           std::wstring* error) {
    return write_checks::ObservedWriteUtf8(root, dest, "data", temp, quarantine, error);
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: workspace_write_boundary_tests <empty work directory>\n");
        return 2;
    }
    const fs::path base = fs::absolute(argv[1]);
    const fs::path outside = base / L"outside";
    const fs::path workspace = base / L"workspace";
    const fs::path settings = workspace / L"__pdf_note_workspace__" / L"__settings__";
    fs::create_directories(outside);
    fs::create_directories(settings);
    const fs::path tmp = workspace / L"__pdf_note_workspace__" / L"__tmp__";
    fs::create_directories(tmp);
    std::wstring error;

    Check(Write(workspace, settings / L"ok.json", tmp, {}, &error) && fs::exists(settings / L"ok.json"),
          "a plain path inside the workspace is written");

    const fs::path planted = workspace / L"__pdf_note_workspace__" / L"__recent__";
    if (!MakeJunction(planted, outside)) {
        std::fprintf(stderr, "cannot create a test junction\n");
        return 2;
    }
    error.clear();
    Check(!Write(workspace, planted / L"session_last_open.txt", tmp, {}, &error) &&
          !fs::exists(outside / L"session_last_open.txt") && error.find(L"reparse point") != std::wstring::npos,
          "a junction inside the workspace stops the write and leaves its target untouched");
    Check(!Write(workspace, settings / L"temp.json", planted, {}, &error) && !fs::exists(settings / L"temp.json"),
          "a temporary folder through a junction stops the write");
    Check(!Write(workspace, settings / L"quarantine.json", tmp, planted, &error) &&
          !fs::exists(settings / L"quarantine.json"), "a quarantine folder through a junction stops the write");
    Check(!workspace_write_boundary::NoReparseBelowRoot(workspace, planted / L"not" / L"yet" / L"here.txt"),
          "missing folders below a junction are still refused");
    Check(workspace_write_boundary::NoReparseBelowRoot(workspace, settings / L"not" / L"yet" / L"here.txt"),
          "missing folders below plain folders are allowed");

    Check(!workspace_write_boundary::NoReparseBelowRoot(workspace, settings / L".." / L"__recent__" / L"x.txt") &&
          !workspace_write_boundary::NoReparseBelowRoot(workspace, workspace / L"." / L"__pdf_note_workspace__" / L"__recent__" / L"x.txt"),
          "dot parts do not hide a junction");
    Check(workspace_write_boundary::NoReparseBelowRoot(workspace, settings / L"." / L"x.txt"),
          "dot parts inside plain folders are allowed");
    Check(!workspace_write_boundary::NoReparseBelowRoot(workspace, planted / L"x.txt:stream"),
          "a drive path that cannot be compared is refused");
    Check(workspace_write_boundary::NoReparseBelowRoot(workspace, workspace / L".." / L"outside" / L"x.txt"),
          "a path that leaves the workspace is judged as outside");

    using workspace_write_boundary::IsBelowChosenRoot;
    const std::vector<fs::path> chosen{workspace, base / L"registered"};
    Check(IsBelowChosenRoot(chosen, workspace / L"classes" / L"lecture") &&
          IsBelowChosenRoot(chosen, base / L"registered" / L"lecture"),
          "folders may be created in the workspace and in a registered external folder");
    Check(!IsBelowChosenRoot(chosen, workspace / L".." / L"other" / L"lecture") &&
          !IsBelowChosenRoot(chosen, workspace / fs::path(outside) / L"lecture") &&
          !IsBelowChosenRoot(chosen, base / L"workspace2" / L"lecture") &&
          !IsBelowChosenRoot(chosen, workspace), "no folder is created outside the chosen folders");
    Check(!IsBelowChosenRoot(chosen, workspace / L"\\\\server\\share" / L"lecture") &&
          !IsBelowChosenRoot(chosen, L"\\\\server\\share\\lecture") &&
          !IsBelowChosenRoot(chosen, L"//server/share/lecture"), "a network name does not become a local folder");
    Check(!IsBelowChosenRoot(chosen, planted / L"lecture") && !IsBelowChosenRoot({}, workspace / L"x") &&
          !IsBelowChosenRoot({fs::path{}}, workspace / L"x"), "a junction or a missing root refuses creation");

    const fs::path appDir = base / L"app_link";
    if (!MakeJunction(appDir, outside)) return 2;
    Check(Write(workspace, appDir / L"setup.json", {}, {}, &error) && fs::exists(outside / L"setup.json"),
          "targets outside the workspace are not judged here");

    const fs::path linkedRoot = base / L"workspace_link";
    if (!MakeJunction(linkedRoot, workspace)) return 2;
    Check(Write(linkedRoot, linkedRoot / L"__pdf_note_workspace__" / L"__settings__" / L"root_link.json", {}, {}, &error),
          "a reparse point above the workspace root is not judged here");
    Check(!Write(fs::path{}, planted / L"no_root.json", {}, {}, &error) && !fs::exists(outside / L"no_root.json"),
          "a management-folder write without a root is judged from the management folder's workspace");
    Check(!atomic_write::AtomicWriteUtf8(planted / L"direct.json", "data", tmp, &error) &&
          !fs::exists(outside / L"direct.json"), "direct atomic writes into a management folder are judged too");
    Check(atomic_write::AtomicWriteUtf8(settings / L"direct_ok.json", "data", tmp, &error) &&
          fs::exists(settings / L"direct_ok.json"), "direct atomic writes into a plain management folder still work");
    const fs::path lectureLink = workspace / L"lecture_link";
    if (!MakeJunction(lectureLink, outside)) return 2;
    Check(Write(fs::path{}, lectureLink / L"note.md", {}, {}, &error) && fs::exists(outside / L"note.md"),
          "outside a management folder, a write without a root keeps its old behaviour");
    Check(workspace_write_boundary::ManagedWorkspaceRootOf(settings / L"x.json") ==
              workspace && workspace_write_boundary::ManagedWorkspaceRootOf(outside / L"x.json").empty(),
          "the owning workspace is the management folder's parent");
    fs::remove(lectureLink);

    fs::remove(planted);
    fs::remove(appDir);
    fs::remove(linkedRoot);
    std::printf("%s workspace write boundary: %d checks\n", g_failures ? "FAIL" : "PASS", g_checks);
    return g_failures ? 1 : 0;
}
