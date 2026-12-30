// file: core/path_safety.h
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <vector>
#include <algorithm>

// Path safety helpers (no-network, no reparse traversal)

inline bool IsPathSeparator(wchar_t ch) { return ch == L'\\' || ch == L'/'; }

// Any spelling Windows may resolve outside a plain drive path: \\server\share,
// //server/share, \\?\..., \\.\... and \??\... . Purely lexical, so it is safe
// to call before anything touches the path. Call it before joining a path to a
// base folder: this toolchain's std::filesystem treats "\\\\server\\share" as
// relative, and "D:\\app" / "//server/share" becomes the local "D://server/share".
inline bool HasNetworkOrDevicePrefix(std::wstring_view path) {
    if (path.size() < 2 || !IsPathSeparator(path[0])) return false;
    return IsPathSeparator(path[1]) ||
           (path.size() >= 4 && path[1] == L'?' && path[2] == L'?' && IsPathSeparator(path[3]));
}

// True for every spelling that may reach a network server. The only prefixed
// paths judged local are "\\?\" and "\\.\" followed by a drive or a volume GUID,
// without "." or ".." parts: Windows resolves \\.\C:\..\UNC\server\share to the
// server. Modelled in tests/lean/PdfNote/NetworkPath.lean.
inline bool IsUncPathString(std::wstring_view path) {
    if (!HasNetworkOrDevicePrefix(path)) return false;
    if (path.size() < 4 || (path[2] != L'?' && path[2] != L'.') || !IsPathSeparator(path[3])) return true;
    path.remove_prefix(4);
    const auto end = [](std::wstring_view text) {
        size_t i = 0;
        while (i < text.size() && !IsPathSeparator(text[i])) ++i;
        return i;
    };
    const auto device = path.substr(0, end(path));
    const bool drive = device.size() == 2 && device[1] == L':' &&
        ((device[0] >= L'A' && device[0] <= L'Z') || (device[0] >= L'a' && device[0] <= L'z'));
    constexpr std::wstring_view kVolume = L"volume{";
    bool volume = device.size() > kVolume.size() && device.back() == L'}';
    for (size_t i = 0; volume && i < kVolume.size(); ++i) {
        const wchar_t ch = device[i] >= L'A' && device[i] <= L'Z' ? static_cast<wchar_t>(device[i] + 32) : device[i];
        volume = ch == kVolume[i];
    }
    if (!drive && !volume) return true;
    while (!path.empty()) {
        const size_t length = end(path);
        const auto part = path.substr(0, length);
        if (!part.empty() && part.find_first_not_of(L". ") == std::wstring_view::npos) return true;
        path.remove_prefix(std::min(length + 1, path.size()));
    }
    return false;
}

inline bool IsUncPath(const std::filesystem::path& p) {
    return IsUncPathString(p.wstring());
}

inline std::wstring ToExtendedWin32PathIfAbsoluteLocal(const std::filesystem::path& p) {
    std::wstring s = p.wstring();
    if (s.empty()) return s;
    std::replace(s.begin(), s.end(), L'/', L'\\');
    if (s.rfind(L"\\\\?\\", 0) == 0) return s;
    // \\.\C:\... is a local device spelling, not a server named ".".
    if (s.rfind(L"\\\\.\\", 0) == 0) {
        s[2] = L'?';
        return s;
    }
    // A drive-relative path such as "C:notes\\a.pdf" is not absolute and
    // cannot be converted to an extended path without changing its meaning.
    if (s.size() >= 3 && s[1] == L':' && (s[2] == L'\\' || s[2] == L'/')) {
        return L"\\\\?\\" + s;
    }
    if (s.rfind(L"\\\\", 0) == 0) {
        return L"\\\\?\\UNC\\" + s.substr(2);
    }
    return s;
}

inline bool TryIsReparsePointNoFollow(const std::filesystem::path& p, bool& outIsReparse) {
    outIsReparse = false;
    if (p.empty()) return false;
    const DWORD attrs = GetFileAttributesW(ToExtendedWin32PathIfAbsoluteLocal(p).c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) return false;
    outIsReparse = (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    return true;
}

inline std::int64_t FileTimeToUnixEpochMsWin32(const FILETIME& ft) {
    ULARGE_INTEGER value{};
    value.LowPart = ft.dwLowDateTime;
    value.HighPart = ft.dwHighDateTime;
    constexpr ULONGLONG kUnixEpochOffset100ns = 116444736000000000ULL;
    if (value.QuadPart < kUnixEpochOffset100ns) return 0;
    return static_cast<std::int64_t>((value.QuadPart - kUnixEpochOffset100ns) / 10000ULL);
}

inline bool TryGetPathAttributesWin32(const std::filesystem::path& p, DWORD* outAttrs = nullptr) {
    if (outAttrs) *outAttrs = INVALID_FILE_ATTRIBUTES;
    if (p.empty()) return false;
    std::wstring openPath = ToExtendedWin32PathIfAbsoluteLocal(p);
    DWORD attrs = GetFileAttributesW(openPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) return false;
    if (outAttrs) *outAttrs = attrs;
    return true;
}

inline bool PathExistsWin32(const std::filesystem::path& p) {
    return TryGetPathAttributesWin32(p, nullptr);
}

inline bool DirectoryExistsWin32(const std::filesystem::path& p) {
    DWORD attrs = INVALID_FILE_ATTRIBUTES;
    return TryGetPathAttributesWin32(p, &attrs) && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

inline bool RegularFileExistsWin32(const std::filesystem::path& p) {
    DWORD attrs = INVALID_FILE_ATTRIBUTES;
    return TryGetPathAttributesWin32(p, &attrs) && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

inline bool TryGetFileMetaWin32(const std::filesystem::path& path,
                                std::uint64_t* outSize,
                                std::int64_t* outMtimeMs) {
    if (outSize) *outSize = 0;
    if (outMtimeMs) *outMtimeMs = 0;
    if (path.empty()) return false;

    std::wstring openPath = ToExtendedWin32PathIfAbsoluteLocal(path);
    HANDLE h = CreateFileW(openPath.c_str(),
                           FILE_READ_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr,
                           OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;

    BY_HANDLE_FILE_INFORMATION info{};
    LARGE_INTEGER size{};
    const bool ok = GetFileInformationByHandle(h, &info) && GetFileSizeEx(h, &size) && size.QuadPart >= 0;
    CloseHandle(h);
    if (!ok) return false;

    if (outSize) *outSize = static_cast<std::uint64_t>(size.QuadPart);
    if (outMtimeMs) *outMtimeMs = FileTimeToUnixEpochMsWin32(info.ftLastWriteTime);
    return true;
}

inline bool ReadFileBytesWin32(const std::filesystem::path& path, std::string& out) {
    out.clear();
    if (path.empty()) return false;

    std::wstring openPath = ToExtendedWin32PathIfAbsoluteLocal(path);
    HANDLE h = CreateFileW(openPath.c_str(),
                           GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr,
                           OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER size{};
    const auto maxReadableSize = static_cast<unsigned long long>(std::numeric_limits<size_t>::max());
    if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 ||
        static_cast<unsigned long long>(size.QuadPart) > maxReadableSize) {
        CloseHandle(h);
        return false;
    }

    std::vector<char> buffer(static_cast<size_t>(size.QuadPart));
    size_t total = 0;
    while (total < buffer.size()) {
        const size_t remaining = buffer.size() - total;
        const DWORD chunkSize =
            static_cast<DWORD>(std::min<size_t>(remaining, static_cast<size_t>(1 << 20)));
        DWORD read = 0;
        if (!ReadFile(h, buffer.data() + total, chunkSize, &read, nullptr) || read == 0) {
            out.clear();
            CloseHandle(h);
            return false;
        }
        total += static_cast<size_t>(read);
    }

    CloseHandle(h);
    out.assign(buffer.begin(), buffer.end());
    return true;
}

[[nodiscard]] inline bool ReadFileBytesNoFollowLimitedWin32(
    const std::filesystem::path& path,
    std::uint64_t maxBytes,
    std::string& out) {
    out.clear();
    if (path.empty()) return false;

    const std::wstring openPath = ToExtendedWin32PathIfAbsoluteLocal(path);
    HANDLE handle = CreateFileW(openPath.c_str(),
                                GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr,
                                OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN |
                                    FILE_FLAG_OPEN_REPARSE_POINT,
                                nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;

    FILE_ATTRIBUTE_TAG_INFO tagInfo{};
    LARGE_INTEGER size{};
    const bool metadataOk =
        GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tagInfo, sizeof(tagInfo)) &&
        (tagInfo.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0 &&
        GetFileSizeEx(handle, &size) && size.QuadPart >= 0 &&
        static_cast<std::uint64_t>(size.QuadPart) <= maxBytes &&
        static_cast<unsigned long long>(size.QuadPart) <=
            static_cast<unsigned long long>(std::numeric_limits<size_t>::max());
    if (!metadataOk) {
        CloseHandle(handle);
        return false;
    }

    try {
        out.resize(static_cast<size_t>(size.QuadPart));
    } catch (...) {
        CloseHandle(handle);
        return false;
    }
    size_t total = 0;
    while (total < out.size()) {
        const DWORD requested = static_cast<DWORD>(
            std::min<size_t>(out.size() - total, static_cast<size_t>(1 << 20)));
        DWORD read = 0;
        if (!ReadFile(handle, out.data() + total, requested, &read, nullptr) || read == 0) {
            out.clear();
            CloseHandle(handle);
            return false;
        }
        total += static_cast<size_t>(read);
    }
    CloseHandle(handle);
    return true;
}

inline std::wstring NormalizePathKey(const std::wstring& path) {
    if (path.empty()) return L"";
    std::filesystem::path p(path);
    std::error_code ec;
    auto canon = std::filesystem::weakly_canonical(p, ec);
    std::wstring key = ec ? p.wstring() : canon.wstring();
    std::transform(key.begin(), key.end(), key.begin(), ::towlower);
    return key;
}
