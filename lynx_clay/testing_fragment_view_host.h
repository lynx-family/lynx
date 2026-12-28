// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef LYNX_CLAY_TESTING_FRAGMENT_VIEW_HOST_H_
#define LYNX_CLAY_TESTING_FRAGMENT_VIEW_HOST_H_

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "clay/lynx_adaptor/fragment_view_host.h"
namespace lynx::tasm {
class StubFragmentViewHost : public FragmentViewHost,
                             public PaintingCtxPlatformRef {
 public:
  PaintingCtxPlatformRef& PlatformRef() override { return *this; }
  void BindProxies(const std::shared_ptr<shell::ListEngineProxy>& list,
                   const std::shared_ptr<shell::LynxEngineProxy>& engine,
                   const std::shared_ptr<shell::LynxRuntimeProxy>& runtime,
                   const std::shared_ptr<PerfControllerClay>& perf) override {}
  void UnbindViews() override {}
  void CreateView(int id, const std::string& tag,
                  const fml::RefPtr<PropBundle>& props, bool flatten) override {
  }
  void UpdateView(int id, const fml::RefPtr<PropBundle>& props,
                  bool flatten) override {}
  void LayoutView(int id, float left, float top, float width, float height,
                  const float* padding, const float* margin,
                  const float* sticky, bool hidden) override {}
  void FinishViewLayout(int child, int parent) override {}
  void SetKeyframes(fml::RefPtr<PropBundle> data) override {}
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
  void ResumeExposure() override {}
  std::unique_ptr<pub::Value> GetTextInfo(const std::string& content,
                                          const pub::Value& info) override {
    return {};
  }
  void GetAbsolutePosition(int id, float* position) override {}
  void OnFirstMeaningfulLayout() override {}
  std::vector<float> GetRectToLynxView(int64_t id) override { return {}; }
  std::vector<float> ScrollBy(int64_t id, float width, float height) override {
    return {};
  }
  void ConsumeGesture(int64_t id, int32_t gesture,
                      const pub::Value& params) override {}
  int32_t GetTagInfo(const std::string& tag) override { return {}; }
};
}  // namespace lynx::tasm
#endif  // LYNX_CLAY_TESTING_FRAGMENT_VIEW_HOST_H_
