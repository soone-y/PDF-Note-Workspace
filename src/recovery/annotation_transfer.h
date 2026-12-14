#pragma once
#include "core/annot_stage_replay.h"
#include <iterator>
#include <limits>
#include <set>
#include <type_traits>

namespace recovery {
// Transactional, additive transfer. Preserve every field and order; only an
// identity collision creates a new ID. Reserve incoming IDs before allocating.
[[nodiscard]] inline bool
AppendAnnotations(std::vector<Annotation> *destination,
                  const std::vector<Annotation> &source) {
  if (!destination || !annot_stage_replay::ValidList(*destination) ||
      !annot_stage_replay::ValidList(source))
    return false;
  if (source.size() > destination->max_size() - destination->size())
    return false;
  std::vector<Annotation> additions;
  additions.reserve(source.size());
  std::set<std::wstring> existing, reserved;
  for (const auto &annotation : *destination)
    existing.insert(annotation.id);
  reserved = existing;
  for (const auto &annotation : source)
    reserved.insert(annotation.id);
  size_t suffix = 1;
  for (const auto &annotation : source) {
    auto copy = annotation;
    if (existing.count(copy.id)) {
      do {
        if (suffix == std::numeric_limits<size_t>::max())
          return false;
        copy.id = L"recovery-copy-" + std::to_wstring(suffix++);
      } while (reserved.count(copy.id));
    }
    existing.insert(copy.id);
    reserved.insert(copy.id);
    additions.push_back(std::move(copy));
  }
  static_assert(std::is_nothrow_move_constructible_v<Annotation>);
  destination->insert(destination->end(),
                      std::make_move_iterator(additions.begin()),
                      std::make_move_iterator(additions.end()));
  return true;
}
} // namespace recovery
