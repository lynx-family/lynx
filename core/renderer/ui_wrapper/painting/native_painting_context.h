// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_UI_WRAPPER_PAINTING_NATIVE_PAINTING_CONTEXT_H_
#define CORE_RENDERER_UI_WRAPPER_PAINTING_NATIVE_PAINTING_CONTEXT_H_

#include <cstddef>
#include <memory>
#include <vector>

#include "base/include/value/base_string.h"
#include "core/public/painting_ctx_platform_impl.h"
#include "core/public/platform_renderer_type.h"
#include "core/renderer/dom/fragment/event/platform_text_event_target.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer.h"
#include "core/renderer/ui_wrapper/painting/public/paint_image.h"
#include "gfx/public/display_list.h"
#include "gfx/public/path_impl_factory.h"

namespace lynx::tasm {
class Element;
class PlatformEventBundle;
class NativePaintingContext {
 public:
  class ScopedDisplayListBatch {
   public:
    ScopedDisplayListBatch(NativePaintingContext* context, size_t capacity);
    ~ScopedDisplayListBatch();

    ScopedDisplayListBatch(const ScopedDisplayListBatch&) = delete;
    ScopedDisplayListBatch& operator=(const ScopedDisplayListBatch&) = delete;

   private:
    NativePaintingContext* context_;
    DisplayListUpdateBatch batch_;
  };

  NativePaintingContext() = default;
  virtual ~NativePaintingContext() = default;
  virtual const gfx::PathImplFactory& GetPathImplFactory() const = 0;
  virtual void FinishTasmOperation(
      const std::shared_ptr<PipelineOptions>& options) = 0;
  virtual void FinishLayoutOperation(
      const std::shared_ptr<PipelineOptions>& options) = 0;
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
  void UpdateDisplayList(int id, DisplayList list);
  virtual fml::RefPtr<PaintImage> CreateImage(
      int id, base::String src, const ImagePaintInfo& paint_info, float width,
      float height, int32_t event_mask = 0,
      bool disable_default_resize = false) = 0;
  // Return true if the existing image accepts the update.
  // Return false to fall back to creating a replacement.
  virtual bool UpdateImage(int32_t image_key, int id, base::String src,
                           const ImagePaintInfo& paint_info, uint32_t changes,
                           float width, float height, int32_t event_mask) {
    return false;
  }
  virtual void UpdateTextBundle(int id, intptr_t bundle) = 0;
  virtual void DestroyTextBundle(int id) = 0;
  virtual void UpdateTextEventTargetRanges(
      int id, std::vector<PlatformTextEventTargetRange> ranges) {}
  void ReconstructEventTargetTreeRecursively();
  virtual void UpdatePlatformEventBundle(int id,
                                         PlatformEventBundle bundle) = 0;
  // Logical render-tree changes exclude paint-only restacking. The render
  // parent is already linked on insertion and cleared on removal.
  virtual void OnFragmentInserted(Element& child) {}
  virtual void OnFragmentRemoved(Element& child) {}
  virtual bool NeedsOverlayAttachmentUpdates() const { return false; }
  virtual void UpdateOverlayAttachment(int id, bool attached) {}

 protected:
  virtual void EnqueueDisplayList(int id, DisplayList list) = 0;
  virtual void EnqueueDisplayLists(DisplayListUpdateBatch batch) = 0;
  virtual void EnqueueReconstructEventTargetTreeRecursively() = 0;

 private:
  void BeginDisplayListBatch(DisplayListUpdateBatch* batch);
  void EndDisplayListBatch(DisplayListUpdateBatch* batch);
  void SubmitDisplayListBatch();

  DisplayListUpdateBatch* current_display_list_batch_{nullptr};
};

}  // namespace lynx::tasm

#endif  // CORE_RENDERER_UI_WRAPPER_PAINTING_NATIVE_PAINTING_CONTEXT_H_
