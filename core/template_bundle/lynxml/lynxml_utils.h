// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_TEMPLATE_BUNDLE_LYNXML_LYNXML_UTILS_H_
#define CORE_TEMPLATE_BUNDLE_LYNXML_LYNXML_UTILS_H_

#include <algorithm>
#include <string_view>

namespace lynx {
namespace lynxml {

// The parser and source block consumers use the same five whitespace
// characters, regardless of the current locale.
constexpr bool IsASCIIWhitespace(char value) {
  switch (value) {
    case ' ':
    case '\t':
    case '\n':
    case '\r':
    case '\f':
      return true;
    default:
      return false;
  }
}

// Returns true for empty input or input made entirely of LynxML whitespace.
// Check the original source without trimming it so leading newlines still
// count toward the line numbers in script stack traces.
inline bool IsBlank(std::string_view source) {
  return std::all_of(source.begin(), source.end(), IsASCIIWhitespace);
}

// A LynxML element or attribute name must start with an ASCII letter.
constexpr bool IsASCIIAlpha(char value) {
  return (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z');
}

// Subsequent characters may also be digits or hyphens.
constexpr bool IsNameCharacter(char value) {
  return IsASCIIAlpha(value) || (value >= '0' && value <= '9') || value == '-';
}

}  // namespace lynxml
}  // namespace lynx

#endif  // CORE_TEMPLATE_BUNDLE_LYNXML_LYNXML_UTILS_H_
