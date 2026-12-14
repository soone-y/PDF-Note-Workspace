// file: core/json_salvage.h
#pragma once

// Reads what can still be read from a damaged top-level JSON object, such as a
// settings file that was cut short, hand-edited, or written by a newer
// version.  Nothing is guessed: a field is kept only when its key and its
// whole value parse as JSON and nothing else follows the value on its line.
// Damaged parts are skipped up to the next line, because the application
// writes one top-level field per line.  Every problem is reported with its
// line number so the user can find it.  This module never touches a file.

#include <cstddef>
#include <string>
#include <vector>

namespace json_salvage {

struct Field {
    std::string key;        // decoded key
    std::string value;      // the value's JSON text, exactly as written
    std::size_t line = 0;   // 1-based line of the key
};

enum class IssueKind {
    UnreadableValue,   // `key` was found but its value cannot be used
    BrokenText,        // text that is not a field
    MissingComma,      // the field on `line` follows the previous one without a comma; both were read
    MissingOpenBrace,  // the text does not start with '{'
    Truncated,         // the text ends before the closing '}'
};

struct Issue {
    IssueKind kind = IssueKind::BrokenText;
    std::size_t line = 0;       // 1-based
    std::string key;            // UnreadableValue and MissingComma
    std::size_t keptLine = 0;   // UnreadableValue: line of a readable occurrence of the same key, or 0
};

struct Result {
    // Readable top-level fields in file order.  A repeated key keeps its first
    // readable occurrence, matching the configuration readers.
    std::vector<Field> fields;
    // Problems in file order.  Empty for a well-formed object.
    std::vector<Issue> issues;
};

[[nodiscard]] Result SalvageTopLevelObject(const std::string& rawJson);

// A valid JSON object holding `fields`, one per line.
[[nodiscard]] std::string BuildObject(const std::vector<Field>& fields);

} // namespace json_salvage
