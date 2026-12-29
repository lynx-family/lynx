// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/ui_wrapper/painting/harmony/native_painting_context_platform_harmony_ref.h"

#include <arkui/native_node.h>

#include <utility>

#include "core/value_wrapper/value_impl_lepus.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/lynx_context.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/renderer/lynx_renderer_context.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/text/paragraph_harmony.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/lynx_image_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_base.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_list.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_owner.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_root.h"

namespace lynx::tasm {

NativePaintingCtxPlatformHarmonyRef::NativePaintingCtxPlatformHarmonyRef(
    std::unique_ptr<PlatformRendererFactory> renderer_factory,
    std::weak_ptr<harmony::LynxRendererContext> renderer_context)
    : NativePaintingCtxPlatformRef(std::move(renderer_factory)),
      renderer_context_(std::move(renderer_context)) {}

NativePaintingCtxPlatformHarmonyRef::~NativePaintingCtxPlatformHarmonyRef() {
  Destroy();
}

bool NativePaintingCtxPlatformHarmonyRef::RequestRootFocus(int32_t root_id,
                                                           bool focused) {
  auto renderer_context = renderer_context_.lock();
  auto* owner = renderer_context ? renderer_context->GetUIOwner() : nullptr;
  return owner && owner->RequestRootFocus(root_id, focused);
}

void NativePaintingCtxPlatformHarmonyRef::ApplyListScrollState(
    int32_t sign, float scroll_x, float scroll_y, float content_width,
    float content_height, bool cmp_managed) {
  auto context = renderer_context_.lock();
  auto* owner = context ? context->GetUIOwner() : nullptr;
  if (!owner || owner->Destroyed()) return;
  auto* ui = owner->FindUIBySign(sign);
  if (ui && ui->IsList()) {
    static_cast<harmony::UIList*>(ui)->ApplyListScrollState(
        scroll_x, scroll_y, content_width, content_height, cmp_managed);
  }
}

void NativePaintingCtxPlatformHarmonyRef::SetNeedMarkPaintEndTiming(
    const tasm::PipelineID& pipeline_id) {
  if (auto renderer_context = renderer_context_.lock()) {
    auto* ui_owner = renderer_context->GetUIOwner();
    if (ui_owner != nullptr) {
      ui_owner->PostDrawEndTimingFrameCallback(pipeline_id);
    }
  }
}

std::vector<float> NativePaintingCtxPlatformHarmonyRef::GetTransformValue(
    int32_t sign, const std::vector<float>& offsets) {
  return GetTransformValueForEventTarget(sign, offsets);
}

bool NativePaintingCtxPlatformHarmonyRef::GetEventRootHostSize(int32_t root_id,
                                                               float size[2]) {
  const auto renderer = renderer_context_.lock();
  auto* owner = renderer ? renderer->GetUIOwner() : nullptr;
  auto* page = owner && !owner->Destroyed() ? owner->Root() : nullptr;
  if (!page || !page->IsAttachedToViewTree() || !owner->Context()) {
    return false;
  }
  auto* node = page->GetProxyNode();
  if (root_id != kRootId) {
    auto* root = owner->FindUIBySign(root_id);
    node = root ? root->RootNode() : nullptr;
  }
  const float density = owner->Context()->ScaledDensity();
  ArkUI_IntSize layout{};
  if (!node || density <= 0.f ||
      OH_ArkUI_NodeUtils_GetLayoutSize(node, &layout) !=
          ARKUI_ERROR_CODE_NO_ERROR) {
    return false;
  }
  size[0] = layout.width / density;
  size[1] = layout.height / density;
  return true;
}

bool NativePaintingCtxPlatformHarmonyRef::GetRootLocation(int32_t root_id,
                                                          CoordinateSpace space,
                                                          float location[2]) {
  auto context = renderer_context_.lock();
  auto* owner = context ? context->GetUIOwner() : nullptr;
  if (!owner || owner->Destroyed() || !owner->Context()) {
    return false;
  }
  if (root_id == kRootId) {
    auto* page = owner->Root();
    if (space == CoordinateSpace::kScreen) {
      return page && page->GetOffsetToScreen(location);
    }
    return page && page->IsAttachedToViewTree() &&
           page->GetOffsetToWindow(location);
  }
  auto* root = owner->FindUIBySign(root_id);
  auto* node = root ? root->RootNode() : nullptr;
  const float density = owner->Context()->ScaledDensity();
  if (!node || density <= 0.f) {
    return false;
  }
  ArkUI_IntOffset offset{};
  const auto result =
      space == CoordinateSpace::kScreen
          ? OH_ArkUI_NodeUtils_GetPositionWithTranslateInScreen(node, &offset)
          : OH_ArkUI_NodeUtils_GetPositionWithTranslateInWindow(node, &offset);
  if (result != ARKUI_ERROR_CODE_NO_ERROR) {
    return false;
  }
  location[0] = offset.x / density;
  location[1] = offset.y / density;
  return true;
}

void NativePaintingCtxPlatformHarmonyRef::GetScreenSize(float size[2]) {
  if (size == nullptr) {
    return;
  }
  size[0] = 0.f;
  size[1] = 0.f;
  auto renderer_context = renderer_context_.lock();
  auto lynx_context =
      renderer_context ? renderer_context->GetLynxContext() : nullptr;
  if (lynx_context != nullptr) {
    lynx_context->ScreenSize(size);
  }
}

void NativePaintingCtxPlatformHarmonyRef::InsertListItemPaintingNode(
    int32_t list_id, int32_t child_id) {
  auto renderer_context = renderer_context_.lock();
  auto* ui_owner = renderer_context ? renderer_context->GetUIOwner() : nullptr;
  if (ui_owner == nullptr || ui_owner->Destroyed()) {
    return;
  }
  ui_owner->InsertListItemPaintingNode(list_id, child_id);
}

void NativePaintingCtxPlatformHarmonyRef::RemoveListItemPaintingNode(
    int32_t list_id, int32_t child_id) {
  auto renderer_context = renderer_context_.lock();
  auto* ui_owner = renderer_context ? renderer_context->GetUIOwner() : nullptr;
  if (ui_owner == nullptr || ui_owner->Destroyed()) {
    return;
  }
  ui_owner->RemoveListItemPaintingNode(list_id, child_id);
}

void NativePaintingCtxPlatformHarmonyRef::UpdateContentOffsetForListContainer(
    int32_t container_id, float content_size, float delta_x, float delta_y,
    bool is_init_scroll_offset, bool from_layout) {
  auto renderer_context = renderer_context_.lock();
  auto* ui_owner = renderer_context ? renderer_context->GetUIOwner() : nullptr;
  if (ui_owner == nullptr || ui_owner->Destroyed()) {
    return;
  }
  ui_owner->UpdateContentOffsetForListContainer(
      container_id, content_size, delta_x, delta_y, is_init_scroll_offset,
      from_layout);
}

PlatformTextEventTargetRegions
NativePaintingCtxPlatformHarmonyRef::GetTextEventTargetRegions(
    int32_t text_id) {
  PlatformTextEventTargetRegions regions;
  const auto* ranges = GetTextEventTargetRanges(text_id);
  auto renderer_context = renderer_context_.lock();
  auto context =
      renderer_context ? renderer_context->GetLynxContext() : nullptr;
  auto paragraph =
      renderer_context ? renderer_context->GetTextBundle(text_id) : nullptr;
  if (ranges == nullptr || context == nullptr || paragraph == nullptr) {
    return regions;
  }
  const float density = context->ScaledDensity();
  if (density <= 0.f) {
    return regions;
  }
  for (const auto& range : *ranges) {
    if (range.start < 0 || range.end <= range.start) {
      continue;
    }
    auto rects = paragraph->GetRectsForRange(range.start, range.end);
    for (uint32_t i = 0; i < rects.GetCount(); ++i) {
      const float width = rects.GetRight(i) - rects.GetLeft(i);
      const float height = rects.GetBottom(i) - rects.GetTop(i);
      if (width <= 0.f || height <= 0.f) {
        continue;
      }
      // Typography uses physical pixels; event targets use logical units.
      // The text target already accounts for the text content's origin.
      regions.push_back(PlatformTextEventTargetRegion{
          range.sign,
          (rects.GetLeft(i) + paragraph->GetTranslateLeftOffset()) / density,
          rects.GetTop(i) / density, width / density, height / density});
    }
  }
  return regions;
}

void NativePaintingCtxPlatformHarmonyRef::InvokePlatformViewUIMethod(
    int32_t id, const std::string& method, const lepus::Value& params,
    base::MoveOnlyClosure<void, int32_t, const pub::Value&> callback) {
  auto renderer_context = renderer_context_.lock();
  auto* ui_owner = renderer_context ? renderer_context->GetUIOwner() : nullptr;
  if (ui_owner == nullptr || ui_owner->Destroyed()) {
    NativePaintingCtxPlatformRef::InvokePlatformViewUIMethod(
        id, method, params, std::move(callback));
    return;
  }
  base::MoveOnlyClosure<void, int32_t, const lepus::Value&> cb =
      [callback = std::move(callback)](int32_t code,
                                       const lepus::Value& data) mutable {
        if (!callback) {
          return;
        }
        auto invoke_callback = std::move(callback);
        invoke_callback(code, PubLepusValue(data));
      };
  auto image_manager = renderer_context->GetImageManagerForSign(id);
  if (image_manager && image_manager->InvokeUIMethod(method, cb)) {
    return;
  }
  ui_owner->InvokeUIMethod(id, method, params, std::move(cb));
}

void NativePaintingCtxPlatformHarmonyRef::NotifyNodeReady(
    const std::vector<int32_t>& signs) {
  auto renderer_context = renderer_context_.lock();
  auto* ui_owner = renderer_context ? renderer_context->GetUIOwner() : nullptr;
  if (ui_owner == nullptr || ui_owner->Destroyed()) {
    return;
  }
  for (const auto sign : signs) {
    ui_owner->OnNodeReady(sign);
  }
}

void NativePaintingCtxPlatformHarmonyRef::DestroyImageOnPlatformThread(
    int32_t image_key) {
  if (auto renderer_context = renderer_context_.lock()) {
    renderer_context->DestroyImageManager(image_key);
  }
}

}  // namespace lynx::tasm
