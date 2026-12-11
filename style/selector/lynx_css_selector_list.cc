// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
/*
 * Copyright (C) 2008, 2012 Apple Inc. All rights reserved.
 * Copyright (C) 2009 Google Inc. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY APPLE INC. ``AS IS'' AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL APPLE INC. OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "style/selector/lynx_css_selector_list.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace lynx {
namespace css {

namespace {

size_t ComputeFlattenedLength(const LynxCSSSelector* first) {
  if (!first) {
    return 0;
  }
  size_t count = 0;
  const LynxCSSSelector* current = first;
  while (true) {
    ++count;
    if (current->IsLastInTagHistory() && current->IsLastInSelectorList()) {
      break;
    }
    ++current;
  }
  return count;
}

}  // namespace

LynxCSSSelectorList::LynxCSSSelectorList(
    std::unique_ptr<LynxCSSSelector[]> selector_array, size_t flattened_size)
    : selector_array_(flattened_size > 0 ? std::move(selector_array) : nullptr),
      flattened_size_(selector_array_ ? flattened_size : 0) {}

LynxCSSSelectorList::LynxCSSSelectorList(
    std::unique_ptr<LynxCSSSelector[]> selector_array)
    : selector_array_(std::move(selector_array)),
      flattened_size_(ComputeFlattenedLength(selector_array_.get())) {}

// static
LynxCSSSelectorList LynxCSSSelectorList::FromDecoded(
    std::unique_ptr<LynxCSSSelector[]> selector_array, size_t flattened_size) {
  if (!selector_array || flattened_size == 0) {
    return {};
  }

  // Validate flattened sentinel layout:
  // - Only the final item may terminate the selector list.
  // - The final item must terminate both its tag history and the selector list.
  for (size_t i = 0; i + 1 < flattened_size; ++i) {
    if (selector_array[i].IsLastInSelectorList()) {
      return {};
    }
  }
  const LynxCSSSelector& last = selector_array[flattened_size - 1];
  if (!last.IsLastInTagHistory() || !last.IsLastInSelectorList()) {
    return {};
  }

  // Ensure each selector head in the list has its specificity populated.
  // Existing encoded templates already carry head specificity; when a decoded
  // selector head has 0 specificity we compute it (which stays 0 for :where()).
  size_t index = 0;
  while (index < flattened_size) {
    LynxCSSSelector& head = selector_array[index];
    if (head.Specificity() == 0) {
      head.UpdateSpecificity(head.CalcSpecificity());
    }
    const LynxCSSSelector* next = Next(head);
    if (!next) {
      break;
    }
    index = static_cast<size_t>(next - selector_array.get());
  }

  return LynxCSSSelectorList(std::move(selector_array), flattened_size);
}

// static
LynxCSSSelectorList LynxCSSSelectorList::FromDecoded(
    std::vector<LynxCSSSelector> selectors) {
  if (selectors.empty()) {
    return {};
  }
  const size_t flattened_size = selectors.size();
  auto selector_array = std::make_unique<LynxCSSSelector[]>(flattened_size);
  for (size_t i = 0; i < flattened_size; ++i) {
    selector_array[i] = std::move(selectors[i]);
  }
  return FromDecoded(std::move(selector_array), flattened_size);
}

unsigned LynxCSSSelectorList::IndexOfNextSelectorAfter(size_t index) const {
  if (!IsValid() || index >= flattened_size_) {
    return UINT_MAX;
  }
  const LynxCSSSelector* next = Next(SelectorAt(index));
  if (!next) {
    return UINT_MAX;
  }
  return SelectorIndex(*next);
}

unsigned LynxCSSSelectorList::CalcSpecificity() const {
  unsigned specificity = 0;

  for (const LynxCSSSelector* s = First(); s; s = Next(*s))
    specificity = std::max(specificity, s->CalcSpecificity());

  return specificity;
}

std::string LynxCSSSelectorList::SelectorsText(const LynxCSSSelector* first) {
  std::string result;

  for (const LynxCSSSelector* s = first; s; s = Next(*s)) {
    if (s != first) result.append(", ");
    result.append(s->ToString());
  }

  return result;
}

const LynxCSSSelector* LynxCSSSelectorList::Next(
    const LynxCSSSelector& current) {
  // Skip subparts of compound selectors.
  const LynxCSSSelector* last = &current;
  while (!last->IsLastInTagHistory()) last++;
  return last->IsLastInSelectorList() ? nullptr : last + 1;
}

}  // namespace css
}  // namespace lynx
