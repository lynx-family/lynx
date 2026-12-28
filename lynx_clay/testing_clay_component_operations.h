// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef LYNX_CLAY_TESTING_CLAY_COMPONENT_OPERATIONS_H_
#define LYNX_CLAY_TESTING_CLAY_COMPONENT_OPERATIONS_H_

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "lynx_clay/native_painting_context_clay.h"

namespace lynx::tasm {
class StubClayComponentOperations {
 public:
  virtual ~StubClayComponentOperations() = default;
  virtual void UnbindViews() {}
  std::shared_ptr<PaintingCtxPlatformRef> ViewRef() const { return ref_; }
  virtual base::closure CreateView(int id, const std::string& tag,
                                   const fml::RefPtr<PropBundle>& data,
                                   bool flatten, bool async, uint32_t index) {
    return [] {};
  }
  virtual base::closure UpdateView(int id, bool flatten,
                                   const fml::RefPtr<PropBundle>& data) {
    return [] {};
  }
  virtual base::closure LayoutView(int id, float x, float y, float width,
                                   float height, const float* paddings,
                                   const float* margins, const float* borders,
                                   const float* bounds, const float* sticky,
                                   float max_height, uint32_t index,
                                   bool display_none) {
    return [] {};
  }
  base::closure SetKeyframes(fml::RefPtr<PropBundle> data) {
    return [] {};
  }
  base::closure FinishViewLayout(
      const std::shared_ptr<PipelineOptions>& options) {
    return [] {};
  }
  base::closure UpdateExtraData(int32_t id, PlatformExtraBundle* bundle) {
    return [] {};
  }
  base::closure InvokeUIMethod(int32_t id, const std::string& method,
                               fml::RefPtr<PropBundle> args,
                               int32_t callback_id) {
    return [] {};
  }
  base::closure PrepareInvoke(
      int64_t id, const std::string& method, const pub::Value& params,
      const std::function<void(int32_t, const pub::Value&)>& callback) {
    return [] {};
  }
  base::closure StopExposure(const pub::Value& options) {
    return [] {};
  }
  base::closure ResumeExposure() {
    return [] {};
  }
  void Invoke(int64_t id, const std::string& method, const pub::Value& params,
              const std::function<void(int32_t, const pub::Value&)>& callback) {
  }
  std::unique_ptr<pub::Value> GetTextInfo(const std::string& content,
                                          const pub::Value& info) {
    return {};
  }
  void GetAbsolutePosition(int id, float* position) {}
  void OnFirstMeaningfulLayout() {}
  std::vector<float> GetRectToLynxView(int64_t id) { return {}; }
  std::vector<float> ScrollBy(int64_t id, float x, float y) { return {}; }
  void ConsumeGesture(int64_t id, int32_t gesture, const pub::Value& params) {}
  int32_t GetTagInfo(const std::string& tag) { return {}; }

 protected:
  std::shared_ptr<PaintingCtxPlatformRef> ref_ =
      std::make_shared<PaintingCtxPlatformRef>();
};

std::unique_ptr<PaintingCtxPlatformImpl> CreateNativePaintingContextClay(
    std::shared_ptr<StubClayComponentOperations> components,
    std::unique_ptr<PlatformRendererFactory> renderer_factory,
    std::unique_ptr<TextLayoutImpl> text_layout,
    std::shared_ptr<RecordedPageContext> page_context,
    decltype(&NativePaintingCtxPlatformRef::Create) create_tree =
        &NativePaintingCtxPlatformRef::Create);
}  // namespace lynx::tasm
#endif  // LYNX_CLAY_TESTING_CLAY_COMPONENT_OPERATIONS_H_
