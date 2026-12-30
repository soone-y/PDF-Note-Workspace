#pragma once

#include "note/note_render_final_gdi_measurement_provider.h"
#include "note/note_render_final_transaction.h"
#include "note/note_text_core.h"

#include <algorithm>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <vector>

// Differential oracle for geometry reuse: after every random edit, a frame
// that copies unchanged rows from the previous publication must equal one
// that measures every row again.
namespace note_measure_reuse_test {

inline bool SameSpan(note::Span a, note::Span b) { return a.start == b.start && a.end == b.end; }

inline bool SameFrame(const note::NoteRenderFinalPublication& a, const note::NoteRenderFinalPublication& b) {
    std::vector<note::NoteRenderLinePlacement> x, y;
    if (!a.placement()->CopyLinesForDifferentialTest(&x) ||
        !b.placement()->CopyLinesForDifferentialTest(&y) || x.size() != y.size()) return false;
    for (size_t line = 0; line < x.size(); ++line) {
        const auto p = note::NoteRenderLineLayoutMap::LineAt(a.layout()->line_layouts(), {line});
        const auto q = note::NoteRenderLineLayoutMap::LineAt(b.layout()->line_layouts(), {line});
        if (!p || !q || p->layout.height_px != q->layout.height_px ||
            p->layout.inline_extent_px != q->layout.inline_extent_px ||
            p->layout.collapsed_into_atomic_group != q->layout.collapsed_into_atomic_group ||
            !std::equal(x[line].runs.begin(), x[line].runs.end(), y[line].runs.begin(), y[line].runs.end(),
                [](const auto& r, const auto& s) {
                    return SameSpan(r.source_span, s.source_span) && r.x_px == s.x_px &&
                        r.width_px == s.width_px && !r.math_formula == !s.math_formula &&
                        std::equal(r.boundaries.begin(), r.boundaries.end(), s.boundaries.begin(), s.boundaries.end(),
                            [](const auto& c, const auto& d) {
                                return c.source_offset == d.source_offset && c.x_px == d.x_px &&
                                    c.fragment_index == d.fragment_index;
                            }) &&
                        std::equal(r.fragments.begin(), r.fragments.end(), s.fragments.begin(), s.fragments.end(),
                            [](const auto& c, const auto& d) {
                                return SameSpan(c.source_span, d.source_span) && c.x_px == d.x_px &&
                                    c.width_px == d.width_px && c.top_offset_px == d.top_offset_px &&
                                    c.height_px == d.height_px && c.baseline_offset_px == d.baseline_offset_px;
                            });
                }) ||
            !std::equal(x[line].decorations.begin(), x[line].decorations.end(),
                        y[line].decorations.begin(), y[line].decorations.end(),
                [](const auto& c, const auto& d) {
                    return c.kind == d.kind && SameSpan(c.source_span, d.source_span) &&
                        c.left_px == d.left_px && c.top_offset_px == d.top_offset_px &&
                        c.right_px == d.right_px && c.bottom_offset_px == d.bottom_offset_px &&
                        c.text == d.text && c.checked == d.checked;
                })) return false;
    }
    return true;
}

inline bool Run(HDC hdc, size_t* outCompared = nullptr) {
    static const wchar_t* const pieces[] = {
        L"plain text ", L"\n", L"\n\n", L"- item\n", L"1. first\n2. second\n", L"- [x] done\n",
        L"> quote\n", L"```\n", L"# heading\n", L"**bold** ", L"`code` ", L"[a](b) ", L"<cr>red</> ",
        L"| a | b |\n|---|---|\n| 1 | 2 |\n", L"\t", L"日本語の長い文を折り返すまで続けて書きます。", L"---\n",
        L"<d=4>indent</>\n", L"*", L"$x^2$ ", L"$$\ny\n$$\n"};
    std::mt19937 random(20261223);
    const auto pick = [&](size_t count) { return static_cast<size_t>(random() % count); };
    note::NoteRenderFinalGdiMeasurementProvider provider(hdc);
    size_t compared = 0;
    for (int session = 0; session < 24; ++session) {
        // Formula rows need the math assets, so most sessions avoid them.
        const size_t available = std::size(pieces) - (session % 4 ? 2 : 0);
        std::wstring text;
        for (int index = 0; index < 30; ++index) text += pieces[pick(available)];
        note::NoteTextCore core;
        core.Reset(note::NoteId{1200}, note::NoteMetadata{L"reuse.clro", L"reuse"}, text, 1, 1);
        std::shared_ptr<const note::NoteRenderFinalPublication> previous;
        for (int step = 0; step < 25; ++step) {
            note::NoteRenderFinalCompleteBuildInput input;
            input.layout_key = {360, 96, 96, 7, 4, 8, true};
            input.owner_input.render_active = true;
            input.owner_input.editor_text_core_current = true;
            input.owner_input.visible_lines = {{0}, {core.logical_line_count()}};
            std::shared_ptr<const note::NoteRenderFinalPublication> full, reused;
            const auto fullResult = note::NoteRenderFinalTransaction::BuildComplete(core, input, provider, &full);
            const auto reusedResult = note::NoteRenderFinalTransaction::BuildComplete(
                core, input, provider, &reused, previous.get());
            if (fullResult != reusedResult || !full != !reused) return false;
            if (full) {
                if (!SameFrame(*full, *reused)) return false;
                if (previous) ++compared;
                previous = reused;
            }
            note::TextEdit edit;
            edit.start = {pick(core.text_length() + 1)};
            edit.deleted_len = pick(3) ? 0 : std::min(core.text_length() - edit.start.value, pick(12));
            if (edit.deleted_len == 0 || pick(2)) edit.inserted_text = pieces[pick(available)];
            (void)core.Apply(edit);
        }
    }
    if (outCompared) *outCompared = compared;
    return compared > 200;
}

} // namespace note_measure_reuse_test
