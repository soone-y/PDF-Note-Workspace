// Partial reading of damaged settings files (json_salvage).
#include "core/json_fields.h"
#include "core/json_salvage.h"

#include <cstdio>
#include <string>

namespace {
int g_failures = 0;

void Check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++g_failures;
    }
}

std::string Fields(const json_salvage::Result& result) {
    std::string out;
    for (const auto& field : result.fields) {
        out += field.key + "@" + std::to_string(field.line) + "=" + field.value + ";";
    }
    return out;
}

// kind letter, line, key and kept line, e.g. "U3:b>5;".
std::string Issues(const json_salvage::Result& result) {
    std::string out;
    for (const auto& issue : result.issues) {
        switch (issue.kind) {
        case json_salvage::IssueKind::UnreadableValue: out += "U"; break;
        case json_salvage::IssueKind::BrokenText: out += "B"; break;
        case json_salvage::IssueKind::MissingComma: out += "C"; break;
        case json_salvage::IssueKind::MissingOpenBrace: out += "O"; break;
        case json_salvage::IssueKind::Truncated: out += "T"; break;
        }
        out += std::to_string(issue.line);
        if (!issue.key.empty()) out += ":" + issue.key;
        if (issue.keptLine != 0) out += ">" + std::to_string(issue.keptLine);
        out += ";";
    }
    return out;
}
} // namespace

int main() {
    using json_salvage::SalvageTopLevelObject;
    {
        const auto r = SalvageTopLevelObject("\xEF\xBB\xBF\n{\n  \"a\": 1,\n  \"b\": [1, {\"c\": \"x\"}],\n  \"d\": \"q\\\"\"\n}\n");
        Check(Fields(r) == "a@3=1;b@4=[1, {\"c\": \"x\"}];d@5=\"q\\\"\";", "valid object is read whole with file lines");
        Check(r.issues.empty(), "valid object has no issues");
    }
    {
        // Cut short in the middle of a value.
        const auto r = SalvageTopLevelObject("{\n  \"a\": true,\n  \"b\": \"unterminated\n");
        Check(Fields(r) == "a@2=true;", "fields before a cut are kept");
        Check(Issues(r) == "U3:b;T4;", "cut value and missing brace are located");
    }
    {
        // A broken line between good ones.
        const auto r = SalvageTopLevelObject("{\r\n  \"a\": 1,\r\n  \"b\": tru,\r\n  garbage line\r\n  \"c\": 3\r\n}");
        Check(Fields(r) == "a@2=1;c@5=3;", "fields after damaged lines are kept (CRLF)");
        Check(Issues(r) == "U3:b;B4;", "bad literal and garbage line are located");
    }
    {
        // Missing commas between fields, and a duplicate key.
        const auto r = SalvageTopLevelObject("{\"a\": 1\n \"b\": 2\n\"a\": 9}");
        Check(Fields(r) == "a@1=1;b@2=2;", "missing comma keeps both fields, first duplicate wins");
        Check(Issues(r) == "C2:b;C3:a;", "each missing comma is located at the following field");
        const auto sameLine = SalvageTopLevelObject("{\"a\": 1 \"b\": 2,\n\"c\": 3}");
        Check(Fields(sameLine) == "c@2=3;" && Issues(sameLine) == "U1:a;",
              "text after a value on the same line makes it unreadable");
    }
    {
        // A damaged nested value whose closing brace is left behind.
        const auto r = SalvageTopLevelObject("{\n  \"a\": {\"x\": 1,\n  },\n  \"b\": 2\n}\n");
        Check(Fields(r) == "b@4=2;", "fields after a damaged nested value are kept");
        Check(Issues(r) == "U2:a;", "damaged nested value is skipped up to its closing brace");
    }
    {
        // Keys inside a damaged multi-line value are not read as settings.
        const auto object = SalvageTopLevelObject(
            "{\n  \"a\": {\n    \"workspaceRoot\": \"C:/x\",\n    \"bad\": tru,\n    \"w\": 2\n  },\n  \"b\": 2\n}\n");
        Check(Fields(object) == "b@7=2;" && Issues(object) == "U2:a;", "inner keys of a damaged object are skipped");
        const auto array = SalvageTopLevelObject(
            "{\n  \"list\": [\n    {\"noteFontPt\": 99},\n    oops\n  ],\n  \"b\": 2\n}\n");
        Check(Fields(array) == "b@6=2;" && Issues(array) == "U2:list;", "inner lines of a damaged array are skipped");
        // The closing brace is missing: the next key at the same indentation ends the value.
        const auto open = SalvageTopLevelObject("{\n  \"a\": {\n    \"x\": tru,\n  \"b\": 2\n}\n");
        Check(Fields(open) == "b@4=2;" && Issues(open) == "U2:a;", "an unclosed object ends at the next sibling key");
        // On the first line no indentation tells the value apart: the file's
        // last brace does not close it, so the following lines are still read.
        const auto first = SalvageTopLevelObject("{\"a\": {\"x\": tru,\n  \"b\": 2,\n  \"c\": 3\n}\n");
        Check(Fields(first) == "b@2=2;c@3=3;" && Issues(first) == "U1:a;",
              "an unclosed value on the first line does not swallow later fields");
        // A string cut by a line break inside the damaged value does not hide the rest.
        const auto cut = SalvageTopLevelObject("{\n  \"a\": {\n    \"x\": \"cut\n  },\n  \"b\": 2\n}\n");
        Check(Fields(cut) == "b@5=2;" && Issues(cut) == "U2:a;", "a string cut by a line break ends at the line");
    }
    {
        // A damaged occurrence followed by a readable one of the same key.
        const auto r = SalvageTopLevelObject("{\n  \"a\": 1x,\n  \"a\": 2\n}");
        Check(Fields(r) == "a@3=2;" && Issues(r) == "U2:a>3;", "unreadable value points at the readable one");
    }
    {
        Check(Issues(SalvageTopLevelObject("not json at all")) == "O1;B1;T1;", "text without an object is located");
        Check(Issues(SalvageTopLevelObject("")) == "T1;", "empty input is reported as cut short");
        Check(Issues(SalvageTopLevelObject("{\n  \"a\": 1,\n}")) == "B2;", "trailing comma is located");
        const auto missingColon = SalvageTopLevelObject("{\"a\" 1,\n\"b\": 2}");
        Check(Fields(missingColon) == "b@2=2;" && Issues(missingColon) == "U1:a;", "missing colon is located");
    }
    {
        // The rebuilt object is valid JSON and round-trips.
        const auto r = SalvageTopLevelObject("{\n  \"k\\u00e9y\": [1,\n 2],\n  \"broken\": ,\n  \"n\": null\n");
        const std::string rebuilt = json_salvage::BuildObject(r.fields);
        Check(json_fields::IsSyntacticallyValidJsonLite(rebuilt), "rebuilt object is valid JSON");
        const auto again = SalvageTopLevelObject(rebuilt);
        Check(again.fields.size() == r.fields.size() && again.issues.empty(), "rebuilt object reads back cleanly");
        Check(json_fields::IsSyntacticallyValidJsonLite(json_salvage::BuildObject({})), "empty rebuild is valid JSON");
    }
    if (g_failures == 0) std::printf("json_salvage_tests: ok\n");
    return g_failures == 0 ? 0 : 1;
}
