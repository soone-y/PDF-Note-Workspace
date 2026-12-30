#include "core/ui_automation_build.h"

#if PDF_NOTE_ENABLE_UI_AUTOMATION
// Runs only inside the existing isolated UI-automation fixture, never at startup.
// Selection uses the real dispatch path. No physical keyboard input is injected.
#include "features/automation/ui_automation_support.h"

#include "clrop/bridge.h"
#include "core/annotation_sidecar_path.h"
#include "core/app_core.h"
#include "core/atomic_write.h"
#include "file_output/file_output.h"
#include "pdf_view/pdf_view.h"
#include "settings/shortcut_key_model.h"
#include "ui/application_shortcuts.h"
#include "ui/core/main_window_api.h"
#include "ui/page_number.h"

#include <array>

[[nodiscard]] static bool RunPdfSidecarConsolidationScenario(HWND owner, std::wstring* error) {
    const auto fail = [&](const wchar_t* message) {
        if (error) *error = message;
        return false;
    };
    const std::wstring original = CurrentLogicalPdfPath();
    const auto directory = std::filesystem::path(original).parent_path();
    std::string pdfBytes;
    if (!ReadUiAutomationFileBytes(original, &pdfBytes)) return fail(L"Cannot read the PDF fixture.");

    enum class Case { Merge, Conflict, Locked, Corrupt };
    const std::pair<Case, const wchar_t*> cases[] = {
        {Case::Merge, L"sidecar_merge.pdf"}, {Case::Conflict, L"sidecar_conflict.pdf"},
        {Case::Locked, L"sidecar_locked.pdf"}, {Case::Corrupt, L"sidecar_corrupt.pdf"}
    };
    for (const auto& [test, filename] : cases) {
        const auto pdf = directory / filename;
        const auto legacy = annotation_sidecar::LegacyPdfPathFor(pdf);
        const auto full = annotation_sidecar::PathFor(pdf);
        if (clrop_bridge::ClropPathForPdf(pdf.wstring()) != full.wstring() ||
            !atomic_write::AtomicWriteBytes(pdf, pdfBytes.data(), pdfBytes.size(), directory, error)) {
            return fail(L"Cannot prepare PDF fixture with its full-name annotation path.");
        }
        Annotation first;
        first.id = L"first";
        first.pageIndex = 0;
        first.type = Annotation::Type::TextBox;
        first.x1 = 10;
        first.y1 = 50;
        first.x2 = 90;
        first.y2 = 30;
        first.text = L"legacy";
        auto added = first;
        added.id = test == Case::Conflict ? first.id : L"second";
        added.text = L"new";
        const auto incoming = test == Case::Conflict ? std::vector<Annotation>{added}
                                                     : std::vector<Annotation>{first, added};
        std::wstring saveError;
        std::string oldLegacy, oldFull, reopened;
        if (!clrop_bridge::SaveAnnotations(legacy.wstring(), pdf.wstring(), {first}, saveError) ||
            !clrop_bridge::SaveAnnotations(full.wstring(), pdf.wstring(), incoming, saveError) ||
            (test == Case::Corrupt && !atomic_write::AtomicWriteUtf8(legacy, "{", directory, &saveError)) ||
            !ReadUiAutomationFileBytes(legacy, &oldLegacy) || !ReadUiAutomationFileBytes(full, &oldFull)) {
            return fail(L"Cannot create two independently saved PDF sidecars.");
        }
        const HANDLE readLock = test == Case::Locked
            ? CreateFileW(legacy.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr)
            : INVALID_HANDLE_VALUE;
        if (test == Case::Locked && readLock == INVALID_HANDLE_VALUE) {
            return fail(L"Cannot open the independent reader that denies replacement.");
        }
        const bool opened = OpenPdfWithAnnotations(owner, pdf.wstring());
        if (readLock != INVALID_HANDLE_VALUE) CloseHandle(readLock);
        if (!opened ||
            CurrentLogicalPdfPath() != pdf.wstring() || g_annots.empty() ||
            g_annots.front().text != L"legacy" || !clrop_bridge::CanEditCurrentAnnotations() ||
            clrop_bridge::ClropPathForPdf(pdf.wstring()) != (test == Case::Corrupt ? full : legacy).wstring()) {
            return fail(L"Opening a PDF with two sidecars did not select its verified annotations.");
        }
        if (test != Case::Merge) {
            std::string actualFull;
            const size_t expectedCount = test == Case::Corrupt ? 2 : 1;
            if (g_annots.size() != expectedCount || !ReadUiAutomationFileBytes(legacy, &reopened) || reopened != oldLegacy ||
                !ReadUiAutomationFileBytes(full, &actualFull) || actualFull != oldFull) {
                return fail(L"Failed consolidation changed either original sidecar.");
            }
        } else {
            if (PathExistsWin32(full) || g_annots.size() != 2 || g_annots.back().text != L"new" ||
                !OpenPdfWithAnnotations(owner, original) || !OpenPdfWithAnnotations(owner, pdf.wstring()) ||
                g_annots.size() != 2 || g_annots.back().text != L"new") {
                return fail(L"Annotation consolidation did not deduplicate, retire and reopen the two inputs.");
            }
        }
        if (!ReadUiAutomationFileBytes(pdf, &reopened) || reopened != pdfBytes ||
            !OpenPdfWithAnnotations(owner, original)) return fail(L"The source PDF changed or navigation failed.");
    }
    AppendUiAutomationTrace(L"pdf_sidecars:merge_and_safe_failure_ok cases=4");
    return true;
}

[[nodiscard]] static bool RunImageAnnotationScenario(HWND owner, std::wstring* error) {
    const auto fail = [&](const wchar_t* message) {
        if (error) *error = message;
        return false;
    };
    const std::wstring originalPdf = CurrentLogicalPdfPath();
    const auto directory = std::filesystem::path(originalPdf).parent_path();
    const auto image = directory / L"annotation_probe.png";
    if (!file_output::ExportPdfPagePng(owner, 0, image.wstring(), file_output::PdfPngStyle::PdfLike,
                                       false, 384, 384)) {
        return fail(L"Cannot create the disposable image annotation fixture.");
    }
    std::string before;
    if (!ReadUiAutomationFileBytes(image, &before) || before.empty() ||
        !OpenPdfWithAnnotations(owner, image.wstring()) || g_pdf.kind != DocKind::Image ||
        !g_annots.empty() || g_pdf.pageCount != 1) {
        return fail(L"Cannot open the disposable image annotation fixture.");
    }
    const ToolMode originalMode = g_toolMode;
    if (!SelectAnnotToolModeForAutomation(owner, ToolMode::TextBox, false, false, true)) {
        return fail(L"Cannot select the image text box tool.");
    }
    RECT client{};
    GetClientRect(g_hPdfView, &client);
    JumpToPdfPoint(g_hPdfView, 0, g_pdf.pages.front().widthPt * 0.5, g_pdf.pages.front().heightPt * 0.5);
    const auto point = MAKELPARAM(client.right / 2, client.bottom / 2);
    SendMessageW(g_hPdfView, WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(g_hPdfView, WM_LBUTTONUP, 0, point);
    if (!g_pdf.editingText) return fail(L"Clicking the image did not start text entry.");
    for (wchar_t ch : std::wstring_view(L"image note")) {
        if (!SendPdfTextboxProbeChar(ch, nullptr, error)) return false;
    }
    CommitActiveTextEditing(true);
    SetFocus(g_hPdfView);
    if (g_annots.size() != 1 || g_annots.front().text != L"image note" ||
        !ExecutePdfUndoRedoFromFocus(owner, true) || !g_annots.empty() ||
        !ExecutePdfUndoRedoFromFocus(owner, false) || g_annots.size() != 1 ||
        !SaveAnnotationsIfDirty(owner)) {
        return fail(L"Image text, undo/redo, or staging failed.");
    }
    const auto stage = file_output::FindLatestStagedClropPathForPdf(image.wstring());
    if (stage.empty() || !OpenPdfWithAnnotations(owner, originalPdf) ||
        !OpenPdfWithAnnotations(owner, image.wstring()) ||
        g_annots.size() != 1 || g_annots.front().text != L"image note" || !g_annotsNeedsIntegrate ||
        !file_output::IntegrateStagedDiff(owner, stage)) {
        return fail(L"Image annotation staging did not survive switching and integration.");
    }
    if (!OpenPdfWithAnnotations(owner, originalPdf) || !OpenPdfWithAnnotations(owner, image.wstring()) ||
        g_annots.size() != 1 || g_annots.front().text != L"image note" || g_annotsNeedsIntegrate) {
        return fail(L"Saved image annotations did not reopen.");
    }
    const auto sidecar = clrop_bridge::ClropPathForPdf(image.wstring());
    if (sidecar != (directory / L"annotation_probe.png.clrop").wstring() ||
        sidecar == clrop_bridge::ClropPathForPdf((directory / L"annotation_probe.png.pdf").wstring()) ||
        sidecar == clrop_bridge::ClropPathForPdf((directory / L"annotation_probe.jpg").wstring())) {
        return fail(L"Image and PDF annotation paths collide.");
    }
    std::string after;
    if (!ReadUiAutomationFileBytes(image, &after) || before != after) {
        return fail(L"Saving image annotations changed the source bytes.");
    }
    after.back() ^= 1;
    const auto different = directory / L"annotation_probe_changed.png";
    std::wstring writeError;
    bool mismatch = false;
    std::vector<Annotation> loaded;
    if (!atomic_write::AtomicWriteUtf8(different, after, directory, &writeError) ||
        !clrop_bridge::LoadAnnotations(sidecar, different.wstring(), loaded, mismatch, nullptr, writeError) ||
        !mismatch || !OpenPdfWithAnnotations(owner, originalPdf)) {
        return fail(L"Image annotations did not reject a different same-size source.");
    }
    g_toolMode = originalMode;
    UpdateToolbarUI(owner);
    AppendUiAutomationTrace(L"image_annotations:edit_stage_integrate_reopen_ok");
    return true;
}

bool RunUiAutomationAnnotationShortcutScenario(HWND owner, std::wstring* error) {
    if (!owner || !g_hPdfView || g_pdf.kind != DocKind::Pdf || g_pdf.editingText) {
        if (error) *error = L"Annotation shortcut fixture requires an idle editable PDF.";
        return false;
    }
    int selectorCases = 0;
    for (const auto& key : shortcut_key_model::Keys()) {
        if (shortcut_key_model::Find(key.vk) != &key) {
            if (error) *error = L"Shortcut selector contains duplicate virtual keys.";
            return false;
        }
        for (int mask = 0; mask < 8; ++mask) {
            const bool ctrl = (mask & 1) != 0, alt = (mask & 2) != 0, shift = (mask & 4) != 0;
            const auto chord = shortcut_key_model::Format(key.vk, ctrl, alt, shift);
            AnnotToolShortcutBinding parsed;
            const bool accepted = ParseAnnotToolShortcutKeyForUser(chord, parsed);
            const bool expected = ctrl || alt || (key.vk >= VK_NUMPAD0 && key.vk <= VK_NUMPAD9);
            if (accepted != expected || (accepted && (parsed.vk != key.vk ||
                parsed.ctrl != ctrl || parsed.alt != alt || parsed.shift != shift))) {
                if (error) *error = L"Shortcut selector cannot round-trip through the actual persistence parser.";
                return false;
            }
            ++selectorCases;
        }
    }
    for (const auto& binding : DefaultAnnotToolShortcuts()) {
        if (!shortcut_key_model::Find(binding.vk)) {
            if (error) *error = L"Shortcut selector lost an existing default key.";
            return false;
        }
    }
    AppendUiAutomationTrace(L"annotation_shortcuts:selector_ok cases=" + std::to_wstring(selectorCases));
    // Exercise the actual shared resolver rather than a second list of key rules.
    int applicationCases = 0;
    int closeGuardCases = 0;
    for (auto surface : {application_shortcuts::Surface::Main, application_shortcuts::Surface::Reader}) {
        if (application_shortcuts::Resolve('Q', true, false, false, surface) ||
            application_shortcuts::Resolve('Q', true, true, false, surface) ||
            application_shortcuts::Resolve('W', true, false, false, surface) ||
            application_shortcuts::Resolve('W', true, false, true, surface)) {
            if (error) *error = L"Closing shortcut accepted a chord without its safety modifier or an old W alias.";
            return false;
        }
        closeGuardCases += 4;
        for (const auto& binding : application_shortcuts::bindings) {
            const auto* resolved = application_shortcuts::Resolve(binding.key, true, binding.alt, binding.shift, surface);
            const bool supported = application_shortcuts::Supports(binding, surface);
            if ((supported && resolved != &binding) || (!supported && resolved) ||
                application_shortcuts::Resolve(binding.key, false, binding.alt, binding.shift, surface) ||
                application_shortcuts::MayRun(binding, false, true, false) ||
                application_shortcuts::MayRun(binding, false, false, true) ||
                application_shortcuts::MayRun(binding, true, false, false) != binding.allowTextInput) {
                if (error) *error = L"Application shortcut surface/modifier/input policy failed.";
                return false;
            }
            ++applicationCases;
        }
    }
    AppendUiAutomationTrace(L"application_shortcuts:close_guard_ok cases=" + std::to_wstring(closeGuardCases));
    AppendUiAutomationTrace(L"application_shortcuts:policy_ok cases=" + std::to_wstring(applicationCases));
    int page = 77;
    for (const auto input : {L"", L"0", L"-1", L"12abc", L"2147483648", L"9999999999999999", L"101"}) {
        if (ui::ParsePageNumber(input, 100, page) || page != 77) {
            if (error) *error = L"Page jump accepted invalid input or changed the output on failure.";
            return false;
        }
    }
    if (!ui::ParsePageNumber(L"100", 100, page) || page != 100 ||
        !ui::ParsePageNumber(L"0001", 100, page) || page != 1) {
        if (error) *error = L"Page jump rejected a valid boundary or zero-padded number.";
        return false;
    }
    AppendUiAutomationTrace(L"application_shortcuts:page_number_ok cases=9");
    const auto originalOrder = AnnotToolModeUiOrder();
    const auto originalStates = GetAnnotToolModeUiStates();
    const auto originalConfig = g_config;
    const auto originalBindings = AnnotToolShortcutBindings();
    const auto originalMode = g_toolMode;
    const auto originalShapeDetail = g_shapeDetail;
    const auto originalShapeKind = g_shapeKind;
    const auto originalShapeMode = g_shapeGroupMode;
    const auto originalShapeSelection = g_shapeToolSelection;
    const auto originalMarker = g_markerGroupMode;
    const auto originalPen = g_penGroupMode;
    const auto originalKind = g_pdf.kind;
    const auto originalUnderline = g_markerTextUnderline;
    const auto originalColor = g_activeColor;
    auto restore = [&]() {
        g_pdf.kind = originalKind;
        g_config = originalConfig;
        g_toolMode = originalMode;
        g_shapeDetail = originalShapeDetail;
        g_shapeKind = originalShapeKind;
        g_shapeGroupMode = originalShapeMode;
        g_shapeToolSelection = originalShapeSelection;
        g_markerGroupMode = originalMarker;
        g_penGroupMode = originalPen;
        g_markerTextUnderline = originalUnderline;
        g_activeColor = originalColor;
        PublishAnnotToolUiConfig({originalOrder, originalStates});
        UpdateToolbarUI(owner);
        const bool shortcutsRestored = ReplaceAnnotToolShortcutBindings(originalBindings);
        const bool configRestored = TryPersistConfig();
        return shortcutsRestored && configRestored;
    };
    auto fail = [&](const wchar_t* message) {
        const bool restored = restore();
        if (error) *error = std::wstring(message) + (restored ? L"" : L" Fixture restoration also failed.");
        return false;
    };
    auto order = originalOrder;
    std::reverse(order.begin(), order.end());
    int cases = 0;
    for (const auto state : {AnnotToolUiState::Hidden, AnnotToolUiState::Disabled}) {
        for (int value = 0; value < kToolModeCount; ++value) {
            // The bar policy requires one enabled button. Keep a different
            // sentinel enabled so every target really is hidden/disabled.
            AnnotToolUiStates states;
            states.fill(state);
            states[static_cast<size_t>((value + 1) % kToolModeCount)] = AnnotToolUiState::Enabled;
            PublishAnnotToolUiConfig(PrepareAnnotToolUiConfig({order, states}));
            const auto mode = static_cast<ToolMode>(value);
            if (!SelectAnnotToolModeForAutomation(owner, mode, false, false, true) || g_toolMode != mode ||
                GetAnnotToolModeUiStates() != states || AnnotToolModeUiOrder() != order) {
                return fail(L"Direct annotation binding depended on bar visibility/order or changed its target.");
            }
            UpdateToolbarUI(owner);
            if (g_toolMode != mode) return fail(L"Toolbar refresh undid a direct annotation binding.");
            ++cases;
        }
    }
    g_pdf.kind = DocKind::Image;
    if (!SelectAnnotToolModeForAutomation(owner, ToolMode::TextBox, false, false, true) ||
        g_toolMode != ToolMode::TextBox) {
        return fail(L"Direct annotation binding could not select a text box on an image.");
    }
    const auto beforeImage = g_toolMode;
    if (SelectAnnotToolModeForAutomation(owner, ToolMode::MarkerText, false, false, true) ||
        g_toolMode != beforeImage) {
        return fail(L"Direct annotation binding selected a PDF text tool on an image.");
    }
    g_pdf.kind = originalKind;

    g_shapeKind = ShapeKind::Ellipse;
    if (!SelectAnnotToolModeForAutomation(owner, ToolMode::Arrow, false, false, true) ||
        !SelectLastShapeToolInGroupForAutomation(owner, ToolMode::Shape) ||
        g_toolMode != ToolMode::Shape || g_shapeDetail != ShapeDetail::Ellipse ||
        !SelectLastShapeToolInGroupForAutomation(owner, ToolMode::Line) ||
        g_toolMode != ToolMode::Arrow || g_shapeDetail != ShapeDetail::Arrow) {
        return fail(L"Shape group shortcuts did not restore the last line and rotatable shape.");
    }

    const auto defaults = DefaultAnnotToolShortcuts();
    if (!ReplaceAnnotToolShortcutBindings(defaults)) return fail(L"Cannot set up default annotation shortcuts.");
    const auto pressDigit = [owner](UINT digit, bool reverse) {
        std::array<BYTE, 256> saved{}, keys{};
        if (!GetKeyboardState(saved.data())) return false;
        keys[VK_CONTROL] = keys[VK_LCONTROL] = 0x80;
        if (reverse) keys[VK_SHIFT] = keys[VK_LSHIFT] = 0x80;
        if (!SetKeyboardState(keys.data())) return false;
        MSG key{};
        key.hwnd = GetFocus();
        key.message = WM_KEYDOWN;
        key.wParam = digit;
        key.lParam = 1;
        const bool handled = HandleAnnotToolShortcutInLoop(owner, key);
        return SetKeyboardState(saved.data()) && handled;
    };

    // Pressing the same shortcut again rotates within its target, as a repeated
    // toolbar button does; a different tool in between starts over from the target.
    {
        AnnotToolUiStates enabled;
        enabled.fill(AnnotToolUiState::Enabled);
        PublishAnnotToolUiConfig(PrepareAnnotToolUiConfig({originalOrder, enabled}));
        auto chord = [](unsigned int vk, AnnotToolShortcutTargetKind kind, ToolMode mode) {
            AnnotToolShortcutBinding binding;
            binding.vk = vk;
            binding.ctrl = true;
            binding.targetKind = kind;
            binding.family = AnnotToolFamilyForMode(mode);
            binding.mode = mode;
            return binding;
        };
        auto groupDetails = [](bool linear) {
            std::vector<ShapeDetail> out;
            for (ShapeDetail detail : OrderedShapeDetails()) {
                if (ShapeDetailIsLinear(detail) == linear) out.push_back(detail);
            }
            return out;
        };
        const auto lineGroup = chord('8', AnnotToolShortcutTargetKind::ShapeGroup, ToolMode::Line);
        const auto boxGroup = chord('9', AnnotToolShortcutTargetKind::ShapeGroup, ToolMode::Shape);
        if (!SelectAnnotToolModeForAutomation(owner, ToolMode::Select, false, false, true)) {
            return fail(L"Shortcut rotation fixture could not start from the select tool.");
        }
        for (const bool linear : {true, false}) {
            const auto& binding = linear ? lineGroup : boxGroup;
            const auto details = groupDetails(linear);
            DispatchAnnotToolShortcutForAutomation(owner, binding);
            auto it = std::find(details.begin(), details.end(), g_shapeDetail);
            if (g_toolMode != ToolModeForShapeDetail(g_shapeDetail) || it == details.end()) {
                return fail(L"First shape group shortcut press did not select its group.");
            }
            for (size_t step = 1; step <= details.size(); ++step) {
                const size_t before = static_cast<size_t>(std::distance(details.begin(), it));
                DispatchAnnotToolShortcutForAutomation(owner, binding);
                it = std::find(details.begin(), details.end(), g_shapeDetail);
                if (it == details.end() ||
                    static_cast<size_t>(std::distance(details.begin(), it)) != (before + 1) % details.size()) {
                    return fail(L"Repeated shape group shortcut did not rotate to the next shape.");
                }
            }
            for (size_t step = 0; step < details.size(); ++step) {
                if (it == details.begin()) it = details.end();
                --it;
                if (!pressDigit(binding.vk, true) || g_shapeDetail != *it) {
                    return fail(L"Ctrl+Shift+digit did not step back within the shape group.");
                }
            }
        }
        if (!pressDigit('5', true) || g_toolMode != ToolMode::MarkerText ||
            !pressDigit('5', false) || g_toolMode == ToolMode::MarkerText) {
            return fail(L"Marker shortcut did not select then advance.");
        }
        const auto nextMarker = g_toolMode;
        SetFocus(g_hNoteEdit);
        if (!g_hNoteEdit || GetFocus() != g_hNoteEdit || !pressDigit('5', true) ||
            GetFocus() != g_hPdfView || g_toolMode != nextMarker) {
            return fail(L"Returning from the note reset or cycled the current marker detail.");
        }
        if (!pressDigit('5', false) || g_toolMode == nextMarker ||
            !pressDigit('5', true) || g_toolMode != nextMarker ||
            !pressDigit('5', true) || g_toolMode != ToolMode::MarkerText) {
            return fail(L"Changing direction restarted the marker shortcut.");
        }
        if (!pressDigit('5', false) || g_toolMode != nextMarker ||
            !SelectAnnotToolModeForAutomation(owner, ToolMode::Pan, false, false, true) ||
            !SelectAnnotToolModeForAutomation(owner, nextMarker, false, false, true) ||
            !pressDigit('5', false) || g_toolMode != ToolMode::MarkerText) {
            return fail(L"Returning to the rotated marker via the toolbar resumed an old shortcut.");
        }
        SetFocus(g_hNoteEdit);
        if (GetFocus() != g_hNoteEdit || !pressDigit('0', true) || g_toolMode != ToolMode::Eraser ||
            GetFocus() != g_hPdfView) {
            return fail(L"Ctrl+Shift+0 did not select the eraser.");
        }
        SetFocus(g_hNoteEdit);
        if (GetFocus() != g_hNoteEdit || !pressDigit('8', false) || GetFocus() != g_hPdfView) {
            return fail(L"Ctrl+8 did not select the line group from the note.");
        }
        const auto selectedLine = g_shapeDetail;
        SetFocus(g_hNoteEdit);
        if (GetFocus() != g_hNoteEdit || !pressDigit('8', false) || GetFocus() != g_hPdfView ||
            g_shapeDetail != selectedLine || !pressDigit('8', false) || g_shapeDetail == selectedLine ||
            !pressDigit('8', true) || g_shapeDetail != selectedLine) {
            return fail(L"Line details must cycle only after focus returns to the PDF.");
        }
        AppendUiAutomationTrace(L"annotation_shortcuts:note_focus_ok");
        const auto selectKey = chord('1', AnnotToolShortcutTargetKind::Detail, ToolMode::Select);
        DispatchAnnotToolShortcutForAutomation(owner, selectKey);
        DispatchAnnotToolShortcutForAutomation(owner, selectKey);
        if (g_toolMode != ToolMode::Select) {
            return fail(L"Repeating a shortcut with nothing to rotate changed the tool.");
        }
        PublishAnnotToolUiConfig({originalOrder, originalStates});
    }

    int digits = 0;
    for (const auto& binding : defaults) {
        if (binding.ctrl && !binding.alt && !binding.shift && binding.vk >= '0' && binding.vk <= '9') {
            const auto expected = (binding.vk == '8' || binding.vk == '9')
                ? AnnotToolShortcutTargetKind::ShapeGroup : AnnotToolShortcutTargetKind::Detail;
            if (binding.targetKind != expected || IsReservedAnnotToolShortcut(binding)) {
                return fail(L"Ctrl+digit default has the wrong target kind or conflicts with a fixed key.");
            }
            ++digits;
        }
    }
    if (digits != 10) return fail(L"Ctrl+digit defaults are incomplete.");
    SyncUserToolShortcutsToRuntime();
    const auto& savedBindings = AnnotToolShortcutBindings();
    if (savedBindings.size() != defaults.size() ||
        !std::equal(savedBindings.begin(), savedBindings.end(), defaults.begin(), [](const auto& saved, const auto& expected) {
            return saved.key == expected.key && saved.targetKind == expected.targetKind &&
                (saved.targetKind != AnnotToolShortcutTargetKind::ShapeGroup || saved.mode == expected.mode);
        })) {
        return fail(L"Shape group shortcuts did not survive saving and reloading.");
    }
    const auto path = std::filesystem::path(g_workspaceRoot) / L"__pdf_note_workspace__" /
        L"__settings__" / L"tool_shortcuts.json";
    std::string before;
    if (!ReadUiAutomationFileBytes(path, &before)) return fail(L"Cannot snapshot shortcut file.");
    auto duplicates = defaults;
    duplicates.push_back(defaults.front());
    if (ReplaceAnnotToolShortcutBindings(duplicates) || AnnotToolShortcutBindings().size() != defaults.size()) {
        return fail(L"Duplicate rejection changed the active shortcuts.");
    }
    auto reserved = defaults;
    reserved.front().key = L"Ctrl+S";
    if (ReplaceAnnotToolShortcutBindings(reserved)) return fail(L"Shortcut save bypassed the save reservation.");
    HANDLE lock = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (lock == INVALID_HANDLE_VALUE) return fail(L"Cannot prepare shortcut save-failure fixture.");
    auto changed = defaults;
    changed.front().key = L"Ctrl+Shift+1";
    const bool lockedSave = ReplaceAnnotToolShortcutBindings(changed);
    const bool closed = CloseHandle(lock) != FALSE;
    std::string after;
    if (!closed || lockedSave || !ReadUiAutomationFileBytes(path, &after) || before != after ||
        AnnotToolShortcutBindings().front().key != defaults.front().key) {
        return fail(L"Rejected/failed shortcut save changed the file or active bindings.");
    }
    AnnotToolShortcutBinding invalid;
    if (ParseAnnotToolShortcutKeyForUser(L"Ctrl+F9999999999999999999999", invalid)) {
        return fail(L"Out-of-range shortcut key was accepted.");
    }
    if (!ReplaceAnnotToolShortcutBindings({})) return fail(L"Empty shortcut list could not be saved.");
    SyncUserToolShortcutsToRuntime();
    if (!AnnotToolShortcutBindings().empty()) return fail(L"Deleted bindings returned after reload.");
    if (!restore()) {
        if (error) *error = L"Annotation shortcut fixture restoration failed.";
        return false;
    }
    AppendUiAutomationTrace(L"annotation_shortcuts:independent_ok cases=" + std::to_wstring(cases));
    return RunImageAnnotationScenario(owner, error) && RunPdfSidecarConsolidationScenario(owner, error);
}
#endif
