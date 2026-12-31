// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_UI_WRAPPER_PAINTING_NATIVE_PAINTING_PLATFORM_H_
#define CORE_RENDERER_UI_WRAPPER_PAINTING_NATIVE_PAINTING_PLATFORM_H_

#include <cstdint>
#include <memory>
#include <vector>

#include "base/include/fml/memory/ref_ptr.h"
#include "base/include/value/base_string.h"
#include "core/public/painting_ctx_platform_impl.h"
#include "core/public/platform_renderer_type.h"
#include "core/public/prop_bundle.h"
#include "core/renderer/dom/fragment/event/platform_event_bundle.h"
#include "core/renderer/dom/fragment/event/platform_event_target.h"
#include "core/renderer/dom/fragment/event/platform_text_event_target.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer.h"
#include "gfx/public/display_list.h"

namespace lynx::tasm {

class PlatformEventTarget;

// Abstract view of Core's native painting platform ref used by an integration
// module that is linked as a separate shared library. Keeping all operations on
// this interface avoids exporting the concrete NativePaintingCtxPlatformRef
// implementation and its internal C++ ABI.
class NativePaintingPlatformRef : public PaintingCtxPlatformRef {
 public:
  ~NativePaintingPlatformRef() override = default;

  virtual void Destroy() = 0;
  virtual void SetMounted(int id, bool mounted) = 0;

  virtual void CreatePlatformRenderer(
      int id, PlatformRendererType type,
      const fml::RefPtr<PropBundle>& init_data,
      const PlatformRendererInitConfig& init_config =
          PlatformRendererInitConfig()) = 0;
  virtual void CreatePlatformExtendedRenderer(
      int id, const base::String& tag_name,
      const fml::RefPtr<PropBundle>& init_data,
      const PlatformRendererInitConfig& init_config =
          PlatformRendererInitConfig()) = 0;
  virtual void UpdateDisplayList(int id, DisplayList&& display_list) = 0;
  virtual void UpdateDisplayLists(DisplayListUpdateBatch&& batch) = 0;
  virtual void UpdateLayoutMetrics(int id, float left, float top, float width,
                                   float height, const float* paddings,
                                   const float* margins,
                                   const float* borders) = 0;
  virtual void UpdateAttributes(int id,
                                const fml::RefPtr<PropBundle>& attributes) = 0;
  virtual void UpdatePlatformEventBundle(int id,
                                         PlatformEventBundle bundle) = 0;
  virtual void UpdateTextEventTargetRanges(
      int id, std::vector<PlatformTextEventTargetRange> ranges) = 0;
  virtual fml::RefPtr<PlatformEventTarget>
  ReconstructEventTargetTreeRecursively() = 0;
  virtual base::String GetPlatformRendererTagName(
      PlatformRendererType type) const = 0;
  virtual bool ShouldCreateView(
      PlatformRendererType type,
      const PlatformRendererInitConfig& config) const {
    return false;
  }
  // Flush pending view-tree changes produced by the recorded layer provider.
  virtual void FlushViewOperations() {}
};

}  // namespace lynx::tasm

#endif  // CORE_RENDERER_UI_WRAPPER_PAINTING_NATIVE_PAINTING_PLATFORM_H_
