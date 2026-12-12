// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/simple_styling/simple_style_resolver.h"

#include <utility>

#include "core/renderer/simple_styling/simple_style_node.h"
#include "core/renderer/simple_styling/style_object.h"

namespace lynx::style {
namespace {

using tasm::CSSProperty;
using tasm::CSSValue;
using tasm::StyleMap;

bool ContainsObject(StyleObject* const* objects, const StyleObject* object) {
  for (; *objects; ++objects) {
    if (*objects == object) return true;
  }
  return false;
}

StyleMap ResolveStaticProperties(StyleObject* const* objects,
                                 size_t reserve = 0) {
  StyleMap result;
  if (reserve) result.reserve(reserve);
  for (; objects && *objects; ++objects) {
    (*objects)->FromBinary();
    result.merge((*objects)->Properties());
  }
  return result;
}

StyleMap ResolveDynamicProperties(StyleObject* object) {
  StyleMap result;
  if (!object) return result;

  object->FromBinary();
  for (const auto& [id, value] : object->Properties()) {
    // Non-empty shorthands were expanded during parsing; expand reset
    // tombstones here so they can reveal the same longhands in the base.
    if (value.IsEmpty()) {
      size_t count = 0;
      if (const auto* ids = CSSProperty::GetExpandedLonghands(id, &count)) {
        for (size_t i = 0; i < count; ++i) {
          result.insert_or_assign(ids[i], CSSValue());
        }
      } else {
        result.insert_or_assign(id, CSSValue());
      }
      continue;
    }
    result.insert_or_assign(id, value);
  }
  return result;
}

}  // namespace

void SimpleStyleResolver::ResolveObjects(StyleObject* const* previous,
                                         StyleObject* const* current,
                                         SimpleStyleNode& target) {
  while (previous && *previous && current && *current) {
    if (*previous == *current) {
      ++previous;
      ++current;
      continue;
    }
    // If the new object isn't in the remaining old list, reset the whole
    // suffix before binding and applying any replacement.
    if (!ContainsObject(previous + 1, *current)) break;
    (*previous)->ResetStylesInElement(&target);
    ++previous;
  }
  for (; previous && *previous; ++previous) {
    (*previous)->ResetStylesInElement(&target);
  }
  for (; current && *current; ++current) {
    (*current)->FromBinary();
    (*current)->BindToElement(&target);
    target.UpdateSimpleStyles((*current)->Properties());
  }
}

void SimpleStyleResolver::ResolveProperties(StaticLayer base,
                                            DynamicLayer overrides,
                                            SimpleStyleNode& target) {
  if (base.dirty) {
    const bool has_committed_overrides =
        overrides.committed && !overrides.committed->empty();
    if (!overrides.dirty && !overrides.object && !has_committed_overrides) {
      if (!base.objects && base.committed.empty()) return;
      auto next = ResolveStaticProperties(
          base.objects, base.committed.size() + (base.objects ? 8 : 0));
      for (const auto& [id, value] : base.committed) {
        if (!next.contains(id)) target.ResetSimpleStyle(id);
      }
      // Even a reset-only update must run the usual apply tail.
      target.UpdateSimpleStyles(std::move(next));
      return;
    }

    auto next_base = ResolveStaticProperties(base.objects);
    auto next_overrides = ResolveDynamicProperties(overrides.object);
    if (!overrides.dirty && next_overrides.empty() && has_committed_overrides) {
      // A resolved-only clone can have committed overrides without a source.
      next_overrides = *overrides.committed;
    }
    const auto reset_if_removed = [&](tasm::CSSPropertyID id) {
      if (!next_base.contains(id) && !next_overrides.contains(id)) {
        target.ResetSimpleStyle(id);
      }
    };
    for (const auto& [id, value] : base.committed) reset_if_removed(id);
    if (overrides.committed) {
      for (const auto& [id, value] : *overrides.committed) {
        if (!base.committed.contains(id)) reset_if_removed(id);
      }
    }
    target.UpdateStaticAndDynamicSimpleStyles(std::move(next_base),
                                              std::move(next_overrides));
    return;
  }

  if (!overrides.dirty) return;
  auto next = ResolveDynamicProperties(overrides.object);
  if (overrides.committed ? *overrides.committed == next : next.empty()) return;

  if (overrides.committed) {
    for (const auto& [id, value] : *overrides.committed) {
      if (next.contains(id)) continue;
      const auto it = base.committed.find(id);
      if (it != base.committed.end()) {
        target.ResetSimpleStyle(id, it->second);
      } else {
        target.ResetSimpleStyle(id);
      }
    }
  }
  target.UpdateDynamicSimpleStyles(std::move(next));
}

}  // namespace lynx::style
