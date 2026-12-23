// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/css/style_sheet_scope.h"

#include <algorithm>
#include <utility>

#include "core/renderer/css/css_fragment.h"
#include "core/renderer/css/css_fragment_decorator.h"
#include "core/renderer/css/ng/style/cascade_layer_map.h"

namespace lynx {
namespace css {
namespace {

// Rule sets visited while collecting layer trees. The set is small (intrinsic
// + deps + adopted fragments), so a linear flat set with inline storage avoids
// per-collect heap allocation.
using VisitedRuleSets = base::InlineLinearFlatSet<const RuleSet*, 8>;

// Merges every reachable fragment's layer tree into |map|, creating |map|
// lazily on the first fragment that declares an @layer.
void CollectLayerTreesFromRuleSet(const RuleSet* rule_set,
                                  VisitedRuleSets& visited,
                                  std::shared_ptr<CascadeLayerMap>& map) {
  if (!rule_set || !visited.insert(rule_set).second) {
    // Dedup shared deps: merging a fragment twice would duplicate its anonymous
    // layers (each merge makes a new node) and skew layer order.
    return;
  }
  for (const auto* dep : rule_set->deps()) {
    CollectLayerTreesFromRuleSet(dep, visited, map);
  }
  if (auto* fragment = rule_set->fragment()) {
    if (fragment->root_layer()) {
      if (!map) {
        map = std::make_shared<CascadeLayerMap>();
      }
      map->MergeLayerTree(fragment->root_layer());
    }
  }
}

bool AffectsHost(const StyleSheetScope::SheetHandle& sheet,
                 bool host_uses_layers) {
  if (!sheet || !sheet->fragment_) return false;
  const uint8_t flags = sheet->fragment_->GetFeatureFlags();
  return (flags & (RuleSet::kHasHostRules |
                   (host_uses_layers ? RuleSet::kHasCascadeLayers : 0))) != 0;
}

const fml::RefPtr<tasm::CSSKeyframesToken>* FindKeyframes(
    const StyleSheetScope::SheetList& sheets, const base::String& name) {
  for (auto sheet = sheets.rbegin(); sheet != sheets.rend(); ++sheet) {
    if (*sheet && (*sheet)->fragment_) {
      const auto& keyframes = (*sheet)->fragment_->GetKeyframesRuleMap();
      const auto token = keyframes.find(name);
      if (token != keyframes.end()) {
        return &token->second;
      }
    }
  }
  return nullptr;
}

}  // namespace

StyleSheetScope::StyleSheetScope(StyleNode* host)
    : host_(host),
      fragment_(host ? std::make_unique<tasm::CSSFragmentDecorator>(*this)
                     : nullptr) {}

StyleSheetScope::~StyleSheetScope() = default;

tasm::CSSFragment* StyleSheetScope::GetCSSFragment() const {
  return fragment_.get();
}

void StyleSheetScope::CollectHostInvalidationTargets(
    const RuleSet::HostMutation& changed,
    DescendantInvalidationSet& targets) const {
  if (!fragment_ || !(GetFeatureFlags() & RuleSet::kHasHostDependentRules)) {
    return;
  }
  struct Context {
    const RuleSet::HostMutation& changed;
    DescendantInvalidationSet& targets;
  } context{changed, targets};
  fragment_->ForEachRuleSet(
      [](RuleSet* rules, void* data) {
        auto& context = *static_cast<Context*>(data);
        rules->CollectHostInvalidation(context.changed, context.targets);
      },
      &context);
}

StyleSheetScope::Invalidation StyleSheetScope::Adopt(SheetHandle sheet) {
  Invalidation invalidation;
  invalidation.changed = true;
  invalidation.host_rules_changed =
      IsShadowScope() && AffectsHost(sheet, false);
  std::unique_lock<std::shared_mutex> lock(mutex_);
  if (sheet && sheet->fragment_) {
    feature_flags_.fetch_or(sheet->fragment_->GetFeatureFlags(),
                            std::memory_order_release);
    if (sheet->fragment_->HasTouchPseudoToken()) {
      invalidation.has_touch_pseudo = true;
    }
    for (const auto& entry : sheet->fragment_->GetKeyframesRuleMap()) {
      invalidation.changed_keyframes.insert(entry.first);
    }
  }
  sheets_.push_back(std::move(sheet));
  cascade_layer_map_cache_.clear();
  return invalidation;
}

StyleSheetScope::Invalidation StyleSheetScope::Replace(SheetList sheets) {
  Invalidation invalidation;
  if (std::any_of(sheets.begin(), sheets.end(), [](const auto& sheet) {
        return !sheet || !sheet->fragment_;
      })) {
    return invalidation;
  }

  std::unique_lock<std::shared_mutex> lock(mutex_);
  if (sheets_ == sheets) {
    return invalidation;
  }

  invalidation.changed = true;
  // Preserve the old owners until every borrowed invalidation pointer has been
  // discarded. Later sheets win for each keyframe name.
  invalidation.retained_previous_sheets = std::move(sheets_);
  sheets_ = std::move(sheets);

  if (IsShadowScope()) {
    // Ordinary child rules cannot change the host's style. A separate
    // @layer statement can, however, reorder layered host declarations.
    const auto& old_sheets = invalidation.retained_previous_sheets;
    bool host_uses_layers = false;
    for (const auto& sheet : old_sheets) {
      if (AffectsHost(sheet, false) && sheet->fragment_->HasCascadeLayers()) {
        host_uses_layers = true;
        break;
      }
    }
    auto old = old_sheets.begin();
    auto next = sheets_.begin();
    for (;;) {
      while (old != old_sheets.end() && !AffectsHost(*old, host_uses_layers)) {
        ++old;
      }
      while (next != sheets_.end() && !AffectsHost(*next, host_uses_layers)) {
        ++next;
      }
      if (old == old_sheets.end() || next == sheets_.end()) {
        invalidation.host_rules_changed =
            old != old_sheets.end() || next != sheets_.end();
        break;
      }
      if (*old++ != *next++) {
        invalidation.host_rules_changed = true;
        break;
      }
    }
  }

  for (const auto& sheet : invalidation.retained_previous_sheets) {
    if (sheet && sheet->fragment_) {
      for (const auto& keyframe : sheet->fragment_->GetKeyframesRuleMap()) {
        const auto& name = keyframe.first;
        const auto* old_token =
            FindKeyframes(invalidation.retained_previous_sheets, name);
        const auto* current_token = FindKeyframes(sheets_, name);
        if (!current_token || *old_token != *current_token) {
          invalidation.changed_keyframes.insert(name);
        }
      }
    }
  }

  uint8_t feature_flags = RuleSet::kNoFeatures;
  for (const auto& sheet : sheets_) {
    if (sheet && sheet->fragment_) {
      feature_flags |= sheet->fragment_->GetFeatureFlags();
      for (const auto& keyframe : sheet->fragment_->GetKeyframesRuleMap()) {
        if (!FindKeyframes(invalidation.retained_previous_sheets,
                           keyframe.first)) {
          invalidation.changed_keyframes.insert(keyframe.first);
        }
      }
      if (sheet->fragment_->HasTouchPseudoToken()) {
        invalidation.has_touch_pseudo = true;
      }
    }
  }
  feature_flags_.store(feature_flags, std::memory_order_release);
  cascade_layer_map_cache_.clear();
  return invalidation;
}

void StyleSheetScope::Clear() {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  sheets_.clear();
  feature_flags_.store(RuleSet::kNoFeatures, std::memory_order_release);
  cascade_layer_map_cache_.clear();
}

StyleSheetScope::SheetList StyleSheetScope::GetSheets() const {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  return sheets_;
}

bool StyleSheetScope::HasSheets() const {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  return !sheets_.empty();
}

void StyleSheetScope::ForEachSheet(SheetVisitor visitor, void* user_data,
                                   bool reverse) const {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  if (reverse) {
    for (auto it = sheets_.rbegin(); it != sheets_.rend(); ++it) {
      if (!visitor(*it, user_data)) return;
    }
  } else {
    for (const auto& sheet : sheets_) {
      if (!visitor(sheet, user_data)) return;
    }
  }
}

void StyleSheetScope::ForEachFragment(FragmentVisitor visitor, void* user_data,
                                      bool reverse) const {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  if (reverse) {
    for (auto it = sheets_.rbegin(); it != sheets_.rend(); ++it) {
      if (*it && (*it)->fragment_ && !visitor(*(*it)->fragment_, user_data)) {
        return;
      }
    }
  } else {
    for (const auto& sheet : sheets_) {
      if (sheet && sheet->fragment_ && !visitor(*sheet->fragment_, user_data)) {
        return;
      }
    }
  }
}

std::shared_ptr<const CascadeLayerMap> StyleSheetScope::GetCascadeLayerMap(
    tasm::CSSFragment* intrinsic_style_sheet) {
  {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    auto it = cascade_layer_map_cache_.find(intrinsic_style_sheet);
    if (it != cascade_layer_map_cache_.end()) {
      return it->second;
    }
  }

  // A cache miss upgrades to the exclusive lock. Recheck after the upgrade
  // because another reader may have built the same map first.
  std::unique_lock<std::shared_mutex> lock(mutex_);
  auto it = cascade_layer_map_cache_.find(intrinsic_style_sheet);
  if (it != cascade_layer_map_cache_.end()) {
    return it->second;
  }

  std::shared_ptr<CascadeLayerMap> map;
  VisitedRuleSets visited;
  const auto collect_if_css_rule = [&visited, &map](tasm::CSSFragment* frag) {
    if (frag && frag->enable_css_rule()) {
      CollectLayerTreesFromRuleSet(frag->rule_set(), visited, map);
    }
  };
  collect_if_css_rule(intrinsic_style_sheet);
  for (const auto& wrapper : sheets_) {
    if (wrapper) {
      collect_if_css_rule(wrapper->fragment_.get());
    }
  }
  if (map) {
    map->ComputeLayerOrder();
  }
  return cascade_layer_map_cache_.emplace(intrinsic_style_sheet, std::move(map))
      .first->second;
}

void StyleSheetScope::InvalidateCascadeLayerMapCache() {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  cascade_layer_map_cache_.clear();
}

}  // namespace css
}  // namespace lynx
