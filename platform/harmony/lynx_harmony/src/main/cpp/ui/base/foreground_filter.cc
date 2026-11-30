// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/foreground_filter.h"

#include <dlfcn.h>

#include <algorithm>
#include <cmath>

#include "base/include/platform/harmony/napi_util.h"
#include "core/base/harmony/harmony_function_loader.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/lynx_context.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/node_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_owner.h"

namespace lynx {
namespace tasm {
namespace harmony {

std::unique_ptr<UIBase::ForegroundFilter> UIBase::ForegroundFilter::Mount(
    UIBase& ui, ArkUI_NodeAttributeType type, float amount) {
  auto filter = std::make_unique<ForegroundFilter>();
  filter->env = ui.context_->GetNapiEnv();
  auto* owner = ui.context_->GetUIOwner();
  if (!filter->env || !owner) {
    return nullptr;
  }
  base::NapiHandleScope scope(filter->env);
  filter->radius_px = BlurRadius(type, amount);
  if (!filter->InitFrame(*owner)) {
    return nullptr;
  }
  ui.InitDrawNode(DrawNodeReason::kForegroundFilter);
  if (!ui.draw_node_ || !filter->CreatePaint(ui)) {
    return nullptr;
  }
  auto& manager = NodeManager::Instance();
  manager.RemoveNode(ui.draw_node_, ui.Node());
  manager.InsertNode(filter->paint, ui.Node(), 0);
  manager.InsertNode(ui.draw_node_, filter->frame, 0);
  return filter;
}

bool UIBase::ForegroundFilter::Apply(ArkUI_NodeAttributeType type,
                                     float amount) {
  // On API 21, uiEffect.Filter supports blur but has no CSS color filters
  // or color matrix. Apply color attributes to the paint node inside the
  // offscreen Stack so transparent pixels preserve the backdrop.
  if (!SetBlurRadius(BlurRadius(type, amount))) {
    return false;
  }
  auto& manager = NodeManager::Instance();
  if (color_filter && *color_filter != type) {
    manager.ResetAttribute(paint, *color_filter);
    color_filter.reset();
  }
  if (type != NODE_BLUR && (color_filter != type || color_amount != amount)) {
    manager.SetAttributeWithNumberValue(paint, type, amount);
    color_filter = type;
    color_amount = amount;
  }
  return true;
}

void UIBase::ForegroundFilter::Detach(ArkUI_NodeHandle draw,
                                      ArkUI_NodeHandle node) {
  auto& manager = NodeManager::Instance();
  manager.RemoveNode(paint, node);
  manager.RemoveNode(draw, frame);
}

float UIBase::ForegroundFilter::BlurRadius(ArkUI_NodeAttributeType type,
                                           float amount) {
  return type == NODE_BLUR && std::isfinite(amount) ? std::max(0.f, amount)
                                                    : 0.f;
}

bool UIBase::ForegroundFilter::SetBlurRadius(float radius) {
  if (radius_px == radius) {
    return true;
  }
  base::NapiHandleScope scope(env);
  napi_value value;
  if (napi_create_double(env, radius, &value) != napi_ok ||
      base::NapiUtil::InvokeJsMethod(env, host, "setBlurRadius", 1, &value) !=
          napi_ok) {
    return false;
  }
  radius_px = radius;
  return true;
}

bool UIBase::ForegroundFilter::InitFrame(UIOwner& owner) {
  static const auto get_unique_id =
      reinterpret_cast<decltype(&OH_ArkUI_NodeUtils_GetNodeUniqueId)>(dlsym(
          base::harmony::GetSharedObjectHandler(base::harmony::kAceNdkSoName),
          "OH_ArkUI_NodeUtils_GetNodeUniqueId"));
  if (!get_unique_id) {
    return false;
  }
  auto& manager = NodeManager::Instance();
  frame = manager.CreateNode(ARKUI_NODE_STACK);
  if (!frame || !SetCrossLanguageAttributeAccess(frame, true)) {
    return false;
  }
  int32_t id = -1;
  if (get_unique_id(frame, &id) != 0 || id < 0) {
    return false;
  }
  auto binding = owner.CreateForegroundFilterHost(radius_px, id);
  if (!binding || napi_create_reference(env, binding, 1, &host) != napi_ok) {
    return false;
  }
  manager.SetAttributeWithNumberValue(frame, NODE_WIDTH_PERCENT, 1.f);
  manager.SetAttributeWithNumberValue(frame, NODE_HEIGHT_PERCENT, 1.f);
  manager.SetAttributeWithNumberValue(
      frame, NODE_STACK_ALIGN_CONTENT,
      static_cast<int32_t>(ARKUI_ALIGNMENT_TOP_START));
  return true;
}

bool UIBase::ForegroundFilter::CreatePaint(UIBase& ui) {
  auto& manager = NodeManager::Instance();
  paint = manager.CreateNode(ARKUI_NODE_CUSTOM);
  if (!paint) {
    return false;
  }
  manager.InsertNode(frame, paint, 0);
  manager.SetAttributeWithNumberValue(paint, NODE_WIDTH_PERCENT, 1.f);
  manager.SetAttributeWithNumberValue(paint, NODE_HEIGHT_PERCENT, 1.f);
  if (!manager.RegisterNodeCustomEvent(paint, ARKUI_NODE_CUSTOM_EVENT_ON_DRAW,
                                       &ui) ||
      !manager.RegisterNodeCustomEvent(
          paint, ARKUI_NODE_CUSTOM_EVENT_ON_OVERLAY_DRAW, &ui)) {
    return false;
  }
  manager.AddNodeCustomEventReceiver(paint, CustomEventReceiver);
  return true;
}

UIBase::ForegroundFilter::~ForegroundFilter() {
  auto& manager = NodeManager::Instance();
  if (paint) {
    manager.RemoveNode(frame, paint);
    manager.UnregisterNodeCustomEvent(paint, ARKUI_NODE_CUSTOM_EVENT_ON_DRAW);
    manager.UnregisterNodeCustomEvent(paint,
                                      ARKUI_NODE_CUSTOM_EVENT_ON_OVERLAY_DRAW);
    manager.RemoveNodeCustomEventReceiver(paint, CustomEventReceiver);
    manager.DisposeNode(paint);
  }
  if (frame) {
    manager.DisposeNode(frame);
  }
  if (host) {
    napi_delete_reference(env, host);
  }
}

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx
