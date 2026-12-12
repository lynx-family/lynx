// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_DOM_FIBER_WITH_SIMPLE_STYLE_H_
#define CORE_RENDERER_DOM_FIBER_WITH_SIMPLE_STYLE_H_

#include <utility>

#include "base/include/fml/memory/ref_ptr.h"
#include "core/renderer/dom/fiber/element_simple_style.h"

namespace lynx::tasm {

template <typename T>
class WithSimpleStyle final : public T {
 public:
  using T::T;

  // A clone is detached and may be attached to a SimpleStyling page later.
  static fml::RefPtr<T> Clone(const T& source, bool resolved) {
    return fml::AdoptRef<T>(new WithSimpleStyle(source, resolved));
  }

 private:
  WithSimpleStyle(const T& source, bool resolved) : T(source, resolved) {
    if (auto* previous = source.GetSimpleStyle()) {
      previous->CloneCommittedTo(style_, resolved);
    }
  }

  ElementSimpleStyle style_{*this};
};

template <typename T, typename... Args>
fml::RefPtr<T> CreateFiberNodeWithStyle(bool simple, Args&&... args) {
  if (simple) {
    return fml::AdoptRef<T>(
        new WithSimpleStyle<T>(std::forward<Args>(args)...));
  }
  return fml::AdoptRef<T>(new T(std::forward<Args>(args)...));
}

}  // namespace lynx::tasm

#endif  // CORE_RENDERER_DOM_FIBER_WITH_SIMPLE_STYLE_H_
