#include "diagnostics/sound_event_log.h"

#include "core/app_log.h"
#include "diagnostics/sound_event_format.h"
#include "ui/core/edit_beep_guard.h"
#include "ui/core/silent_input_filter.h"

#include <windows.h>

#include <cwchar>
#include <iterator>
#include <string>

namespace sound_event_log {
namespace {

// Main-thread state: the input observer and the out-of-context WinEvent
// callback both run on the thread that called SyncWithRuntimeConfig.
struct LastInput {
    bool valid = false;
    ULONGLONG tick = 0;
    UINT message = 0;
    std::wstring key;
    std::wstring target;
    bool dropped = false;
    bool menuLoop = false;
};

LastInput g_lastInput;
HWINEVENTHOOK g_hook = nullptr;
bool g_recording = false;
DWORD g_uiThread = 0;


// Class names and control IDs identify the UI part.  Window titles are never
// read because they can contain file names.
std::wstring DescribeWindow(HWND hwnd) {
    if (!hwnd) return L"-";
    wchar_t cls[96]{};
    if (!GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls)) - 1)) return L"?";
    std::wstring out = cls;
    if ((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD) != 0) {
        out += L"#" + std::to_wstring(GetDlgCtrlID(hwnd));
    }
    return out;
}

bool IsOwnThread(DWORD threadId) {
    if (threadId == 0) return false;
    if (threadId == GetCurrentThreadId()) return true;
    HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, threadId);
    if (!thread) return false;
    const DWORD process = GetProcessIdOfThread(thread);
    CloseHandle(thread);
    return process == GetCurrentProcessId();
}

bool IsOwnWindow(HWND hwnd) {
    if (!hwnd) return false;
    DWORD process = 0;
    GetWindowThreadProcessId(hwnd, &process);
    return process == GetCurrentProcessId();
}

void ObserveInput(const MSG& msg, bool dropped, bool menuLoop) {
    try {
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool alt = msg.message == WM_SYSCHAR || msg.message == WM_SYSKEYDOWN ||
            (GetKeyState(VK_MENU) & 0x8000) != 0;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        g_lastInput.valid = true;
        g_lastInput.tick = GetTickCount64();
        g_lastInput.message = msg.message;
        g_lastInput.key = sound_event_format::DescribeInput(msg.message, msg.wParam, ctrl, alt, shift);
        g_lastInput.target = DescribeWindow(msg.hwnd);
        g_lastInput.dropped = dropped;
        g_lastInput.menuLoop = menuLoop;
    } catch (...) {
        g_lastInput.valid = false;
    }
}

std::wstring ModuleNameOf(const void* address) {
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &module) || !module) {
        return L"?";
    }
    const std::wstring name = ui::edit_beep_guard::ModuleFileName(module);
    return name.empty() ? L"?" : name;
}

// Window, focus and last-input context.  Last input is main-thread state and
// is reported only when the sound comes from that thread.
std::wstring DescribeContext(HWND eventWindow, bool onUiThread) {
    std::wstring line;
    line += L" event_window=" + DescribeWindow(eventWindow);
    line += L" focus=" + DescribeWindow(GetFocus());
    line += L" foreground=" + DescribeWindow(GetForegroundWindow());
    if (onUiThread && g_lastInput.valid) {
        line += L" last_input=";
        line += sound_event_format::MessageName(g_lastInput.message);
        line += L" key=" + g_lastInput.key;
        line += L" target=" + g_lastInput.target;
        line += L" filtered=";
        line += g_lastInput.dropped ? L"yes" : L"no";
        line += L" menu_loop=";
        line += g_lastInput.menuLoop ? L"yes" : L"no";
        line += L" age_ms=" + std::to_wstring(GetTickCount64() - g_lastInput.tick);
    } else {
        line += onUiThread ? L" last_input=none" : L" last_input=other_thread";
    }
    return line;
}

// Observer of ui::edit_beep_guard: an edit control asked for its warning
// beep and the guard silenced it.  Windows raises no accessibility event for
// that beep, so the guard is the only point that sees it.
void RecordSilencedBeep(UINT type, const void* caller) {
    try {
        std::wstring line = L"sound=edit_control_beep silenced=yes type=" + sound_event_format::Hex2(type & 0xFF);
        if (type > 0xFF) line += L"+";
        line += L" source=" + ModuleNameOf(caller);
        const bool onUiThread = GetCurrentThreadId() == g_uiThread;
        line += L" thread=";
        line += onUiThread ? L"ui" : L"other";
        line += DescribeContext(nullptr, onUiThread);
        AppendAppLogLine(AppLogKind::Sound, line);
    } catch (...) {
        // Optional diagnostics never interrupt the application.
    }
}

void CALLBACK OnWinEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild,
                         DWORD eventThread, DWORD) {
    if (event != EVENT_SYSTEM_SOUND) return;
    try {
        if (!sound_event_format::IsRecordedSound(idChild)) return;
        // The event is attributed to the thread that raised it.  If Windows
        // reports another thread while one of our windows is in front, keep
        // it with a weaker attribution so a missed route is still visible.
        const HWND foreground = GetForegroundWindow();
        const bool ownThread = IsOwnThread(eventThread);
        if (!ownThread && !IsOwnWindow(foreground)) return;

        std::wstring line = L"sound=";
        line += sound_event_format::SoundName(idChild);
        line += L"(" + std::to_wstring(idChild) + L")";
        line += L" attribution=";
        line += ownThread ? (eventThread == GetCurrentThreadId() ? L"ui_thread" : L"other_own_thread")
                          : L"foreground_only";
        line += L" object=" + std::to_wstring(idObject);
        line += DescribeContext(hwnd, eventThread == GetCurrentThreadId());
        AppendAppLogLine(AppLogKind::Sound, line);
    } catch (...) {
        // Optional diagnostics never interrupt the application.
    }
}

} // namespace

void SyncWithRuntimeConfig() noexcept {
    const bool enable = IsAppLogEnabled(AppLogKind::Sound);
    if (enable && !g_recording) {
        g_recording = true;
        g_lastInput = LastInput{};
        g_uiThread = GetCurrentThreadId();
        ui::edit_beep_guard::SetObserver(RecordSilencedBeep);
        // All processes, filtered in the callback: Windows may attribute the
        // event to the thread that played it rather than to a process filter.
        g_hook = SetWinEventHook(EVENT_SYSTEM_SOUND, EVENT_SYSTEM_SOUND, nullptr, OnWinEvent, 0, 0,
                                 WINEVENT_OUTOFCONTEXT);
        ui::silent_input::SetInputObserver(ObserveInput);
    } else if (!enable && g_recording) {
        g_recording = false;
        ui::silent_input::SetInputObserver(nullptr);
        ui::edit_beep_guard::SetObserver(nullptr);
        if (g_hook) UnhookWinEvent(g_hook);
        g_hook = nullptr;
    }
}

} // namespace sound_event_log
