// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "lynx_clay/platform_renderer_clay.h"

#include <utility>

#include "core/public/painting_ctx_platform_impl.h"

namespace lynx::tasm {

PlatformRendererClay::PlatformRendererClay(
    int id, PlatformRendererType type, const base::String& tag,
    const PlatformRendererInitConfig& config,
    std::weak_ptr<PlatformRendererClayContext> context)
    : PlatformRendererImpl(id, type, tag), context_(std::move(context)) {
  is_platform_extended_renderer_ =
      is_platform_extended_renderer_ || ShouldCreateView(type, config);
  if (is_platform_extended_renderer_) {
    UpdateIsOnTree(type == PlatformRendererType::kPage);
  }
  opacity_.data.opacity = 1.f;
  SetFragmentParentId(config.fragment_parent_id);
  SetDirectChildOfCompatibleComponent(
      config.is_direct_child_of_compatible_component);
}

bool PlatformRendererClay::ShouldCreateView(
    PlatformRendererType type, const PlatformRendererInitConfig& config) {
  return type == PlatformRendererType::kPage ||
         type == PlatformRendererType::kScroll ||
         type == PlatformRendererType::kList ||
         type == PlatformRendererType::kListItem ||
         config.is_direct_child_of_compatible_component;
}

const RecordedLayerClay* PlatformRendererClay::GetPaintChild(size_t index,
                                                             int id) const {
  const auto& children = Children();
  if (index >= children.size() || children[index]->GetId() != id) {
    return nullptr;
  }
  return static_cast<PlatformRendererClay*>(children[index].get());
}

void PlatformRendererClay::OnUpdateSubtreeProperties(const DisplayList& list) {
  // The base retains opacity, transform and clip path. Keep the remaining
  // filter state independently of the lifetime of this update.
  for (size_t i = 0; i < list.GetSubtreePropertiesSize(); ++i) {
    const auto& property = list.GetSubtreePropertiesData()[i];
    if (property.type == DisplayListSubtreePropertyOpType::kFilter) {
      *filter_ = property;
    }
  }
}

void PlatformRendererClay::OnUpdateDisplayList(DisplayList list) {
  if (list.GetContentItemsSize() != 0) {
    // Begin/End clears a hidden subtree. Property updates retain the content.
    list.ClearSubtreeProperties();
    display_list_ = std::move(list);
  }
  if (auto context = context_.lock()) context->page->RequestPaint();
}

PlatformRendererClay* PlatformRendererClay::ViewParent() const {
  auto* parent = static_cast<PlatformRendererClay*>(GetParent());
  while (parent && !parent->IsPlatformExtendedRenderer()) {
    parent = static_cast<PlatformRendererClay*>(parent->GetParent());
  }
  return parent;
}

void PlatformRendererClay::OnAddChild(PlatformRenderer* child, int, bool) {
  // AddChild calls us before inserting into Children(). Resolve indices after
  // the diff, skipping layers that have no corresponding Clay view.
  auto* host = static_cast<PlatformRendererClay*>(child)->ViewParent();
  if (host && host->type_ != PlatformRendererType::kList) {
    if (auto context = context_.lock()) context->hosts.insert(host);
  }
}

void PlatformRendererClay::DetachViews(PlatformRendererClayContext& context) {
  if (IsPlatformExtendedRenderer()) {
    if (type_ != PlatformRendererType::kListItem &&
        GetPlatformState()->is_on_tree == true) {
      context.removed.push_back(fml::Ref(this));
      UpdateIsOnTree(false);
    }
    return;
  }
  for (const auto& child : Children()) {
    static_cast<PlatformRendererClay*>(child.get())->DetachViews(context);
  }
}

void PlatformRendererClay::OnRemoveFromParent(bool) {
  if (auto context = context_.lock()) {
    DetachViews(*context);
    context->page->RequestPaint();
  }
}

void PlatformRendererClay::MountChildren(PaintingCtxPlatformRef& clay, int host,
                                         int& index) {
  for (const auto& child : Children()) {
    auto* renderer = static_cast<PlatformRendererClay*>(child.get());
    if (!renderer->IsPlatformExtendedRenderer()) {
      renderer->MountChildren(clay, host, index);
    } else if (renderer->type_ != PlatformRendererType::kListItem) {
      if (renderer->GetPlatformState()->is_on_tree != true) {
        clay.InsertPaintingNode(host, renderer->GetId(), index);
        renderer->UpdateIsOnTree(true);
      }
      ++index;
    }
  }
}

void PlatformRendererClayContext::Flush(PaintingCtxPlatformRef& clay) {
  // Restacking can remove and reinsert the same view in this batch.
  for (const auto& child : removed) {
    clay.RemovePaintingNode(-1, child->GetId(), -1,
                            child->ViewParent() != nullptr);
  }
  removed.clear();
  for (auto* host : hosts) {
    int index = 0;
    host->MountChildren(clay, host->GetId(), index);
  }
  hosts.clear();
}

PlatformRendererClayFactory::PlatformRendererClayFactory(
    std::weak_ptr<PlatformRendererClayContext> context)
    : context_(std::move(context)) {}

fml::RefPtr<PlatformRenderer> PlatformRendererClayFactory::CreateRenderer(
    int id, PlatformRendererType type, const fml::RefPtr<PropBundle>&,
    const PlatformRendererInitConfig& config) {
  auto renderer = fml::MakeRefCounted<PlatformRendererClay>(
      id, type, base::String(), config, context_);
  if (type == PlatformRendererType::kPage) {
    if (auto context = context_.lock()) {
      fml::WeakPtr<PlatformRendererClay> root = renderer->WeakFromThis();
      context->page->SetRootRenderer(root);
    }
  }
  return renderer;
}

fml::RefPtr<PlatformRenderer>
PlatformRendererClayFactory::CreateExtendedRenderer(
    int id, const base::String& tag, const fml::RefPtr<PropBundle>&,
    const PlatformRendererInitConfig& config) {
  // Core identifies an extended renderer by its custom tag and kUnknown.
  return fml::MakeRefCounted<PlatformRendererClay>(
      id, PlatformRendererType::kUnknown, tag, config, context_);
}

}  // namespace lynx::tasm
