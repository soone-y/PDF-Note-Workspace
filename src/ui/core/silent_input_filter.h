// file: ui/core/silent_input_filter.h
#pragma once

// Thread-local filter for keyboard input that standard Win32 UI answers with
// the Windows "Default Beep".  The application never plays sounds itself
// (AGENTS.md requirement 3); these routes are the implicit ones:
//   - Alt+character: DefWindowProc turns WM_SYSCHAR into SC_KEYMENU and beeps
//     when no menu mnemonic matches.  No UI text defines a mnemonic and every
//     main-menu item is owner-drawn, so a match is impossible and dropping the
//     character loses nothing.
//   - A character typed while a menu is open: the menu sends WM_MENUCHAR and
//     beeps on the default MNC_IGNORE result.
//   - Enter/Esc in a single-line EDIT, Esc in a multi-line EDIT.
//   - Characters typed into a read-only EDIT or an EDIT already at its limit.
//   - A click on a window disabled by a modal dialog: the window receives
//     WM_SETCURSOR with HTERROR and DefWindowProc beeps.
//   - Backspace at the start / Delete at the end of an editable EDIT or rich
//     edit (the note editor): the control calls MessageBeep because nothing
//     can be deleted.  Read-only rich edits are left alone because the note
//     editor consumes input itself and shows a silent notice when no note is
//     open.
// Header-only so the main application, the standalone recovery process and
// the read-only viewer share one implementation without extra build units.

#include <windows.h>
#include <richedit.h>

#include <cwchar>
#include <iterator>

namespace ui::silent_input {

enum class TargetKind { Other, Edit, RichEdit };

struct TargetState {
    TargetKind kind = TargetKind::Other;
    bool multiline = false;
    bool readOnly = false;
    // True only when the text already fills the limit and no selection would be
    // replaced by the next character.
    bool atLimit = false;
    // Caret facts, filled only for Backspace/Delete key-downs.
    bool selectionEmpty = false;
    bool caretAtStart = false;
    bool caretAtEnd = false;
};

// Pure decision for a message removed from the queue.  Kept free of window
// access so it can be checked without a desktop.
[[nodiscard]] inline bool ShouldDropQueuedInput(UINT message, WPARAM wParam, const TargetState& target) noexcept {
    const auto ch = static_cast<unsigned>(wParam);
    if (message == WM_KEYDOWN) {
        if (target.kind == TargetKind::Other || (ch != VK_BACK && ch != VK_DELETE)) return false;
        if (target.readOnly) return target.kind == TargetKind::Edit;
        if (!target.selectionEmpty) return false;
        return ch == VK_BACK ? target.caretAtStart : target.caretAtEnd;
    }
    if (message == WM_SYSCHAR) {
        // Alt+Space opens the system menu and must keep working.
        if (ch == L' ') return false;
        // Alt+Backspace is the standard undo of edit controls.
        if (ch == L'\b') return target.kind == TargetKind::Other;
        return true;
    }
    if (message != WM_CHAR || target.kind != TargetKind::Edit) return false;
    if (ch == 27) return true;
    if (ch == L'\r') return !target.multiline || target.readOnly || target.atLimit;
    // Control characters (Ctrl+C/Ctrl+A and so on) keep their edit behavior.
    const bool insertsText = ch >= 0x20 || ch == L'\b';
    if (!insertsText) return false;
    if (target.readOnly) return true;
    return ch != L'\b' && target.atLimit;
}

// Characters typed while a menu loop is active.  Control characters are left
// to the menu (Enter/Esc arrive as key-downs and are handled there).
[[nodiscard]] inline bool ShouldSwallowMenuLoopInput(UINT message, WPARAM wParam) noexcept {
    return (message == WM_CHAR || message == WM_SYSCHAR) && static_cast<unsigned>(wParam) >= 0x20;
}

// Receives every keyboard/mouse-button message the filter inspects on the
// installing thread, with whether it was dropped.  Used only by the optional
// sound diagnostics; nullptr disables it.
using InputObserver = void (*)(const MSG& msg, bool dropped, bool menuLoop);

[[nodiscard]] inline bool IsDisabledWindowClick(UINT hitTest, UINT message) noexcept {
    return static_cast<short>(hitTest) == HTERROR &&
           (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN ||
            message == WM_XBUTTONDOWN || message == WM_LBUTTONDBLCLK || message == WM_RBUTTONDBLCLK ||
            message == WM_MBUTTONDBLCLK || message == WM_XBUTTONDBLCLK || message == WM_NCLBUTTONDOWN ||
            message == WM_NCRBUTTONDOWN || message == WM_NCMBUTTONDOWN || message == WM_NCXBUTTONDOWN);
}

// Does what DefWindowProc does for such a click, without the beep: brings the
// dialog that disabled the window to the front and flashes its frame.
inline bool HandleDisabledWindowClick(HWND window, UINT hitTest, UINT message) noexcept {
    if (!IsDisabledWindowClick(hitTest, message)) return false;
    const HWND root = GetAncestor(window, GA_ROOT);
    const HWND popup = root ? GetLastActivePopup(root) : nullptr;
    if (popup && popup != root && IsWindowVisible(popup) && IsWindowEnabled(popup)) {
        SetForegroundWindow(popup);
        FLASHWINFO flash{sizeof(flash), popup, FLASHW_CAPTION, 3, 60};
        FlashWindowEx(&flash);
    }
    return true;
}

namespace detail {
inline HHOOK g_mouseHook = nullptr;
inline HHOOK g_getMessageHook = nullptr;
inline HHOOK g_msgFilterHook = nullptr;
inline InputObserver g_observer = nullptr;

enum class Probe { Character, DeleteBackward, DeleteForward };

// Reads only what the decision for `probe` needs: ordinary typing into the
// note editor costs one class-name query, and only Delete measures the text.
inline TargetState InspectTarget(HWND hwnd, Probe probe) noexcept {
    TargetState state;
    if (!hwnd) return state;
    wchar_t cls[64]{};
    if (!GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls)) - 1)) return state;
    if (_wcsicmp(cls, L"Edit") == 0) {
        state.kind = TargetKind::Edit;
    } else if (_wcsnicmp(cls, L"RichEdit", 8) == 0) {
        state.kind = TargetKind::RichEdit;
    } else {
        return state;
    }
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    state.multiline = (style & ES_MULTILINE) != 0;
    state.readOnly = (style & ES_READONLY) != 0;
    const bool rich = state.kind == TargetKind::RichEdit;
    if (probe == Probe::Character) {
        if (rich) return state;
        const auto limit = static_cast<LRESULT>(SendMessageW(hwnd, EM_GETLIMITTEXT, 0, 0));
        if (limit > 0 && GetWindowTextLengthW(hwnd) >= limit) {
            DWORD selStart = 0;
            DWORD selEnd = 0;
            SendMessageW(hwnd, EM_GETSEL, reinterpret_cast<WPARAM>(&selStart), reinterpret_cast<LPARAM>(&selEnd));
            state.atLimit = selStart == selEnd;
        }
        return state;
    }
    if (state.readOnly) return state;
    LONG selStart = 0;
    LONG selEnd = 0;
    if (rich) {
        CHARRANGE range{};
        SendMessageW(hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&range));
        selStart = range.cpMin;
        selEnd = range.cpMax;
    } else {
        DWORD start = 0;
        DWORD end = 0;
        SendMessageW(hwnd, EM_GETSEL, reinterpret_cast<WPARAM>(&start), reinterpret_cast<LPARAM>(&end));
        selStart = static_cast<LONG>(start);
        selEnd = static_cast<LONG>(end);
    }
    state.selectionEmpty = selStart == selEnd;
    state.caretAtStart = state.selectionEmpty && selEnd <= 0;
    if (probe == Probe::DeleteForward && state.selectionEmpty) {
        LONG length = 0;
        if (rich) {
            // Same units as EM_EXGETSEL: one character per paragraph mark.
            GETTEXTLENGTHEX query{GTL_NUMCHARS | GTL_PRECISE, 1200};
            length = static_cast<LONG>(SendMessageW(hwnd, EM_GETTEXTLENGTHEX,
                                                    reinterpret_cast<WPARAM>(&query), 0));
        } else {
            length = GetWindowTextLengthW(hwnd);
        }
        state.caretAtEnd = length >= 0 && selEnd >= length;
    }
    return state;
}

inline Probe ProbeFor(UINT message, WPARAM wParam) noexcept {
    if (message == WM_KEYDOWN && wParam == VK_BACK) return Probe::DeleteBackward;
    if (message == WM_KEYDOWN && wParam == VK_DELETE) return Probe::DeleteForward;
    return Probe::Character;
}

inline bool IsObservedInput(UINT message) noexcept {
    switch (message) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_CHAR:
    case WM_SYSCHAR:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_NCLBUTTONDOWN:
    case WM_NCRBUTTONDOWN:
        return true;
    default:
        return false;
    }
}

inline LRESULT CALLBACK GetMessageProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code >= 0 && wParam == PM_REMOVE && lParam) {
        MSG* msg = reinterpret_cast<MSG*>(lParam);
        const UINT original = msg->message;
        bool dropped = false;
        const bool deleteKey = original == WM_KEYDOWN && (msg->wParam == VK_BACK || msg->wParam == VK_DELETE);
        if (original == WM_SYSCHAR || original == WM_CHAR || deleteKey) {
            dropped = ShouldDropQueuedInput(original, msg->wParam,
                                            InspectTarget(msg->hwnd, ProbeFor(original, msg->wParam)));
        }
        if (g_observer && IsObservedInput(original)) {
            MSG copy = *msg;
            g_observer(copy, dropped, false);
        }
        if (dropped) msg->message = WM_NULL;
    }
    return CallNextHookEx(g_getMessageHook, code, wParam, lParam);
}

// Runs before the window receives WM_SETCURSOR, so it covers every window of the
// thread, including dialogs disabled by a nested dialog.
inline LRESULT CALLBACK MouseProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION && lParam) {
        const auto* info = reinterpret_cast<const MOUSEHOOKSTRUCT*>(lParam);
        if (HandleDisabledWindowClick(info->hwnd, static_cast<UINT>(info->wHitTestCode),
                                      static_cast<UINT>(wParam))) return 1;
    }
    return CallNextHookEx(g_mouseHook, code, wParam, lParam);
}

inline LRESULT CALLBACK MessageFilterProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == MSGF_MENU && lParam) {
        const MSG* msg = reinterpret_cast<const MSG*>(lParam);
        const bool swallow = ShouldSwallowMenuLoopInput(msg->message, msg->wParam);
        if (g_observer && IsObservedInput(msg->message)) g_observer(*msg, swallow, true);
        // Nonzero tells the menu loop the character was handled, so it never
        // searches for a mnemonic or sends WM_MENUCHAR.
        if (swallow) return 1;
    }
    return CallNextHookEx(g_msgFilterHook, code, wParam, lParam);
}
} // namespace detail

// Installs the hooks for the calling UI thread.  Idempotent; hooks end with
// the thread.  Failure leaves standard behavior and is not reported.
inline void Install() noexcept {
    const DWORD thread = GetCurrentThreadId();
    if (!detail::g_getMessageHook) {
        detail::g_getMessageHook = SetWindowsHookExW(WH_GETMESSAGE, detail::GetMessageProc, nullptr, thread);
    }
    if (!detail::g_mouseHook) {
        detail::g_mouseHook = SetWindowsHookExW(WH_MOUSE, detail::MouseProc, nullptr, thread);
    }
    if (!detail::g_msgFilterHook) {
        detail::g_msgFilterHook = SetWindowsHookExW(WH_MSGFILTER, detail::MessageFilterProc, nullptr, thread);
    }
}

inline void SetInputObserver(InputObserver observer) noexcept {
    detail::g_observer = observer;
}

} // namespace ui::silent_input
