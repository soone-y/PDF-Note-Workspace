#pragma once
#include "recovery/annotation_transfer.h"

namespace recovery {
enum class AnnotationEditResult { Applied, Invalid, ProtectFailed };

// The review owns the visible list. All edits append to its tail, so undo
// needs just one count per edit. Only undone annotations own a redo payload.
// Persist reads the proposed visible list and returns false on failure.
class AnnotationHistory {
public:
  [[nodiscard]] bool CanUndo() const { return !undo_.empty(); }
  [[nodiscard]] bool CanRedo() const { return !redo_.empty(); }

  template <typename Persist>
  [[nodiscard]] AnnotationEditResult Append(std::vector<Annotation> &annotations,
                                            const std::vector<Annotation> &source,
                                            Persist persist) {
    static_assert(std::is_nothrow_invocable_r_v<bool, Persist &>);
    if (source.empty())
      return AnnotationEditResult::Invalid;
    const auto before = annotations.size();
    undo_.push_back(source.size());
    try {
      if (!AppendAnnotations(&annotations, source)) {
        undo_.pop_back();
        return AnnotationEditResult::Invalid;
      }
    } catch (...) {
      undo_.pop_back();
      throw;
    }
    if (!persist()) {
      annotations.resize(before);
      undo_.pop_back();
      return AnnotationEditResult::ProtectFailed;
    }
    redo_.clear();
    return AnnotationEditResult::Applied;
  }

  template <typename Persist>
  [[nodiscard]] bool Undo(std::vector<Annotation> &annotations, Persist persist) {
    static_assert(std::is_nothrow_invocable_r_v<bool, Persist &>);
    if (!CanUndo() || undo_.back() > annotations.size())
      return false;
    const auto count = undo_.back();
    const auto first = annotations.size() - count;
    std::vector<Annotation> batch;
    batch.reserve(count);
    redo_.push_back(std::move(batch));
    for (size_t i = first; i < annotations.size(); ++i)
      redo_.back().push_back(std::move(annotations[i]));
    annotations.resize(first);
    if (!persist()) {
      for (auto &annotation : redo_.back())
        annotations.push_back(std::move(annotation));
      redo_.pop_back();
      return false;
    }
    undo_.pop_back();
    return true;
  }

  template <typename Persist>
  [[nodiscard]] bool Redo(std::vector<Annotation> &annotations, Persist persist) {
    static_assert(std::is_nothrow_invocable_r_v<bool, Persist &>);
    static_assert(std::is_nothrow_move_assignable_v<Annotation>);
    if (!CanRedo())
      return false;
    auto &batch = redo_.back();
    const auto first = annotations.size();
    if (batch.size() > annotations.max_size() - first)
      return false;
    annotations.reserve(first + batch.size());
    undo_.push_back(batch.size());
    for (auto &annotation : batch)
      annotations.push_back(std::move(annotation));
    if (!persist()) {
      for (size_t i = 0; i < batch.size(); ++i)
        batch[i] = std::move(annotations[first + i]);
      annotations.resize(first);
      undo_.pop_back();
      return false;
    }
    redo_.pop_back();
    return true;
  }

private:
  std::vector<size_t> undo_;
  std::vector<std::vector<Annotation>> redo_;
};
} // namespace recovery
