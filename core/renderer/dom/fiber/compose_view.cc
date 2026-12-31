// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/dom/fiber/compose_view.h"

#include <cmath>

#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/view_element.h"
#include "core/renderer/starlight/style/layout_computed_style.h"

namespace lynx {
namespace tasm {

namespace {

bool IsValidBox(const ComposeView::Box& box) {
  auto valid = [](float value) { return value >= 0 && std::isfinite(value); };
  return valid(box.width.value_or(0)) && valid(box.height.value_or(0)) &&
         valid(box.left) && valid(box.top) && valid(box.right) &&
         valid(box.bottom);
}

}  // namespace

std::optional<ComposeView> ComposeView::Create(ElementManager* manager,
                                               const Box& box) {
  if (!manager || !manager->IsFragmentLayerRenderModeOn() || !IsValidBox(box)) {
    return std::nullopt;
  }

  ComposeView view(manager->CreateFiberView());
  auto& node = *view.element_;
  node.MarkAsComposeLayout();
  auto* style = node.computed_css_style()->GetLayoutComputedStyle();
  style->SetDisplay(starlight::DisplayType::kXBox);
  style->SetBoxSizing(starlight::BoxSizingType::kBorderBox);
  view.CommitBox(box);
  return view;
}

bool ComposeView::Update(const Box& box) {
  if (!IsValidBox(box)) return false;
  CommitBox(box);
  return true;
}

void ComposeView::CommitBox(const Box& box) {
  using starlight::NLength;
  auto size = [](std::optional<float> value) {
    return value ? NLength::MakeUnitNLength(*value)
                 : NLength::MakeAutoNLength();
  };
  auto* style = element_->computed_css_style()->GetLayoutComputedStyle();
  bool changed = style->SetWidth(size(box.width));
  changed |= style->SetHeight(size(box.height));
  changed |= style->SetPaddingLeft(NLength::MakeUnitNLength(box.left));
  changed |= style->SetPaddingTop(NLength::MakeUnitNLength(box.top));
  changed |= style->SetPaddingRight(NLength::MakeUnitNLength(box.right));
  changed |= style->SetPaddingBottom(NLength::MakeUnitNLength(box.bottom));
  changed |=
      style->SetXBoxPropagateMinConstraints(box.propagate_min_constraints);
  if (!changed && !element_->IsNewlyCreated()) return;

  element_->CommitResolvedLayout();
}

bool ComposeView::InsertBefore(const ComposeView& child,
                               const ComposeView* before) {
  return element_->InsertResolvedChild(
      child.element_, before ? before->element_.get() : nullptr);
}

bool ComposeView::Remove(const ComposeView& child) {
  return element_->RemoveResolvedChild(child.element_);
}

bool ComposeView::Layout() {
  auto* root = element_->slnode();
  if (element_->parent() || !root->IsDirty()) return false;
  root->ReLayout();
  // Only View nodes are admitted. No list collection or platform layout
  // callbacks are needed for this tree.
  element_->UpdateLayoutInfoRecursively(nullptr);
  return true;
}

}  // namespace tasm
}  // namespace lynx
