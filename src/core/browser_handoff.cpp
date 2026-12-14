#include "core/browser_handoff.h"

#include "core/json_fields.h"
#include "core/utf8_file_read.h"

#include <shellapi.h>
#include <array>
#include <vector>

namespace browser_handoff {

std::filesystem::path SetupPath(const std::filesystem::path& exeDir) {
    return exeDir / L"pdf_note_workspace_setup.json";
}

bool EnabledInSetup(const std::string& json) {
    size_t start = 0, end = 0;
    return json_fields::IsSyntacticallyValidJsonLite(json) &&
           json_fields::FindJsonFieldValueRange(json, kSetupKey, &start, &end) &&
           end - start == 4 && json.compare(start, 4, "true") == 0;
}

bool Enabled() {
    std::vector<wchar_t> executable(512);
    while (true) {
        const DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
        if (!length) return false;
        if (length < executable.size()) {
            const std::filesystem::path path(std::wstring_view(executable.data(), length));
            std::string json;
            return utf8_file::ReadLimited(SetupPath(path.parent_path()), kSetupMaxBytes, &json, nullptr) &&
                   EnabledInSetup(json);
        }
        if (executable.size() >= 32768) return false;
        executable.resize(executable.size() * 2);
    }
}

bool IsWebUrl(std::wstring_view uri) {
    const auto separator = uri.find(L':');
    if (separator != 4 && separator != 5) return false;
    const auto* scheme = separator == 4 ? L"http" : L"https";
    if (CompareStringOrdinal(uri.data(), static_cast<int>(separator), scheme, -1, TRUE) != CSTR_EQUAL)
        return false;
    const auto destination = uri.substr(separator + 1);
    if (destination.size() < 3 || destination.substr(0, 2) != L"//" ||
        destination.find_first_of(L"/?#", 2) == 2) return false;
    for (const wchar_t ch : uri) {
        if (ch <= 0x20 || ch == 0x7f || ch == L'\\' || ch == L'"') return false;
    }
    return true;
}

static Result OpenAssociatedTarget(HWND owner, const wchar_t* target) {
    SHELLEXECUTEINFOW request{};
    request.cbSize = sizeof(request);
    request.fMask = SEE_MASK_FLAG_NO_UI;
    request.hwnd = owner;
    request.lpVerb = L"open";
    request.lpFile = target;
    request.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&request) ? Result::Opened : Result::Failed;
}

Result OpenUrl(HWND owner, const std::wstring& uri) {
    if (!IsWebUrl(uri) || !Enabled()) return Result::Unavailable;
    return OpenAssociatedTarget(owner, uri.c_str());
}

bool IsSupportedOutput(const std::filesystem::path& path) {
    if (!path.is_absolute()) return false;
    constexpr std::array extensions{L".pdf", L".png", L".txt", L".md", L".markdown", L".html", L".htm", L".zip"};
    const auto ext = path.extension().wstring();
    for (const auto* accepted : extensions) {
        if (CompareStringOrdinal(ext.c_str(), -1, accepted, -1, TRUE) == CSTR_EQUAL) return true;
    }
    return false;
}

Result OpenOutput(HWND owner, const std::filesystem::path& path) {
    if (!IsSupportedOutput(path) || !Enabled()) return Result::Unavailable;
    return OpenAssociatedTarget(owner, path.c_str());
}

} // namespace browser_handoff
