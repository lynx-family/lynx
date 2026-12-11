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

#ifndef STYLE_SELECTOR_LYNX_CSS_SELECTOR_LIST_H_
#define STYLE_SELECTOR_LYNX_CSS_SELECTOR_LIST_H_

#include <climits>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "style/selector/lynx_css_selector.h"

namespace lynx {
namespace css {

// Owned, immutable-after-construction representation of a compiled CSS selector
// list stored as a single flattened contiguous array of LynxCSSSelector items.
//
// For example, "div.c1 > span.c2 + .c3#ident" is represented as a
// LynxCSSSelectorList that owns six LynxCSSSelector instances stored right to
// left by compound selector and left to right within each compound:
//   .c3, #ident, span, .c2, div, .c1
//
// Two entry points construct this exact representation:
//   1. Text compilation: CSSSelectorParser::Compile(...)
//   2. Template/pre-decoded construction: LynxCSSSelectorList::FromDecoded(...)
//
// Ownership is explicit and move-only: LynxCSSSelectorList owns both the
// contiguous LynxCSSSelector[] buffer and its flattened_size_.
class LynxCSSSelectorList {
 public:
  LynxCSSSelectorList() = default;

  LynxCSSSelectorList(LynxCSSSelectorList&& o) noexcept
      : selector_array_(std::move(o.selector_array_)),
        flattened_size_(std::exchange(o.flattened_size_, 0)) {}

  // Constructs an owned selector list with a known flattened element count.
  LynxCSSSelectorList(std::unique_ptr<LynxCSSSelector[]> selector_array,
                      size_t flattened_size);

  // Compatibility constructor when only the sentinel-terminated array is
  // provided; scans the sentinels once to record flattened_size_.
  explicit LynxCSSSelectorList(
      std::unique_ptr<LynxCSSSelector[]> selector_array);

  LynxCSSSelectorList& operator=(LynxCSSSelectorList&& o) noexcept {
    DCHECK(this != &o);
    selector_array_ = std::move(o.selector_array_);
    flattened_size_ = std::exchange(o.flattened_size_, 0);
    return *this;
  }

  ~LynxCSSSelectorList() = default;

  // Constructs the canonical compiled selector representation from already
  // decoded flattened selector items (e.g. template binary / Lepus decoding).
  // Takes explicit ownership of the selector storage, validates flattened
  // terminator invariants, and ensures selector-head specificities are
  // populated. Returns an invalid (empty) list if input is empty or malformed.
  static LynxCSSSelectorList FromDecoded(
      std::unique_ptr<LynxCSSSelector[]> selector_array, size_t flattened_size);
  static LynxCSSSelectorList FromDecoded(
      std::vector<LynxCSSSelector> selectors);

  bool IsValid() const {
    return selector_array_ != nullptr && flattened_size_ > 0;
  }
  size_t FlattenedSize() const { return flattened_size_; }

  const LynxCSSSelector* First() const { return selector_array_.get(); }
  const LynxCSSSelector& SelectorAt(size_t index) const {
    DCHECK(selector_array_ != nullptr);
    DCHECK(index < flattened_size_);
    return selector_array_[index];
  }
  unsigned SelectorIndex(const LynxCSSSelector& selector) const {
    DCHECK(selector_array_ != nullptr);
    return static_cast<unsigned>(&selector - First());
  }
  unsigned IndexOfNextSelectorAfter(size_t index) const;

  static const LynxCSSSelector* Next(const LynxCSSSelector&);

  // The CSS selector represents a single sequence of simple selectors.
  bool HasOneSelector() const { return IsValid() && !Next(*First()); }

  std::string SelectorsText() const { return SelectorsText(First()); }
  static std::string SelectorsText(const LynxCSSSelector* first);

  // Return the specificity of the selector with the highest specificity.
  unsigned CalcSpecificity() const;

  // Transfers raw buffer ownership for legacy callers migrating incrementally.
  std::unique_ptr<LynxCSSSelector[]> ReleaseSelectorArray() {
    flattened_size_ = 0;
    return std::move(selector_array_);
  }

  LynxCSSSelectorList(const LynxCSSSelectorList&) = delete;
  LynxCSSSelectorList& operator=(const LynxCSSSelectorList&) = delete;

 private:
  // End of a multipart selector is indicated by is_last_in_tag_history_ bit in
  // the last item. End of the array is indicated by is_last_in_selector_list_
  // bit in the last item.
  std::unique_ptr<LynxCSSSelector[]> selector_array_;
  size_t flattened_size_ = 0;
};

}  // namespace css
}  // namespace lynx

#endif  // STYLE_SELECTOR_LYNX_CSS_SELECTOR_LIST_H_
