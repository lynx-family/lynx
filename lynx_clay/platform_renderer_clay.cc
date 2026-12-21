// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "lynx_clay/platform_renderer_clay.h"

#include <utility>

#include "base/include/log/logging.h"
#include "core/renderer/starlight/style/css_type.h"

namespace lynx::tasm {

PlatformRendererClay::PlatformRendererClay(
    int id, PlatformRendererType type, const base::String& tag,
    const PlatformRendererInitConfig& config,
    std::shared_ptr<PlatformRendererClayContext> context)
    : PlatformRendererImpl(id, type, tag), context_(std::move(context)) {
  opacity_.data.opacity = 1.f;
  SetFragmentParentId(config.fragment_parent_id);
  SetDirectChildOfCompatibleComponent(
      config.is_direct_child_of_compatible_component);
}

void PlatformRendererClay::OnUpdateSubtreeProperties(const DisplayList& list) {
  // The base retains opacity, transform and clip path. Keep the remaining
  // filter state independently of the lifetime of this update.
  for (size_t i = 0; i < list.GetSubtreePropertiesSize(); ++i) {
    const auto& property = list.GetSubtreePropertiesData()[i];
    if (property.type == DisplayListSubtreePropertyOpType::kFilter) {
      if (property.data.filter.type ==
          static_cast<int>(starlight::FilterType::kNone)) {
        filter_.reset();
      } else {
        *filter_ = property;
      }
    }
  }
}

void PlatformRendererClay::OnUpdateDisplayList(DisplayList list) {
  if (list.GetContentItemsSize() != 0) {
    // Begin/End clears a hidden subtree. Property updates retain the content.
    list.ClearSubtreeProperties();
    recorded_content_ = context_->RecordContent(list);
    display_list_ = std::move(list);
  }
  context_->RequestPaint();
}

void PlatformRendererClay::OnRemoveFromParent(bool) {
  // A logical removal can arrive without a replacement parent display list.
  context_->RequestPaint();
}

PlatformRendererClayFactory::PlatformRendererClayFactory(
    std::shared_ptr<PlatformRendererClayContext> context)
    : context_(std::move(context)) {
  DCHECK(context_);
}

fml::RefPtr<PlatformRenderer> PlatformRendererClayFactory::CreateRenderer(
    int id, PlatformRendererType type, const fml::RefPtr<PropBundle>&,
    const PlatformRendererInitConfig& config) {
  auto renderer = fml::MakeRefCounted<PlatformRendererClay>(
      id, type, base::String(), config, context_);
  if (type == PlatformRendererType::kPage) {
    context_->SetRootRenderer(renderer->WeakFromThis());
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
