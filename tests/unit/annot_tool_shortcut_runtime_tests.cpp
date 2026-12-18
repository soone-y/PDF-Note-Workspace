#include "core/annot_tool_shortcut_runtime.h"

#include <windows.h>

#include <cstdio>
#include <vector>

namespace {
int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s\n", what);
    }
}

AnnotToolShortcutBinding Binding(const wchar_t* key, unsigned int vk, bool ctrl, bool alt, bool shift, ToolMode mode) {
    AnnotToolShortcutBinding b;
    b.key = key;
    b.vk = vk;
    b.ctrl = ctrl;
    b.alt = alt;
    b.shift = shift;
    b.mode = mode;
    return b;
}
} // namespace

int main() {
    namespace rt = annot_tool_shortcut_runtime;

    rt::RepeatState repeat{true, '5', ToolMode::MarkerTextUnderline, ShapeDetail::Line};
    repeat.Observe(ToolMode::MarkerTextUnderline, ShapeDetail::Line);
    Check(repeat.valid, "refreshing the same tool keeps the sequence");
    repeat.Observe(ToolMode::Pan, ShapeDetail::Line);
    repeat.Observe(ToolMode::MarkerTextUnderline, ShapeDetail::Line);
    Check(!repeat.valid, "returning to the last marker does not resume the sequence");
    repeat = {true, '9', ToolMode::Shape, ShapeDetail::Ellipse};
    repeat.Observe(ToolMode::Shape, ShapeDetail::Rectangle);
    repeat.Observe(ToolMode::Shape, ShapeDetail::Ellipse);
    Check(!repeat.valid, "a different shape detail also interrupts the sequence");

    const std::vector<AnnotToolShortcutBinding>* address = &rt::Current();
    Check(rt::Current().empty(), "nothing is published before the first sync");

    std::vector<AnnotToolShortcutBinding> list = {
        Binding(L"Ctrl+1", '1', true, false, false, ToolMode::Select),
        Binding(L"Ctrl+Alt+1", '1', true, true, false, ToolMode::Pan),
        Binding(L"Numpad1", VK_NUMPAD1, false, false, false, ToolMode::Magnifier),
        Binding(L"Ctrl + 1", '1', true, false, false, ToolMode::Eraser),
    };
    Check(rt::Find(list, '1', true, false, false)->mode == ToolMode::Select, "exact chord, first match wins");
    Check(rt::Find(list, '1', true, true, false)->mode == ToolMode::Pan, "Alt is part of the chord");
    Check(rt::Find(list, '1', true, false, true) == nullptr, "an extra Shift does not match");
    Check(rt::Find(list, '1', false, false, false) == nullptr, "a missing Ctrl does not match");
    Check(rt::Find(list, VK_NUMPAD1, false, false, false)->mode == ToolMode::Magnifier, "modifier-free numpad key");
    Check(rt::Find({}, '1', true, false, false) == nullptr, "an empty list matches nothing");

    for (unsigned int vk = '0'; vk <= '9'; ++vk) {
        const std::vector<AnnotToolShortcutBinding> digit = {
            Binding((L"Ctrl+" + std::to_wstring(vk - '0')).c_str(), vk, true, false, false, ToolMode::MarkerText)
        };
        const auto forward = rt::Resolve(digit, vk, true, false, false);
        const auto reverse = rt::Resolve(digit, vk, true, false, true);
        Check(forward.binding == &digit.front() && !forward.reverse &&
              reverse.binding == forward.binding && reverse.reverse,
              "Ctrl+Shift+digit reverses the same binding, including zero");
    }
    auto custom = list;
    custom.push_back(Binding(L"Ctrl+Shift+1", '1', true, false, true, ToolMode::Freehand));
    const auto exact = rt::Resolve(custom, '1', true, false, true);
    Check(exact.binding == &custom.back() && !exact.reverse, "explicit Shift assignment wins");
    custom.push_back(Binding(L"Ctrl+U", 'U', true, false, false, ToolMode::MarkerTextUnderline));
    Check(!rt::Resolve(custom, 'U', true, false, true).binding, "letters do not gain Shift aliases");
    Check(!rt::Resolve(list, '1', true, true, true).binding, "Ctrl+Alt+digit does not gain a Shift alias");
    Check(!rt::Resolve(list, '1', false, false, true).binding, "Shift alone cannot reverse a binding");
    Check(!rt::Resolve(list, '2', true, false, true).binding, "an unassigned digit stays unassigned");
    Check(!rt::Resolve({}, '1', true, false, true).binding, "disabling shortcuts disables reverse too");

    rt::Publish(list);
    Check(&rt::Current() == address, "publishing keeps the same list object");
    Check(rt::Current().size() == 4 && rt::Current()[1].key == L"Ctrl+Alt+1", "publishing keeps order and content");
    const std::vector<AnnotToolShortcutBinding>& held = rt::Current();

    rt::Publish({});
    Check(&rt::Current() == address && held.empty(), "an empty list is published as empty; held references see it");
    Check(rt::Find(rt::Current(), '1', true, false, false) == nullptr, "an empty published list disables every binding");

    rt::Publish({Binding(L"Ctrl+2", '2', true, false, false, ToolMode::Pan)});
    Check(held.size() == 1 && held.front().key == L"Ctrl+2", "a held reference sees the next publication");

    std::printf("%s annotation shortcut runtime: %d checks\n", g_failures ? "FAIL" : "PASS", g_checks);
    return g_failures ? 1 : 0;
}
