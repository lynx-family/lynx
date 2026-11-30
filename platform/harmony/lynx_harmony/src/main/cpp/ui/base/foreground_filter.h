// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_BASE_FOREGROUND_FILTER_H_
#define PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_BASE_FOREGROUND_FILTER_H_

#include <memory>
#include <optional>

#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_base.h"

namespace lynx {
namespace tasm {
namespace harmony {

struct UIBase::ForegroundFilter {
  ForegroundFilter() = default;
  ForegroundFilter(const ForegroundFilter&) = delete;
  ForegroundFilter& operator=(const ForegroundFilter&) = delete;
  ~ForegroundFilter();

  static std::unique_ptr<ForegroundFilter> Mount(UIBase& ui,
                                                 ArkUI_NodeAttributeType type,
                                                 float amount);
  bool Apply(ArkUI_NodeAttributeType type, float amount);
  void Detach(ArkUI_NodeHandle draw, ArkUI_NodeHandle node);
  ArkUI_NodeHandle Paint() const { return paint; }

 private:
  static float BlurRadius(ArkUI_NodeAttributeType type, float amount);
  bool SetBlurRadius(float radius);
  bool InitFrame(UIOwner& owner);
  bool CreatePaint(UIBase& ui);

  napi_env env{nullptr};
  napi_ref host{nullptr};
  ArkUI_NodeHandle frame{nullptr};
  float radius_px{0.f};
  std::optional<ArkUI_NodeAttributeType> color_filter;
  float color_amount{0.f};
  ArkUI_NodeHandle paint{nullptr};
};

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

#endif  // PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_BASE_FOREGROUND_FILTER_H_
