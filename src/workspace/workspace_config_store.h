#pragma once

#include "core/workspace_config.h"

#include <filesystem>
#include <string>

namespace workspace_config_store {

[[nodiscard]] WorkspaceConfig Load(const std::wstring& root, const std::wstring& activeRoot);
[[nodiscard]] bool Save(const std::filesystem::path& root, const WorkspaceConfig& cfg,
                        const std::wstring& activeRoot);
[[nodiscard]] bool SaveToFile(const std::filesystem::path& path, const WorkspaceConfig& cfg,
                              const std::wstring& activeRoot);
// True while workspace.json under root must not be written: the file could not
// be fully read and the user left it unchanged, or its rebuild failed.
[[nodiscard]] bool IsSavingHeld(const std::filesystem::path& root);

} // namespace workspace_config_store
