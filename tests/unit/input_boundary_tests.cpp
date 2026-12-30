// Feeds truncated and mutated input to every parser of outside data. The runner
// links guarded_heap.cpp, so reading or writing one byte past a buffer, or after
// it was freed, ends the process.
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "clrop/json.h"
#include "core/json_fields.h"
#include "core/json_salvage.h"
#include "core/text_encoding.h"
#include "note/note_load_decode.h"
#include "readonly_viewer/mermaid_subset_parser.h"
#include "search/search_wire.h"

#include "office/docx_space_protection.cpp"

namespace localization {
std::wstring Text(std::wstring_view id) { return std::wstring(id); }
} // namespace localization

std::wstring UTF8ToWide(const std::string& text) {
    return text_encoding::DecodeUtf8Strict(text).value_or(std::wstring{});
}

namespace {

uint32_t NextRandom(uint32_t& state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

template <typename Text>
Text Mutate(const Text& seed, uint32_t round) {
    Text value = seed;
    uint32_t state = 0x9e3779b9u ^ (round * 0x85ebca6bu);
    for (unsigned count = 1u + NextRandom(state) % 4u; count > 0 && !value.empty(); --count) {
        const size_t at = NextRandom(state) % value.size();
        const auto offset = static_cast<std::ptrdiff_t>(at);
        switch (NextRandom(state) % 4u) {
        case 0: value[at] = static_cast<typename Text::value_type>(NextRandom(state)); break;
        case 1: value.erase(value.begin() + offset); break;
        case 2: value.insert(value.begin() + offset, static_cast<typename Text::value_type>(NextRandom(state))); break;
        case 3: value[at] = static_cast<typename Text::value_type>(NextRandom(state) % 2u ? 0xFF : 0); break;
        }
    }
    return value;
}

// Every prefix, then mutations. A copy of exact size puts the end of the input
// at the guard page.
template <typename Text, typename Parse>
void Exercise(const char* name, const Text& seed, uint32_t rounds, Parse parse) {
    for (size_t length = 0; length <= seed.size(); ++length) {
        Text exact(seed.begin(), seed.begin() + static_cast<std::ptrdiff_t>(length));
        exact.shrink_to_fit();
        parse(exact);
    }
    for (uint32_t round = 0; round < rounds; ++round) {
        Text exact = Mutate(seed, round);
        exact.shrink_to_fit();
        parse(exact);
    }
    std::cout << "  " << name << "\n" << std::flush;
}

void Append16(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value));
    out.push_back(static_cast<uint8_t>(value >> 8));
}
void Append32(std::vector<uint8_t>& out, uint32_t value) {
    Append16(out, value);
    Append16(out, value >> 16);
}

std::vector<uint8_t> MakePackage(const std::string& name, const std::string& content) {
    std::vector<uint8_t> out;
    const auto header = [&](bool central) {
        Append32(out, central ? 0x02014b50u : 0x04034b50u);
        if (central) Append16(out, 20);
        Append16(out, 20); Append16(out, 0); Append16(out, 0); Append32(out, 0);
        Append32(out, crc32(0, reinterpret_cast<const Bytef*>(content.data()), static_cast<uInt>(content.size())));
        Append32(out, static_cast<uint32_t>(content.size()));
        Append32(out, static_cast<uint32_t>(content.size()));
        Append16(out, static_cast<uint32_t>(name.size())); Append16(out, 0);
        if (central) { Append16(out, 0); Append16(out, 0); Append16(out, 0); Append32(out, 0); Append32(out, 0); }
        out.insert(out.end(), name.begin(), name.end());
    };
    header(false);
    out.insert(out.end(), content.begin(), content.end());
    const auto start = static_cast<uint32_t>(out.size());
    header(true);
    const auto size = static_cast<uint32_t>(out.size()) - start;
    Append32(out, 0x06054b50u); Append16(out, 0); Append16(out, 0); Append16(out, 1); Append16(out, 1);
    Append32(out, size); Append32(out, start); Append16(out, 0);
    return out;
}

} // namespace

int main() {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    constexpr uint32_t kRounds = 1500;
    int failures = 0;

    const std::string clropSeed =
        R"({"version":1,"pdf_id":{"path":"s\u3042\ud83d\ude00.pdf","size":42,"page_count":1},"pages":[{"page":0,"items":[)"
        R"({"type":"text","id":"a","content":"hello","bbox":[1,2,3,4]},{"type":"line","id":"b","points":[[1.5e1,-2],[3,4]],"x":null,"y":true}]}]})";
    Exercise("CLROP", clropSeed, kRounds, [](const std::string& input) {
        clrop::Document document;
        std::wstring error;
        (void)clrop::ParseClropFromJson(input, document, error);
    });

    const std::string settingsSeed =
        R"({"a":"x\u3042\n","list":["p","q\"r"],"n":-1.5e+3,"o":{"k":[true,false,null]},"last":"C:\\dir"})";
    Exercise("settings JSON", settingsSeed, kRounds, [](const std::string& input) {
        (void)json_fields::IsSyntacticallyValidJsonLite(input);
        (void)json_fields::CollectTopLevelJsonObjectKeys(input);
        for (const char* key : {"a", "list", "last", "missing"}) {
            (void)json_fields::ParseJsonStringField(input, key);
            (void)json_fields::ParseJsonStringArrayField(input, key);
            std::string edited = input;
            (void)json_fields::RemoveJsonStringOrArrayField(edited, key);
        }
        const auto salvaged = json_salvage::SalvageTopLevelObject(input);
        (void)json_salvage::BuildObject(salvaged.fields);
    });

    for (const std::string& seed : {std::string("plain \xE3\x81\x82\xF0\x9F\x98\x80 text\r\n"),
                                    std::string("\xFF\xFE" "a\0\x42\x30\x3D\xD8\x00\xDE", 10),
                                    std::string("\xFE\xFF\0a\x30\x42\xD8\x3D\xDE\x00", 10),
                                    std::string("\x82\xA0\x83\x5C\n")}) {
        Exercise("note bytes", seed, kRounds, [](const std::string& input) {
            for (const wchar_t* path : {L"C:\\w\\note.clro", L"C:\\w\\note.md", L"C:\\w\\note.txt"}) {
                text_encoding::DecodedText text;
                std::wstring error;
                const wchar_t* errorId = nullptr;
                (void)note_load_decode::Decode(path, input, &text, &error, &errorId);
            }
        });
    }

    const std::wstring mermaidSeed =
        L"flowchart TD\n  A[\"start\"] -->|yes| B{choice}\n  B -.-> C((end))\n  subgraph s [title]\n  C ==> D\n  end\n%% c\n";
    Exercise("Mermaid", mermaidSeed, kRounds, [](const std::wstring& input) {
        (void)textviewer::mermaid::ParseFlowchart(input);
    });

    search::Writer writer;
    writer.Put<uint32_t>(search::kRequestVersion);
    writer.Text(L"needle");
    writer.Put<uint64_t>(7);
    writer.Text(L"C:\\w\\a.md");
    Exercise("search record", writer.bytes, kRounds, [](const std::string& input) {
        try {
            search::Reader reader(input);
            (void)reader.Get<uint32_t>();
            (void)reader.Text();
            (void)reader.Get<uint64_t>();
            (void)reader.Text();
            reader.End();
        } catch (const std::runtime_error&) {
        }
    });

    const std::string relationship = R"(<Relationships><Relationship Id="r" Target="x" TargetMode="MODE"/></Relationships>)";
    const auto accepts = [](const std::vector<uint8_t>& package) {
        std::wstring error;
        return office::ValidateOfficePackageBytesForOfflineConversion(package, &error);
    };
    const auto withMode = [&](const std::string& mode) {
        std::string xml = relationship;
        return xml.replace(xml.find("MODE"), 4, mode);
    };
    const std::string name = "word/_rels/document.xml.rels";
    if (!accepts(MakePackage(name, withMode("Internal")))) { ++failures; std::cerr << "internal link refused\n"; }
    if (!accepts(MakePackage(name, "\xEF\xBB\xBF" + withMode("Internal")))) { ++failures; std::cerr << "UTF-8 mark refused\n"; }
    std::string wide("\xFF\xFE", 2);
    for (const char c : withMode("External")) { wide.push_back(c); wide.push_back('\0'); }
    for (const std::string& xml : {withMode("External"), withMode("Ext&#101;rnal"), wide, wide.substr(2)}) {
        if (accepts(MakePackage(name, xml))) { ++failures; std::cerr << "external link accepted\n"; }
    }
    Exercise("Office package", MakePackage(name, withMode("Internal")), kRounds, [&](const std::vector<uint8_t>& input) {
        (void)accepts(input);
    });
    Exercise("DOCX text", std::string("<w:document><w:t xml:space=\"preserve\">a\xE3\x80\x80\xE5\xB0\x8F</w:t>"
                                      "<w:rFonts w:ascii=\"Calibri\"/></w:document>"), 400, [](const std::string& input) {
        (void)office::ProtectJapaneseTokensAfterIdeographicSpaceUtf8(input);
        (void)office::TransformDocxWordXmlForConversion("word/document.xml", input);
    });

    if (failures != 0) {
        std::cerr << "Input boundary tests failed: " << failures << "\n";
        return 1;
    }
    std::cout << "Input boundary tests passed.\n";
    return 0;
}
