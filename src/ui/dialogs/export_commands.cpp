#include "ui/dialogs/export_commands.h"

#include "core/localization.h"
#include "core/trim_whitespace.h"
#include "core/ui_notify.h"
#include "resources/app_resource.h"
#include "ui/dialogs/export_dialog.h"
#include "workspace/directory_labels.h"

#include <algorithm>
#include <optional>

namespace export_commands {
namespace {

void RunZipExport(HWND owner, UINT id) {
    namespace fs = std::filesystem;
    workspace_zip::Selection source;
    source.workspace = g_workspaceRoot;
    const wchar_t* scope = L"export.zip.open_files";
    if (id == ID_FILE_EXPORT_ZIP_LECTURE) {
        scope = L"export.zip.lecture";
        source.folder = g_currentLecturePath;
    } else if (id == ID_FILE_EXPORT_ZIP_SESSION) {
        scope = L"export.zip.session";
        source.folder = g_currentSessionPath;
        source.directSession = IsDirectFilesSessionPath(g_currentSessionPath, g_currentLecturePath);
    } else {
        if (!CurrentLogicalPdfPath().empty()) source.openFiles.emplace_back(CurrentLogicalPdfPath());
        if (!g_currentNotePath.empty()) source.openFiles.emplace_back(g_currentNotePath);
    }
    if (source.folder.empty() && source.openFiles.empty()) {
        ShowSoftNotice(owner, localization::Text(L"export.zip.no_files"), SoftNoticeKind::Warning);
        return;
    }

    SilentDialogOptions options;
    options.title = localization::Text(L"export.zip.title");
    options.message = localization::Text(L"export.zip.merge_question");
    options.buttons = SilentDialogButtons::YesNoCancel;
    options.yesLabel = localization::Text(L"export.zip.merge_yes");
    options.noLabel = localization::Text(L"export.zip.merge_no");
    options.cancelLabel = localization::Text(L"common.cancel");
    options.defaultResult = SilentDialogResult::No;
    options.escapeResult = SilentDialogResult::Cancel;
    if (!source.folder.empty()) {
        options.paths.push_back({localization::Text(scope), source.folder.wstring()});
    } else {
        for (const auto& file : source.openFiles) options.paths.push_back({localization::Text(scope), file.wstring()});
    }
    const auto choice = ShowSilentDialog(owner, options);
    if (choice != SilentDialogResult::Yes && choice != SilentDialogResult::No) return;
    source.mergeAnnotations = choice == SilentDialogResult::Yes;

    const fs::path& anchor = source.folder.empty() ? source.openFiles.front() : source.folder;
    auto name = source.folder.empty() ? localization::Text(L"export.zip.open_files_name") : source.folder.filename().wstring();
    if (source.directSession) name += L" - " + DirectFilesSessionLabel();
    const auto destination = file_output::PickExportDestination(owner, options.title, anchor.parent_path(),
                                                                name + L".zip", L"zip");
    if (!destination) return;
    ExportDialogResult result;
    result.outputPath = *destination;
    result.zip = std::move(source);
    ExecuteUnifiedExports(owner, {result});
}

bool CanStartExportCommand(HWND hWnd, UINT id, bool hasPdf, bool hasNote) {
    const bool needPdf =
        (id == ID_FILE_EXPORT_PDF || id == ID_FILE_EXPORT_PDF_QUICK ||
         id == ID_FILE_EXPORT_PDF_PAGES || id == ID_FILE_EXPORT_PNG_PAGE);
    const bool needNote =
        (id == ID_FILE_EXPORT_NOTE_TEXT_QUICK || id == ID_FILE_EXPORT_NOTE_MARKDOWN_QUICK ||
         id == ID_FILE_EXPORT_NOTE_HTML_QUICK || id == ID_FILE_EXPORT_NOTE_TEXT || id == ID_FILE_EXPORT_NOTE_MARKUP ||
         id == ID_FILE_EXPORT_NOTE_HTML);
    if (needPdf && !hasPdf) {
        ShowSoftNotice(hWnd, localization::Text(L"workspace.file_ops.no_pdf"), SoftNoticeKind::Warning);
        return false;
    }
    if (needNote && !hasNote) {
        ShowSoftNotice(hWnd, localization::Text(L"workspace.file_ops.no_note"), SoftNoticeKind::Warning);
        return false;
    }
    return true;
}

std::optional<ExportDialogResult> BuildQuickRequest(
    UINT id, const WorkspaceConfig& config, const std::vector<PageCache>& pages) {
    switch (id) {
    case ID_FILE_EXPORT_PDF_QUICK: {
        ExportDialogResult result{};
        result.kind = ExportDialogKind::PdfAll;
        // Snapshot only the live document's temporary angles, never persist them in settings.
        for (size_t page = 0; page < pages.size(); ++page) {
            file_output::PdfPageSpec spec{static_cast<int>(page), true};
            spec.rotation = config.quickPdfKeepPageRotation ? pages[page].viewRotation : 0;
            result.pages.push_back(spec);
        }
        result.standardTextAnnots = config.quickPdfStandardTextAnnots;
        result.embedEditableData = config.quickPdfEmbedEditableData;
        result.matchPdfPaneTextLayout = config.quickPdfMatchPdfPaneTextLayout;
        result.textColor.mode = static_cast<pdf_annotation_export::TextColorMode>(config.quickPdfTextColorMode);
        result.textColor.background = config.quickPdfTextColorBackground;
        result.pdfScale = static_cast<double>(std::clamp(config.quickPdfScalePercent, 13, 800)) / 100.0;
        return result;
    }
    case ID_FILE_EXPORT_NOTE_TEXT_QUICK: {
        ExportDialogResult result{};
        result.kind = ExportDialogKind::NoteText;
        result.textOptions.mathMode = config.quickNoteMathPlaceholder
                                          ? file_output::MathMode::Placeholder
                                          : file_output::MathMode::Raw;
        if (config.quickNoteMathPlaceholder) {
            std::wstring placeholder = TrimWhitespace(config.quickNoteMathPlaceholderText);
            if (placeholder.empty()) placeholder = L"[math]";
            result.textOptions.mathPlaceholder = WideToUTF8(placeholder);
        }
        result.textOptions.markupMode = config.quickNoteStripMarkup
                                            ? file_output::MarkupMode::Simplified
                                            : file_output::MarkupMode::Raw;
        result.textOptions.includeCommentLines = config.quickNoteIncludeComments;
        return result;
    }
    case ID_FILE_EXPORT_NOTE_MARKDOWN_QUICK: {
        ExportDialogResult result{};
        result.kind = ExportDialogKind::NoteMarkup;
        result.noteMarkupOptions.format = file_output::NoteMarkupExportOptions::Format::Markdown;
        result.noteMarkupOptions.mathMode = file_output::NoteMarkupExportOptions::MathMode::Format;
        result.noteMarkupOptions.includeCommentLines = true;
        result.noteMarkupOptions.includeTitleHeading = false;
        result.noteMarkupOptions.shiftHeadingLevels = true;
        return result;
    }
    case ID_FILE_EXPORT_NOTE_HTML_QUICK: {
        ExportDialogResult result{};
        result.kind = ExportDialogKind::NoteMarkup;
        result.noteMarkupOptions.format = file_output::NoteMarkupExportOptions::Format::Html;
        result.noteMarkupOptions.mathMode = file_output::NoteMarkupExportOptions::MathMode::Format;
        result.noteMarkupOptions.includeCommentLines = true;
        result.noteMarkupOptions.includeTitleHeading = true;
        result.noteMarkupOptions.shiftHeadingLevels = true;
        return result;
    }
    default:
        return std::nullopt;
    }
}

std::optional<ExportDialogKind> DialogPreset(UINT id) {
    switch (id) {
    case ID_FILE_EXPORT_PDF:
    case ID_FILE_EXPORT_COMBINED:
        return ExportDialogKind::PdfAll;
    case ID_FILE_EXPORT_PDF_PAGES:
        return ExportDialogKind::PdfPages;
    case ID_FILE_EXPORT_PNG_PAGE:
        return ExportDialogKind::PdfPng;
    case ID_FILE_EXPORT_NOTE_TEXT:
        return ExportDialogKind::NoteText;
    case ID_FILE_EXPORT_NOTE_MARKUP:
    case ID_FILE_EXPORT_NOTE_HTML:
        return ExportDialogKind::NoteMarkup;
    default:
        return std::nullopt;
    }
}

} // namespace

bool Run(HWND owner, UINT id, const WorkspaceConfig& config,
         const std::vector<PageCache>& pages, bool hasPdf, bool hasNote) {
    if (id == ID_FILE_EXPORT_ZIP_LECTURE || id == ID_FILE_EXPORT_ZIP_SESSION || id == ID_FILE_EXPORT_ZIP_OPEN_FILES) {
        RunZipExport(owner, id);
        return false;
    }
    if (!CanStartExportCommand(owner, id, hasPdf, hasNote)) return false;
    if (const auto request = BuildQuickRequest(id, config, pages)) {
        ExecuteUnifiedExports(owner, {*request});
        return false;
    }

    const bool merge = id == ID_FILE_EXPORT_PDF_MERGE;
    const auto preset = merge ? std::optional<ExportDialogKind>(ExportDialogKind::PdfAll) : DialogPreset(id);
    if (!preset) return false;
    std::vector<ExportDialogResult> dialogResults;
    if (ShowUnifiedExportDialog(owner, *preset, dialogResults,
                                merge ? ExportDialogPage::PdfMerge : ExportDialogPage::Auto)) {
        ExecuteUnifiedExports(owner, dialogResults);
    }
    return true;
}

} // namespace export_commands
