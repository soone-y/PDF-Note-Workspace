// file: ui/core/edit_beep_guard.h
#pragma once

// Silences the warning beep that the standard Windows edit controls play by
// themselves (AGENTS.md requirement 3).  Rich edit (the note editor) and EDIT
// call the user32 beep function when nothing can be deleted, when input hits a
// read-only control or the text limit, and in other cases the application
// cannot see.  The source has no such call, so these beeps can only be
// stopped where the control looks the function up.
//
// What this changes: in this process only, the import-table entry through
// which the listed control modules reach that beep function is pointed at
// SilentBeep, which plays nothing.  Nothing else is touched: no file on disk,
// no code bytes, no other process and no Windows setting; the change ends
// with the process.  Entries are validated before writing, already redirected
// entries are skipped, and any unexpected module layout leaves the module
// unchanged (it then keeps its original, audible behavior).
//
// Beeps from user32 itself (menus, dialog manager) do not pass through these
// tables; ui/core/silent_input_filter.h handles those input routes.
// Header-only so the main application, standalone recovery and the read-only
// viewer share it without extra build units.

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <string>

namespace ui::edit_beep_guard {

// Receives each silenced call: the beep type and an address inside the module
// that asked for it.  Used only by the optional sound log.
using BeepObserver = void (*)(UINT type, const void* caller);

// File name (no folder) of a loaded module, or empty.  Growing buffer: the
// long-path contract forbids fixed MAX_PATH buffers.
[[nodiscard]] inline std::wstring ModuleFileName(HMODULE module) {
    std::wstring buffer(260, L'\0');
    for (int attempt = 0; attempt < 8; ++attempt) {
        const DWORD length = GetModuleFileNameW(module, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) return {};
        if (length < buffer.size()) {
            buffer.resize(length);
            const std::size_t slash = buffer.find_last_of(L"\\/");
            return slash == std::wstring::npos ? buffer : buffer.substr(slash + 1);
        }
        buffer.resize(buffer.size() * 2);
    }
    return {};
}

namespace detail {
inline BeepObserver g_observer = nullptr;
inline long g_redirectedSlots = 0;

// Plays nothing.  Reports the call to the observer when one is set.
inline BOOL WINAPI SilentBeep(UINT type) {
    if (BeepObserver observer = g_observer) observer(type, __builtin_return_address(0));
    return TRUE;
}

// Only these control modules are changed.
[[nodiscard]] inline bool IsGuardedModuleName(const wchar_t* fileName) noexcept {
    for (const wchar_t* name : {L"msftedit.dll", L"riched20.dll", L"comctl32.dll"}) {
        if (_wcsicmp(fileName, name) == 0) return true;
    }
    return false;
}

// True when [rva, rva + size) lies inside the mapped image.
[[nodiscard]] inline bool InImage(DWORD imageSize, ULONGLONG rva, ULONGLONG size) noexcept {
    return rva != 0 && rva < imageSize && size <= imageSize - rva;
}

inline void RedirectThunks(BYTE* base, DWORD imageSize, DWORD namesRva, DWORD slotsRva) noexcept {
    if (!InImage(imageSize, namesRva, sizeof(IMAGE_THUNK_DATA)) ||
        !InImage(imageSize, slotsRva, sizeof(IMAGE_THUNK_DATA))) {
        return;
    }
    auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + namesRva);
    auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + slotsRva);
    const auto silent = reinterpret_cast<ULONG_PTR>(&SilentBeep);
    for (; ; ++names, ++slots) {
        const auto namesOffset = static_cast<ULONGLONG>(reinterpret_cast<BYTE*>(names) - base);
        const auto slotsOffset = static_cast<ULONGLONG>(reinterpret_cast<BYTE*>(slots) - base);
        if (!InImage(imageSize, namesOffset, sizeof(*names)) || !InImage(imageSize, slotsOffset, sizeof(*slots))) {
            return;
        }
        const ULONGLONG nameEntry = names->u1.AddressOfData;
        if (nameEntry == 0) return;
        if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
        if (!InImage(imageSize, nameEntry, sizeof(WORD) + 12)) continue;  // hint + name + NUL
        const auto* byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + nameEntry);
        // Exactly the beep function's exported name, including the terminator.
        if (std::memcmp(byName->Name, "MessageBeep", 12) != 0) continue;
        ULONG_PTR* slot = &slots->u1.Function;
        if (*slot == silent) continue;
        DWORD oldProtect = 0;
        if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &oldProtect)) continue;
        // One aligned pointer-sized store: a concurrent caller sees either the
        // old or the new entry, never a torn one.
        InterlockedExchangePointer(reinterpret_cast<PVOID volatile*>(slot), reinterpret_cast<PVOID>(silent));
        VirtualProtect(slot, sizeof(*slot), oldProtect, &oldProtect);
        ++g_redirectedSlots;
    }
}

inline void RedirectModule(HMODULE module) noexcept {
    auto* base = reinterpret_cast<BYTE*>(module);
    MODULEINFO info{};
    if (!K32GetModuleInformation(GetCurrentProcess(), module, &info, sizeof(info))) return;
    const DWORD imageSize = info.SizeOfImage;
    if (imageSize < sizeof(IMAGE_DOS_HEADER)) return;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 ||
        !InImage(imageSize, static_cast<ULONGLONG>(dos->e_lfanew), sizeof(IMAGE_NT_HEADERS))) {
        return;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR_MAGIC) return;

    const IMAGE_DATA_DIRECTORY& imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (InImage(imageSize, imports.VirtualAddress, imports.Size)) {
        const auto* first = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + imports.VirtualAddress);
        const std::size_t count = imports.Size / sizeof(IMAGE_IMPORT_DESCRIPTOR);
        for (std::size_t i = 0; i < count && first[i].Name != 0; ++i) {
            if (first[i].OriginalFirstThunk == 0) continue;  // no name table: cannot match by name
            RedirectThunks(base, imageSize, first[i].OriginalFirstThunk, first[i].FirstThunk);
        }
    }
    const IMAGE_DATA_DIRECTORY& delayed = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
    if (InImage(imageSize, delayed.VirtualAddress, delayed.Size)) {
        const auto* first = reinterpret_cast<const IMAGE_DELAYLOAD_DESCRIPTOR*>(base + delayed.VirtualAddress);
        const std::size_t count = delayed.Size / sizeof(IMAGE_DELAYLOAD_DESCRIPTOR);
        for (std::size_t i = 0; i < count && first[i].DllNameRVA != 0; ++i) {
            // Only RVA-based descriptors (all current Windows modules).
            if ((first[i].Attributes.AllAttributes & 1u) == 0) continue;
            // A not-yet-resolved entry points at the module's own loader stub;
            // replacing it means the stub never runs, which is the intent.
            RedirectThunks(base, imageSize, first[i].ImportNameTableRVA, first[i].ImportAddressTableRVA);
        }
    }
}
} // namespace detail

// Redirects the guarded modules currently loaded in this process.  Call after
// the application loads a rich edit module and once at startup (common
// controls); repeated calls only handle what is new.  Never fails visibly.
inline void Install() noexcept {
    HMODULE modules[512]{};
    DWORD needed = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed)) return;
    const DWORD count = std::min<DWORD>(needed / sizeof(HMODULE), static_cast<DWORD>(std::size(modules)));
    for (DWORD i = 0; i < count; ++i) {
        std::wstring name;
        try {
            name = ModuleFileName(modules[i]);
        } catch (...) {
            continue;
        }
        if (name.empty() || !detail::IsGuardedModuleName(name.c_str())) continue;
        detail::RedirectModule(modules[i]);
    }
}

// Number of entries redirected so far (diagnostics and tests).
[[nodiscard]] inline long RedirectedEntryCount() noexcept {
    return detail::g_redirectedSlots;
}

inline void SetObserver(BeepObserver observer) noexcept {
    detail::g_observer = observer;
}

} // namespace ui::edit_beep_guard
