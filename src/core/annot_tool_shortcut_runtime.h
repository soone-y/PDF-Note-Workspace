#pragma once

#include "core/annot_tool_shortcuts.h"

#include <vector>

// Runtime owner of the accepted annotation-tool shortcuts. It only holds and
// looks up bindings: the workspace store loads and
// saves them. Publishing accepted results, reading key state and dispatching
// commands stay with app_core and the message loop. UI thread only, as before.
namespace annot_tool_shortcut_runtime {

// The published bindings. The returned reference always names the same list
// object, so it stays valid for the whole process; its contents change when
// Publish is called. An empty list means every individual binding is off.
[[nodiscard]] const std::vector<AnnotToolShortcutBinding>& Current();

// Replaces the published bindings. Callers publish only lists that were
// already validated and, where they are persisted, written successfully.
void Publish(std::vector<AnnotToolShortcutBinding> bindings) noexcept;

// First binding in list order whose key and all three modifiers match exactly.
[[nodiscard]] const AnnotToolShortcutBinding* Find(const std::vector<AnnotToolShortcutBinding>& bindings,
                                                   unsigned int vk, bool ctrl, bool alt, bool shift);

struct ShortcutMatch {
    const AnnotToolShortcutBinding* binding = nullptr;
    bool reverse = false;
};

// Owned by the message loop. Once the user leaves the last shortcut result,
// returning to it by mouse must not resume the old sequence.
struct RepeatState {
    bool valid = false;
    unsigned int chord = 0;
    ToolMode mode = ToolMode::Select;
    ShapeDetail shapeDetail = ShapeDetail::Line;

    void Observe(ToolMode current, ShapeDetail detail) noexcept {
        if (mode != current || shapeDetail != detail) valid = false;
    }
};

// An explicit assignment wins. Otherwise Shift reverses the same Ctrl+digit
// binding, retaining its chord identity for consecutive presses.
[[nodiscard]] ShortcutMatch Resolve(const std::vector<AnnotToolShortcutBinding>& bindings,
                                    unsigned int vk, bool ctrl, bool alt, bool shift);

} // namespace annot_tool_shortcut_runtime
