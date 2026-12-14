// file: workspace/config_salvage_prompt.h
#pragma once

// Asks the user what to do with a settings file that this version cannot read
// completely (unknown fields, damaged JSON, or a read failure).  The question
// states what was found and what each answer leaves behind; nothing is moved,
// copied or rewritten unless the user chooses to rebuild.  Closing the dialog
// or pressing Esc keeps the file unchanged.

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

#include "core/json_salvage.h"

namespace config_salvage {

enum class Choice {
    Keep,     // leave the file as it is; use what was read; do not save settings
    Rebuild,  // keep a copy of the file, then rewrite it from what was read
};

enum class IssueKind {
    Unknown,            // read, but this version cannot interpret the field
    UnreadableValue,
    BrokenText,
    MissingComma,
    MissingOpenBrace,
    Truncated,
};

// One problem at one place in the file.
struct Issue {
    IssueKind kind = IssueKind::BrokenText;
    std::size_t line = 0;       // 1-based
    std::string key;
    std::size_t keptLine = 0;   // UnreadableValue: the line whose value is used instead
};

struct Report {
    std::wstring fileName;                  // e.g. workspace.json
    std::filesystem::path path;             // the file in question
    std::filesystem::path backupPath;       // where a rebuild keeps the copy
    bool readFailed = false;                // the file could not be read at all
    std::wstring readError;
    std::size_t readableCount = 0;          // fields that will be used
    std::vector<Issue> issues;              // in line order
    std::wstring extraNote;                 // optional file-specific consequence
};

// Adds the damage found while reading, and the fields of `salvaged` that this
// version does not interpret, at their lines.  Keeps `report.issues` sorted.
void AddIssues(Report& report, const json_salvage::Result& salvaged,
               const std::vector<std::string>& unknownKeys);

// Shows the question (UI automation answers Keep without a modal dialog).
[[nodiscard]] Choice Ask(const Report& report);

// Reports a rebuild that could not be completed.  `backup` is empty when no
// copy was made; the original file is unchanged in either case.
void ShowRebuildFailure(const Report& report, const std::filesystem::path& backup,
                        const std::wstring& reason);

} // namespace config_salvage
