// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef LYNX_CLAY_PLATFORM_RENDERER_CLAY_H_
#define LYNX_CLAY_PLATFORM_RENDERER_CLAY_H_

#include <memory>

#include "base/include/auto_create_optional.h"
#include "base/include/fml/memory/weak_ptr.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"

namespace lynx::tasm {

class PlatformRendererClay;

// UI-thread callbacks for one page binding. The native painting ref owns
// the renderer tree. The host coalesces invalidations until its next frame.
class PlatformRendererClayContext {
 public:
  virtual ~PlatformRendererClayContext() = default;
  virtual void SetRootRenderer(fml::WeakPtr<PlatformRendererClay> root) = 0;
  virtual void RequestPaint() = 0;
};

class PlatformRendererClay final : public PlatformRendererImpl {
 public:
  PlatformRendererClay(int id, PlatformRendererType type,
                       const base::String& tag,
                       const PlatformRendererInitConfig& config,
                       std::shared_ptr<PlatformRendererClayContext> context);

  float GetOpacity() const { return opacity_.data.opacity; }
  const SubtreeProperty* GetFilter() const { return filter_.get(); }

 private:
  void OnUpdateDisplayList(DisplayList list) override;
  void OnUpdateSubtreeProperties(const DisplayList& list) override;

  // NativePaintingContextClay forwards component attributes and logical
  // hierarchy changes to Clay. DrawView ordering only affects the paint tree.
  void OnUpdateAttributes(const fml::RefPtr<PropBundle>&) override {}
  void OnAddChild(PlatformRenderer*, int, bool) override {}
  void OnRemoveFromParent(bool) override;

  std::shared_ptr<PlatformRendererClayContext> context_;
  base::auto_create_optional<SubtreeProperty> filter_;
};

class PlatformRendererClayFactory final : public PlatformRendererFactory {
 public:
  explicit PlatformRendererClayFactory(
      std::shared_ptr<PlatformRendererClayContext> context);

  fml::RefPtr<PlatformRenderer> CreateRenderer(
      int id, PlatformRendererType type,
      const fml::RefPtr<PropBundle>& init_data,
      const PlatformRendererInitConfig& config) override;
  fml::RefPtr<PlatformRenderer> CreateExtendedRenderer(
      int id, const base::String& tag, const fml::RefPtr<PropBundle>& init_data,
      const PlatformRendererInitConfig& config) override;

 private:
  std::shared_ptr<PlatformRendererClayContext> context_;
};

}  // namespace lynx::tasm

#endif  // LYNX_CLAY_PLATFORM_RENDERER_CLAY_H_
