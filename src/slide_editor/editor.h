#pragma once
#include <windows.h>

namespace slide_editor {
inline constexpr wchar_t mode[] = L"--slide-editor";
[[nodiscard]] bool Launch() noexcept;
[[nodiscard]] int Run(HINSTANCE instance);
} // namespace slide_editor
