#pragma once

#include <string>
#include <optional>
#include <vector>

#include "types.h"
#include "core/app_core.h"

namespace clrop_bridge {

enum class LoadAnnotationsValidation {
    None,
    Fast,
    Strong,
};

enum class CorruptFileHandling { Quarantine, KeepOriginal };

// New sidecars keep the document extension. An existing unambiguous PDF
// sidecar keeps its legacy name.
std::wstring ClropPathForPdf(const std::wstring& pdfPath);
// A failed adjacent-file merge may leave one verified file usable. Pin it
// for the current session. An empty override means both candidates are unsafe.
void SetCurrentAnnotationSidecar(std::optional<std::wstring> path);
[[nodiscard]] std::optional<std::wstring> CurrentAnnotationSidecarOverride();
[[nodiscard]] bool CanEditCurrentAnnotations();
[[nodiscard]] bool SidecarNamesAndMatchesSource(const std::filesystem::path& sidecar,
                                               const std::filesystem::path& source);

// clropファイルを読み、Annotation配列に変換する。
// mismatch には指定された validation における pdf_id 不一致を返す。err は致命エラー時。
bool LoadAnnotations(const std::wstring& clropPath,
                     const std::wstring& pdfPath,
                     std::vector<Annotation>& out,
                     bool& mismatch,
                     clrop::PdfId* loadedId,
                     std::wstring& err,
                     LoadAnnotationsValidation validation = LoadAnnotationsValidation::Strong,
                     const clrop::PdfId* expectedPdfId = nullptr,
                     CorruptFileHandling corruptFile = CorruptFileHandling::Quarantine,
                     size_t* unreadableItems = nullptr);
// True when the file holds annotations this version cannot read, or cannot be
// checked. Such a file must not be deleted as empty.
[[nodiscard]] bool MayHoldUnreadableAnnotations(const std::filesystem::path& clropPath);

// Annotation配列を clrop にシリアライズして保存する。
// Parts of the replaced clrop file that this version cannot read are kept.
bool SaveAnnotations(const std::wstring& clropPath,
                     const std::wstring& pdfPath,
                     const std::vector<Annotation>& annots,
                     std::wstring& err,
                     const std::wstring& publishedPdfPath = {});
bool SerializeAnnotations(const std::wstring& pdfPath,
                          const std::vector<Annotation>& annots,
                          std::string& outJson,
                          std::wstring& err,
                          const std::filesystem::path& replacedClropPath = {});

} // namespace clrop_bridge
