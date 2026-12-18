#include "workspace/file_labels.h"

#include "core/app_core.h"
#include "core/identity_path_scope.h"
#include "core/localization.h"
#include "workspace/file_entry.h"
#include "workspace/list_label_batch.h"

#include <filesystem>
#include <vector>

#include <windows.h>

namespace {

std::wstring FileBaseLabel(const FileEntry& file) {
    return workspace_display::FilenameOrPath(std::filesystem::path(file.path));
}

std::wstring FileLabelPrefix(workspace_display::FileLabelKind kind) {
    switch (kind) {
    case workspace_display::FileLabelKind::Pinned:
        return localization::Text(L"main.ui.5581ff31a58e").c_str();
    case workspace_display::FileLabelKind::Search:
        return localization::Text(L"main.ui.709793f5ff93").c_str();
    case workspace_display::FileLabelKind::Hierarchy:
        return localization::Text(L"main.ui.441dd4e29aa1").c_str();
    case workspace_display::FileLabelKind::Regular:
        return {};
    }
    return {};
}

// Where a pinned file came from, when that is not the session on display:
// "lecture / session", or only the session inside the current lecture.
// Lexical only: labels are rebuilt for every row and must not probe the disk.
std::wstring PinnedFileOriginLabel(const std::wstring& filePath) {
    const auto file = identity_path_scope::LocalPath(filePath);
    if (!file) return {};
    auto session = file->parent_path();
    auto written = std::filesystem::path(filePath).parent_path();
    if (const auto folder = session.filename().wstring(); folder == L"pdf" || folder == L"note") {
        session = session.parent_path();
        written = written.parent_path();
    }
    if (const auto current = identity_path_scope::LocalPath(g_currentSessionPath); current && *current == session) {
        return {};
    }
    for (const auto& lecturePath : g_lectures) {
        const auto lecture = identity_path_scope::LocalPath(lecturePath);
        if (!lecture || (session != *lecture && !identity_path_scope::Below(session, *lecture))) continue;
        // LocalPath lower-cases, so take the names as written from the file path.
        std::vector<std::wstring> parts;
        for ([[maybe_unused]] const auto& part : session.lexically_relative(*lecture)) {
            parts.insert(parts.begin(), written.filename().wstring());
            written = written.parent_path();
        }
        std::wstring sessionName;
        for (const auto& part : parts) {
            if (!sessionName.empty()) sessionName += L'\\';
            sessionName += part;
        }
        const auto currentLecture = identity_path_scope::LocalPath(g_currentLecturePath);
        if (currentLecture && *currentLecture == *lecture) {
            return sessionName.empty() ? localization::Text(L"main.ui.edaca69ae4a6") : sessionName;
        }
        auto lectureName = std::filesystem::path(lecturePath).filename().wstring();
        if (lectureName.empty()) lectureName = lecturePath;
        return sessionName.empty() ? lectureName : lectureName + L" / " + sessionName;
    }
    return {};
}

// A listed note without a file is a new note whose text is protected only
// until Save Work creates it. Mark it so the list does not look saved.
bool IsUnsavedNewNoteLabelTarget(const std::wstring& filePath) {
    if (!IsNoteFile(std::filesystem::path(filePath))) return false;
    if (GetFileAttributesW(filePath.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

std::wstring FileDisplayLabel(const std::wstring& filePath, const std::wstring& base,
                              const std::wstring& parent) {
    if (filePath.empty()) return L"-";
    const auto kind = workspace_display::FileLabelKindForPath(filePath);
    std::wstring prefix = FileLabelPrefix(kind);
    if (IsUnsavedNewNoteLabelTarget(filePath)) prefix += localization::Text(L"workspace.file_label.unsaved_new_note");
    auto label = workspace_display::WithParentSuffix(prefix + base, parent);
    if (kind == workspace_display::FileLabelKind::Pinned) {
        if (const auto origin = PinnedFileOriginLabel(filePath); !origin.empty()) {
            label += localization::Format(L"workspace.file_label.pinned_origin", {{L"ORIGIN", origin}});
        }
    }
    return label;
}

} // namespace

std::wstring FileDisplayLabelForPath(const std::wstring& filePath,
                                    const std::vector<FileEntry>& files) {
    if (filePath.empty()) return L"-";
    const auto base = workspace_display::FilenameOrPath(std::filesystem::path(filePath));
    const auto parent = workspace_display::ParentSuffixForLabel(filePath, base, files,
        FileBaseLabel, [](const FileEntry& item) -> const auto& { return item.path; });
    return FileDisplayLabel(filePath, base, parent);
}

std::vector<std::wstring> FileDisplayLabelsForPaths(const std::vector<FileEntry>& files) {
    const workspace_display::LabelBatch labels(files, FileBaseLabel);
    const auto parents = labels.ParentSuffixes(files, [](const FileEntry& item) -> const auto& { return item.path; });
    std::vector<std::wstring> result;
    result.reserve(files.size());
    for (size_t i = 0; i < files.size(); ++i) {
        result.push_back(FileDisplayLabel(files[i].path, labels.Base(i), parents[i]));
    }
    return result;
}
