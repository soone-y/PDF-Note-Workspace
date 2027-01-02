#pragma once

#include "note/note_clro_markdown.h"
#include "note/note_markup_color.h"
#include "readonly_viewer/reader_math.h"
#include "note_font_size_regression.h"

namespace note_lean {
[[nodiscard]] inline bool CheckColour(const std::wstring& raw, const std::wstring& expected) {
    const auto color = note::ResolveNoteMarkupColor(raw);
    const wchar_t kind = color.kind == note::NoteMarkupColorKind::Explicit ? L'R' :
        color.kind == note::NoteMarkupColorKind::HighContrast ? L'H' : L'I';
    return expected.size() == 4 && kind == expected[0] &&
        color.rgb == (uint32_t(expected[1]) << 16 | uint32_t(expected[2]) << 8 | expected[3]);
}

[[nodiscard]] inline bool CheckSize(const std::wstring& raw, const std::wstring& expected) {
    if (expected.size() != 6) return false;
    note::NoteRenderSourceLinePlan line;
    line.decoration.heading_level = expected[1];
    note::NoteRenderSourceRun run;
    run.heading_level = expected[2];
    for (size_t pos = 0; pos < raw.size();) {
        const auto end = raw.find(L'|', pos);
        run.styles.push_back({note::StyleKind::FontSize, raw.substr(pos, end - pos)});
        if (end == std::wstring::npos) break;
        pos = end + 1;
    }
    note::NoteRenderFinalRunFontStyle result;
    if (!note::ResolveNoteRenderFinalRunFontStyle(line, run, expected[0], &result)) return false;
    if (result.font_height_px == expected[3] && result.font_size_specified == expected[4] &&
        result.overrides_font_height == expected[5]) return true;
    std::cerr << "Base " << int(expected[0]) << " height " << result.font_height_px
              << " expected " << int(expected[3]) << '\n';
    return false;
}

// Each visible run carries two optional RGB triples. An absent colour
// leaves the reader's paper or ink in charge, even when its RGB is black.
[[nodiscard]] inline bool CheckReaderColours(const std::wstring& raw, std::wstring_view expected) {
    const auto reader = readonly_viewer::CollectReaderMath(
        L"styles.clro", raw, readonly_viewer::ReaderMathSource::Note);
    if (!reader || expected.size() != 24) return false;
    size_t pos = 0;
    for (const auto& run : reader->inlineRuns) {
        if (run.kind == ReaderInlineRun::Kind::Hidden) continue;
        if (pos + 8 > expected.size()) return false;
        for (const auto actual : {run.textColor, run.backColor}) {
            const auto wanted = expected[pos] ?
                RGB(expected[pos+1], expected[pos+2], expected[pos+3]) : kReaderNoColor;
            if (actual != wanted) {
                std::cerr << "Reader colour " << pos / 4 << " got " << actual << " expected " << wanted << '\n';
                return false;
            }
            pos += 4;
        }
    }
    return pos == expected.size();
}

// Against a flat, explicit Lean rendering, compare both pixels and the
// link targets of all three runs. The theme is fixed only in this memory DC.
[[nodiscard]] inline bool CheckCascade(const std::wstring& raw, const std::wstring& flat,
                                       const std::wstring& htmlFragment, const std::wstring& target) {
    note_font_test::Surface surface;
    if (!surface.valid()) return false;
    LOGFONTW description{};
    description.lfHeight = -16;
    description.lfQuality = NONANTIALIASED_QUALITY;
    std::copy_n(L"Segoe UI", 9, description.lfFaceName);
    note_font_test::Font font(surface.dc, description);
    if (!font.valid()) return false;
    const auto render = [&](const std::wstring& text, std::vector<uint32_t>& pixels,
                            std::vector<std::wstring>& links) {
        note::NoteTextCore core;
        core.Reset(note::NoteId{15000}, {L"styles.clro", L"styles"}, text, 1, 1);
        note::NoteRenderFinalCompleteBuildInput input;
        input.content_kind = note::NoteContentKind::Markdown;
        input.layout_key = {384, 96, 96, 1, 4, 8, true};
        input.owner_input.render_active = true;
        input.owner_input.editor_text_core_current = true;
        input.owner_input.visible_lines = {{0}, {core.logical_line_count()}};
        note::NoteRenderFinalGdiMeasurementProvider provider(surface.dc);
        std::shared_ptr<const note::NoteRenderFinalPublication> frame;
        if (note::NoteRenderFinalTransaction::BuildComplete(core, input, provider, &frame) !=
                note::NoteRenderFinalCompleteBuildResult::Built || !frame) return false;
        note::NoteRenderSourceLinePlan line;
        if (!frame->source_plan()->ResolveLine({0}, &line)) return false;
        std::wstring visible;
        for (const auto& run : line.runs) {
            note::NoteRenderFinalDisplayRun display;
            if (note::BuildNoteRenderFinalDisplayRun(*frame->source_plan()->syntax(), run, &display) !=
                note::NoteRenderFinalDisplayRunBuildResult::Built) return false;
            if (display.display_text.empty()) continue;
            visible += display.display_text;
            links.emplace_back(run.effective_link_id());
        }
        if (visible != L"ABC") return false;
        surface.clear();
        if (!note::NoteRenderFinalGdiPainter::Paint(surface.dc, *frame, {}) ||
            !GdiFlush() || !core.MatchesRaw(text)) return false;
        const auto* p = static_cast<const uint32_t*>(surface.pixels);
        pixels.assign(p, p + surface.width * surface.height);
        return std::any_of(pixels.begin(), pixels.end(), [](uint32_t v) { return (v & 0xffffff) != 0xffffff; });
    };
    std::vector<uint32_t> actual, reference;
    std::vector<std::wstring> links, expectedLinks;
    if (!render(raw, actual, links) || !render(flat, reference, expectedLinks) ||
        links.size() != 3 || links[0] != L"outer" || links[1] != target || links[2] != L"outer" ||
        links != expectedLinks || actual != reference) {
        std::cerr << "GDI equal=" << (actual == reference) << " runs=" << links.size()
                  << " reference=" << TestWideToUTF8(flat) << '\n';
        return false;
    }
    const auto model = note::MakeNoteTextModel({L"styles.clro", L""}, raw, 1);
    const auto html = note::ExportHtml(model, note::ParseNoteDocument(model), {});
    if (!htmlFragment.empty() && html.find(TestWideToUTF8(htmlFragment)) != std::string::npos) return true;
    const auto pos = html.find("<p>");
    std::cerr << "HTML: " << html.substr(pos == std::string::npos ? 0 : pos, 480)
              << "\nExpected: " << TestWideToUTF8(htmlFragment) << '\n';
    return false;
}

[[nodiscard]] inline bool CheckFold(const std::wstring& raw, const std::wstring& expected, size_t chunk) {
    if (raw.size() != 1024 || expected.size() != 2048) return false;
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] != chunk * 1024 + i || note::ClroMarkdownCharacter(raw[i]) != expected[i] ||
            note::FoldClroMarkupNameCharacter(raw[i]) != expected[1024 + i]) {
            std::cerr << "UTF-16 unit " << chunk * 1024 + i << " failed folding\n";
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool CheckWide(const std::wstring& raw, const std::wstring& expected) {
    if (expected.size() != raw.size()) return false;
    for (int mode = 0; mode < 3; ++mode) {
        auto model = note::MakeNoteTextModel({mode == 2 ? L"test.md" : L"test.clro", L""}, raw, 1);
        model.meta.clro_ascii_only = mode == 1;
        const auto doc = note::ParseNoteDocument(model);
        if (note::NoteDocumentHasFatalParseFailure(doc)) return false;
        if (mode == 0 && expected != raw) {
            const auto start = expected.find(L'>');
            const auto stop = expected.rfind(L'<');
            if (start == std::wstring::npos || stop == std::wstring::npos ||
                doc.style_spans.size() != 1 || doc.style_spans.front().span.start.value != start + 1 ||
                doc.style_spans.front().span.end.value != stop) return false;
        } else if (!doc.style_spans.empty()) return false;
        note::MarkupExportConfig original;
        original.normalizeClroSyntax = false;
        const auto md = note::ExportMarkdown(model, doc, {});
        if (md != TestWideToUTF8(mode == 0 ? expected : raw) ||
            note::ExportMarkdown(model, doc, original) != TestWideToUTF8(raw) || model.raw != raw) {
            std::cerr << "Mode " << mode << " got " << md.value_or("<failed>") << '\n';
            return false;
        }
    }
    return true;
}
} // namespace note_lean
