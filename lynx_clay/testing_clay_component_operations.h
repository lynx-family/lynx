// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef LYNX_CLAY_TESTING_CLAY_COMPONENT_OPERATIONS_H_
#define LYNX_CLAY_TESTING_CLAY_COMPONENT_OPERATIONS_H_

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "clay/lynx_adaptor/painting_context_clay.h"
#include "lynx_clay/native_painting_context_clay.h"

namespace lynx::tasm {
class StubClayComponentOperations : public ClayComponentOperations {
 public:
  ~StubClayComponentOperations() override = default;
  void UnbindViews() override {}
  std::shared_ptr<PaintingCtxPlatformRef> ViewRef() const override {
    return ref_;
  }
  std::shared_ptr<RecordedPageContext> CreateRecordedPageContext() override {
    return nullptr;
  }
  void SetEngineProxy(const std::shared_ptr<shell::LynxEngineProxy>&) override {
  }
  void SetRuntimeProxy(
      const std::shared_ptr<shell::LynxRuntimeProxy>&) override {}
  void SetListEngineProxy(
      const std::shared_ptr<shell::ListEngineProxy>&) override {}
  void SetPerfController(const std::shared_ptr<PerfControllerClay>&) override {}
  base::closure CreateView(int id, const std::string& tag,
                           const fml::RefPtr<PropBundle>& data, bool flatten,
                           bool async, uint32_t index) override {
    return [] {};
  }
  base::closure UpdateView(int id, bool flatten,
                           const fml::RefPtr<PropBundle>& data) override {
    return [] {};
  }
  base::closure LayoutView(int id, float x, float y, float width, float height,
                           const float* paddings, const float* margins,
                           const float* borders, const float* bounds,
                           const float* sticky, float max_height,
                           uint32_t index, bool display_none) override {
    return [] {};
  }
  base::closure SetKeyframes(fml::RefPtr<PropBundle> data) override {
    return [] {};
  }
  base::closure FinishViewLayout(
      const std::shared_ptr<PipelineOptions>& options) override {
    return [] {};
  }
  base::closure UpdateExtraData(int32_t id,
                                PlatformExtraBundle* bundle) override {
    return [] {};
  }
  base::closure InvokeUIMethod(int32_t id, const std::string& method,
                               fml::RefPtr<PropBundle> args,
                               int32_t callback_id) override {
    return [] {};
  }
  base::closure PrepareInvoke(
      int64_t id, const std::string& method, const pub::Value& params,
      const std::function<void(int32_t, const pub::Value&)>& callback)
      override {
    return [] {};
  }
  base::closure StopExposure(const pub::Value& options) override {
    return [] {};
  }
  base::closure ResumeExposure() override {
    return [] {};
  }
  void Invoke(int64_t id, const std::string& method, const pub::Value& params,
              const std::function<void(int32_t, const pub::Value&)>& callback)
      override {}
  std::unique_ptr<pub::Value> GetTextInfo(const std::string& content,
                                          const pub::Value& info) override {
    return {};
  }
  void GetAbsolutePosition(int id, float* position) override {}
  void OnFirstMeaningfulLayout() override {}
  std::vector<float> GetRectToLynxView(int64_t id) override { return {}; }
  std::vector<float> ScrollBy(int64_t id, float x, float y) override {
    return {};
  }
  void ConsumeGesture(int64_t id, int32_t gesture,
                      const pub::Value& params) override {}
  int32_t GetTagInfo(const std::string& tag) override { return {}; }
#if ENABLE_CLAY_INSPECTOR
  void BindCompositingSource(std::weak_ptr<clay::ViewContext> context,
                             std::function<std::string()> host_query) override {
  }
#endif

 protected:
  std::shared_ptr<PaintingCtxPlatformRef> ref_ =
      std::make_shared<PaintingCtxPlatformRef>();
};
}  // namespace lynx::tasm
#endif  // LYNX_CLAY_TESTING_CLAY_COMPONENT_OPERATIONS_H_
