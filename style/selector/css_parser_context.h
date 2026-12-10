// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
// Copyright 2016 The Chromium Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef STYLE_SELECTOR_CSS_PARSER_CONTEXT_H_
#define STYLE_SELECTOR_CSS_PARSER_CONTEXT_H_

#include <cstdint>

namespace lynx {
namespace css {

// Explicit selector name casing policy applied during selector parsing.
// Case normalization is strictly a parse-time concern rather than being
// patched up during selector matching.
enum class SelectorNameCasePolicy : uint8_t {
  // Lynx / HTML-like mode: ASCII-lowercase tag names and attribute names
  // during selector compilation.
  kLynx = 0,
  // SVG / XML mode: preserve exact case of tag names (e.g. linearGradient vs
  // lineargradient) and attribute names (e.g. viewBox vs viewbox).
  kSvgXml = 1,
};

class CSSParserContext final {
 public:
  constexpr CSSParserContext() = default;
  constexpr explicit CSSParserContext(SelectorNameCasePolicy name_case_policy)
      : name_case_policy_(name_case_policy) {}

  static constexpr CSSParserContext Lynx() {
    return CSSParserContext(SelectorNameCasePolicy::kLynx);
  }

  static constexpr CSSParserContext SvgXml() {
    return CSSParserContext(SelectorNameCasePolicy::kSvgXml);
  }

  constexpr SelectorNameCasePolicy NameCasePolicy() const {
    return name_case_policy_;
  }

  constexpr bool LowercaseTagNames() const {
    return name_case_policy_ == SelectorNameCasePolicy::kLynx;
  }

  constexpr bool LowercaseAttributeNames() const {
    return name_case_policy_ == SelectorNameCasePolicy::kLynx;
  }

 private:
  SelectorNameCasePolicy name_case_policy_ = SelectorNameCasePolicy::kLynx;
};

}  // namespace css
}  // namespace lynx

#endif  // STYLE_SELECTOR_CSS_PARSER_CONTEXT_H_
