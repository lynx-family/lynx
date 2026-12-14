// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_SIMPLE_STYLING_SIMPLE_STYLE_RESOLVER_H_
#define CORE_RENDERER_SIMPLE_STYLING_SIMPLE_STYLE_RESOLVER_H_

#include "core/renderer/css/css_property.h"

namespace lynx::style {
class SimpleStyleNode;
class StyleObject;

class SimpleStyleResolver {
 public:
  // Object mode compares null-terminated lists by identity. It binds and
  // applies each new object's own properties, never a merged property map.
  static void ResolveObjects(StyleObject* const* previous,
                             StyleObject* const* current,
                             SimpleStyleNode& target);

  // Property mode borrows the committed layers for this resolve only. The
  // target takes ownership of replacement maps after removals are applied.
  struct StaticLayer {
    const tasm::StyleMap& committed;
    StyleObject* const* objects;
    bool dirty;
  };
  struct DynamicLayer {
    const tasm::StyleMap* committed;
    StyleObject* object;
    bool dirty;
  };
  static void ResolveProperties(StaticLayer base, DynamicLayer overrides,
                                SimpleStyleNode& target);

  template <typename Apply>
  static void ApplyDynamicValues(const tasm::StyleMap& overrides,
                                 const tasm::StyleMap& base, Apply apply) {
    for (const auto& [id, value] : overrides) {
      // A tombstone reveals the current static value or resets to default.
      if (value.IsEmpty()) {
        const auto it = base.find(id);
        if (it != base.end()) {
          apply(id, it->second);
        } else {
          apply(id, tasm::CSSValue());
        }
      } else {
        apply(id, value);
      }
    }
  }
};

}  // namespace lynx::style

#endif  // CORE_RENDERER_SIMPLE_STYLING_SIMPLE_STYLE_RESOLVER_H_
