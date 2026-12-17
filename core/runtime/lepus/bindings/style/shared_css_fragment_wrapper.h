// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RUNTIME_LEPUS_BINDINGS_STYLE_SHARED_CSS_FRAGMENT_WRAPPER_H_
#define CORE_RUNTIME_LEPUS_BINDINGS_STYLE_SHARED_CSS_FRAGMENT_WRAPPER_H_

#include <atomic>
#include <memory>
#include <utility>

#include "base/include/value/ref_counted_class.h"
#include "core/renderer/css/shared_css_fragment.h"

namespace lynx {
namespace tasm {

class SharedCSSFragmentWrapper : public lepus::RefCounted {
 public:
  explicit SharedCSSFragmentWrapper(std::shared_ptr<SharedCSSFragment> fragment)
      : fragment_(std::move(fragment)) {}
  std::shared_ptr<SharedCSSFragment> fragment_;

  bool HasFontFacesResolved() const {
    return has_font_faces_resolved_.load(std::memory_order_relaxed);
  }
  void MarkFontFacesResolved(bool resolved) {
    has_font_faces_resolved_.store(resolved, std::memory_order_relaxed);
  }

  lepus::RefType GetRefType() const override {
    return lepus::RefType::kCSSFragment;
  }

 private:
  // Scopes adopting the same handle share this flag. Other loads of the same
  // predecoded fragment must resolve their own fonts.
  std::atomic_bool has_font_faces_resolved_{false};
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RUNTIME_LEPUS_BINDINGS_STYLE_SHARED_CSS_FRAGMENT_WRAPPER_H_
