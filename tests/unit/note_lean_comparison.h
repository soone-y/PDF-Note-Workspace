#pragma once

#include "note/note_input_assist.h"
#include "note/note_link_markup.h"
#include "note/note_markdown_escape.h"
#include "note/note_visible_text.h"
#include "note/note_syntax_lexical.h"
#include "note_lean_style.h"

// NoteVectors.lean emits length-prefixed decimal UTF-16 fields, including
// isolated surrogates. Never pass those through the console encoding.
namespace note_lean {
[[nodiscard]] inline bool ReadField(std::wstring& field) {
    unsigned size;
    if (!(std::cin >> size) || size > 4096) return false;
    field.clear();
    for (unsigned i = 0; i < size; ++i) {
        unsigned unit;
        if (!(std::cin >> unit) || unit > 65535) return false;
        field.push_back(static_cast<wchar_t>(unit));
    }
    return true;
}

[[nodiscard]] inline bool CheckPositions(std::wstring_view raw, size_t visibleLength) {
    std::wstring before, offsets;
    if (!ReadField(before) || !ReadField(offsets) ||
        before.size() != raw.size() + 2 || offsets.size() != visibleLength + 2) return false;
    for (size_t i = 0; i < before.size(); ++i) {
        if (note::VisibleCharsBeforeRawOffset(raw, i, true, true) != before[i]) return false;
    }
    for (size_t i = 0; i < offsets.size(); ++i) {
        if (note::RawOffsetForVisibleCharCount(raw, i, true, true) != offsets[i]) return false;
    }
    return true;
}

[[nodiscard]] inline bool CheckUnits(const std::wstring& raw, const std::wstring& visible,
                                     const std::wstring& widths) {
    if (note::DecodeMarkdownEscapes(raw, true) != visible || widths.size() != visible.size() ||
        !CheckPositions(raw, visible.size())) return false;
    size_t pos = 0;
    for (size_t width : widths) {
        if (!width || width > raw.size() - pos ||
            note::MarkdownEscapeLength(raw, pos, true) != (width == 1 ? 0 : width)) return false;
        pos += width;
        if (raw[pos - 1] == L'*' &&
            note::IsMarkdownDelimiterEscaped(raw, pos - 1, true) != (width > 1)) return false;
    }
    return pos == raw.size();
}

// Each generated paragraph contains at most one inline construct. Compare
// its original source range even when export would hide an offset error.
[[nodiscard]] inline bool CheckSyntax(const note::NoteDocument& doc, std::wstring_view raw) {
    std::wstring expected;
    if (!ReadField(expected) || raw.empty() || raw.back() != L'\n') return false;
    raw.remove_suffix(1);
    if (expected.size() != 3 || expected[1] > expected[2] || expected[2] > raw.size()) return false;
    const auto matches = [&](note::Span span) {
        return span.start.value == expected[1] && span.end.value == expected[2];
    };
    const auto body = raw.substr(expected[1], expected[2] - expected[1]);
    if (doc.math_spans.size() != (expected[0] == L'$' ? 1u : 0u)) return false;
    if (!doc.math_spans.empty()) {
        const auto& math = doc.math_spans.front();
        if (!matches(math.content_span) || math.normalized_tex != body) return false;
    }
    size_t overlays = 0;
    for (const auto& node : doc.inlines) {
        if (node.kind == note::InlineKind::Emphasis || node.kind == note::InlineKind::Strong)
            return false;
        if (node.kind != note::InlineKind::Link && node.kind != note::InlineKind::Code) continue;
        if (!matches(node.span)) return false;
        ++overlays;
        if (node.kind == note::InlineKind::Code) {
            if (expected[0] != L'`') return false;
        } else {
            std::wstring dest;
            if (expected[0] != L'[' || !ReadField(dest) || node.target != dest ||
                !CheckPositions(raw, note::DecodeMarkdownEscapes(body, true).size())) return false;
        }
    }
    return overlays == (expected[0] == L'[' || expected[0] == L'`' ? 1u : 0u);
}

[[nodiscard]] inline bool CheckDocument(const std::wstring& raw, const std::wstring& markdown,
                                       const std::wstring& fragment) {
    const auto model = note::MakeNoteTextModel({L"test.clro", L""}, raw, 1);
    const auto doc = note::ParseNoteDocument(model);
    if (note::NoteDocumentHasFatalParseFailure(doc) || !CheckSyntax(doc, raw)) return false;
    const auto md = note::ExportMarkdown(model, doc, {});
    const auto html = note::ExportHtml(model, doc, {});
    if (md == TestWideToUTF8(markdown) && !fragment.empty() &&
        html.find(TestWideToUTF8(fragment)) != std::string::npos) return true;
    std::cerr << "Markdown: " << md.value_or("<failed>") << " expected: " << TestWideToUTF8(markdown)
              << " HTML fragment: " << TestWideToUTF8(fragment) << '\n';
    return false;
}
// Five integers per range: kind, UTF-16 start/end, fence width, parent
// start plus one (zero for a root). Preserve duplicate spans, ignore order.
[[nodiscard]] inline bool CheckNested(const std::wstring& raw, const std::wstring& expected) {
    using Range = std::array<size_t, 5>;
    if (expected.size() % 5 != 0) return false;
    std::vector<Range> actual, wanted;
    for (size_t i = 0; i < expected.size(); i += 5) {
        wanted.push_back({expected[i], expected[i+1], expected[i+2], expected[i+3], expected[i+4]});
    }
    const auto model = note::MakeNoteTextModel({L"nested.clro", L""}, raw, 1);
    const auto doc = note::ParseNoteDocument(model);
    if (note::NoteDocumentHasFatalParseFailure(doc) || model.raw != raw) return false;
    const auto add = [&](wchar_t kind, note::Span span) {
        actual.push_back({kind, span.start.value, span.end.value, 0, 0});
    };
    for (const auto& block : doc.blocks) {
        if (block.kind != note::BlockKind::FencedContainer) continue;
        size_t parent = 0;
        if (block.parent != static_cast<size_t>(-1)) {
            if (block.parent >= doc.blocks.size() ||
                doc.blocks[block.parent].kind != note::BlockKind::FencedContainer) return false;
            parent = doc.blocks[block.parent].span.start.value + 1;
        }
        actual.push_back({block.fence_closed ? L'C' : L'O', block.span.start.value,
                          block.span.end.value, block.fence_marker_count, parent});
    }
    for (const auto& style : doc.style_spans) {
        switch (style.kind) {
        case note::StyleKind::Bold: add(L'b', style.span); break;
        case note::StyleKind::Italic: add(L'i', style.span); break;
        case note::StyleKind::Underline: add(L'u', style.span); break;
        default: return false;
        }
    }
    for (const auto& node : doc.inlines) {
        if (node.kind == note::InlineKind::Code) add(L'K', node.span);
    }
    for (const auto& math : doc.math_spans) {
        switch (math.delimiter) {
        case note::MathDelimiter::DoubleDollar: add(L'$', math.content_span); break;
        case note::MathDelimiter::BackslashParen: add(L'(', math.content_span); break;
        case note::MathDelimiter::BackslashBracket: add(L'[', math.content_span); break;
        case note::MathDelimiter::MathTag: add(L'M', math.content_span); break;
        case note::MathDelimiter::LegacyMathTag: add(L'm', math.content_span); break;
        default: return false;
        }
    }
    for (const auto& diagnostic : doc.diagnostics) {
        if (diagnostic.code == L"NOTE-E-MATH-TAG") add(L'E', diagnostic.span);
    }
    std::sort(actual.begin(), actual.end());
    std::sort(wanted.begin(), wanted.end());
    if (actual == wanted) return true;
    for (const auto* ranges : {&wanted, &actual}) {
        std::cerr << (ranges == &wanted ? "expected" : "actual");
        for (const auto& r : *ranges)
            std::cerr << ' ' << static_cast<char>(r[0]) << '[' << r[1] << ',' << r[2]
                      << ") width=" << r[3] << " parent=" << r[4];
        std::cerr << '\n';
    }
    return false;
}
// The lexical result and the document decision are separate: a malformed
// opener may be recognized and consumed without creating a math span.
[[nodiscard]] inline bool CheckMathTag(const std::wstring& raw, const std::wstring& expected,
                                      bool checkDocument) {
    if (expected.empty()) return false;
    const size_t start = expected[0];
    note::NoteMathOpenTag tag;
    if (!note::TryParseNoteMathOpenTag(raw, {start}, &tag))
        return !checkDocument && expected.size() == 1;
    if ((checkDocument ? expected.size() < 9 : expected.size() != 7) || tag.end.value <= start ||
        tag.end.value > raw.size() || tag.end.value != expected[1] ||
        tag.complete != expected[2] || tag.self_closing != expected[3] ||
        tag.valid_attributes != expected[4] || tag.unknown_attributes != expected[5]) return false;
    const wchar_t display = tag.display == note::NoteMathTagDisplay::Automatic ? L'A' :
        tag.display == note::NoteMathTagDisplay::Inline ? L'I' : L'B';
    if (expected[6] != display) return false;
    if (!checkDocument) return true;
    const auto model = note::MakeNoteTextModel({L"attr.clro", L""}, raw, 1);
    const auto doc = note::ParseNoteDocument(model);
    if (note::NoteDocumentHasFatalParseFailure(doc) || model.raw != raw) return false;
    size_t errors = 0, warnings = 0;
    for (const auto& d : doc.diagnostics) {
        if (d.code == L"NOTE-E-MATH-TAG") {
            if (d.span.start.value != start || d.span.end.value != raw.size()) return false;
            ++errors;
        } else if (d.code == L"NOTE-W-MATH-TAG-ATTRIBUTE") {
            if (d.span.start.value != start || d.span.end != tag.end) return false;
            ++warnings;
        }
    }
    if (warnings != expected[8]) return false;
    if (expected[7] == L'E') return errors == 1 && doc.math_spans.empty() && expected.size() == 9;
    if (errors || doc.math_spans.size() != 1) return false;
    const auto& math = doc.math_spans.front();
    return (math.kind == note::MathKind::Block ? L'B' : L'I') == expected[7] &&
        math.content_span.start == tag.end && math.content_span.end.value + 7 == raw.size() &&
        math.normalized_tex == std::wstring_view(expected).substr(9);
}

// Each paragraph is p<...>x</>z. Keep repeated attributes and their order.
[[nodiscard]] inline bool CheckAttributes(const std::wstring& raw, const std::wstring& expected) {
    const auto model = note::MakeNoteTextModel({L"attr.clro", L""}, raw, 1);
    const auto doc = note::ParseNoteDocument(model);
    if (note::NoteDocumentHasFatalParseFailure(doc) || raw.size() < 5) return false;
    std::wstring actual;
    for (const auto& s : doc.style_spans) {
        if (s.span.start.value + 5 != raw.size() || s.span.end.value + 4 != raw.size()) return false;
        switch (s.kind) {
        case note::StyleKind::Bold: actual += L'b'; break;
        case note::StyleKind::Italic: actual += L'i'; break;
        case note::StyleKind::Underline: actual += L'u'; break;
        case note::StyleKind::Strike: actual += L'x'; break;
        case note::StyleKind::FontSize: actual += L's'; break;
        case note::StyleKind::FontFamily: actual += L'f'; break;
        case note::StyleKind::LinkId: actual += L'l'; break;
        case note::StyleKind::LinkUnderline: actual += L'U'; break;
        case note::StyleKind::LinkAccent: actual += L'A'; break;
        default: return false;
        }
        if (s.value.size() > 4096) return false;
        actual += static_cast<wchar_t>(s.value.size());
        actual += s.value;
    }
    return actual == expected;
}

[[nodiscard]] inline bool CheckFence(const std::wstring& raw, const std::wstring& expected) {
    if (expected.size() != 8) return false;
    note::NoteContainerFenceRun container;
    const bool found = note::TryParseNoteContainerFenceRun(raw, &container);
    if (found != (expected[0] != 0) || (found &&
        (container.marker_count != expected[0] || container.info_span.start.value != expected[1] ||
         container.info_span.end.value != expected[2]))) return false;
    for (size_t i = 0; i < 2; ++i) {
        note::NoteCodeFenceRun code;
        const bool match = note::TryParseNoteCodeFenceRun(raw, {0}, {raw.size()}, i != 0, &code);
        if (match != (expected[3+i] != 0) ||
            (match && (code.marker_count != expected[3+i] || code.marker != expected[5]))) return false;
    }
    const auto title = note::NoteFenceTitleSpan(raw, found);
    return title.start.value == expected[6] && title.end.value == expected[7];
}
[[nodiscard]] inline bool CheckAssist(std::wstring text, const std::wstring& expected) {
    using Action = note::InputAssistAction;
    constexpr Action actions[] = {Action::Apply, Action::Apply, Action::Apply, Action::Bullet,
                                  Action::Quote, Action::Escape, Action::Escape, Action::PageReference};
    std::wstring draft, params;
    if (!ReadField(draft) || !ReadField(params) || params.size() != 6 ||
        params[0] >= std::size(actions) || params[1] > text.size() || params[2] > text.size()) return false;
    const auto action = actions[params[0]];
    const auto plan = note::PlanInputAssistEdit(action, params[1], params[2], !draft.empty());
    if (plan.start != params[3] || plan.end != params[4] || plan.useDraft != (params[5] != 0)) return false;

    std::wstring snippet;
    if (action == Action::PageReference) snippet = L"PDF p.2: 本.pdf";
    else if (action == Action::Escape) snippet = params[0] == 5 ? L"!/" : L"\\";
    else {
        const auto body = plan.useDraft ? draft : text.substr(plan.start, plan.end - plan.start);
        if (!plan.acceptsBody(body)) return false;
        if (plan.start < plan.end && plan.acceptsBody(body.substr(0, body.size() - 1))) return false;
        if (!body.empty()) {
            auto truncated = body;
            truncated.back() = L'\0';
            if (plan.acceptsBody(truncated)) return false;
        }
        note::InputAssistFormat format;
        if (params[0] == 1) format.bold = true;
        if (params[0] == 2) {
            format.heading_level = 7;
            format.bold = format.italic = format.strike = true;
            format.attributes = {L"u", L"c=red"};
        }
        if (action == Action::Apply && body.empty()) return text == expected;
        snippet = action == Action::Apply ? note::BuildInputAssistSnippet(body, format)
            : note::PrefixInputAssistLines(body, action == Action::Quote);
        if (action != Action::Apply || format.heading_level > 0)
            snippet = note::FrameInputAssistBlock(std::move(snippet),
                plan.start ? text[plan.start - 1] : 0, plan.end < text.size() ? text[plan.end] : 0);
    }
    text.replace(plan.start, plan.end - plan.start, snippet);
    return text == expected;
}

[[nodiscard]] inline bool CheckPendingLink(const std::wstring& text, const std::wstring& expected) {
    std::wstring id, args;
    if (!ReadField(id) || !ReadField(args) || args.size() != 8 || args[5] > 2) return false;
    note::NoteMetadata metadata{args[3] ? L"test.clro" : L"test.md", L""};
    metadata.clro_ascii_only = args[4] != 0;
    const auto plan = note::PlanPendingLinkEdit(text, args[0], args[1], id, args[2] != 0, metadata);
    if (!plan) return args[5] == 0 && text == expected;
    if (args[5] == 0 || plan->position != args[6] || plan->anchor != args[7] ||
        (args[5] == 2) != plan->attribute.empty() || plan->position > text.size()) return false;
    auto extra = plan->attribute;
    if (extra.empty()) {
        note::InputAssistFormattingInput input;
        input.link_id = id;
        extra = note::BuildInputAssistSnippet(L"点", note::BuildInputAssistFormat(input));
        if (plan->prefixSpace) extra.insert(0, 1, L' ');
    }
    auto after = text;
    after.insert(plan->position, extra);
    if (after != expected || after.erase(plan->position, extra.size()) != text) return false;
    if (args[5] == 2) return true;

    // Undo the coordinate shift on every previous style, including a
    // surrounding style whose start is before the insertion point.
    const auto a = note::ParseNoteDocument(note::MakeNoteTextModel(metadata, text, 1));
    auto b = note::ParseNoteDocument(note::MakeNoteTextModel(metadata, expected, 2));
    if (note::NoteDocumentHasFatalParseFailure(a) || note::NoteDocumentHasFatalParseFailure(b) ||
        a.style_spans.empty() || b.style_spans.size() != a.style_spans.size() + 1) return false;
    const auto added = std::find_if(b.style_spans.begin(), b.style_spans.end(), [&](const auto& s) {
        return s.kind == note::StyleKind::LinkId && s.value == id &&
            s.span.start.value == plan->anchor && s.span.end.value == plan->anchor + 2;
    });
    if (added == b.style_spans.end()) return false;
    b.style_spans.erase(added);
    auto originalPos = [&](size_t p) { return p > plan->position ? p - extra.size() : p; };
    for (size_t i = 0; i < a.style_spans.size(); ++i) {
        const auto& old = a.style_spans[i];
        const auto& now = b.style_spans[i];
        if (old.kind != now.kind || old.value != now.value ||
            old.span.start.value != originalPos(now.span.start.value) ||
            old.span.end.value != originalPos(now.span.end.value)) return false;
    }
    return true;
}
} // namespace note_lean

[[nodiscard]] inline int CompareLeanNotes() {
    // Windows PowerShell can prepend a UTF-8 BOM to native stdin.
    if (std::cin.peek() == 0xef) {
        std::cin.get();
        if (std::cin.get() != 0xbb || std::cin.get() != 0xbf) return 1;
    }
    size_t links = 0, assists = 0, units = 0, docs = 0, nested = 0;
    std::array<size_t, 4> lexical{};
    std::array<size_t, 5> styleCounts{};
    std::string kind;
    std::wstring raw, expected, extra;
    while (std::cin >> kind && kind != "end") {
        if (!note_lean::ReadField(raw) || !note_lean::ReadField(expected)) return 1;
        if (kind == "link") {
            ++links;
            if (!note_lean::CheckPendingLink(raw, expected)) {
                std::cerr << "Lean mismatch pending link " << links << ": " << TestWideToUTF8(raw) << '\n';
                return 1;
            }
            continue;
        }
        if (kind == "assist") {
            ++assists;
            if (!note_lean::CheckAssist(raw, expected)) {
                std::cerr << "Lean mismatch assist " << assists << '\n';
                return 1;
            }
            continue;
        }
        if (kind == "colour" || kind == "size" || kind == "cascade" || kind == "wide" || kind == "fold") {
            const size_t group = kind == "colour" ? 0 : kind == "size" ? 1 :
                kind == "cascade" ? 2 : kind == "wide" ? 3 : 4;
            ++styleCounts[group];
            std::wstring target, readerColours;
            if (group == 2 && (!note_lean::ReadField(extra) || !note_lean::ReadField(target) ||
                               !note_lean::ReadField(readerColours))) return 1;
            const bool ok = group == 0 ? note_lean::CheckColour(raw, expected) :
                group == 1 ? note_lean::CheckSize(raw, expected) :
                group == 2 ? note_lean::CheckCascade(raw, expected, extra, target) &&
                             note_lean::CheckReaderColours(raw, readerColours) :
                group == 3 ? note_lean::CheckWide(raw, expected) :
                             note_lean::CheckFold(raw, expected, styleCounts[group] - 1);
            if (!ok) {
                std::cerr << "Lean mismatch " << kind << ' ' << styleCounts[group];
                if (kind != "fold") std::cerr << ": " << TestWideToUTF8(raw.substr(0, 160));
                std::cerr << '\n';
                return 1;
            }
            continue;
        }
        if (kind == "mathlex" || kind == "mathdoc" || kind == "attrs" || kind == "fence") {
            const size_t group = kind == "mathlex" ? 0 : kind == "mathdoc" ? 1 : kind == "attrs" ? 2 : 3;
            ++lexical[group];
            const bool ok = group < 2 ? note_lean::CheckMathTag(raw, expected, group == 1) :
                group == 2 ? note_lean::CheckAttributes(raw, expected) : note_lean::CheckFence(raw, expected);
            if (!ok) {
                std::cerr << "Lean mismatch " << kind << ' ' << lexical[group] << ": "
                          << TestWideToUTF8(raw) << "\nExpected:";
                for (auto c : expected) std::cerr << ' ' << static_cast<unsigned>(c);
                std::cerr << '\n';
                return 1;
            }
            continue;
        }
        if (kind == "nested") {
            ++nested;
            if (!note_lean::CheckNested(raw, expected)) {
                std::cerr << "Nested case " << nested << ": " << TestWideToUTF8(raw) << '\n';
                return 1;
            }
            continue;
        }
        if (!note_lean::ReadField(extra)) return 1;
        if (kind == "units") ++units;
        else if (kind == "doc") ++docs;
        else return 1;
        if (!(kind == "units" ? note_lean::CheckUnits(raw, expected, extra)
                              : note_lean::CheckDocument(raw, expected, extra))) {
            std::cerr << "Lean mismatch at row " << units + docs << ", UTF-16:";
            for (auto c : raw) std::cerr << ' ' << static_cast<unsigned>(c);
            std::cerr << '\n';
            return 1;
        }
    }
    size_t expectedUnits, expectedDocs, expectedNested;
    if (kind != "end" || !(std::cin >> expectedUnits >> expectedDocs >> expectedNested) ||
        !units || !docs || !nested || units != expectedUnits || docs != expectedDocs ||
        nested != expectedNested) return 1;
    for (size_t count : lexical) {
        size_t declared;
        if (!count || !(std::cin >> declared) || count != declared) return 1;
    }
    for (size_t count : styleCounts) {
        size_t declared;
        if (!count || !(std::cin >> declared) || count != declared) return 1;
    }
    size_t declaredAssists;
    if (!assists || !(std::cin >> declaredAssists) || assists != declaredAssists) return 1;
    size_t declaredLinks;
    if (!links || !(std::cin >> declaredLinks) || links != declaredLinks) return 1;
    if (styleCounts[4] != 64 || std::cin >> kind) return 1;
    std::cout << "Lean pending link PASS: " << links << " edits\n";
    std::cout << "Lean assist PASS: " << assists << " edits\n";
    std::cout << "Lean comparison PASS: " << units << " sequences, " << docs << " documents, "
              << nested << " nested/delimiter cases\n";
    std::cout << "Lean lexical PASS: " << lexical[0] << " openers, " << lexical[1]
              << " math documents, " << lexical[2] << " style combinations, "
              << lexical[3] << " fence lines\n";
    std::cout << "Lean style PASS: " << styleCounts[0] << " colours, " << styleCounts[1]
              << " sizes, " << styleCounts[2] << " cascades, " << styleCounts[3]
              << " fullwidth documents, 65536 code units\n";
    return 0;
}
