// Silent-input filter and sound-log formatting (AGENTS.md requirement 3).
#include "diagnostics/sound_event_format.h"
#include "ui/core/silent_input_filter.h"

#include <richedit.h>

#include <cstdio>
#include <string>

namespace {
int g_failures = 0;

void Check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++g_failures;
    }
}

using ui::silent_input::IsDisabledWindowClick;
using ui::silent_input::ShouldDropQueuedInput;
using ui::silent_input::ShouldSwallowMenuLoopInput;
using ui::silent_input::TargetKind;
using ui::silent_input::TargetState;

void DecisionTests() {
    const TargetState other{};
    const TargetState singleEdit{TargetKind::Edit, false, false, false};
    const TargetState multiEdit{TargetKind::Edit, true, false, false};
    const TargetState readOnlyEdit{TargetKind::Edit, true, true, false};
    const TargetState fullEdit{TargetKind::Edit, false, false, true};
    const TargetState richEdit{TargetKind::RichEdit, true, false, false};

    // Alt+character never has a mnemonic to match.
    Check(ShouldDropQueuedInput(WM_SYSCHAR, L'k', other), "Alt+K on a plain window drops");
    Check(ShouldDropQueuedInput(WM_SYSCHAR, L'1', richEdit), "Alt+1 on the note editor drops");
    Check(ShouldDropQueuedInput(WM_SYSCHAR, L'\r', other), "Alt+Enter drops");
    Check(!ShouldDropQueuedInput(WM_SYSCHAR, L' ', other), "Alt+Space keeps the system menu");
    Check(!ShouldDropQueuedInput(WM_SYSCHAR, L'\b', singleEdit), "Alt+Backspace keeps edit undo");
    Check(!ShouldDropQueuedInput(WM_SYSCHAR, L'\b', richEdit), "Alt+Backspace keeps rich edit undo");
    Check(ShouldDropQueuedInput(WM_SYSCHAR, L'\b', other), "Alt+Backspace drops outside edits");

    // Previous filter behavior is kept.
    Check(ShouldDropQueuedInput(WM_CHAR, L'\r', singleEdit), "Enter in single-line edit drops");
    Check(ShouldDropQueuedInput(WM_CHAR, 27, singleEdit), "Esc in single-line edit drops");
    Check(ShouldDropQueuedInput(WM_CHAR, 27, multiEdit), "Esc in multi-line edit drops");
    Check(!ShouldDropQueuedInput(WM_CHAR, L'\r', multiEdit), "Enter in multi-line edit is a newline");

    // Read-only and full edits.
    Check(ShouldDropQueuedInput(WM_CHAR, L'a', readOnlyEdit), "typing into read-only edit drops");
    Check(ShouldDropQueuedInput(WM_CHAR, L'\b', readOnlyEdit), "Backspace in read-only edit drops");
    Check(ShouldDropQueuedInput(WM_CHAR, L'\r', readOnlyEdit), "Enter in read-only edit drops");
    Check(!ShouldDropQueuedInput(WM_CHAR, 3, readOnlyEdit), "Ctrl+C in read-only edit copies");
    Check(!ShouldDropQueuedInput(WM_CHAR, 1, readOnlyEdit), "Ctrl+A in read-only edit selects");
    Check(ShouldDropQueuedInput(WM_CHAR, L'a', fullEdit), "typing into full edit drops");
    Check(!ShouldDropQueuedInput(WM_CHAR, L'\b', fullEdit), "Backspace in full edit deletes");
    Check(!ShouldDropQueuedInput(WM_CHAR, L'a', singleEdit), "ordinary typing passes");

    // Other targets keep every WM_CHAR, including the note editor.
    Check(!ShouldDropQueuedInput(WM_CHAR, L'a', richEdit), "typing into rich edit passes");
    Check(!ShouldDropQueuedInput(WM_CHAR, 27, other), "Esc to custom windows passes");
    Check(!ShouldDropQueuedInput(WM_KEYDOWN, L'K', other), "key-down messages pass");
    Check(!ShouldDropQueuedInput(WM_SYSKEYDOWN, L'K', other), "Alt key-down passes to shortcuts");

    // Backspace/Delete with nothing to delete.
    TargetState emptyRich{TargetKind::RichEdit, true, false, false, true, true, true};
    TargetState middleRich{TargetKind::RichEdit, true, false, false, true, false, false};
    TargetState selectedRich{TargetKind::RichEdit, true, false, false, false, true, true};
    TargetState readOnlyRich{TargetKind::RichEdit, true, true, false, true, true, true};
    TargetState readOnlyEditKeys{TargetKind::Edit, false, true, false, true, false, false};
    Check(ShouldDropQueuedInput(WM_KEYDOWN, VK_BACK, emptyRich), "Backspace at start of note drops");
    Check(ShouldDropQueuedInput(WM_KEYDOWN, VK_DELETE, emptyRich), "Delete at end of note drops");
    Check(!ShouldDropQueuedInput(WM_KEYDOWN, VK_BACK, middleRich), "Backspace inside text deletes");
    Check(!ShouldDropQueuedInput(WM_KEYDOWN, VK_DELETE, middleRich), "Delete inside text deletes");
    Check(!ShouldDropQueuedInput(WM_KEYDOWN, VK_BACK, selectedRich), "Backspace deletes a selection");
    Check(!ShouldDropQueuedInput(WM_KEYDOWN, VK_BACK, readOnlyRich),
          "read-only rich edit keeps keys for the note-open notice");
    Check(ShouldDropQueuedInput(WM_KEYDOWN, VK_DELETE, readOnlyEditKeys), "Delete in read-only edit drops");
    Check(!ShouldDropQueuedInput(WM_KEYDOWN, VK_BACK, other), "Backspace to custom windows passes");

    Check(ShouldSwallowMenuLoopInput(WM_CHAR, L'x'), "letters in an open menu are swallowed");
    Check(ShouldSwallowMenuLoopInput(WM_SYSCHAR, L'x'), "Alt+letters in an open menu are swallowed");
    Check(!ShouldSwallowMenuLoopInput(WM_CHAR, L'\r'), "Enter stays with the menu");
    Check(!ShouldSwallowMenuLoopInput(WM_KEYDOWN, VK_DOWN), "arrow keys stay with the menu");
}

void FormatTests() {
    using sound_event_format::DescribeInput;
    Check(DescribeInput(WM_KEYDOWN, 'A', false, false, false) == L"character", "plain letters stay private");
    Check(DescribeInput(WM_KEYDOWN, 'A', false, false, true) == L"character", "shifted letters stay private");
    Check(DescribeInput(WM_CHAR, L'x', false, false, false) == L"character", "typed characters stay private");
    Check(DescribeInput(WM_CHAR, 0x3042, false, false, false) == L"character", "IME characters stay private");
    Check(DescribeInput(WM_KEYDOWN, 'S', true, false, false) == L"Ctrl+S", "Ctrl shortcuts are named");
    Check(DescribeInput(WM_SYSKEYDOWN, 'K', false, true, false) == L"Alt+K", "Alt shortcuts are named");
    Check(DescribeInput(WM_SYSCHAR, L'k', false, true, false) == L"Alt+K", "Alt characters are named");
    Check(DescribeInput(WM_KEYDOWN, VK_RETURN, false, false, false) == L"Enter", "Enter is named");
    Check(DescribeInput(WM_KEYDOWN, VK_F5, false, false, true) == L"Shift+F5", "function keys are named");
    Check(DescribeInput(WM_KEYDOWN, VK_MENU, false, true, false) == L"Alt", "modifier alone is named");
    Check(DescribeInput(WM_KEYDOWN, VK_OEM_1, true, false, false) == L"Ctrl+VK_0xBA", "OEM shortcuts use codes");
    Check(DescribeInput(WM_CHAR, 3, true, false, false) == L"Ctrl+C", "control characters are named");
    Check(DescribeInput(WM_LBUTTONDOWN, 0, false, false, false) == L"-", "mouse has no key");

    Check(std::wstring(sound_event_format::SoundName(3)) == L"BEEP", "default beep name");
    Check(sound_event_format::IsRecordedSound(3), "beep is recorded");
    Check(sound_event_format::IsRecordedSound(6), "warning is recorded");
    Check(!sound_event_format::IsRecordedSound(16), "menu popup is not recorded");
    Check(!sound_event_format::IsRecordedSound(8), "maximize is not recorded");
}

// Real windows on this thread: the installed hooks rewrite queued messages.
// Posts the message and a sentinel, then drains the target's queue so window
// creation traffic cannot be mistaken for the result.  Returns whether the
// posted message arrived unchanged.
bool ArrivesUnchanged(HWND target, UINT message, WPARAM wParam) {
    constexpr UINT kSentinel = WM_APP + 77;
    PostMessageW(target, message, wParam, 0);
    PostMessageW(target, kSentinel, 0, 0);
    bool arrived = false;
    for (int i = 0; i < 1000; ++i) {
        MSG msg{};
        if (!PeekMessageW(&msg, target, 0, 0, PM_REMOVE)) continue;
        if (msg.message == kSentinel) break;
        if (msg.message == message && msg.wParam == wParam) arrived = true;
        DispatchMessageW(&msg);
    }
    return arrived;
}

void HookTests() {
    ui::silent_input::Install();
    ui::silent_input::Install();  // idempotent

    HWND host = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 100, 100, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    HWND readOnly = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_READONLY, 0, 0, 50, 20, host, nullptr,
                                    GetModuleHandleW(nullptr), nullptr);
    HWND full = CreateWindowExW(0, L"EDIT", L"ab", WS_CHILD, 0, 0, 50, 20, host, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    HWND normal = CreateWindowExW(0, L"EDIT", L"", WS_CHILD, 0, 0, 50, 20, host, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
    Check(host && readOnly && full && normal, "test windows created");
    if (!host || !readOnly || !full || !normal) return;
    SendMessageW(full, EM_SETLIMITTEXT, 2, 0);
    SendMessageW(full, EM_SETSEL, 2, 2);

    using ui::silent_input::detail::InspectTarget;
    using ui::silent_input::detail::Probe;
    const auto inspected = InspectTarget(full, Probe::Character);
    Check(inspected.kind == TargetKind::Edit && inspected.atLimit, "full edit is detected at its limit");
    Check(InspectTarget(readOnly, Probe::Character).readOnly, "read-only edit is detected");
    Check(InspectTarget(full, Probe::DeleteForward).caretAtEnd, "edit caret at end is detected");

    HMODULE msftedit = LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HWND rich = msftedit ? CreateWindowExW(0, MSFTEDIT_CLASS, L"", WS_CHILD | ES_MULTILINE, 0, 0, 50, 20, host,
                                           nullptr, GetModuleHandleW(nullptr), nullptr) : nullptr;
    Check(rich != nullptr, "rich edit created");

    struct Case { HWND hwnd; UINT message; WPARAM wParam; bool dropped; const char* what; };
    const Case cases[] = {
        {host, WM_SYSCHAR, L'k', true, "queued Alt+K is removed"},
        {host, WM_SYSCHAR, L' ', false, "queued Alt+Space is kept"},
        {readOnly, WM_CHAR, L'a', true, "queued character to read-only edit is removed"},
        {full, WM_CHAR, L'c', true, "queued character to full edit is removed"},
        {normal, WM_CHAR, L'a', false, "queued character to normal edit is kept"},
        {normal, WM_KEYDOWN, VK_DELETE, true, "queued Delete at end of edit is removed"},
        {rich, WM_KEYDOWN, VK_BACK, true, "queued Backspace in empty rich edit is removed"},
        {rich, WM_KEYDOWN, VK_DELETE, true, "queued Delete in empty rich edit is removed"},
    };
    for (const Case& c : cases) {
        Check(ArrivesUnchanged(c.hwnd, c.message, c.wParam) != c.dropped, c.what);
    }
    Check(GetWindowTextLengthW(normal) == 1, "kept character reached the normal edit");
    Check(GetWindowTextLengthW(full) == 2, "full edit was not changed");
    if (rich) {
        SetWindowTextW(rich, L"a\r\nb");
        SendMessageW(rich, EM_SETSEL, 1, 1);
        Check(!InspectTarget(rich, Probe::DeleteForward).caretAtEnd, "rich edit caret inside text");
        Check(ArrivesUnchanged(rich, WM_KEYDOWN, VK_BACK), "Backspace inside rich text is kept");
        const LONG end = static_cast<LONG>(SendMessageW(rich, WM_GETTEXTLENGTH, 0, 0)) + 10;
        SendMessageW(rich, EM_SETSEL, end, end);
        Check(InspectTarget(rich, Probe::DeleteForward).caretAtEnd, "rich edit caret at end over paragraphs");
        SendMessageW(rich, EM_SETREADONLY, TRUE, 0);
        Check(ArrivesUnchanged(rich, WM_KEYDOWN, VK_BACK), "read-only rich edit keeps Backspace");
    }
    DestroyWindow(host);
}

void DisabledWindowClickTests() {
    const UINT error = static_cast<UINT>(static_cast<WORD>(HTERROR));
    Check(IsDisabledWindowClick(error, WM_LBUTTONDOWN), "click on a disabled window is taken over");
    Check(IsDisabledWindowClick(error, WM_NCRBUTTONDOWN), "caption click on a disabled window is taken over");
    Check(!IsDisabledWindowClick(error, WM_MOUSEMOVE), "moving over a disabled window is left alone");
    Check(!IsDisabledWindowClick(error, WM_LBUTTONUP), "releasing over a disabled window is left alone");
    Check(!IsDisabledWindowClick(HTCLIENT, WM_LBUTTONDOWN), "click on an enabled window is left alone");
}
} // namespace

int wmain() {
    DecisionTests();
    DisabledWindowClickTests();
    FormatTests();
    HookTests();
    if (g_failures == 0) std::printf("silent_input_filter_tests: ok\n");
    return g_failures == 0 ? 0 : 1;
}
