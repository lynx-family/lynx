// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_UI_COMMON_PAINTING_ORDER_H_
#define CLAY_UI_COMMON_PAINTING_ORDER_H_

#include <algorithm>
#include <memory>
#include <vector>

namespace clay {
namespace painting_order {

// Small ranges use in-place insertion sort; only larger sorts need merge
// scratch.
constexpr int kInsertionSortThreshold = 12;

template <typename Node>
bool Before(Node* lhs, Node* rhs) {
  const float left = lhs->GetTranslateZ();
  const float right = rhs->GetTranslateZ();
  return left < right ||
         (left == right && lhs->GetPaintingOrder() < rhs->GetPaintingOrder());
}

template <typename Node>
void SortRange(Node** first, Node** last, Node** scratch) {
  if (last - first <= kInsertionSortThreshold) {
    for (auto it = first + 1; it < last; ++it) {
      auto* node = *it;
      auto pos = it;
      while (pos != first && Before(node, pos[-1])) {
        *pos = pos[-1];
        --pos;
      }
      *pos = node;
    }
    return;
  }
  auto mid = first + (last - first) / 2;
  SortRange(first, mid, scratch);
  SortRange(mid, last, scratch);
  if (!Before(*mid, mid[-1])) {
    return;
  }
  auto left_end = std::copy(first, mid, scratch);
  auto left = scratch;
  auto right = mid;
  while (left != left_end && right != last) {
    // Equal paint keys retain their sibling order.
    *first++ = Before(*right, *left) ? *right++ : *left++;
  }
  std::copy(left, left_end, first);
}

template <typename Node>
void Sort(std::vector<Node*>& nodes) {
  if (std::is_sorted(nodes.begin(), nodes.end(), Before<Node>)) {
    return;
  }
  std::unique_ptr<Node*[]> scratch;
  if (nodes.size() > kInsertionSortThreshold) {
    scratch.reset(new Node*[nodes.size() / 2]);
  }
  SortRange(nodes.data(), nodes.data() + nodes.size(), scratch.get());
}

}  // namespace painting_order
}  // namespace clay

#endif  // CLAY_UI_COMMON_PAINTING_ORDER_H_
