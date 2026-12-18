#pragma once

#include <optional>
#include <string>
#include <vector>

// Page selection for PDF export, parsed from the text the export dialog shows
// (for example "1-3a, 5n, 1[0:0:360:540]"). Pure: it never opens a document;
// the export flow validates the crop against the real page and writes.
namespace file_output {

struct PdfCropRectPt {
    double left = 0.0;
    double bottom = 0.0;
    double right = 0.0;
    double top = 0.0;
};

struct PdfPageSpec {
    int pageIndex = -1;     // 0-based
    bool withAnnotations = false;
    std::optional<PdfCropRectPt> cropPt;
    int rotation = 0; // Additional clockwise quarter turns on the output copy only.
};

// Validate source bounds before expanding a range; failure returns no partial selection.
[[nodiscard]] std::vector<PdfPageSpec> ParsePdfPageSpec(const std::wstring& spec, int pageCount,
                                                     bool defaultAnnot, std::wstring* err);

// The merge editor accepts page numbers and ranges only. The single annotation
// checkbox applies to every source. An empty result rejects the entire row.
[[nodiscard]] std::vector<PdfPageSpec> ParsePdfMergePages(std::wstring spec, int pageCount, bool annotations);

} // namespace file_output
