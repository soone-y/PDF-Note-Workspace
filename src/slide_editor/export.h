#pragma once
#include "slides.h"
#include <windows.h>
#include <bcrypt.h>
#include <shobjidl.h>
#include <iomanip>
#include <sstream>

namespace slides {
namespace fs = std::filesystem;
inline void saveNew(const fs::path &target, const Bytes &bytes) {
    require(target.is_absolute() && !fs::exists(target));
    GUID id{};
    wchar_t name[40]{};
    require(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, name, 40) > 0);
    auto stage = target.parent_path() / name;
    HANDLE file =
        CreateFileW(stage.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(file != INVALID_HANDLE_VALUE);
    DWORD written = 0;
    bool ok = WriteFile(file, bytes.data(), DWORD(bytes.size()), &written, nullptr) &&
              written == bytes.size() && FlushFileBuffers(file);
    bool closed = CloseHandle(file);
    try {
        require(ok && closed && read(stage) == bytes && MoveFileW(stage.c_str(), target.c_str()));
    } catch (...) {
        DeleteFileW(stage.c_str());
        throw;
    }
}

[[nodiscard]] inline Bytes coordinates(const Pdf &source, const Layout &layout) {
    unsigned char digest[32]{};
    require(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, const_cast<PUCHAR>(source.bytes.data()),
                       static_cast<ULONG>(source.bytes.size()), digest, sizeof(digest)) >= 0);
    std::ostringstream json;
    json.imbue(std::locale::classic());
    json << R"({"sha256":")" << std::hex << std::setfill('0');
    for (unsigned char byte : digest)
        json << std::setw(2) << unsigned(byte);
    json << R"(","pages":[)" << std::dec << std::setprecision(17);
    bool firstPage = true;
    for (const auto &s : layout) {
        json << (firstPage ? "[" : ",[");
        firstPage = false;
        bool first = true;
        for (auto a : s.boxes) {
            require(s.valid(a));
            json << (first ? "[" : ",[") << a.l / s.w << ',' << a.t / s.h << ',' << a.r / s.w << ','
                 << a.b / s.h << ']';
            first = false;
        }
        json << ']';
    }
    json << "]}";
    auto str = json.str();
    return {str.begin(), str.end()};
}

[[nodiscard]] inline fs::path saveBundle(const fs::path &parent, const fs::path &input, const Pdf &source,
                                         const Layout &layout, const Pdf &output) {
    require(parent.is_absolute() && fs::is_directory(parent));
    auto base = input.stem().wstring() + L"_slides";
    auto target = parent / base;
    for (int i = 2; fs::exists(target); ++i)
        target = parent / (base + L"_" + std::to_wstring(i));
    Pdf preview(overview(source, layout));
    require(FPDF_GetPageCount(preview.doc.get()) == int(layout.size()));
    auto json = coordinates(source, layout);
    GUID id{};
    wchar_t name[40]{};
    require(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, name, 40) > 0);
    auto stage = parent / name;
    require(CreateDirectoryW(stage.c_str(), nullptr));
    try {
        saveNew(stage / L"slides.pdf", output.bytes);
        saveNew(stage / L"preview.pdf", preview.bytes);
        saveNew(stage / L"layout.json", json);
        require(MoveFileW(stage.c_str(), target.c_str()));
    } catch (...) {
        for (auto file : {L"slides.pdf", L"preview.pdf", L"layout.json"})
            DeleteFileW((stage / file).c_str());
        RemoveDirectoryW(stage.c_str());
        throw;
    }
    return target;
}

struct ComRelease {
    template <class T> void operator()(T *ptr) const { ptr->Release(); }
};
[[nodiscard]] inline fs::path selectDirectory(HWND owner, const std::wstring &title) {
    IFileOpenDialog *raw = nullptr;
    require(
        SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&raw))));
    std::unique_ptr<IFileOpenDialog, ComRelease> dialog(raw);
    require(SUCCEEDED(dialog->SetTitle(title.c_str())) &&
            SUCCEEDED(dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST |
                                         FOS_DONTADDTORECENT | FOS_NOCHANGEDIR)));
    HRESULT result = dialog->Show(owner);
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        return {};
    IShellItem *selected = nullptr;
    require(SUCCEEDED(result) && SUCCEEDED(dialog->GetResult(&selected)));
    std::unique_ptr<IShellItem, ComRelease> item(selected);
    PWSTR buffer = nullptr;
    require(SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &buffer)));
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(buffer, CoTaskMemFree);
    return fs::path(path.get());
}
} // namespace slides
