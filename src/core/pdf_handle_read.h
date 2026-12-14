#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>

#include <string>

// Reading a PDF through FPDF_LoadCustomDocument from a Win32 file handle.
namespace pdf_handle_read {

// Long-path form used when opening a PDF for reading. Unlike
// ToExtendedWin32PathIfAbsoluteLocal in core/path_safety.h it does not rewrite
// '/' separators; the callers that open PDFs have always behaved this way.
inline std::wstring ToExtendedPathIfAbsolute(const std::wstring& path) {
    if (path.rfind(L"\\\\?\\", 0) == 0) return path;
    if (path.size() >= 2 && path[0] == L'\\' && path[1] == L'\\') {
        // UNC path: \\server\share -> \\?\UNC\server\share
        return std::wstring(L"\\\\?\\UNC\\") + path.substr(2);
    }
    if (path.size() >= 3 && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/')) {
        return std::wstring(L"\\\\?\\") + path;
    }
    return path; // relative path
}

// FPDF_FILEACCESS::m_GetBlock for a HANDLE passed as m_Param. It reads at an
// explicit offset, so it never moves the handle's file pointer.
inline int GetBlock(void* param, unsigned long position, unsigned char* outBuffer, unsigned long size) {
    if (!param || !outBuffer || size == 0) return 0;
    HANDLE h = reinterpret_cast<HANDLE>(param);
    if (!h || h == INVALID_HANDLE_VALUE) return 0;

    OVERLAPPED ov{};
    ov.Offset = static_cast<DWORD>(position);
    ov.OffsetHigh = static_cast<DWORD>(static_cast<unsigned long long>(position) >> 32);
    DWORD read = 0;
    if (ReadFile(h, outBuffer, size, &read, &ov)) {
        return (read == size) ? 1 : 0;
    }
    DWORD e = GetLastError();
    if (e == ERROR_IO_PENDING) {
        if (GetOverlappedResult(h, &ov, &read, TRUE)) {
            return (read == size) ? 1 : 0;
        }
    }
    return 0;
}

} // namespace pdf_handle_read
