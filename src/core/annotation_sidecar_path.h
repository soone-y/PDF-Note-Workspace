#pragma once

#include "core/path_safety.h"
#include <cwctype>
#include <filesystem>

namespace annotation_sidecar {

[[nodiscard]] inline std::wstring LowerExtension(const std::filesystem::path& path) {
    auto extension = path.extension().wstring();
    for (auto& ch : extension) ch = static_cast<wchar_t>(std::towlower(ch));
    return extension;
}

[[nodiscard]] inline bool IsImageSource(const std::filesystem::path& path) {
    const auto extension = LowerExtension(path);
    return extension == L".png" || extension == L".jpg" || extension == L".jpeg";
}

[[nodiscard]] inline std::filesystem::path PathFor(std::filesystem::path source) {
    source += L".clrop";
    return source;
}

[[nodiscard]] inline std::filesystem::path LegacyPdfPathFor(std::filesystem::path source) {
    return source.replace_extension(L".clrop");
}

[[nodiscard]] inline bool HasOtherSourceForLegacyPdfPath(const std::filesystem::path& pdf) {
    // photo.png.clrop is the new sidecar for photo.png as well as the old
    // sidecar for photo.png.pdf. Reserve the name for the full-name source.
    const auto stem = pdf.parent_path() / pdf.stem();
    return (LowerExtension(stem) == L".pdf" || IsImageSource(stem)) && PathExistsWin32(stem);
}

[[nodiscard]] inline std::filesystem::path PreferredPath(const std::filesystem::path& source) {
    if (LowerExtension(source) == L".pdf" && !HasOtherSourceForLegacyPdfPath(source)) {
        const auto legacy = LegacyPdfPathFor(source);
        if (PathExistsWin32(legacy)) return legacy;
    }
    return PathFor(source);
}

} // namespace annotation_sidecar
