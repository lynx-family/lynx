// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/ui_wrapper/painting/ios/native_painting_context_platform_darwin_ref.h"

#include <algorithm>

#include "core/renderer/dom/fragment/event/platform_event_target.h"
#include "core/renderer/dom/ios/lepus_value_converter.h"
#include "core/renderer/ui_wrapper/painting/ios/platform_renderer_context_darwin.h"
#include "core/renderer/ui_wrapper/painting/ios/platform_renderer_darwin.h"
#include "core/value_wrapper/value_impl_lepus.h"

#import <Lynx/LynxContext+Internal.h>
#import <Lynx/LynxEventDetail.h>
#import <Lynx/LynxImageManager.h>
#import <Lynx/LynxRendererContext.h>
#import <Lynx/LynxRendererHost.h>
#import <Lynx/LynxRootUI.h>
#import <Lynx/LynxService.h>
#import <Lynx/LynxServiceTextProtocol.h>
#import <Lynx/LynxTemplateData+Converter.h>
#import <Lynx/LynxTemplateRender+Internal.h>
#import <Lynx/LynxTextRenderManager.h>
#import <Lynx/LynxTextRenderer.h>
#import <Lynx/LynxTouchEvent.h>
#import <Lynx/LynxUI.h>
#import <Lynx/LynxUIContext.h>
#import <Lynx/LynxUIListContainer+Internal.h>
#import <Lynx/LynxUIOwner.h>
#import "LynxTimingConstants.h"

@interface LynxRendererContext (ImageUIMethod)

- (LynxImageManager*)imageManagerForSign:(int32_t)sign;

@end

@interface LynxImageManager (UIMethod)

- (BOOL)invokeUIMethod:(NSString*)method
                params:(NSDictionary*)params
              callback:(LynxUIMethodCallbackBlock)callback;

@end

@interface LynxFLREventTarget : NSObject <LynxEventTargetBase>
- (instancetype)initWithParent:(LynxFLREventTarget*)parent
                       dataset:(NSDictionary*)dataset
              builtinEventMask:(uint32_t)builtinEventMask
               otherEventNames:(NSArray<NSString*>*)otherEventNames;
@end

@implementation LynxFLREventTarget {
  LynxFLREventTarget* _parent;
  NSDictionary* _dataset;
  uint32_t _builtinEventMask;
  NSArray<NSString*>* _otherEventNames;
}

- (instancetype)initWithParent:(LynxFLREventTarget*)parent
                       dataset:(NSDictionary*)dataset
              builtinEventMask:(uint32_t)builtinEventMask
               otherEventNames:(NSArray<NSString*>*)otherEventNames {
  self = [super init];
  if (self != nil) {
    _parent = parent;
    _dataset = dataset;
    _builtinEventMask = builtinEventMask;
    _otherEventNames = otherEventNames;
  }
  return self;
}

- (id<LynxEventTargetBase>)parentResponder {
  return _parent;
}

- (NSDictionary*)getDataset {
  return _dataset;
}

- (BOOL)hasEventListener:(NSString*)eventName {
  if (const char* name = eventName.UTF8String) {
    auto event = lynx::tasm::PlatformEventNameFromString(
        std::string_view(name, [eventName lengthOfBytesUsingEncoding:NSUTF8StringEncoding]));
    if (event != lynx::tasm::PlatformEventName::kUnknown) {
      return (_builtinEventMask & event) != 0;
    }
  }
  return [_otherEventNames containsObject:eventName];
}

@end

@interface LynxFLREventDetail : LynxEventDetail
@property(nonatomic, strong) LynxFLREventTarget* targetSnapshot;
@end

@implementation LynxFLREventDetail
@end

namespace lynx {
namespace tasm {
namespace {

class DarwinLynxEventTargetSnapshot final : public LynxEventTargetSnapshot {
 public:
  explicit DarwinLynxEventTargetSnapshot(LynxFLREventTarget* target) : target(target) {}

  __strong LynxFLREventTarget* target;
};

std::unique_ptr<LynxEventTargetSnapshot> CreateLynxEventTargetSnapshot(
    const PlatformEventTarget& node, const LynxEventTargetSnapshot* parent) {
  auto* parent_target =
      parent ? static_cast<const DarwinLynxEventTargetSnapshot*>(parent)->target : nil;
  NSDictionary* dataset =
      node.Dataset().IsEmpty() ? nil : convertLepusValueToNSObject(node.Dataset());
  NSMutableArray<NSString*>* other_event_names = nil;
  if (const auto* names = node.OtherEventNames()) {
    other_event_names = [NSMutableArray arrayWithCapacity:names->size()];
    for (const auto& name : *names) {
      [other_event_names addObject:[NSString stringWithUTF8String:name.c_str()]];
    }
  }
  auto* target = [[LynxFLREventTarget alloc] initWithParent:parent_target
                                                    dataset:dataset
                                           builtinEventMask:node.BuiltinEventMask()
                                            otherEventNames:other_event_names];
  return std::make_unique<DarwinLynxEventTargetSnapshot>(target);
}

CGPoint GetTouchPoint(NSArray<NSNumber*>* points, NSUInteger index) {
  return CGPointMake(points[index].doubleValue, points[index + 1].doubleValue);
}

}  // namespace

NativePaintingCtxPlatformDarwinRef::NativePaintingCtxPlatformDarwinRef(
    std::unique_ptr<PlatformRendererFactory> view_factory)
    : NativePaintingCtxPlatformRef(std::move(view_factory)) {}

PlatformTextEventTargetRegions NativePaintingCtxPlatformDarwinRef::GetTextEventTargetRegions(
    int32_t text_id) {
  PlatformTextEventTargetRegions regions;
  const auto* ranges = GetTextEventTargetRanges(text_id);
  LynxRendererContext* context = GetRendererContext();
  if (ranges == nullptr || context == nil) {
    return regions;
  }
  auto append = [&](int32_t sign, CGRect rect) {
    if (!CGRectIsEmpty(rect) && !CGRectIsNull(rect) && !CGRectIsInfinite(rect)) {
      regions.push_back(PlatformTextEventTargetRegion{
          sign, static_cast<float>(rect.origin.x), static_cast<float>(rect.origin.y),
          static_cast<float>(rect.size.width), static_cast<float>(rect.size.height)});
    }
  };
  if (context.uiContext.lynxContext.isTextServiceModeOn) {
    void* page = [context getTextBundle:text_id];
    id<LynxServiceTextProtocol> service = LynxService(LynxServiceTextProtocol);
    if (page == nullptr || service == nil) {
      return regions;
    }
    for (const auto& range : *ranges) {
      if (range.start < 0 || range.end <= range.start) continue;
      NSArray* rects =
          [service getSelectionRectsOfPage:page
                               ByCharRange:NSMakeRange(range.start, range.end - range.start)];
      for (NSValue* value in rects) append(range.sign, value.CGRectValue);
    }
  } else {
    LynxTextRenderer* renderer = [context.textRenderManager takeTextRender:text_id];
    if (renderer == nil) return regions;
    NSLayoutManager* layout = renderer.layoutManager;
    NSTextContainer* container = layout.textContainers.firstObject;
    if (container == nil) return regions;
    const NSRange visible = [layout glyphRangeForTextContainer:container];
    for (const auto& range : *ranges) {
      if (range.start < 0 || range.end <= range.start ||
          static_cast<NSUInteger>(range.end) > renderer.textStorage.length)
        continue;
      // Exclude line terminators: their enclosing rects extend to the line edge.
      NSString* text = renderer.textStorage.string;
      const CGFloat offset = renderer.textContentOffsetX;
      NSUInteger position = range.start;
      while (position < static_cast<NSUInteger>(range.end)) {
        NSUInteger lineEnd, contentsEnd;
        [text getLineStart:nullptr
                       end:&lineEnd
               contentsEnd:&contentsEnd
                  forRange:NSMakeRange(position, 0)];
        const NSUInteger end = std::min(contentsEnd, static_cast<NSUInteger>(range.end));
        if (end > position) {
          NSRange glyphs = [layout glyphRangeForCharacterRange:NSMakeRange(position, end - position)
                                          actualCharacterRange:nullptr];
          glyphs = NSIntersectionRange(glyphs, visible);
          if (glyphs.length > 0) {
            [layout enumerateEnclosingRectsForGlyphRange:glyphs
                                withinSelectedGlyphRange:NSMakeRange(NSNotFound, 0)
                                         inTextContainer:container
                                              usingBlock:^(CGRect rect, BOOL* stop) {
                                                rect.origin.x += offset;
                                                append(range.sign, rect);
                                              }];
          }
        }
        if (lineEnd <= position) break;
        position = lineEnd;
      }
    }
  }
  return regions;
}

std::vector<float> NativePaintingCtxPlatformDarwinRef::GetTransformValue(
    int32_t sign, const std::vector<float>& offsets) {
  return GetTransformValueForEventTarget(sign, offsets);
}

void NativePaintingCtxPlatformDarwinRef::GetRootViewLocationOnScreen(float location[2]) {
  if (location == nullptr) {
    return;
  }
  location[0] = 0.f;
  location[1] = 0.f;

  auto* factory = static_cast<PlatformRendererDarwinFactory*>(view_factory_.get());
  if (factory == nullptr) {
    return;
  }
  auto* context = factory->GetContext();
  if (context == nullptr) {
    return;
  }
  const auto res = context->GetRootViewLocationOnScreen();
  location[0] = res.x;
  location[1] = res.y;
}

bool NativePaintingCtxPlatformDarwinRef::GetRootViewLocationInWindow(float location[2]) {
  auto* factory = static_cast<PlatformRendererDarwinFactory*>(view_factory_.get());
  auto* context = factory != nullptr ? factory->GetContext() : nullptr;
  CGPoint point = CGPointZero;
  if (context == nullptr || !context->GetRootViewLocationInWindow(&point)) {
    return false;
  }
  location[0] = point.x;
  location[1] = point.y;
  return true;
}

void NativePaintingCtxPlatformDarwinRef::GetScreenSize(float size[2]) {
  if (size == nullptr) {
    return;
  }
  size[0] = 0.f;
  size[1] = 0.f;

  auto* factory = static_cast<PlatformRendererDarwinFactory*>(view_factory_.get());
  if (factory == nullptr) {
    return;
  }
  auto* context = factory->GetContext();
  if (context == nullptr) {
    return;
  }
  const auto res = context->GetScreenSize();
  size[0] = res.width;
  size[1] = res.height;
}

LynxRendererContext* NativePaintingCtxPlatformDarwinRef::GetRendererContext() {
  return static_cast<PlatformRendererDarwinFactory*>(view_factory_.get())
      ->GetContext()
      ->GetRendererContext();
}

LynxUIOwner* NativePaintingCtxPlatformDarwinRef::GetUIOwner() {
  return static_cast<PlatformRendererDarwinFactory*>(view_factory_.get())
      ->GetContext()
      ->GetUIOwner();
}

void NativePaintingCtxPlatformDarwinRef::InsertListItemPaintingNode(int32_t list_id,
                                                                    int32_t child_id) {
  LynxUIOwner* uiOwner = GetUIOwner();
  if (uiOwner == nil) {
    return;
  }
  [uiOwner insertListComponent:list_id componentSign:child_id];
}

void NativePaintingCtxPlatformDarwinRef::RemoveListItemPaintingNode(int32_t list_id,
                                                                    int32_t child_id) {
  LynxUIOwner* uiOwner = GetUIOwner();
  if (uiOwner == nil) {
    return;
  }
  [uiOwner removeListComponent:list_id componentSign:child_id];
}

void NativePaintingCtxPlatformDarwinRef::UpdateContentOffsetForListContainer(
    int32_t container_id, float content_size, float delta_x, float delta_y,
    bool is_init_scroll_offset, bool from_layout) {
  (void)is_init_scroll_offset;
  (void)from_layout;
  LynxUIOwner* uiOwner = GetUIOwner();
  if (uiOwner == nil) {
    return;
  }
  [uiOwner updateContentOffsetForListContainer:container_id
                                   contentSize:content_size
                                        deltaX:delta_x
                                        deltaY:delta_y];
}

void NativePaintingCtxPlatformDarwinRef::GetPlatformRendererScrollOffset(int32_t sign,
                                                                         float offset[2]) {
  if (offset == nullptr) {
    return;
  }
  offset[0] = 0.f;
  offset[1] = 0.f;

  UIView* view = GetPlatformRendererView(sign);
  if ([view isKindOfClass:[UIScrollView class]]) {
    const auto content_offset = ((UIScrollView*)view).contentOffset;
    offset[0] = content_offset.x;
    offset[1] = content_offset.y;
  }
}

bool NativePaintingCtxPlatformDarwinRef::IsPlatformRendererScrollable(int32_t sign) {
  UIView* view = GetPlatformRendererView(sign);
  return [view isKindOfClass:[UIScrollView class]];
}

bool NativePaintingCtxPlatformDarwinRef::RequestRootFocus(int32_t root_id, bool focused) {
  if (root_id != kRootId && !GetEventTargetHelper()->IsActiveEventRoot(root_id)) {
    return false;
  }
  UIView* view = GetPlatformRendererView(root_id);
  if (view.window == nil || (focused && !view.window.isKeyWindow)) {
    return false;
  }
  if (focused) {
    return [view becomeFirstResponder] && view.isFirstResponder;
  }
  return !view.isFirstResponder || ([view resignFirstResponder] && !view.isFirstResponder);
}

void NativePaintingCtxPlatformDarwinRef::NotifyInputRootsStateChanged(UIWindow* window) {
  if (!IsRawInputEnabled()) {
    return;
  }
  std::vector<int32_t> roots{kRootId};
  const auto& active_roots = GetEventTargetHelper()->GetActiveEventRootIds();
  roots.insert(roots.end(), active_roots.begin(), active_roots.end());
  for (int32_t root_id : roots) {
    UIView* view = GetPlatformRendererView(root_id);
    if (window != nil && view.window != window) {
      continue;
    }
    NotifyInputRootStateChanged(root_id, view.window != nil,
                                view.window.isKeyWindow && view.isFirstResponder);
  }
}

void NativePaintingCtxPlatformDarwinRef::ApplyListScrollState(int32_t sign, float scroll_x,
                                                              float scroll_y, float content_width,
                                                              float content_height, bool managed) {
  LynxUI* ui = [GetUIOwner() findUIBySign:sign];
  if (LynxIsListContainerUI(ui) &&
      [ui respondsToSelector:@selector(applyComposeScrollState:contentSize:managed:)]) {
    [(id<LynxListContainerInternal>)ui
        applyComposeScrollState:CGPointMake(scroll_x, scroll_y)
                    contentSize:CGSizeMake(content_width, content_height)
                        managed:managed];
  }
}

UIView* NativePaintingCtxPlatformDarwinRef::GetPlatformRendererView(int32_t sign) {
  auto it = renderers_.find(sign);
  if (it == renderers_.end() || !it->second) {
    return nil;
  }
  return static_cast<PlatformRendererDarwin*>(it->second.get())->GetUIView();
}

bool NativePaintingCtxPlatformDarwinRef::DispatchLynxEvent(const PlatformLynxEvent& event) {
  LynxTemplateRender* render = template_render_;
  if (render == nil || render.isDestroyed) {
    return false;
  }

  LynxUI* component = nil;
  if (auto it = renderers_.find(event.target.RendererHostSign());
      it != renderers_.end() && it->second) {
    component = static_cast<PlatformRendererDarwin*>(it->second.get())->GetLynxEventReceiver();
  }
  if (component == nil && ![render hasLynxEventListener]) {
    return false;
  }

  NSString* name = [NSString stringWithUTF8String:event.name.c_str()];
  id data = convertLepusValueToNSObject(event.data);
  const int32_t target_sign = event.target.Sign();
  LynxEvent* platform_event;
  switch (event.type) {
    case PlatformLynxEvent::Type::kCustom: {
      platform_event = [[LynxCustomEvent alloc] initWithName:name
                                                  targetSign:target_sign
                                                      params:data];
      break;
    }
    case PlatformLynxEvent::Type::kMultiTouch: {
      NSMutableDictionary* touches = [NSMutableDictionary new];
      for (NSArray<NSNumber*>* point in (NSArray*)data) {
        touches[point[0]] = @[ point[5], point[6] ];
      }
      platform_event = [[LynxTouchEvent alloc] initWithName:name
                                                  targetTag:target_sign
                                                   touchMap:touches];
      break;
    }
    case PlatformLynxEvent::Type::kTouch: {
      NSArray<NSNumber*>* points = data;
      platform_event = [[LynxTouchEvent alloc] initWithName:name
                                                  targetTag:target_sign
                                                clientPoint:GetTouchPoint(points, 1)
                                                  pagePoint:GetTouchPoint(points, 3)
                                                  viewPoint:GetTouchPoint(points, 5)];
      break;
    }
  }

  const auto& snapshot = static_cast<const DarwinLynxEventTargetSnapshot&>(
      event.target.GetOrCreateLynxEventTargetSnapshot(CreateLynxEventTargetSnapshot));
  LynxFLREventTarget* target = snapshot.target;
  platform_event.eventTarget = target;
  LynxFLREventDetail* detail =
      [[LynxFLREventDetail alloc] initWithEvent:platform_event
                                         target:target
                                       lynxView:[GetUIOwner() rootUI].lynxView];
  detail.targetSnapshot = target;
  return [render dispatchLynxEvent:detail toTarget:component];
}

void NativePaintingCtxPlatformDarwinRef::SetNeedMarkPaintEndTiming(
    const tasm::PipelineID& pipeline_id) {
  LynxPerformanceController* performance_controller = perf_controller_;
  NSString* pipeline_id_string = [NSString stringWithUTF8String:pipeline_id.c_str()];
  dispatch_async(dispatch_get_main_queue(), ^{
    [performance_controller markTiming:kTimingPaintEnd pipelineID:pipeline_id_string];
  });
}

void NativePaintingCtxPlatformDarwinRef::UpdatePlatformRendererExtraBundle(
    int32_t sign, id platform_extra_bundle) {
  if (auto it = renderers_.find(sign); it != renderers_.end()) {
    auto* renderer = static_cast<PlatformRendererDarwin*>(it->second.get());
    renderer->UpdatePlatformExtraBundle(platform_extra_bundle);
  }
}

void NativePaintingCtxPlatformDarwinRef::InvokePlatformViewUIMethod(
    int32_t sign, const std::string& method, const lepus::Value& params,
    base::MoveOnlyClosure<void, int32_t, const pub::Value&> callback) {
  NSString* method_name = [[NSString alloc] initWithUTF8String:method.c_str()];
  id ns_params = convertLepusValueToNSObject(params);
  NSDictionary* params_dict =
      [ns_params isKindOfClass:[NSDictionary class]] ? (NSDictionary*)ns_params : nil;
  if (auto it = renderers_.find(sign); it != renderers_.end() && it->second) {
    auto* renderer = static_cast<PlatformRendererDarwin*>(it->second.get());
    UIView<LynxRendererHost>* view = renderer->GetUIView();
    if (view != nil && [view respondsToSelector:@selector(invokeUIMethod:params:callback:)]) {
      auto callback_holder =
          std::make_shared<base::MoveOnlyClosure<void, int32_t, const pub::Value&>>(
              std::move(callback));
      LynxUIMethodCallbackBlock block = ^(int code, id _Nullable data) {
        if (!callback_holder || !(*callback_holder)) {
          return;
        }
        auto callback = std::move(*callback_holder);
        callback(code, PubLepusValue(LynxConvertToLepusValue(data)));
      };
      BOOL handled = [view invokeUIMethod:method_name params:params_dict callback:block];
      if (handled) {
        return;
      }
      if (!callback_holder || !(*callback_holder)) {
        return;
      }
      callback = std::move(*callback_holder);
    }
  }

  LynxRendererContext* renderer_context = GetRendererContext();
  LynxImageManager* image_manager = [renderer_context imageManagerForSign:sign];
  if (image_manager != nil) {
    auto callback_holder =
        std::make_shared<base::MoveOnlyClosure<void, int32_t, const pub::Value&>>(
            std::move(callback));
    LynxUIMethodCallbackBlock block = ^(int code, id _Nullable data) {
      if (!callback_holder || !(*callback_holder)) {
        return;
      }
      auto image_callback = std::move(*callback_holder);
      image_callback(code, PubLepusValue(LynxConvertToLepusValue(data)));
    };
    BOOL handled = [image_manager invokeUIMethod:method_name params:params_dict callback:block];
    if (handled) {
      return;
    }
    if (!callback_holder || !(*callback_holder)) {
      return;
    }
    callback = std::move(*callback_holder);
  }

  auto* factory = static_cast<PlatformRendererDarwinFactory*>(view_factory_.get());
  if (factory == nullptr) {
    NativePaintingCtxPlatformRef::InvokePlatformViewUIMethod(sign, method, params,
                                                             std::move(callback));
    return;
  }
  auto* context = factory->GetContext();
  if (context == nullptr) {
    NativePaintingCtxPlatformRef::InvokePlatformViewUIMethod(sign, method, params,
                                                             std::move(callback));
    return;
  }
  LynxUIOwner* owner = context->GetUIOwner();
  if (owner == nil) {
    NativePaintingCtxPlatformRef::InvokePlatformViewUIMethod(sign, method, params,
                                                             std::move(callback));
    return;
  }
  auto callback_holder = std::make_shared<base::MoveOnlyClosure<void, int32_t, const pub::Value&>>(
      std::move(callback));
  LynxUIMethodCallbackBlock block = ^(int code, id _Nullable data) {
    if (!callback_holder || !(*callback_holder)) {
      return;
    }
    auto callback = std::move(*callback_holder);
    callback(code, PubLepusValue(LynxConvertToLepusValue(data)));
  };
  [owner invokeUIMethodForSelectorQuery:method_name params:params_dict callback:block toNode:sign];
}

void NativePaintingCtxPlatformDarwinRef::NotifyNodeReady(const std::vector<int32_t>& signs) {
  auto* factory = static_cast<PlatformRendererDarwinFactory*>(view_factory_.get());
  if (factory == nullptr) {
    return;
  }
  auto* context = factory->GetContext();
  if (context == nullptr) {
    return;
  }
  LynxUIOwner* owner = context->GetUIOwner();
  if (owner == nil) {
    return;
  }
  for (const auto sign : signs) {
    if ([owner findUIBySign:sign] == nil) {
      continue;
    }
    [owner onNodeReady:sign];
  }
}

}  // namespace tasm
}  // namespace lynx
