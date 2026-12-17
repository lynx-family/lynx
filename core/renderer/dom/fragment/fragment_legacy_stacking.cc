// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <algorithm>

#include "core/renderer/dom/fragment/fragment.h"
#include "core/renderer/dom/fragment/fragment_sort.h"

namespace lynx::tasm {

void Fragment::SortChildren() {
  // Normal flow already follows insertion order unless display:contents
  // moved children out of their logical parent. Use the same order within
  // the entire group so the comparator stays transitive.
  const bool flattened = std::any_of(
      children_.begin(), children_.end(),
      [](const Fragment* child) { return child->display_contents_; });
  StableSortFragments(
      children_.data(), children_.size(),
      [flattened](const Fragment* a, const Fragment* b) {
        if (a->old_z_index() != b->old_z_index()) {
          return a->old_z_index() < b->old_z_index();
        }
        if (a->old_z_index() == 0) {
          if (a->was_position_fixed() != b->was_position_fixed()) {
            return !a->was_position_fixed();
          }
          if (!a->was_position_fixed() && !flattened) return false;
        }
        return CompareElementOrder(a->element(), b->element()) < 0;
      });
  InvalidateForRedraw();
}

}  // namespace lynx::tasm
