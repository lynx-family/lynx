// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_UI_WRAPPER_PAINTING_IOS_NATIVE_PAINTING_CONTEXT_PLATFORM_DARWIN_REF_H_
#define CORE_RENDERER_UI_WRAPPER_PAINTING_IOS_NATIVE_PAINTING_CONTEXT_PLATFORM_DARWIN_REF_H_

#import <Lynx/LynxPerformanceController.h>

#include <memory>
#include <string>
#include <vector>

#include "core/renderer/ui_wrapper/painting/ios/platform_renderer_darwin_factory.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"

@class LynxRendererContext;
@class LynxTemplateRender;
@class LynxUIOwner;
@class UIView;
@class UIWindow;

namespace lynx {
namespace tasm {

class NativePaintingCtxPlatformDarwinRef : public NativePaintingCtxPlatformRef {
 public:
  explicit NativePaintingCtxPlatformDarwinRef(
      std::unique_ptr<PlatformRendererFactory> view_factory);
  ~NativePaintingCtxPlatformDarwinRef() override = default;
  void SetTemplateRender(LynxTemplateRender* render) { template_render_ = render; }

  std::vector<float> GetTransformValue(int32_t sign, const std::vector<float>& offsets) override;
  void GetRootViewLocationOnScreen(float location[2]) override;
  bool GetRootViewLocationInWindow(float location[2]) override;
  void GetScreenSize(float size[2]) override;
  void GetPlatformRendererScrollOffset(int32_t sign, float offset[2]) override;
  bool IsPlatformRendererScrollable(int32_t sign) override;
  bool RequestRootFocus(int32_t root_id, bool focused) override;
  void NotifyInputRootsStateChanged(UIWindow* window = nil);
  void ApplyListScrollState(int32_t sign, float scroll_x, float scroll_y, float content_width,
                            float content_height, bool managed) override;
  LynxRendererContext* GetRendererContext();
  PlatformTextEventTargetRegions GetTextEventTargetRegions(int32_t text_id) override;

  void InsertListItemPaintingNode(int32_t list_id, int32_t child_id) override;
  void RemoveListItemPaintingNode(int32_t list_id, int32_t child_id) override;
  void UpdateContentOffsetForListContainer(int32_t container_id, float content_size, float delta_x,
                                           float delta_y, bool is_init_scroll_offset,
                                           bool from_layout) override;

  void SetNeedMarkPaintEndTiming(const tasm::PipelineID& pipeline_id) override;

  void SetPerformanceController(LynxPerformanceController* controller) {
    perf_controller_ = controller;
  }

  void UpdatePlatformRendererExtraBundle(int32_t sign, id platform_extra_bundle);
  void InvokePlatformViewUIMethod(
      int32_t sign, const std::string& method, const lepus::Value& params,
      base::MoveOnlyClosure<void, int32_t, const pub::Value&> callback) override;

 protected:
  bool DispatchLynxEvent(const PlatformLynxEvent& event) override;
  void NotifyNodeReady(const std::vector<int32_t>& signs) override;

 private:
  LynxUIOwner* GetUIOwner();
  UIView* GetPlatformRendererView(int32_t sign);
  __weak LynxPerformanceController* perf_controller_;
  __weak LynxTemplateRender* template_render_;
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_UI_WRAPPER_PAINTING_IOS_NATIVE_PAINTING_CONTEXT_PLATFORM_DARWIN_REF_H_
