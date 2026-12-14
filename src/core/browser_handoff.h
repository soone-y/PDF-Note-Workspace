#pragma once

#include <windows.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace browser_handoff {

inline constexpr auto kSetupKey = "allowBrowserHandoff";
inline constexpr auto kSetupMaxBytes = 256ull * 1024ull;

[[nodiscard]] std::filesystem::path SetupPath(const std::filesystem::path& exeDir);
[[nodiscard]] bool EnabledInSetup(const std::string& json);
[[nodiscard]] bool Enabled();
// Implemented by the main application's setup store.
[[nodiscard]] bool SetEnabled(bool enabled);
[[nodiscard]] bool IsWebUrl(std::wstring_view uri);
[[nodiscard]] bool IsSupportedOutput(const std::filesystem::path& path);

enum class Result { Unavailable, Failed, Opened };
// Called only by explicit UI commands. Recheck the shared setting before asking
// Windows to hand off the URL or completed local output to its registered app.
[[nodiscard]] Result OpenUrl(HWND owner, const std::wstring& uri);
[[nodiscard]] Result OpenOutput(HWND owner, const std::filesystem::path& path);

} // namespace browser_handoff
