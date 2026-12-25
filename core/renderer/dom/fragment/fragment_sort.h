// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_DOM_FRAGMENT_FRAGMENT_SORT_H_
#define CORE_RENDERER_DOM_FRAGMENT_FRAGMENT_SORT_H_

#include <algorithm>
#include <cstddef>
#include <memory>

#include "base/include/algorithm.h"

namespace lynx::tasm {

class Fragment;

// Keep small and already ordered groups allocation-free. Merging sorted
// runs preserves the original order of ties with one scratch buffer.
template <typename Less>
void StableSortFragments(Fragment** children, size_t count, const Less& less) {
  constexpr size_t kSmallGroup = 16;
  if (count <= kSmallGroup) {
    base::InsertionSort(children, count, less);
    return;
  }
  if (std::is_sorted(children, children + count, less)) return;

  auto buffer = std::make_unique<Fragment*[]>(count);
  auto sort = [&](auto&& self, Fragment** first, Fragment** last) -> void {
    const size_t size = last - first;
    if (size <= kSmallGroup) {
      base::InsertionSort(first, size, less);
      return;
    }
    Fragment** middle = first + size / 2;
    self(self, first, middle);
    self(self, middle, last);
    if (less(*middle, *(middle - 1))) {
      std::merge(first, middle, middle, last, buffer.get(), less);
      std::copy_n(buffer.get(), size, first);
    }
  };
  sort(sort, children, children + count);
}

}  // namespace lynx::tasm

#endif  // CORE_RENDERER_DOM_FRAGMENT_FRAGMENT_SORT_H_
