// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_LYNX_ADAPTOR_FRAGMENT_VIEW_HOST_H_
#define CLAY_LYNX_ADAPTOR_FRAGMENT_VIEW_HOST_H_

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/public/painting_ctx_platform_impl.h"

namespace clay {
class ViewContext;
}
namespace lynx::shell {
class ListEngineProxy;
class LynxEngineProxy;
class LynxRuntimeProxy;
}  // namespace lynx::shell
namespace lynx::tasm {
class PerfControllerClay;

// Real views embedded in a Fragment page. Create, update and layout run on
// the UI thread; closures below snapshot arguments owned by the caller.
class FragmentViewHost {
 public:
  virtual ~FragmentViewHost() = default;
  virtual PaintingCtxPlatformRef& PlatformRef() = 0;
  virtual void BindProxies(
      const std::shared_ptr<shell::ListEngineProxy>& list,
      const std::shared_ptr<shell::LynxEngineProxy>& engine,
      const std::shared_ptr<shell::LynxRuntimeProxy>& runtime,
      const std::shared_ptr<PerfControllerClay>& perf) = 0;
  virtual void UnbindViews() = 0;
  virtual void CreateView(int id, const std::string& tag,
                          const fml::RefPtr<PropBundle>& props,
                          bool flatten) = 0;
  virtual void UpdateView(int id, const fml::RefPtr<PropBundle>& props,
                          bool flatten) = 0;
  virtual void LayoutView(int id, float left, float top, float width,
                          float height, const float* padding,
                          const float* margin, const float* sticky,
                          bool hidden) = 0;
  virtual void FinishViewLayout(int child, int parent) = 0;
  virtual void SetKeyframes(fml::RefPtr<PropBundle> data) = 0;
  virtual base::closure UpdateExtraData(int32_t id,
                                        PlatformExtraBundle* bundle) = 0;
  virtual base::closure InvokeUIMethod(int32_t id, const std::string& method,
                                       fml::RefPtr<PropBundle> args,
                                       int32_t callback_id) = 0;
  virtual base::closure PrepareInvoke(
      int64_t id, const std::string& method, const pub::Value& params,
      const std::function<void(int32_t, const pub::Value&)>& callback) = 0;
  virtual base::closure StopExposure(const pub::Value& options) = 0;
  virtual void ResumeExposure() = 0;
  virtual std::unique_ptr<pub::Value> GetTextInfo(const std::string& content,
                                                  const pub::Value& info) = 0;
  virtual void GetAbsolutePosition(int id, float* position) = 0;
  virtual void OnFirstMeaningfulLayout() = 0;
  virtual std::vector<float> GetRectToLynxView(int64_t id) = 0;
  virtual std::vector<float> ScrollBy(int64_t id, float width,
                                      float height) = 0;
  virtual void ConsumeGesture(int64_t id, int32_t gesture,
                              const pub::Value& params) = 0;
  virtual int32_t GetTagInfo(const std::string& tag) = 0;
};

std::shared_ptr<FragmentViewHost> CreateFragmentViewHost(
    clay::ViewContext* context);
}  // namespace lynx::tasm
#endif  // CLAY_LYNX_ADAPTOR_FRAGMENT_VIEW_HOST_H_
