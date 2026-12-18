#include "core/json_salvage.h"

#include "core/json_fields.h"
#include "core/json_string.h"

#include <algorithm>
#include <map>
#include <utility>

namespace json_salvage {
namespace {

// Continue at the start of the next line.
std::size_t NextLine(const std::string& json, std::size_t pos) {
    const std::size_t newline = json.find('\n', pos);
    return newline == std::string::npos ? json.size() : newline + 1;
}

// Where reading resumes after a field whose value could not be read.  An
// object or array value may span lines: resuming on the next line would read
// its inner keys as settings of their own, so its lines are skipped up to the
// bracket that closes it, or up to a line that starts a key no further
// indented than the damaged field (its closing bracket is missing).
std::size_t SkipDamagedValue(const std::string& json, std::size_t fieldStart, std::size_t valueStart) {
    if (valueStart >= json.size() || (json[valueStart] != '{' && json[valueStart] != '[')) {
        return NextLine(json, fieldStart);
    }
    const std::size_t lineStart = json.rfind('\n', fieldStart);
    const std::size_t fieldIndent = fieldStart - (lineStart == std::string::npos ? 0 : lineStart + 1);
    int depth = 0;
    bool inString = false;
    bool escaped = false;
    for (std::size_t pos = valueStart; pos < json.size(); ++pos) {
        const char ch = json[pos];
        if (ch == '\n') {
            // A JSON string never holds a raw line break: a damaged one ends here.
            inString = false;
            escaped = false;
            std::size_t next = pos + 1;
            while (next < json.size() && (json[next] == ' ' || json[next] == '\t')) ++next;
            if (next < json.size() && json[next] == '"' && next - (pos + 1) <= fieldIndent) return next;
            continue;
        }
        if (inString) {
            if (escaped) {
                escaped = false;
            } else if (ch == '\\') {
                escaped = true;
            } else if (ch == '"') {
                inString = false;
            }
            continue;
        }
        if (ch == '"') {
            inString = true;
        } else if (ch == '{' || ch == '[') {
            ++depth;
        } else if ((ch == '}' || ch == ']') && --depth == 0) {
            // A value whose own closing bracket is missing takes the file's
            // last brace instead: then it closed nothing, and skipping to it
            // would lose every field that follows.  Read on line by line.
            std::size_t rest = pos + 1;
            json_fields::SkipJsonWhitespace(json, &rest);
            return rest < json.size() ? pos + 1 : NextLine(json, fieldStart);
        }
    }
    return json.size();  // the file ends inside the damaged value
}

class LineIndex {
public:
    explicit LineIndex(const std::string& text) {
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '\n') newlines_.push_back(i);
        }
    }
    // 1-based line of a byte offset.
    [[nodiscard]] std::size_t At(std::size_t offset) const {
        return 1 + static_cast<std::size_t>(
            std::lower_bound(newlines_.begin(), newlines_.end(), offset) - newlines_.begin());
    }
    [[nodiscard]] std::size_t Last() const { return newlines_.size() + 1; }

private:
    std::vector<std::size_t> newlines_;
};

} // namespace

Result SalvageTopLevelObject(const std::string& rawJson) {
    Result result;
    // Keep every line in place so that reported line numbers match the file:
    // only the byte-order mark is removed; whitespace is skipped while reading.
    std::string json = rawJson;
    if (json.size() >= 3 && static_cast<unsigned char>(json[0]) == 0xEF &&
        static_cast<unsigned char>(json[1]) == 0xBB && static_cast<unsigned char>(json[2]) == 0xBF) {
        json.erase(0, 3);
    }
    const LineIndex lines(json);
    std::map<std::string, std::size_t> keptLines;
    const auto report = [&](IssueKind kind, std::size_t offset, std::string key = {}) {
        result.issues.push_back({kind, lines.At(offset), std::move(key), 0});
    };

    std::size_t pos = 0;
    json_fields::SkipJsonWhitespace(json, &pos);
    if (pos >= json.size()) {
        result.issues.push_back({IssueKind::Truncated, lines.Last(), {}, 0});
        return result;
    }
    if (json[pos] == '{') {
        ++pos;
    } else {
        report(IssueKind::MissingOpenBrace, pos);  // read the fields that follow anyway
    }
    bool closed = false;
    std::size_t trailingComma = std::string::npos;  // a comma not yet followed by a field
    for (;;) {
        json_fields::SkipJsonWhitespace(json, &pos);
        if (pos >= json.size()) break;
        const char ch = json[pos];
        if (ch == '}') {
            // "1,}" is invalid JSON although every field was read.
            if (trailingComma != std::string::npos) report(IssueKind::BrokenText, trailingComma);
            trailingComma = std::string::npos;
            const std::size_t brace = pos++;
            json_fields::SkipJsonWhitespace(json, &pos);
            if (pos >= json.size()) {
                closed = true;
                break;
            }
            // A brace left over from a damaged nested value: keep reading the
            // fields after it.
            report(IssueKind::BrokenText, brace);
            if (json[pos] == ',') ++pos;
            continue;
        }
        if (ch == ',') {  // empty element, as in ",," or "{,"
            report(IssueKind::BrokenText, pos);
            ++pos;
            continue;
        }
        if (ch != '"') {
            report(IssueKind::BrokenText, pos);
            pos = NextLine(json, pos);
            continue;
        }
        trailingComma = std::string::npos;
        const std::size_t fieldStart = pos;
        std::string key;
        std::size_t cursor = pos;
        if (!json_fields::ParseJsonStringToken(json, &cursor, &key)) {
            report(IssueKind::BrokenText, fieldStart);
            pos = NextLine(json, fieldStart);
            continue;
        }
        json_fields::SkipJsonWhitespace(json, &cursor);
        const auto skipDamaged = [&](std::size_t valueStart) {
            report(IssueKind::UnreadableValue, fieldStart, key);
            pos = SkipDamagedValue(json, fieldStart, valueStart);
            json_fields::SkipJsonWhitespace(json, &pos);
            if (pos < json.size() && json[pos] == ',') ++pos;
        };
        if (cursor >= json.size() || json[cursor] != ':') {
            skipDamaged(cursor);
            continue;
        }
        ++cursor;
        json_fields::SkipJsonWhitespace(json, &cursor);
        const std::size_t valueStart = cursor;
        if (!json_fields::ParseJsonValueLite(json, &cursor, 0)) {
            skipDamaged(valueStart);
            continue;
        }
        const std::size_t valueEnd = cursor;
        json_fields::SkipJsonWhitespace(json, &cursor);
        const bool lineBreak = json.find('\n', valueEnd) < cursor;
        const bool ends = cursor >= json.size() || json[cursor] == ',' || json[cursor] == '}' ||
            (json[cursor] == '"' && lineBreak);
        if (!ends) {
            // Text right after the value, as in "12x": the value is not trusted.
            report(IssueKind::UnreadableValue, fieldStart, key);
            pos = NextLine(json, valueEnd);
            continue;
        }
        if (keptLines.emplace(key, lines.At(fieldStart)).second) {
            result.fields.push_back({key, json.substr(valueStart, valueEnd - valueStart), lines.At(fieldStart)});
        }
        pos = cursor;
        if (pos < json.size() && json[pos] == ',') {
            trailingComma = pos++;
        } else if (pos < json.size() && json[pos] == '"') {
            std::size_t nextKeyEnd = pos;
            std::string nextKey;
            if (!json_fields::ParseJsonStringToken(json, &nextKeyEnd, &nextKey)) nextKey.clear();
            report(IssueKind::MissingComma, pos, std::move(nextKey));
        }
    }
    if (!closed) result.issues.push_back({IssueKind::Truncated, lines.Last(), {}, 0});
    // Point an unreadable value to a readable occurrence of the same key.
    for (auto& issue : result.issues) {
        if (issue.kind != IssueKind::UnreadableValue) continue;
        const auto kept = keptLines.find(issue.key);
        if (kept != keptLines.end()) issue.keptLine = kept->second;
    }
    return result;
}

std::string BuildObject(const std::vector<Field>& fields) {
    std::string out = "{\n";
    for (std::size_t i = 0; i < fields.size(); ++i) {
        out += "  \"" + json_string::Escape(fields[i].key) + "\": " + fields[i].value;
        out += i + 1 < fields.size() ? ",\n" : "\n";
    }
    out += "}\n";
    return out;
}

} // namespace json_salvage
