#include "file_output/workspace_zip.h"

#include "clrop/bridge.h"
#include "core/annotation_sidecar_path.h"
#include "core/identity_path_scope.h"
#include "diagnostics/normal_operations.h"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <set>

namespace workspace_zip {
namespace {

namespace fs = std::filesystem;
constexpr auto kSourceError = L"export.zip.source_failed";
constexpr auto kWriteError = L"export.zip.write_failed";
constexpr auto kTempBase = L".pdf-note-workspace-zip";
constexpr DWORD kUnusableSource = FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE;

struct FileHandle {
    FileHandle() = default;
    explicit FileHandle(HANDLE handle) : value(handle) {}
    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;
    HANDLE value = INVALID_HANDLE_VALUE;
    ~FileHandle() { Close(); }
    bool Close() noexcept {
        if (value == INVALID_HANDLE_VALUE) return true;
        const HANDLE handle = value;
        value = INVALID_HANDLE_VALUE;
        return CloseHandle(handle) != FALSE;
    }
};

struct TemporaryArchive {
    fs::path path;
    FileHandle file;
    ~TemporaryArchive() {
        file.Close();
        if (!path.empty()) DeleteFileW(ToExtendedWin32PathIfAbsoluteLocal(path).c_str());
    }
};

struct Entry {
    fs::path source, name, sidecar;
    bool directory = false;
    FILETIME timestamp{};
};

using Entries = std::map<fs::path, Entry>;

bool SafeLocal(const fs::path& path) {
    const auto local = identity_path_scope::LocalPath(path.wstring());
    return local && identity_path_scope::NoReparseAncestors(*local);
}

bool SameName(const fs::path& left, const fs::path& right) {
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
}

struct WindowsNameLess {
    bool operator()(const std::wstring& left, const std::wstring& right) const {
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};

struct FindHandle {
    HANDLE value;
    ~FindHandle() { if (value != INVALID_HANDLE_VALUE) FindClose(value); }
};

Result CollectFolder(const Selection& request, const fs::path& destination, Entries& entries) {
    struct Directory { fs::path path, name; };
    const fs::path rootName = request.folder.filename();
    if (rootName.empty() || !SafeLocal(request.folder) || !DirectoryExistsWin32(request.folder)) {
        return {kSourceError, request.folder};
    }
    std::vector<Directory> pending{{request.folder, rootName}};
    entries.emplace(*identity_path_scope::LocalPath(request.folder.wstring()),
                    Entry{request.folder, rootName, {}, true});
    while (!pending.empty()) {
        const auto dir = std::move(pending.back());
        pending.pop_back();
        if (!SafeLocal(dir.path)) return {kSourceError, dir.path};
        WIN32_FIND_DATAW item{};
        const FindHandle search{FindFirstFileW(ToExtendedWin32PathIfAbsoluteLocal(dir.path / L"*").c_str(), &item)};
        if (search.value == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_NOT_FOUND && DirectoryExistsWin32(dir.path)) continue;
            return {kSourceError, dir.path};
        }
        do {
            const fs::path leaf(item.cFileName);
            if (leaf == L"." || leaf == L"..") continue;
            const bool isDirectory = (item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (isDirectory && SameName(leaf, workspace_layout::kRootName)) continue;
            if (!isDirectory && leaf.extension() == L".tmp" &&
                leaf.native().find(std::wstring(kTempBase) + L".__atomic__.") == 0) continue;
            const auto source = dir.path / leaf;
            if (SameName(source, destination)) continue;
            // Leaving a file out silently would make the ZIP look complete.
            if (item.dwFileAttributes & kUnusableSource) return {L"export.zip.source_unavailable", source};
            const auto name = dir.name / leaf;
            if (isDirectory) {
                const bool atDirectRoot = request.directSession && dir.path == request.folder;
                if (request.directSession && (!atDirectRoot ||
                    (!SameName(leaf, L"pdf") && !SameName(leaf, L"note")))) continue;
                pending.push_back({source, name});
            }
            const auto key = identity_path_scope::LocalPath(source.wstring());
            if (!key || !entries.emplace(*key, Entry{source, name, {}, isDirectory, item.ftLastWriteTime}).second)
                return {kSourceError, source};
        } while (FindNextFileW(search.value, &item));
        if (GetLastError() != ERROR_NO_MORE_FILES) return {kSourceError, dir.path};
    }
    return {};
}

Result CollectOpenFiles(const Selection& request, const fs::path& destination, Entries& entries) {
    for (const auto& source : request.openFiles) {
        const auto key = identity_path_scope::LocalPath(source.wstring());
        if (!key || !SafeLocal(source) || SameName(source, destination) ||
            !workspace_write_boundary::ManagedWorkspaceRootOf(source).empty()) return {kSourceError, source};
        WIN32_FILE_ATTRIBUTE_DATA info{};
        if (!GetFileAttributesExW(ToExtendedWin32PathIfAbsoluteLocal(source).c_str(), GetFileExInfoStandard, &info) ||
            (info.dwFileAttributes & (kUnusableSource | FILE_ATTRIBUTE_DIRECTORY))) return {kSourceError, source};
        entries.try_emplace(*key, Entry{source, source.filename(), {}, false, info.ftLastWriteTime});
        if (!SameName(source.extension(), L".pdf") && !annotation_sidecar::IsImageSource(source)) continue;
        const bool pdf = SameName(source.extension(), L".pdf");
        auto sidecars = std::vector<fs::path>{annotation_sidecar::PathFor(source)};
        if (pdf && !annotation_sidecar::HasOtherSourceForLegacyPdfPath(source)) {
            sidecars.push_back(annotation_sidecar::LegacyPdfPathFor(source));
        }
        for (const auto& sidecar : sidecars) {
            if (!GetFileAttributesExW(ToExtendedWin32PathIfAbsoluteLocal(sidecar).c_str(), GetFileExInfoStandard, &info)) {
                if (GetLastError() == ERROR_FILE_NOT_FOUND) continue;
                return {kSourceError, sidecar};
            }
            if (info.dwFileAttributes & (kUnusableSource | FILE_ATTRIBUTE_DIRECTORY)) return {kSourceError, sidecar};
            if (sidecar == sidecars.front() && PathExistsWin32(fs::path(source.wstring() + L".pdf")) &&
                !clrop_bridge::SidecarNamesAndMatchesSource(sidecar, source)) continue;
            entries.try_emplace(*identity_path_scope::LocalPath(sidecar.wstring()),
                                Entry{sidecar, sidecar.filename(), {}, false, info.ftLastWriteTime});
        }
    }
    return {};
}

void AssociateSidecars(Entries& entries) {
    for (auto& [key, entry] : entries) {
        if (entry.directory || key.extension() != L".pdf") continue;
        const auto sidecarKey = annotation_sidecar::PreferredPath(key);
        const auto sidecar = entries.find(sidecarKey);
        if (sidecar == entries.end() || sidecar->second.directory) continue;
        entry.sidecar = sidecar->second.source;
        entries.erase(sidecar);
    }
}

// Keep forward slashes and the UTF-8 flag in both headers (including for names
// that happen to be ASCII). Prohibit components that Windows could reinterpret.
std::string ZipName(const Entry& entry) {
    if (!identity_path_scope::SafeRelative(entry.name)) return {};
    for (const auto& part : entry.name) {
        const auto name = part.wstring();
        if (name.empty() || name.back() == L'.' || name.back() == L' ') return {};
    }
    auto name = entry.name.generic_wstring();
    if (entry.directory) name += L'/';
    if (name.size() > UINT16_MAX) return {};
    const int length = static_cast<int>(name.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name.data(), length, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0 || bytes > UINT16_MAX) return {};
    std::string utf8(bytes, '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name.data(), length, utf8.data(), bytes, nullptr, nullptr)) return {};
    return utf8;
}

FileHandle OpenSource(const fs::path& path) {
    if (!SafeLocal(path)) return {};
    const HANDLE handle = CreateFileW(ToExtendedWin32PathIfAbsoluteLocal(path).c_str(), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return {};
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & (kUnusableSource | FILE_ATTRIBUTE_DIRECTORY))) {
        CloseHandle(handle);
        return {};
    }
    return FileHandle(handle);
}

struct ZipEntry {
    std::string name;
    uint64_t offset = 0, size = 0;
    uint32_t crc = 0;
    WORD date = 33, time = 0;
    bool directory = false;
};

// Stream stored entries. Revisit each local header after writing its body, so
// PDFium can stream a converted PDF without an extra copy or a temporary PDF.
// Reserve a fixed local extra field and use ZIP64 only when a limit is reached.
class ZipWriter {
public:
    explicit ZipWriter(HANDLE file) : file_(file) {}

    bool Begin(ZipEntry& entry) {
        entry.offset = position_;
        return LocalHeader(entry) && Write(entry.name) && LocalExtra(entry);
    }

    bool Append(ZipEntry& entry, const void* data, size_t size) noexcept {
        if (size > UINT32_MAX || !Write(data, static_cast<DWORD>(size))) return false;
        entry.crc = crc32(entry.crc, static_cast<const Bytef*>(data), static_cast<uInt>(size));
        entry.size += size;
        return true;
    }

    bool End(ZipEntry&& entry) {
        const uint64_t end = position_;
        if (!Seek(entry.offset) || !LocalHeader(entry) || !Write(entry.name) || !LocalExtra(entry) || !Seek(end)) return false;
        entries_.push_back(std::move(entry));
        return true;
    }

    bool Finish() {
        const uint64_t centralOffset = position_;
        for (const auto& entry : entries_) if (!CentralHeader(entry)) return false;
        const uint64_t centralSize = position_ - centralOffset;
        const uint64_t count = entries_.size();
        if (count >= UINT16_MAX || centralOffset >= UINT32_MAX || centralSize >= UINT32_MAX) {
            const auto endOffset = position_;
            if (!Fields(uint32_t{0x06064b50}, uint64_t{44}, uint16_t{45}, uint16_t{45}, uint32_t{0}, uint32_t{0},
                       count, count, centralSize, centralOffset) ||
                !Fields(uint32_t{0x07064b50}, uint32_t{0}, endOffset, uint32_t{1})) return false;
        }
        const auto count16 = static_cast<uint16_t>(std::min<uint64_t>(count, UINT16_MAX));
        return Fields(uint32_t{0x06054b50}, uint16_t{0}, uint16_t{0}, count16, count16,
                      Limit32(centralSize), Limit32(centralOffset), uint16_t{0});
    }

private:
    static uint32_t Limit32(uint64_t size) { return static_cast<uint32_t>(std::min<uint64_t>(size, UINT32_MAX)); }

    template<class... T>
    bool Fields(T... values) {
        std::array<unsigned char, (sizeof(T) + ...)> bytes{};
        size_t cursor = 0;
        const auto append = [&](auto value) {
            for (size_t i = 0; i < sizeof(value); ++i)
                bytes[cursor++] = static_cast<unsigned char>((value >> (8 * i)) & 0xff);
        };
        (append(values), ...);
        return Write(bytes.data(), static_cast<DWORD>(bytes.size()));
    }

    bool LocalHeader(const ZipEntry& e) {
        const uint32_t size = Limit32(e.size);
        return Fields(uint32_t{0x04034b50}, static_cast<uint16_t>(size == UINT32_MAX ? 45 : 20), uint16_t{0x800}, uint16_t{0},
            e.time, e.date, e.crc, size, size, static_cast<uint16_t>(e.name.size()), uint16_t{20});
    }

    bool LocalExtra(const ZipEntry& e) {
        if (e.size >= UINT32_MAX) return Fields(uint16_t{1}, uint16_t{16}, e.size, e.size);
        // A reserved extra field fills the space allocated for a possible ZIP64 local header.
        return Fields(uint16_t{0xffff}, uint16_t{16}, uint64_t{0}, uint64_t{0});
    }

    bool CentralHeader(const ZipEntry& e) {
        const bool bigSize = e.size >= UINT32_MAX;
        const bool bigOffset = e.offset >= UINT32_MAX;
        const auto extra = static_cast<uint16_t>((bigSize ? 16 : 0) + (bigOffset ? 8 : 0));
        const auto version = static_cast<uint16_t>(extra ? 45 : 20);
        if (!Fields(uint32_t{0x02014b50}, version, version, uint16_t{0x800}, uint16_t{0}, e.time, e.date,
                    e.crc, Limit32(e.size), Limit32(e.size), static_cast<uint16_t>(e.name.size()),
                    static_cast<uint16_t>(extra ? extra + 4 : 0), uint16_t{0}, uint16_t{0}, uint16_t{0},
                    uint32_t{e.directory ? FILE_ATTRIBUTE_DIRECTORY : 0u}, Limit32(e.offset)) || !Write(e.name)) return false;
        if (extra && !Fields(uint16_t{1}, extra)) return false;
        if (bigSize && !Fields(e.size, e.size)) return false;
        return !bigOffset || Fields(e.offset);
    }

    bool Write(const std::string& data) noexcept { return Write(data.data(), static_cast<DWORD>(data.size())); }
    bool Write(const void* data, DWORD size) noexcept {
        DWORD actual = 0;
        if (!WriteFile(file_, data, size, &actual, nullptr) || actual != size) return false;
        position_ += actual;
        return true;
    }
    bool Seek(uint64_t position) noexcept {
        LARGE_INTEGER offset{};
        offset.QuadPart = static_cast<LONGLONG>(position);
        if (!SetFilePointerEx(file_, offset, nullptr, FILE_BEGIN)) return false;
        position_ = position;
        return true;
    }

    HANDLE file_;
    uint64_t position_ = 0;
    std::vector<ZipEntry> entries_;
};

Result WriteEntry(ZipWriter& zip, const Entry& entry, std::string name, MergePdf mergePdf) {
    ZipEntry record{std::move(name)};
    record.directory = entry.directory;
    FILETIME localTime{};
    WORD date = 0, time = 0;
    if (FileTimeToLocalFileTime(&entry.timestamp, &localTime) && FileTimeToDosDateTime(&localTime, &date, &time)) {
        record.date = date;
        record.time = time;
    }
    if (!zip.Begin(record)) return {kWriteError};
    if (!entry.directory) {
        const auto file = OpenSource(entry.source);
        if (file.value == INVALID_HANDLE_VALUE) return {kSourceError, entry.source};
        if (entry.sidecar.empty()) {
            std::array<char, 64 * 1024> buffer;
            for (;;) {
                DWORD read = 0;
                if (!ReadFile(file.value, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr))
                    return {kSourceError, entry.source};
                if (!read) break;
                if (!zip.Append(record, buffer.data(), read)) return {kWriteError};
            }
        } else {
            const auto sidecar = OpenSource(entry.sidecar);
            if (sidecar.value == INVALID_HANDLE_VALUE) return {kSourceError, entry.sidecar};
            std::wstring error;
            bool written = true;
            const bool merged = mergePdf && mergePdf(entry.source, entry.sidecar, [&](const void* data, size_t size) {
                written = written && zip.Append(record, data, size);
                return written;
            }, error);
            if (!written) return {kWriteError};
            if (!merged || !record.size)
                return {L"export.zip.merge_failed", entry.source, std::move(error)};
        }
    }
    if (!zip.End(std::move(record))) return {kWriteError};
    return {};
}

} // namespace

Result Write(const Selection& selection, const fs::path& destination, bool replaceExisting, MergePdf mergePdf) {
    try {
        if (!SameName(destination.extension(), L".zip") || !SafeLocal(destination) ||
            !DirectoryExistsWin32(destination.parent_path()) ||
            !workspace_write_boundary::ManagedWorkspaceRootOf(destination).empty() ||
            !workspace_write_boundary::Allows(selection.workspace, destination, destination.parent_path(), {}, nullptr))
            return {kWriteError};
        Entries entries;
        const auto collection = selection.folder.empty() ? CollectOpenFiles(selection, destination, entries)
                                                        : CollectFolder(selection, destination, entries);
        if (!collection.ok()) return collection;
        if (entries.empty()) return {L"export.zip.no_files"};
        if (selection.mergeAnnotations) AssociateSidecars(entries);

        write_checks::NormalOperation observation(selection.workspace, destination);
        TemporaryArchive temp;
        if (!atomic_write::CreateUniqueTempFile(destination.parent_path() / kTempBase,
                destination.parent_path(), &temp.path, &temp.file.value, nullptr))
            return {kWriteError};
        ZipWriter zip(temp.file.value);
        std::set<std::wstring, WindowsNameLess> names;
        for (const auto& [key, entry] : entries) {
            auto name = ZipName(entry);
            if (name.empty() || !names.insert(entry.name.wstring()).second) return {kSourceError, entry.source};
            auto result = WriteEntry(zip, entry, std::move(name), mergePdf);
            if (!result.ok()) return result;
        }
        if (!zip.Finish() || !FlushFileBuffers(temp.file.value) || !temp.file.Close() || !SafeLocal(destination) ||
            !workspace_write_boundary::Allows(selection.workspace, destination, temp.path, {}, nullptr)) return {kWriteError};

        const auto targetPath = ToExtendedWin32PathIfAbsoluteLocal(destination);
        const auto attrs = GetFileAttributesW(targetPath.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & (kUnusableSource | FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY)))
            return {kWriteError};
        if (!MoveFileExW(ToExtendedWin32PathIfAbsoluteLocal(temp.path).c_str(), targetPath.c_str(),
                MOVEFILE_WRITE_THROUGH | (replaceExisting ? MOVEFILE_REPLACE_EXISTING : 0))) return {kWriteError};
        temp.path.clear();
        observation.Success();
        return {};
    } catch (...) {
        return {kWriteError};
    }
}

} // namespace workspace_zip
