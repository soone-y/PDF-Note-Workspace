#pragma once

#include <windows.h>
#include <commctrl.h>

// A BS_OWNERDRAW button has no check state: it ignores BM_SETCHECK, always
// answers BST_UNCHECKED and never toggles. This keeps BS_AUTOCHECKBOX behavior
// while a checkbox is drawn by the theme, so callers can go on using
// BM_GETCHECK / BM_SETCHECK and BN_CLICKED.
namespace ui::owner_draw_checkbox {

namespace detail {
inline constexpr UINT_PTR kSubclass = 0x4F444342;
// Holds the check state plus one, so that a missing property reads as "not ours".
inline constexpr const wchar_t* kCheckState = L"PdfNote.OwnerDrawCheckbox.State";

inline INT_PTR StoredState(HWND button) {
    return reinterpret_cast<INT_PTR>(GetPropW(button, kCheckState));
}

inline bool StoreCheck(HWND button, LRESULT check) {
    return SetPropW(button, kCheckState, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(check) + 1)) != FALSE;
}

inline void Toggle(HWND button) {
    const bool checked = StoredState(button) - 1 == BST_CHECKED;
    StoreCheck(button, checked ? BST_UNCHECKED : BST_CHECKED);
    InvalidateRect(button, nullptr, FALSE);
}

inline LRESULT CALLBACK Proc(HWND button, UINT message, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    switch (message) {
    case BM_GETCHECK:
        return StoredState(button) - 1;
    case BM_SETCHECK:
        if (StoredState(button) - 1 != static_cast<INT_PTR>(wp)) {
            StoreCheck(button, static_cast<LRESULT>(wp));
            InvalidateRect(button, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDBLCLK:
        // Owner-drawn buttons report BN_DOUBLECLICKED here; a checkbox counts
        // the second press of a fast double click as another press.
        message = WM_LBUTTONDOWN;
        break;
    case WM_LBUTTONUP:
        // Still pushed on release means the native handler is about to send
        // BN_CLICKED. The parent must already see the new state by then.
        if (DefSubclassProc(button, BM_GETSTATE, 0, 0) & BST_PUSHED) Toggle(button);
        break;
    case WM_KEYUP:
        if (wp == VK_SPACE && (DefSubclassProc(button, BM_GETSTATE, 0, 0) & BST_PUSHED)) Toggle(button);
        break;
    case WM_NCDESTROY:
        RemoveWindowSubclass(button, Proc, kSubclass);
        RemovePropW(button, kCheckState);
        break;
    default:
        break;
    }
    return DefSubclassProc(button, message, wp, lp);
}
} // namespace detail

[[nodiscard]] inline bool IsManaged(HWND button) {
    return detail::StoredState(button) != 0;
}

// Call before switching the style to BS_OWNERDRAW. Other button types are left
// alone and report success. On failure the checkbox must keep its native style.
[[nodiscard]] inline bool Attach(HWND button) {
    if (IsManaged(button)) return true;
    if ((GetWindowLongPtrW(button, GWL_STYLE) & BS_TYPEMASK) != BS_AUTOCHECKBOX) return true;
    if (!detail::StoreCheck(button, SendMessageW(button, BM_GETCHECK, 0, 0))) return false;
    if (SetWindowSubclass(button, detail::Proc, detail::kSubclass, 0)) return true;
    RemovePropW(button, detail::kCheckState);
    return false;
}

// Call after restoring BS_AUTOCHECKBOX. Hands the check state back to the
// native control; does nothing for buttons that were not attached.
inline void Detach(HWND button) {
    if (!IsManaged(button)) return;
    const LRESULT check = SendMessageW(button, BM_GETCHECK, 0, 0);
    RemoveWindowSubclass(button, detail::Proc, detail::kSubclass);
    RemovePropW(button, detail::kCheckState);
    SendMessageW(button, BM_SETCHECK, static_cast<WPARAM>(check), 0);
}

} // namespace ui::owner_draw_checkbox
