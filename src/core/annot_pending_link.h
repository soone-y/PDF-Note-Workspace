#pragma once

#include "core/annot_commands.h"
#include <algorithm>

namespace annot_pending_link {

[[nodiscard]] inline bool Matches(const Annotation& a, const std::wstring& linkId) {
    return a.type == Annotation::Type::LinkMarker && a.linkId == linkId;
}

// Both stacks start at the live list and replay from back to front. Track
// only the positions omitted by cancellation, in each command's original
// coordinate system. The annotation payloads of unrelated edits stay intact.
[[nodiscard]] inline bool PruneHistory(const std::vector<Annotation>& live,
                                       std::vector<AnnotCommand>& undo,
                                       std::vector<AnnotCommand>& redo,
                                       const std::wstring& linkId) {
    if (linkId.empty()) return false;
    const auto pending = [&](const Annotation& a) { return Matches(a, linkId); };
    std::vector<int> omitted;
    // Allocate before modifying either stack. Between snapshots each command
    // can add at most one more position, including a duplicated endpoint.
    size_t peak = std::count_if(live.begin(), live.end(), pending);
    bool referenced = false;
    for (const auto* stack : {&undo, &redo}) {
        for (const auto& cmd : *stack) {
            referenced = referenced || pending(cmd.before) || pending(cmd.after);
            for (const auto* list : {&cmd.snapshot, &cmd.afterSnapshot}) {
                const size_t count = std::count_if(list->begin(), list->end(), pending);
                peak = std::max(peak, count);
            }
        }
    }
    if (!referenced && !peak) return false;
    omitted.reserve(peak + std::max(undo.size(), redo.size()));
    const auto reset = [&](const std::vector<Annotation>& list) {
        omitted.clear();
        for (size_t i = 0; i < list.size(); ++i)
            if (pending(list[i])) omitted.push_back(static_cast<int>(i));
    };
    bool changed = false;
    const auto strip = [&](std::vector<Annotation>& list) {
        const auto end = std::remove_if(list.begin(), list.end(), pending);
        if (end == list.end()) return false;
        list.erase(end, list.end());
        changed = true;
        return true;
    };
    const auto translate = [&](int& index, bool insert, bool hidden) {
        const int original = index;
        auto at = std::lower_bound(omitted.begin(), omitted.end(), original);
        index -= static_cast<int>(at - omitted.begin());
        if (index != original) changed = true;
        if (!insert && at != omitted.end() && *at == original) at = omitted.erase(at);
        for (auto it = at; it != omitted.end(); ++it) *it += insert ? 1 : -1;
        if (insert && hidden) omitted.insert(at, original);
    };
    const auto prune = [&](std::vector<AnnotCommand>& stack, bool reverse) {
        reset(live);
        for (size_t i = stack.size(); i-- > 0;) {
            auto& cmd = stack[i];
            bool drop = false;
            if (cmd.kind == AnnotCommandKind::Reorder || cmd.kind == AnnotCommandKind::ClearAll) {
                reset(reverse ? cmd.snapshot : cmd.afterSnapshot);
                const bool removedBefore = strip(cmd.snapshot);
                const bool removedAfter = strip(cmd.afterSnapshot);
                // A clear or reorder that only affected the marker is now a no-op.
                drop = (removedBefore || removedAfter) &&
                    std::equal(cmd.snapshot.begin(), cmd.snapshot.end(),
                               cmd.afterSnapshot.begin(), cmd.afterSnapshot.end(),
                               [](const Annotation& a, const Annotation& b) { return a.id == b.id; });
            } else {
                const bool before = cmd.kind != AnnotCommandKind::Add;
                const bool after = cmd.kind != AnnotCommandKind::Remove;
                const bool hideBefore = before && pending(cmd.before);
                const bool hideAfter = after && pending(cmd.after);
                // An update is a removal followed by an insertion, even when
                // its old and new positions are equal.
                if (reverse) {
                    if (after) translate(cmd.afterIndex, false, hideAfter);
                    if (before) translate(cmd.beforeIndex, true, hideBefore);
                } else {
                    if (before) translate(cmd.beforeIndex, false, hideBefore);
                    if (after) translate(cmd.afterIndex, true, hideAfter);
                }
                if (hideBefore || hideAfter) {
                    changed = true;
                    if (cmd.kind != AnnotCommandKind::Update || (hideBefore && hideAfter)) {
                        drop = true;
                    } else if (hideBefore) {
                        // The inspector retargeted the marker to another link.
                        cmd.kind = AnnotCommandKind::Add;
                        cmd.before = {};
                        cmd.beforeIndex = -1;
                    } else {
                        cmd.kind = AnnotCommandKind::Remove;
                        cmd.after = {};
                        cmd.afterIndex = -1;
                    }
                }
            }
            if (drop) {
                stack.erase(stack.begin() + static_cast<std::ptrdiff_t>(i));
                changed = true;
            }
        }
    };
    prune(undo, true);
    prune(redo, false);
    return changed;
}

} // namespace annot_pending_link
