#include "ui/owner_draw_checkbox.h"
#include <iostream>
#include <stdexcept>

namespace {
unsigned checks = 0, clicks = 0, doubleClicks = 0;
LRESULT checkSeenByParent = -1;

void Require(bool value, const char* message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}

LRESULT Check(HWND button) { return SendMessageW(button, BM_GETCHECK, 0, 0); }

LRESULT CALLBACK Parent(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_COMMAND) {
        if (HIWORD(wp) == BN_CLICKED) {
            ++clicks;
            checkSeenByParent = Check(reinterpret_cast<HWND>(lp));
        }
        if (HIWORD(wp) == BN_DOUBLECLICKED) ++doubleClicks;
        return 0;
    }
    if (message == WM_DRAWITEM) return TRUE;
    return DefWindowProcW(window, message, wp, lp);
}

HWND Make(HWND parent, DWORD type) {
    HWND button = CreateWindowExW(0, L"BUTTON", L"Show", WS_CHILD | WS_VISIBLE | type, 0, 0, 160, 30,
                                  parent, reinterpret_cast<HMENU>(7), GetModuleHandleW(nullptr), nullptr);
    Require(button != nullptr, "create button");
    return button;
}

void SetType(HWND button, LONG_PTR type) {
    const LONG_PTR style = GetWindowLongPtrW(button, GWL_STYLE);
    SetWindowLongPtrW(button, GWL_STYLE, (style & ~static_cast<LONG_PTR>(BS_TYPEMASK)) | type);
}

void Run(HWND parent) {
    using namespace ui::owner_draw_checkbox;
    HWND box = Make(parent, BS_AUTOCHECKBOX);
    SendMessageW(box, BM_SETCHECK, BST_CHECKED, 0);
    Require(Attach(box) && IsManaged(box), "attach checkbox");
    SetType(box, BS_OWNERDRAW);
    Require(Attach(box), "attach is repeatable");
    Require(Check(box) == BST_CHECKED, "native state survives the switch");

    SendMessageW(box, BM_CLICK, 0, 0);
    Require(clicks == 1 && checkSeenByParent == BST_UNCHECKED, "click clears before BN_CLICKED");
    SendMessageW(box, BM_CLICK, 0, 0);
    Require(clicks == 2 && checkSeenByParent == BST_CHECKED, "second click sets again");

    const LPARAM inside = MAKELPARAM(5, 5), outside = MAKELPARAM(500, 500);
    SendMessageW(box, WM_LBUTTONDBLCLK, MK_LBUTTON, inside);
    SendMessageW(box, WM_LBUTTONUP, 0, inside);
    Require(clicks == 3 && doubleClicks == 0 && Check(box) == BST_UNCHECKED, "double click counts as a press");

    SendMessageW(box, WM_LBUTTONDOWN, MK_LBUTTON, inside);
    SendMessageW(box, WM_MOUSEMOVE, MK_LBUTTON, outside);
    SendMessageW(box, WM_LBUTTONUP, 0, outside);
    Require(clicks == 3 && Check(box) == BST_UNCHECKED, "release outside cancels");
    SendMessageW(box, WM_LBUTTONUP, 0, inside);
    Require(clicks == 3 && Check(box) == BST_UNCHECKED, "stray release does nothing");

    SendMessageW(box, WM_KEYDOWN, VK_SPACE, 0);
    SendMessageW(box, WM_KEYUP, VK_SPACE, 0);
    Require(clicks == 4 && checkSeenByParent == BST_CHECKED, "space toggles");

    SendMessageW(box, BM_SETCHECK, BST_UNCHECKED, 0);
    Require(Check(box) == BST_UNCHECKED && clicks == 4, "BM_SETCHECK is silent");
    SendMessageW(box, BM_SETCHECK, BST_CHECKED, 0);

    SetType(box, BS_AUTOCHECKBOX);
    Detach(box);
    Require(!IsManaged(box) && Check(box) == BST_CHECKED, "state returns to the native checkbox");
    SendMessageW(box, BM_CLICK, 0, 0);
    Require(clicks == 5 && checkSeenByParent == BST_UNCHECKED, "native toggle works after detach");
    Require(Attach(box), "reattach");
    SetType(box, BS_OWNERDRAW);
    Require(Check(box) == BST_UNCHECKED, "reattach keeps state");
    Require(DestroyWindow(box), "destroy while attached");

    HWND radio = Make(parent, BS_AUTORADIOBUTTON);
    Require(Attach(radio) && !IsManaged(radio), "other button types are left alone");
}
} // namespace

int main() {
    try {
        WNDCLASSW wc{};
        wc.lpfnWndProc = Parent;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"OwnerDrawCheckboxTestParent";
        Require(RegisterClassW(&wc) != 0, "register parent");
        HWND parent = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 300, 200,
                                      nullptr, nullptr, wc.hInstance, nullptr);
        Require(parent != nullptr, "create parent");
        Run(parent);
        DestroyWindow(parent);
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << "\n";
        return 1;
    }
    std::cout << "Owner-draw checkbox PASS: " << checks << " checks;\n";
    return 0;
}
