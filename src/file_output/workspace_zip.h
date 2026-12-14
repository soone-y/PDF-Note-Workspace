#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace workspace_zip {

struct Selection {
    std::filesystem::path workspace;
    std::filesystem::path folder;
    std::vector<std::filesystem::path> openFiles;
    bool directSession = false;
    bool mergeAnnotations = false;
};

using WriteBytes = std::function<bool(const void*, std::size_t)>;
using MergePdf = bool (*)(const std::filesystem::path& pdf, const std::filesystem::path& clrop,
                          const WriteBytes& write, std::wstring& error);

struct Result {
    Result(const wchar_t* message = nullptr, std::filesystem::path path = {}, std::wstring error = {})
        : messageId(message), source(std::move(path)), detail(std::move(error)) {}
    const wchar_t* messageId = nullptr;
    std::filesystem::path source;
    std::wstring detail;
    [[nodiscard]] bool ok() const { return messageId == nullptr; }
};

// Owns the temporary archive until the entire ZIP is ready to publish.
[[nodiscard]] Result Write(const Selection& selection, const std::filesystem::path& destination,
                           bool replaceExisting, MergePdf mergePdf);

} // namespace workspace_zip
