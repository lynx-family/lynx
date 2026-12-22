// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_UI_WRAPPER_PAINTING_IOS_NATIVE_PAINTING_CONTEXT_DARWIN_H_
#define CORE_RENDERER_UI_WRAPPER_PAINTING_IOS_NATIVE_PAINTING_CONTEXT_DARWIN_H_

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#import <Lynx/LynxUIContext.h>
#import <Lynx/LynxUIOwner.h>
#include "core/renderer/dom/fragment/event/platform_event_bundle.h"
#include "core/renderer/ui_wrapper/painting/ios/path_darwin.h"
#include "core/renderer/ui_wrapper/painting/ios/platform_renderer_context_darwin.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context.h"
#include "gfx/public/display_list.h"

@protocol LUIBodyView;
@class LynxComponentScopeRegistry;

namespace lynx {
namespace tasm {

class PaintImage;
class NativePaintingCtxDarwin : public PaintingCtxPlatformImpl, public NativePaintingContext {
 public:
  const gfx::PathImplFactory &GetPathImplFactory() const override { return path_impl_factory_; }
  NativePaintingCtxDarwin(LynxUIOwner *owner, LynxComponentScopeRegistry *component_registry,
                          void *textra);
  ~NativePaintingCtxDarwin() override = default;

  NativePaintingCtxDarwin(const NativePaintingCtxDarwin &) = delete;
  NativePaintingCtxDarwin &operator=(const NativePaintingCtxDarwin &) = delete;

  void SetUIOperationQueue(
      const std::shared_ptr<shell::UIOperationQueueInterface> &queue) override {
    queue_ = std::static_pointer_cast<shell::DynamicUIOperationQueue>(queue);
  }

  // NativePaintingContextDarwin do not need impl this interface.
  void CreatePaintingNode(int id, const std::string &tag,
                          const fml::RefPtr<PropBundle> &painting_data, bool flatten,
                          bool create_node_async, uint32_t node_index) override {}

  void UpdatePaintingNode(int id, bool tend_to_flatten,
                          const fml::RefPtr<PropBundle> &painting_data) override;

  void UpdateLayout(int tag, float x, float y, float width, float height, const float *paddings,
                    const float *margins, const float *borders, const float *bounds,
                    const float *sticky, float max_height, uint32_t node_index,
                    bool display_none) override;

  // NativePaintingContextDarwin do not need impl this interface.
  void SetKeyframes(fml::RefPtr<PropBundle> keyframes_data) override {}

  // NativePaintingContextDarwin do not need impl this interface.
  virtual void HandleValidate(int tag) override{};

  std::unique_ptr<pub::Value> GetTextInfo(const std::string &content,
                                          const pub::Value &info) override;

  std::vector<float> getBoundingClientOrigin(int id) override;

  std::vector<float> getWindowSize(int id) override;

  std::vector<float> GetRectToWindow(int id) override;

  std::vector<float> GetRectToLynxView(int64_t id) override;

  std::vector<float> ScrollBy(int64_t id, float width, float height) override;

  int32_t GetTagInfo(const std::string &tag_name) override;

  bool IsFlatten(base::MoveOnlyClosure<bool, bool> func) override;

  bool NeedAnimationProps() override;

  void Invoke(int64_t id, const std::string &method, const pub::Value &params,
              const std::function<void(int32_t, const pub::Value &)> &callback) override;

  void EnqueueInvoke(int64_t id, const std::string &method, const pub::Value &params,
                     const std::function<void(int32_t, const pub::Value &)> &callback) override;

  void StopExposure(const pub::Value &options) override;
  void ResumeExposure() override;

  void UpdatePlatformExtraBundle(int32_t id, PlatformExtraBundle *bundle) override;

  void FinishTasmOperation(const std::shared_ptr<PipelineOptions> &options) override;

  void FinishLayoutOperation(const std::shared_ptr<PipelineOptions> &options) override;

  void Flush() override;

  NativePaintingContext *CastToNativeCtx() override {
    return static_cast<NativePaintingContext *>(this);
  }

  bool EnableUIOperationQueue() override { return true; }

#pragma region NativePaintingContext

  void CreatePlatformRenderer(
      int id, PlatformRendererType type, const fml::RefPtr<PropBundle> &init_data,
      const PlatformRendererInitConfig &init_config = PlatformRendererInitConfig()) override;
  void CreatePlatformExtendedRenderer(
      int id, const base::String &tag_name, const fml::RefPtr<PropBundle> &init_data,
      const PlatformRendererInitConfig &init_config = PlatformRendererInitConfig()) override;

  void EnqueueDisplayList(int id, DisplayList display_list) override;
  void EnqueueDisplayLists(DisplayListUpdateBatch batch) override;
  bool NeedsOverlayAttachmentUpdates() const override { return true; }
  void UpdateOverlayAttachment(int sign, bool attached) override;

  void UpdateTextBundle(int id, intptr_t bundle) override;

  void DestroyTextBundle(int id) override;
  void UpdateTextEventTargetRanges(int id,
                                   std::vector<PlatformTextEventTargetRange> ranges) override;

  void EnqueueReconstructEventTargetTreeRecursively() override;

  void UpdatePlatformEventBundle(int32_t id, PlatformEventBundle bundle) override;

  bool UpdateImage(int32_t image_key, int id, base::String src, const ImagePaintInfo &paint_info,
                   uint32_t changes, float width, float height, int32_t event_mask) override;

  fml::RefPtr<PaintImage> CreateImage(int id, base::String src, const ImagePaintInfo &paint_info,
                                      float width, float height, int32_t event_mask = 0,
                                      bool disable_default_resize = false) override;

#pragma endregion  // NativePaintingContext

 private:
  PathDarwinFactory path_impl_factory_;
  int32_t GenerateUniqueImageKey() { return ++image_key_; }

  template <typename F>
  void Enqueue(F &&func);

  std::shared_ptr<std::atomic_bool> event_target_tree_update_enqueued_ =
      std::make_shared<std::atomic_bool>(false);
  std::shared_ptr<shell::DynamicUIOperationQueue> queue_;

  std::unique_ptr<PlatformRendererContextDarwin> context_;
  int32_t image_key_{0};
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_UI_WRAPPER_PAINTING_IOS_NATIVE_PAINTING_CONTEXT_DARWIN_H_
