// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_CSS_STYLE_SHEET_SCOPE_H_
#define CORE_RENDERER_CSS_STYLE_SHEET_SCOPE_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <shared_mutex>
#include <type_traits>

#include "base/include/fml/memory/ref_ptr.h"
#include "base/include/value/base_string.h"
#include "base/include/vector.h"
#include "core/renderer/css/ng/style/rule_set.h"
#include "core/runtime/lepus/bindings/style/shared_css_fragment_wrapper.h"

namespace lynx {
namespace tasm {
class CSSFragment;
class CSSFragmentDecorator;
}  // namespace tasm

namespace css {

class CascadeLayerMap;
class StyleNode;

// Owns an independent ordered list of adopted author stylesheets for either
// the document (host == nullptr) or a shadow root host, along with the
// derived CSS feature flags and cascade-layer map cache for that scope.
class StyleSheetScope {
 public:
  using SheetHandle = fml::RefPtr<tasm::SharedCSSFragmentWrapper>;
  using SheetList = base::InlineVector<SheetHandle, 2>;
  using CascadeLayerMapCache =
      base::LinearFlatMap<const tasm::CSSFragment*,
                          std::shared_ptr<const CascadeLayerMap>>;
  using SheetVisitor = bool (*)(const SheetHandle&, void*);
  using FragmentVisitor = bool (*)(tasm::CSSFragment&, void*);

  struct Invalidation {
    bool changed{false};
    bool has_touch_pseudo{false};
    bool host_rules_changed{false};
    base::LinearFlatSet<base::String> changed_keyframes;
    // Keeps replaced stylesheet wrappers alive until callers finish discarding
    // any borrowed invalidation pointers from the previous sheet set.
    SheetList retained_previous_sheets;
  };

  explicit StyleSheetScope(StyleNode* host = nullptr);
  ~StyleSheetScope();

  StyleSheetScope(const StyleSheetScope&) = delete;
  StyleSheetScope& operator=(const StyleSheetScope&) = delete;

  StyleNode* host() const { return host_; }
  bool IsShadowScope() const { return host_ != nullptr; }
  // Shadow children share this fragment, even when the adopted list is empty.
  // Document elements retain their existing component-specific decorators.
  tasm::CSSFragment* Fragment() const;

  // Tree-scoped animation-name references carry the winning declaration's
  // tree, even when its textual value is unchanged after a restyle.
  bool animation_name_from_host_rule() const {
    return animation_name_from_host_rule_;
  }
  void set_animation_name_from_host_rule(bool from_host) {
    animation_name_from_host_rule_ = from_host;
  }

  Invalidation Adopt(SheetHandle sheet);
  Invalidation Replace(SheetList sheets);
  void Clear();

  SheetList GetSheets() const;
  bool HasSheets() const;

  void ForEachSheet(SheetVisitor visitor, void* user_data,
                    bool reverse = false) const;
  void ForEachFragment(FragmentVisitor visitor, void* user_data,
                       bool reverse = false) const;

  template <typename Visitor>
  void ForEachSheet(Visitor&& visitor, bool reverse = false) const {
    using Fn = std::remove_reference_t<Visitor>;
    ForEachSheet(
        [](const SheetHandle& sheet, void* data) -> bool {
          return (*static_cast<Fn*>(data))(sheet);
        },
        &visitor, reverse);
  }

  template <typename Visitor>
  void ForEachFragment(Visitor&& visitor, bool reverse = false) const {
    using Fn = std::remove_reference_t<Visitor>;
    ForEachFragment(
        [](tasm::CSSFragment& fragment, void* data) -> bool {
          return (*static_cast<Fn*>(data))(fragment);
        },
        &visitor, reverse);
  }

  uint8_t GetFeatureFlags() const {
    return feature_flags_.load(std::memory_order_acquire);
  }

  std::shared_ptr<const CascadeLayerMap> GetCascadeLayerMap(
      tasm::CSSFragment* intrinsic_style_sheet);

  void InvalidateCascadeLayerMapCache();

  const CascadeLayerMapCache& cascade_layer_map_cache() const {
    return cascade_layer_map_cache_;
  }

 private:
  StyleNode* host_{nullptr};
  std::unique_ptr<tasm::CSSFragmentDecorator> fragment_;
  bool animation_name_from_host_rule_{false};
  mutable std::shared_mutex mutex_;
  SheetList sheets_;
  std::atomic<uint8_t> feature_flags_{RuleSet::kNoFeatures};
  CascadeLayerMapCache cascade_layer_map_cache_;
};

}  // namespace css
}  // namespace lynx

#endif  // CORE_RENDERER_CSS_STYLE_SHEET_SCOPE_H_
