// Edit-control beep guard (AGENTS.md requirement 3).  Runs silently when the
// guard works: the rich edit's beep reaches SilentBeep instead of user32.
#include "ui/core/edit_beep_guard.h"

#include <richedit.h>

#include <cstdio>
#include <cwchar>
#include <string>

namespace {
int g_failures = 0;
int g_beeps = 0;
std::wstring g_callerModule;

void Check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++g_failures;
    }
}

void RecordBeep(UINT, const void* caller) {
    ++g_beeps;
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(caller), &module)) {
        g_callerModule = ui::edit_beep_guard::ModuleFileName(module);
    }
}
} // namespace

int wmain() {
    using namespace ui::edit_beep_guard;
    Check(detail::IsGuardedModuleName(L"MSFTEDIT.DLL"), "module names compare case-insensitively");
    Check(!detail::IsGuardedModuleName(L"user32.dll"), "user32 itself is never changed");
    Check(detail::InImage(100, 10, 90) && !detail::InImage(100, 10, 91) && !detail::InImage(100, 0, 1),
          "image bounds reject out-of-range and null entries");

    HMODULE msftedit = LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    Check(msftedit != nullptr, "rich edit module loads");
    if (!msftedit) return 1;

    Install();
    const long first = RedirectedEntryCount();
    Check(first > 0, "rich edit beep entry is redirected");
    Install();
    Check(RedirectedEntryCount() == first, "a second install changes nothing");

    SetObserver(RecordBeep);
    HWND host = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 200, 100, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    HWND rich = CreateWindowExW(0, MSFTEDIT_CLASS, L"", WS_CHILD | ES_MULTILINE, 0, 0, 150, 50, host, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    Check(host && rich, "test windows created");
    if (rich) {
        // Nothing to delete: the control asks for its warning beep.
        SendMessageW(rich, WM_KEYDOWN, VK_BACK, 0x000E0001);
        SendMessageW(rich, WM_CHAR, 8, 0x000E0001);
        SendMessageW(rich, WM_KEYDOWN, VK_DELETE, 0x01530001);
        Check(g_beeps >= 1, "the control's beep reached the silent replacement");
        Check(_wcsicmp(g_callerModule.c_str(), L"msftedit.dll") == 0, "the caller is the rich edit module");

        // Normal editing is unaffected.
        SendMessageW(rich, WM_CHAR, L'a', 0);
        Check(GetWindowTextLengthW(rich) == 1, "typing still edits");
    }
    SetObserver(nullptr);
    if (host) DestroyWindow(host);
    if (g_failures == 0) std::printf("edit_beep_guard_tests: ok (redirected=%ld, silenced=%d)\n", first, g_beeps);
    return g_failures == 0 ? 0 : 1;
}
