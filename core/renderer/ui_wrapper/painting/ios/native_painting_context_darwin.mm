// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/ui_wrapper/painting/ios/native_painting_context_darwin.h"

#include <algorithm>
#include <array>

#include "base/include/debug/lynx_error.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/ui_wrapper/common/ios/platform_extra_bundle_darwin.h"
#include "core/renderer/ui_wrapper/layout/ios/text_layout_darwin.h"
#include "core/renderer/ui_wrapper/layout/textra/text_layout_textra.h"
#include "core/renderer/ui_wrapper/painting/ios/native_painting_context_platform_darwin_ref.h"
#include "core/renderer/ui_wrapper/painting/ios/paint_image_darwin.h"
#include "core/renderer/ui_wrapper/painting/ios/painting_context_darwin_utils.h"
#include "core/renderer/ui_wrapper/painting/ios/platform_renderer_context_darwin.h"
#include "core/renderer/ui_wrapper/painting/ios/platform_renderer_darwin_factory.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"
#include "core/renderer/utils/ios/text_utils_ios.h"
#include "core/shell/dynamic_ui_operation_queue.h"
#include "core/value_wrapper/value_wrapper_utils.h"
#include "gfx/public/display_list.h"

#import <Foundation/Foundation.h>
#import <Lynx/LUIBodyView.h>
#import <Lynx/LynxComponentRegistry.h>
#import <Lynx/LynxImageManager.h>
#import <Lynx/LynxRendererContext.h>
#import <Lynx/LynxShadowNodeOwner.h>
#import <Lynx/LynxUI+Private.h>
#import <Lynx/LynxUIOwner+Private.h>
#import <Lynx/LynxURL.h>
#include <cstdint>

namespace lynx {
namespace tasm {

namespace {

void RunOnMainThreadSync(dispatch_block_t block) {
  if ([NSThread isMainThread]) {
    block();
    return;
  }
  dispatch_sync(dispatch_get_main_queue(), block);
}

std::array<float, 4> CopyMetrics(const float *source) {
  std::array<float, 4> result = {0.f, 0.f, 0.f, 0.f};
  if (source != nullptr) {
    std::copy_n(source, result.size(), result.data());
  }
  return result;
}

LynxURL *CreateImageURL(const base::String &url, CGSize image_size,
                        LynxImageRequestType request_type) {
  if (url.empty()) {
    return nil;
  }
  NSString *url_string = [[NSString alloc] initWithUTF8String:url.c_str()];
  NSURL *ns_url = [[NSURL alloc] initWithString:url_string];
  if (ns_url == nil) {
    return nil;
  }
  LynxURL *image_url = [[LynxURL alloc] init];
  image_url.url = ns_url;
  image_url.imageSize = image_size;
  image_url.type = request_type;
  return image_url;
}

}  // namespace

NativePaintingCtxDarwin::NativePaintingCtxDarwin(LynxUIOwner *owner,
                                                 LynxComponentScopeRegistry *component_registry,
                                                 void *textra)
    : context_(std::make_unique<PlatformRendererContextDarwin>([owner tryGetContainerView], owner,
                                                               component_registry)) {
  platform_ref_ = std::make_shared<NativePaintingCtxPlatformDarwinRef>(
      std::make_unique<PlatformRendererDarwinFactory>(context_.get()));

  context_->GetRendererContext().uiContext = owner.uiContext;
  if (textra != 0) {
    text_layout_impl_ = std::make_unique<TextLayoutTextra>(reinterpret_cast<intptr_t>(textra));
  } else {
    context_->GetRendererContext().textRenderManager = owner.textRenderManager;
    text_layout_impl_ =
        std::make_unique<TextLayoutDarwin>(owner.textRenderManager, owner.fontFaceContext);
  }
}

void NativePaintingCtxDarwin::UpdatePaintingNode(int id, bool,
                                                 const fml::RefPtr<PropBundle> &painting_data) {
  if (!painting_data) {
    return;
  }

  Enqueue([ref = platform_ref_, id, painting_data]() mutable {
    auto darwin_ref = std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref);
    if (!darwin_ref) {
      return;
    }

    darwin_ref->UpdateAttributes(id, painting_data);
  });
}

std::unique_ptr<pub::Value> NativePaintingCtxDarwin::GetTextInfo(const std::string &content,
                                                                 const pub::Value &info) {
  return TextUtilsDarwinHelper::GetTextInfo(content, info);
}

std::vector<float> NativePaintingCtxDarwin::getBoundingClientOrigin(int id) {
  // TODO: impl this function later.
  return std::vector<float>();
}

std::vector<float> NativePaintingCtxDarwin::getWindowSize(int id) {
  (void)id;
  float size[2] = {0.f, 0.f};
  auto darwin_ref = std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(platform_ref_);
  if (darwin_ref) {
    darwin_ref->GetScreenSize(size);
  }
  return {size[0], size[1]};
}

std::vector<float> NativePaintingCtxDarwin::GetRectToWindow(int id) {
  // TODO: impl this function later.
  return std::vector<float>();
}

std::vector<float> NativePaintingCtxDarwin::GetRectToLynxView(int64_t id) {
  __block std::vector<float> result;
  RunOnMainThreadSync(^{
    auto darwin_ref = std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(platform_ref_);
    if (darwin_ref != nullptr) {
      result = darwin_ref->GetRectToLynxView(static_cast<int32_t>(id));
    }
  });
  return result;
}

std::vector<float> NativePaintingCtxDarwin::ScrollBy(int64_t id, float width, float height) {
  // TODO: impl this function later.
  return std::vector<float>();
}

void NativePaintingCtxDarwin::UpdateLayout(int tag, float x, float y, float width, float height,
                                           const float *paddings, const float *margins,
                                           const float *borders, const float *bounds,
                                           const float *sticky, float max_height,
                                           uint32_t node_index, bool display_none) {
  (void)bounds;
  (void)sticky;
  (void)max_height;
  (void)node_index;
  (void)display_none;
  auto padding_values = CopyMetrics(paddings);
  auto margin_values = CopyMetrics(margins);
  auto border_values = CopyMetrics(borders);
  Enqueue([ref = platform_ref_, tag, x, y, width, height, padding_values, margin_values,
           border_values]() {
    auto darwin_ref = std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref);
    if (darwin_ref) {
      darwin_ref->UpdateLayoutMetrics(tag, x, y, width, height, padding_values.data(),
                                      margin_values.data(), border_values.data());
    }
  });
}

int32_t NativePaintingCtxDarwin::GetTagInfo(const std::string &tag_name) {
  NSInteger result = 0;
  BOOL supported = YES;
  NSString *nsTagName = [NSString stringWithUTF8String:tag_name.c_str()];
  Class clazz = [LynxComponentRegistry shadowNodeClassWithName:nsTagName accessible:&supported];
  if (supported) {
    LynxShadowNode *node = nil;
    NSInteger sign = 0;
    if (clazz) {
      node = [[clazz alloc] initWithSign:sign tagName:nsTagName];
    }
    if (node != nil) {
      result |= LynxShadowNodeTypeCustom;
      if ([node isVirtual]) {
        result |= LynxShadowNodeTypeVirtual;
      }
    } else {
      result |= LynxShadowNodeTypeCommon;
    }
  }
  return static_cast<int32_t>(result);
}

bool NativePaintingCtxDarwin::IsFlatten(base::MoveOnlyClosure<bool, bool> func) { return false; }

bool NativePaintingCtxDarwin::NeedAnimationProps() { return false; }

// For BTS
void NativePaintingCtxDarwin::Invoke(
    int64_t id, const std::string &method, const pub::Value &params,
    const std::function<void(int32_t, const pub::Value &)> &callback) {
  auto runner = base::UIThread::GetRunner();
  if (!runner) {
    return;
  }
  const auto &lepus_params = pub::ValueUtils::ConvertValueToLepusValue(params);
  base::MoveOnlyClosure<void, int32_t, const pub::Value &> cb =
      [callback](int32_t code, const pub::Value &data) { callback(code, data); };
  runner->PostTask([ref = platform_ref_, id, method, params = lepus_params.ToLepusValue(),
                    cb = std::move(cb)]() mutable {
    auto darwin_ref = std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref);
    if (darwin_ref) {
      darwin_ref->InvokeUIMethod(static_cast<int32_t>(id), method, params, std::move(cb));
    }
  });
}

// For MTS
void NativePaintingCtxDarwin::EnqueueInvoke(
    int64_t id, const std::string &method, const pub::Value &params,
    const std::function<void(int32_t, const pub::Value &)> &callback) {
  const auto &lepus_params = pub::ValueUtils::ConvertValueToLepusValue(params);
  base::MoveOnlyClosure<void, int32_t, const pub::Value &> cb =
      [callback](int32_t code, const pub::Value &data) { callback(code, data); };
  Enqueue([ref = platform_ref_, id, method, params = lepus_params.ToLepusValue(),
           cb = std::move(cb)]() mutable {
    auto darwin_ref = std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref);
    if (darwin_ref) {
      darwin_ref->InvokeUIMethod(static_cast<int32_t>(id), method, params, std::move(cb));
    }
  });
}

void NativePaintingCtxDarwin::StopExposure(const pub::Value &options) {
  auto runner = base::UIThread::GetRunner();
  if (!runner) {
    return;
  }
  auto lepus_options = pub::ValueUtils::ConvertValueToLepusValue(options);
  runner->PostTask([ref = platform_ref_, options = std::move(lepus_options)]() mutable {
    auto darwin_ref = std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref);
    if (darwin_ref) {
      darwin_ref->StopExposure(options);
    }
  });
}

void NativePaintingCtxDarwin::ResumeExposure() {
  auto runner = base::UIThread::GetRunner();
  if (!runner) {
    return;
  }
  runner->PostTask([ref = platform_ref_]() mutable {
    auto darwin_ref = std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref);
    if (darwin_ref) {
      darwin_ref->ResumeExposure();
    }
  });
}

void NativePaintingCtxDarwin::UpdatePlatformExtraBundle(int32_t id, PlatformExtraBundle *bundle) {
  if (!bundle) {
    return;
  }

  auto platform_bundle = static_cast<PlatformExtraBundleDarwin *>(bundle);
  Enqueue([ref = platform_ref_, id, value = platform_bundle->PlatformBundle()]() {
    std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref)
        ->UpdatePlatformRendererExtraBundle(id, value);
  });
}

void NativePaintingCtxDarwin::FinishTasmOperation(const std::shared_ptr<PipelineOptions> &options) {
  if (queue_ != nullptr &&
      options->native_update_data_order_ == queue_->GetNativeUpdateDataOrder()) {
    queue_->UpdateStatus(shell::UIOperationStatus::TASM_FINISH);
  }
}

void NativePaintingCtxDarwin::FinishLayoutOperation(
    const std::shared_ptr<PipelineOptions> &options) {
  MarkLayoutFinish();
  __weak LynxUIOwner *ui_owner = context_ != nullptr ? context_->GetUIOwner() : nil;
  Enqueue(
      [ui_owner, weak_queue = std::weak_ptr<shell::DynamicUIOperationQueue>(queue_), options]() {
        if (auto queue = weak_queue.lock()) {
          [ui_owner finishLayoutOperation:options->operation_id componentID:options->list_comp_id_];
          if (options->has_layout) {
            [ui_owner layoutDidFinish];
          }
          if (options->native_update_data_order_ == queue->GetNativeUpdateDataOrder()) {
            queue->UpdateStatus(shell::UIOperationStatus::ALL_FINISH);
          }
        }
      });

  if (queue_ != nullptr &&
      options->native_update_data_order_ == queue_->GetNativeUpdateDataOrder()) {
    queue_->UpdateStatus(shell::UIOperationStatus::LAYOUT_FINISH);
  }
}

void NativePaintingCtxDarwin::Flush() { queue_->Flush(); }

void NativePaintingCtxDarwin::CreatePlatformRenderer(
    int id, PlatformRendererType type, const fml::RefPtr<PropBundle> &init_data,
    const PlatformRendererInitConfig &init_config) {
  Enqueue([ref = platform_ref_, id, type, init_config = init_config, init_data]() {
    std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref)->CreatePlatformRenderer(
        id, type, init_data, init_config);
  });
}

void NativePaintingCtxDarwin::CreatePlatformExtendedRenderer(
    int id, const base::String &tag_name, const fml::RefPtr<PropBundle> &init_data,
    const PlatformRendererInitConfig &init_config) {
  Enqueue([ref = platform_ref_, id, tag_name, init_config = init_config, init_data]() {
    std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref)
        ->CreatePlatformExtendedRenderer(id, tag_name, init_data, init_config);
  });
}

void NativePaintingCtxDarwin::UpdateOverlayAttachment(int sign, bool attached) {
  __weak LynxUIOwner *owner = context_->GetUIOwner();
  Enqueue([owner, sign, attached]() {
    LynxUI *ui = [owner findUIBySign:sign];
    if ([ui conformsToProtocol:@protocol(LynxFragmentOverlay)]) {
      [(id<LynxFragmentOverlay>)ui setAttachedToFragmentTree:attached];
    }
  });
}

void NativePaintingCtxDarwin::EnqueueDisplayList(int id, DisplayList display_list) {
  Enqueue([ref = platform_ref_, id, dl = std::move(display_list)]() mutable {
    std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref)->UpdateDisplayList(
        id, std::move(dl));
  });
}

void NativePaintingCtxDarwin::EnqueueDisplayLists(DisplayListUpdateBatch batch) {
  Enqueue([ref = platform_ref_, batch = std::move(batch)]() mutable {
    std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref)->UpdateDisplayLists(
        std::move(batch));
  });
}

void NativePaintingCtxDarwin::UpdateTextBundle(int id, intptr_t bundle) {
  Enqueue([ref = platform_ref_, id, bundle]() {
    auto darwin_ref = std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref);
    if (darwin_ref) {
      [darwin_ref->GetRendererContext() updateTextBundle:id
                                              withBundle:reinterpret_cast<void *>(bundle)];
    }
  });
}

void NativePaintingCtxDarwin::UpdateTextEventTargetRanges(
    int id, std::vector<PlatformTextEventTargetRange> ranges) {
  Enqueue([ref = platform_ref_, id, ranges = std::move(ranges)]() mutable {
    if (ref) {
      std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref)
          ->UpdateTextEventTargetRanges(id, std::move(ranges));
    }
  });
}

void NativePaintingCtxDarwin::DestroyTextBundle(int id) {
  Enqueue([ref = platform_ref_, id]() {
    auto darwin_ref = std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref);
    if (darwin_ref) {
      [darwin_ref->GetRendererContext() destroyTextBundle:id];
    }
  });
}

void NativePaintingCtxDarwin::EnqueueReconstructEventTargetTreeRecursively() {
  auto platform_ref = std::static_pointer_cast<NativePaintingCtxPlatformRef>(platform_ref_);
  if (platform_ref && platform_ref->HasScheduledEventTargetTreeUpdate()) {
    return;
  }
  bool expected = false;
  if (!event_target_tree_update_enqueued_->compare_exchange_strong(expected, true)) {
    return;
  }
  Enqueue([enqueued = event_target_tree_update_enqueued_, ref = std::move(platform_ref)]() {
    auto darwin_ref = std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref);
    if (darwin_ref) {
      darwin_ref->ScheduleEnsureEventTargetTree(kRootId);
    }
    enqueued->store(false);
  });
}

void NativePaintingCtxDarwin::UpdatePlatformEventBundle(int32_t id, PlatformEventBundle bundle) {
  Enqueue([ref = platform_ref_, id, bundle = std::move(bundle)]() {
    auto darwin_ref = std::static_pointer_cast<NativePaintingCtxPlatformDarwinRef>(ref);
    if (darwin_ref) {
      darwin_ref->UpdatePlatformEventBundle(id, std::move(bundle));
    }
  });
}

fml::RefPtr<PaintImage> NativePaintingCtxDarwin::CreateImage(int id, base::String src,
                                                             const ImagePaintInfo &paint_info,
                                                             float width, float height,
                                                             int32_t event_mask,
                                                             bool disable_default_resize) {
  CGSize image_size = CGSizeMake(width, height);
  LynxURL *source_url = CreateImageURL(src, image_size, LynxImageRequestSrc);
  LynxURL *placeholder_url =
      CreateImageURL(paint_info.placeholder, image_size, LynxImageRequestPlaceholder);
  int32_t image_key = GenerateUniqueImageKey();

  [context_->GetRendererContext() createImageManager:id
                                       withSourceURL:source_url
                                   andPlaceholderURL:placeholder_url
                                           paintInfo:paint_info
                                           eventMask:event_mask
                                            imageKey:image_key];
  return fml::MakeRefCounted<PaintImageDarwin>(image_key, context_->GetRendererContext());
}

bool NativePaintingCtxDarwin::UpdateImage(int32_t image_key, int id, base::String src,
                                          const ImagePaintInfo &paint_info, uint32_t changes,
                                          float width, float height, int32_t event_mask) {
  LynxImageManager *manager = [context_->GetRendererContext() imageManagerForID:image_key];
  if (manager == nil) {
    return false;
  }
  CGSize size = CGSizeMake(width, height);
  [manager setSign:id];
  [manager setEventMask:event_mask];
  [manager updateSourceURL:CreateImageURL(src, size, LynxImageRequestSrc)
            placeholderURL:CreateImageURL(paint_info.placeholder, size, LynxImageRequestPlaceholder)
                 paintInfo:paint_info
                   changes:changes];
  return true;
}

template <typename F>
void NativePaintingCtxDarwin::Enqueue(F &&func) {
  queue_->EnqueueUIOperation([func = std::move(func)]() mutable {
    @autoreleasepool {
      PaintingContextDarwinUtils::ExecuteSafely(func);
    }
  });
}

}  // namespace tasm
}  // namespace lynx
