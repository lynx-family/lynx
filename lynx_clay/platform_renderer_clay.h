// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef LYNX_CLAY_PLATFORM_RENDERER_CLAY_H_
#define LYNX_CLAY_PLATFORM_RENDERER_CLAY_H_

#include <memory>
#include <unordered_set>
#include <vector>

#include "base/include/auto_create_optional.h"
#include "clay/lynx_adaptor/recorded_page_clay.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"

namespace lynx::tasm {

class PaintingCtxPlatformRef;
class PlatformRendererClay;

// UI-thread changes for one display-list submission. The renderer tree is
// authoritative; no component hierarchy is retained between submissions.
struct PlatformRendererClayContext {
  explicit PlatformRendererClayContext(
      const std::shared_ptr<RecordedPageContext>& binding)
      : page(binding) {}
  void Flush(PaintingCtxPlatformRef& clay);

  std::shared_ptr<RecordedPageContext> page;
  std::vector<fml::RefPtr<PlatformRendererClay>> removed;
  std::unordered_set<PlatformRendererClay*> hosts;
};

class PlatformRendererClay final : public PlatformRendererImpl,
                                   public RecordedLayerClay {
 public:
  PlatformRendererClay(int id, PlatformRendererType type,
                       const base::String& tag,
                       const PlatformRendererInitConfig& config,
                       std::weak_ptr<PlatformRendererClayContext> context);

  static bool ShouldCreateView(PlatformRendererType type,
                               const PlatformRendererInitConfig& config) {
    return type == PlatformRendererType::kPage ||
           type == PlatformRendererType::kScroll ||
           type == PlatformRendererType::kList ||
           type == PlatformRendererType::kListItem ||
           config.is_direct_child_of_compatible_component;
  }
  const DisplayListRecorder* GetRecording() const override {
    return GetClipPath() || GetFilter() ? nullptr : display_list_.GetRecorder();
  }
  const float* GetLayerTransform() const override {
    return GetTransform() ? GetTransform()->data.transform : nullptr;
  }
  const RecordedLayerClay* GetPaintChild(size_t index, int id) const override;
  float GetOpacity() const override { return opacity_.data.opacity; }
  const SubtreeProperty* GetFilter() const { return filter_.get(); }

 private:
  friend struct PlatformRendererClayContext;
  PlatformRendererClay* ViewParent() const;
  void DetachViews(PlatformRendererClayContext& context);
  void MountChildren(PaintingCtxPlatformRef& clay, int host, int& index);
  void OnUpdateDisplayList(DisplayList list) override;
  void OnUpdateSubtreeProperties(const DisplayList& list) override;

  void OnUpdateAttributes(const fml::RefPtr<PropBundle>&) override {}
  void OnAddChild(PlatformRenderer*, int, bool) override;
  void OnRemoveFromParent(bool) override;

  std::weak_ptr<PlatformRendererClayContext> context_;
  base::auto_create_optional<SubtreeProperty> filter_;
};

class PlatformRendererClayFactory final : public PlatformRendererFactory {
 public:
  explicit PlatformRendererClayFactory(
      std::weak_ptr<PlatformRendererClayContext> context);

  fml::RefPtr<PlatformRenderer> CreateRenderer(
      int id, PlatformRendererType type,
      const fml::RefPtr<PropBundle>& init_data,
      const PlatformRendererInitConfig& config) override;
  fml::RefPtr<PlatformRenderer> CreateExtendedRenderer(
      int id, const base::String& tag, const fml::RefPtr<PropBundle>& init_data,
      const PlatformRendererInitConfig& config) override;

 private:
  std::weak_ptr<PlatformRendererClayContext> context_;
};

}  // namespace lynx::tasm

#endif  // LYNX_CLAY_PLATFORM_RENDERER_CLAY_H_
