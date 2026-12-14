// file: diagnostics/sound_event_format.h
#pragma once

// Pure text helpers for sound_events.log.  Privacy rule (artifacts-logs):
// typed text is never recorded.  A plain character key is written only as
// "character"; keys are named only when they are control keys or combined
// with Ctrl/Alt (that is, shortcuts).

#include <windows.h>

#include <string>

namespace sound_event_format {

// EVENT_SYSTEM_SOUND idChild values (SOUND_SYSTEM_* in winuser.h).
[[nodiscard]] inline const wchar_t* SoundName(LONG id) noexcept {
    switch (id) {
    case 1: return L"STARTUP";
    case 2: return L"SHUTDOWN";
    case 3: return L"BEEP";
    case 4: return L"ERROR";
    case 5: return L"QUESTION";
    case 6: return L"WARNING";
    case 7: return L"INFORMATION";
    case 8: return L"MAXIMIZE";
    case 9: return L"MINIMIZE";
    case 10: return L"RESTOREUP";
    case 11: return L"RESTOREDOWN";
    case 12: return L"APPSTART";
    case 13: return L"FAULT";
    case 14: return L"APPEND";
    case 15: return L"MENUCOMMAND";
    case 16: return L"MENUPOPUP";
    default: return L"UNKNOWN";
    }
}

// Window-state and menu sounds follow explicit actions and are silent in the
// default scheme; recording each menu open would flood the shared 10 MB
// diagnostic budget.  Everything else (beeps, errors, notifications) is kept.
[[nodiscard]] inline bool IsRecordedSound(LONG id) noexcept {
    return !((id >= 8 && id <= 11) || id == 15 || id == 16);
}

[[nodiscard]] inline const wchar_t* MessageName(UINT message) noexcept {
    switch (message) {
    case WM_KEYDOWN: return L"WM_KEYDOWN";
    case WM_SYSKEYDOWN: return L"WM_SYSKEYDOWN";
    case WM_CHAR: return L"WM_CHAR";
    case WM_SYSCHAR: return L"WM_SYSCHAR";
    case WM_LBUTTONDOWN: return L"WM_LBUTTONDOWN";
    case WM_RBUTTONDOWN: return L"WM_RBUTTONDOWN";
    case WM_MBUTTONDOWN: return L"WM_MBUTTONDOWN";
    case WM_LBUTTONDBLCLK: return L"WM_LBUTTONDBLCLK";
    case WM_NCLBUTTONDOWN: return L"WM_NCLBUTTONDOWN";
    case WM_NCRBUTTONDOWN: return L"WM_NCRBUTTONDOWN";
    default: return L"OTHER";
    }
}

[[nodiscard]] inline std::wstring NamedVirtualKey(UINT vk) {
    switch (vk) {
    case VK_RETURN: return L"Enter";
    case VK_ESCAPE: return L"Esc";
    case VK_TAB: return L"Tab";
    case VK_BACK: return L"Backspace";
    case VK_SPACE: return L"Space";
    case VK_DELETE: return L"Delete";
    case VK_INSERT: return L"Insert";
    case VK_HOME: return L"Home";
    case VK_END: return L"End";
    case VK_PRIOR: return L"PageUp";
    case VK_NEXT: return L"PageDown";
    case VK_LEFT: return L"Left";
    case VK_RIGHT: return L"Right";
    case VK_UP: return L"Up";
    case VK_DOWN: return L"Down";
    case VK_APPS: return L"Apps";
    case VK_CAPITAL: return L"CapsLock";
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: return L"Shift";
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: return L"Ctrl";
    case VK_MENU: case VK_LMENU: case VK_RMENU: return L"Alt";
    case VK_PROCESSKEY: return L"IME";
    default: break;
    }
    if (vk >= VK_F1 && vk <= VK_F24) return L"F" + std::to_wstring(vk - VK_F1 + 1);
    return {};
}

[[nodiscard]] inline std::wstring Hex2(unsigned value) {
    static constexpr wchar_t digits[] = L"0123456789ABCDEF";
    std::wstring out = L"0x";
    out += digits[(value >> 4) & 0xF];
    out += digits[value & 0xF];
    return out;
}

[[nodiscard]] inline std::wstring Modifiers(bool ctrl, bool alt, bool shift) {
    std::wstring out;
    if (ctrl) out += L"Ctrl+";
    if (alt) out += L"Alt+";
    if (shift) out += L"Shift+";
    return out;
}

// Describes one input message without revealing typed text.
[[nodiscard]] inline std::wstring DescribeInput(UINT message, WPARAM wParam, bool ctrl, bool alt, bool shift) {
    const auto code = static_cast<unsigned>(wParam);
    if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) {
        const bool shortcut = ctrl || alt;
        const std::wstring named = NamedVirtualKey(code);
        if (named == L"Shift" || named == L"Ctrl" || named == L"Alt") return named;
        if (!named.empty()) return Modifiers(ctrl, alt, shift) + named;
        if (!shortcut) return L"character";
        if ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9')) {
            return Modifiers(ctrl, alt, shift) + std::wstring(1, static_cast<wchar_t>(code));
        }
        return Modifiers(ctrl, alt, shift) + L"VK_" + Hex2(code);
    }
    if (message == WM_CHAR) {
        switch (code) {
        case 8: return L"Backspace";
        case 9: return L"Tab";
        case 13: return L"Enter";
        case 27: return L"Esc";
        default: break;
        }
        if (code < 0x20) return L"Ctrl+" + std::wstring(1, static_cast<wchar_t>(L'@' + code));
        return L"character";
    }
    if (message == WM_SYSCHAR) {
        if (code == L' ') return L"Alt+Space";
        if (code == 8) return L"Alt+Backspace";
        if (code == 13) return L"Alt+Enter";
        if (code > 0x20 && code < 0x7F) {
            wchar_t ch = static_cast<wchar_t>(code);
            if (ch >= L'a' && ch <= L'z') ch = static_cast<wchar_t>(ch - L'a' + L'A');
            return L"Alt+" + std::wstring(1, ch);
        }
        return L"Alt+character";
    }
    return L"-";
}

} // namespace sound_event_format
