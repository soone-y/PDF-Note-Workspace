#include "core/annot_tool_shortcut_runtime.h"

#include <utility>

namespace annot_tool_shortcut_runtime {
namespace {

std::vector<AnnotToolShortcutBinding>& Storage() {
    static std::vector<AnnotToolShortcutBinding> bindings;
    return bindings;
}

} // namespace

const std::vector<AnnotToolShortcutBinding>& Current() {
    return Storage();
}

void Publish(std::vector<AnnotToolShortcutBinding> bindings) noexcept {
    // Move assignment keeps the list object, so references from Current() stay valid.
    Storage() = std::move(bindings);
}

const AnnotToolShortcutBinding* Find(const std::vector<AnnotToolShortcutBinding>& bindings,
                                     unsigned int vk, bool ctrl, bool alt, bool shift) {
    for (const auto& binding : bindings) {
        if (binding.vk != vk) continue;
        if (binding.ctrl != ctrl || binding.alt != alt || binding.shift != shift) continue;
        return &binding;
    }
    return nullptr;
}

ShortcutMatch Resolve(const std::vector<AnnotToolShortcutBinding>& bindings,
                      unsigned int vk, bool ctrl, bool alt, bool shift) {
    if (const auto* exact = Find(bindings, vk, ctrl, alt, shift)) return {exact, false};
    if (ctrl && shift && !alt && vk >= '0' && vk <= '9') {
        if (const auto* base = Find(bindings, vk, true, false, false)) return {base, true};
    }
    return {};
}

} // namespace annot_tool_shortcut_runtime
