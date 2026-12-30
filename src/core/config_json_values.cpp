#include "core/config_json_values.h"

#include "core/json_fields.h"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>
#include <regex>

namespace config_json_values {
using json_fields::ParseJsonStringField;

namespace {

// The value of a member of the outermost object only; a member of the same name
// inside a nested object or a string is not taken for it.
std::optional<std::string> RawFieldValue(const std::string& json, const std::string& key) {
    std::size_t start = 0, end = 0;
    if (!json_fields::FindJsonFieldValueRange(json, key, &start, &end) || end <= start) return std::nullopt;
    return json.substr(start, end - start);
}

} // namespace

std::optional<double> ParseJsonDoubleField(const std::string& json, const std::string& key) {
    const auto raw = RawFieldValue(json, key);
    static const std::regex number(R"(-?\d+(\.\d+)?([eE][+-]?\d+)?)");
    if (!raw || !std::regex_match(*raw, number)) return std::nullopt;
    double value = 0.0;
    const auto parsed = std::from_chars(raw->data(), raw->data() + raw->size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != raw->data() + raw->size() || !std::isfinite(value)) return std::nullopt;
    return value;
}

// Accepts 1e3 and 2.0, which are integers in JSON, but not 1.9.
std::optional<int> ParseJsonIntField(const std::string& json, const std::string& key) {
    const auto value = ParseJsonDoubleField(json, key);
    if (!value || std::trunc(*value) != *value || *value < std::numeric_limits<int>::min() ||
        *value > std::numeric_limits<int>::max()) return std::nullopt;
    return static_cast<int>(*value);
}

std::optional<bool> ParseJsonBoolField(const std::string& json, const std::string& key) {
    const auto raw = RawFieldValue(json, key);
    if (!raw || (*raw != "true" && *raw != "false")) return std::nullopt;
    return *raw == "true";
}

std::optional<int> ParseJsonColor(const std::string& json, const std::string& key) {
    auto text = ParseJsonStringField(json, key);
    if (!text) return std::nullopt;
    if (!text->empty() && text->front() == '#') text->erase(0, 1);
    if (text->size() != 6) return std::nullopt;
    int value = 0;
    const auto parsed = std::from_chars(text->data(), text->data() + text->size(), value, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != text->data() + text->size() || value < 0) return std::nullopt;
    return value;
}

std::optional<COLORREF> ParseJsonColorField(const std::string& json, const std::string& key) {
    const auto value = ParseJsonColor(json, key);
    if (!value) return std::nullopt;
    return RGB((*value >> 16) & 0xFF, (*value >> 8) & 0xFF, *value & 0xFF);
}

std::string ColorToHex(COLORREF c) {
    char buf[8]{};
    std::snprintf(buf, sizeof(buf), "%06X", (GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c));
    return std::string("#") + buf;
}

} // namespace config_json_values
