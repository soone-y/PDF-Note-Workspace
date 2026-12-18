#pragma once

#include "core/app_core.h"
#include "file_output/file_output.h"

enum class ExportDialogKind {
    PdfAll,
    PdfPages,
    PdfPng,
    NoteText,
    NoteMarkup
};

struct ExportDialogResult {
    ExportDialogKind kind = ExportDialogKind::PdfAll;
    std::vector<file_output::PdfPageSpec> pages;
    // The merge page supplies one ordered set of inputs for a single output.
    std::vector<file_output::PdfExportPart> pdfParts;
    int pageIndex = 0; // 0-based for PNG export
    bool includeAnnots = true;
    bool standardTextAnnots = true;
    bool embedEditableData = true;
    bool matchPdfPaneTextLayout = true;
    pdf_annotation_export::TextColorOptions textColor;
    double pdfScale = 1.0;
    int pngWidthPx = 0;
    int pngHeightPx = 0;
    file_output::PdfPngStyle pngStyle = file_output::PdfPngStyle::PdfLike;
    file_output::TextExportOptions textOptions{};
    file_output::NoteMarkupExportOptions noteMarkupOptions{};
    // The unified export dialog validates this user-selected destination before
    // any output begins.  An empty value is retained only for legacy callers.
    std::wstring outputPath;
    std::optional<workspace_zip::Selection> zip;
};

// The switch at the top of the export dialog. Auto picks PDF or note from the preset.
enum class ExportDialogPage {
    Auto,
    Pdf,
    Note,
    Zip,
    PdfMerge
};

bool ShowUnifiedExportDialog(HWND owner, ExportDialogKind preset, std::vector<ExportDialogResult>& out,
                             ExportDialogPage page = ExportDialogPage::Auto);
void ExecuteUnifiedExports(HWND hWnd, const std::vector<ExportDialogResult>& results);
// Called by the main window only after a requested pre-export integration transaction ends.
void CompleteUnifiedExportsAfterSave(HWND hWnd, bool saveSucceeded, bool saveRestarted);


