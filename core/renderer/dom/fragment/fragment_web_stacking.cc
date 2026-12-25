// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <algorithm>

#include "core/renderer/css/computed_css_style.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fragment/fragment.h"
#include "core/renderer/dom/fragment/fragment_sort.h"

namespace lynx::tasm {

namespace {
bool HasMaskImage(starlight::ComputedCSSStyle* style) {
  const auto& mask = style->GetMaskData();
  if (!mask || !mask->image_data || !mask->image_data->image.IsArray()) {
    return false;
  }
  const auto& layers = mask->image_data->image.Array();
  // Each mask layer is encoded as a type followed by its image value.
  for (size_t i = 0; i < layers->size(); i += 2) {
    if (layers->get(i).Number() !=
        static_cast<int>(starlight::BackgroundImageType::kNone)) {
      return true;
    }
  }
  return false;
}

starlight::DisplayType BoxDisplay(Element* element) {
  const auto* layout = element->computed_css_style()->GetLayoutComputedStyle();
  const auto& configs = element->element_manager()->GetLayoutConfigs();
  if (const auto* node = element->slnode()) {
    return layout->GetDisplay(configs, node->attr_map());
  }
  return layout->GetDisplay(configs, {});
}

bool IsFlexOrGrid(starlight::DisplayType display) {
  return display == starlight::DisplayType::kFlex ||
         display == starlight::DisplayType::kGrid;
}

bool IsFlexOrGridItem(Element* child) {
  for (auto* parent = child->parent(); parent; parent = parent->parent()) {
    if (parent->is_wrapper()) {
      continue;
    }
    auto display = BoxDisplay(parent);
    if (display != starlight::DisplayType::kContents) {
      return IsFlexOrGrid(display);
    }
  }
  return false;
}
}  // namespace

Fragment::StackingState Fragment::CaptureWebStackingState(bool fixed,
                                                          bool absolute) const {
  auto* node = element();
  auto* style = node->computed_css_style();
  const auto* layout = style->GetLayoutComputedStyle();
  const bool root = node == element_manager()->root();
  const auto display = BoxDisplay(node);
  if (!root && display == starlight::DisplayType::kContents &&
      !node->IsComposeLayout()) {
    return {StackingPlacement::kInFlow, 0, 0, false, true, false, false};
  }
  const bool is_static =
      style->GetPosition() == starlight::PositionType::kStatic;
  const float order = layout->GetOrder();
  const bool item = (order != 0 || (is_static && style->HasZIndex())) &&
                    !fixed && !absolute && IsFlexOrGridItem(node);
  // Static flex/grid items accept even an explicit zero z-index. On other
  // static boxes it neither changes paint order nor isolates descendants.
  const bool has_level =
      (!is_static || item) && style->HasZIndex() && node->GetEnableZIndex();
  const int32_t z_index = has_level ? style->GetZIndex() : 0;
  const bool context = root || fixed || node->is_sticky() || has_level ||
                       style->GetClipPath() || style->GetOpacity() < 1.f ||
                       style->HasContainingBlockEffect() || HasMaskImage(style);
  auto placement = StackingPlacement::kStacked;
  if (fixed) {
    placement = StackingPlacement::kFixedHoisted;
  } else if (is_static && !context) {
    placement = StackingPlacement::kInFlow;
  }
  return {placement, z_index, item ? order : 0,
          context,   false,   IsFlexOrGrid(display),
          absolute};
}

// Rank just the logical paths that contribute children to this paint parent.
// A sort comparison must not allocate ancestor chains or scan sibling lists.
void Fragment::AssignPaintOrder(Fragment* context, uint32_t& ordinal,
                                bool has_order) {
  has_paint_order_descendant_ = false;
  auto visit = [&](Fragment* child) {
    if (child->fragment_parent() == context) {
      child->tree_order_ = ordinal++;
    }
    if (child->has_paint_order_descendant_) {
      child->AssignPaintOrder(context, ordinal, has_order);
    }
  };

  if (!has_order || !flex_or_grid_) {
    for (auto* node = element()->first_render_child(); node;
         node = node->next_render_sibling()) {
      if (auto* child = node->fragment_impl()) {
        visit(child);
      }
    }
    return;
  }

  // Compare flex/grid items with their box siblings, including items of
  // display:contents wrappers. Only this path needs a temporary sequence.
  base::InlineVector<Fragment*, kChildrenInlineVectorSize> items;
  auto collect = [&](auto&& self, Element* parent) -> void {
    for (auto* node = parent->first_render_child(); node;
         node = node->next_render_sibling()) {
      auto* child = node->fragment_impl();
      if (!child || (child->fragment_parent() != context &&
                     !child->has_paint_order_descendant_)) {
        continue;
      }
      items.push_back(child);
      if (child->display_contents_ && child->has_paint_order_descendant_) {
        child->has_paint_order_descendant_ = false;
        self(self, node);
      }
    }
  };
  collect(collect, element());
  StableSortFragments(items.data(), items.size(),
                      [](const Fragment* a, const Fragment* b) {
                        return a->order_ < b->order_;
                      });
  for (auto* item : items) {
    visit(item);
  }
}

void Fragment::SortChildren() {
  if (children_.size() < 2) {
    return;
  }
  bool has_order = false;
  for (auto* child : children_) {
    has_order |= child->order_ != 0;
    for (auto* parent = child->fragment_from_element_parent();
         parent && parent != this && !parent->has_paint_order_descendant_;) {
      parent->has_paint_order_descendant_ = true;
      has_order |= parent->order_ != 0;
      auto* ancestor = parent->element()->render_parent();
      parent = ancestor ? ancestor->fragment_impl() : nullptr;
    }
  }
  uint32_t ordinal = 0;
  AssignPaintOrder(this, ordinal, has_order);
  const auto less = [](const Fragment* a, const Fragment* b) {
    if (a->old_z_index() != b->old_z_index()) {
      return a->old_z_index() < b->old_z_index();
    }
    // At level zero, in-flow content precedes positioned boxes. In legacy
    // mode this also preserves the page's fixed-last ordering.
    if (a->old_z_index() == 0 && a->placement_ != b->placement_ &&
        (a->placement_ == StackingPlacement::kInFlow ||
         b->placement_ == StackingPlacement::kInFlow)) {
      return a->placement_ == StackingPlacement::kInFlow;
    }
    return a->tree_order_ < b->tree_order_;
  };
  if (!std::is_sorted(children_.begin(), children_.end(), less)) {
    std::sort(children_.begin(), children_.end(), less);
    InvalidateForRedraw();
  }
}

}  // namespace lynx::tasm
