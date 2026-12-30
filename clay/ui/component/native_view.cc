// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/ui/component/native_view.h"

#include <cstdint>
#include <tuple>
#include <utility>

#include "base/include/fml/macros.h"
#include "base/trace/native/trace_event.h"
#include "clay/common/graphics/drawable_image.h"
#if OS_LINUX
#include "clay/common/graphics/shared_image_external_bitmap.h"
#endif
#include "clay/common/graphics/shared_image_external_texture.h"
#include "clay/gfx/shared_image/shared_image_sink.h"
#include "clay/ui/common/attribute_utils.h"
#include "clay/ui/component/base_view.h"
#include "clay/ui/component/page_view.h"
#include "clay/ui/lynx_module/lynx_ui_method_registrar.h"
#include "clay/ui/rendering/render_external_content.h"
#include "clay/ui/shadow/shadow_node.h"
#include "core/base/trace/trace_event_def.h"

namespace clay {

NativeView::NativeView(int id, std::string tag, PageView* page_view)
    : WithTypeInfo(id, std::move(tag),
                   std::make_unique<RenderExternalContent>(), page_view) {
  TRACE_EVENT("clay", CLAY_NATIVE_VIEW_CONSTRUCTOR, "id", id, "tag",
              GetName().c_str());
  if (page_view != nullptr && page_view->GetViewContext() != nullptr) {
    composition_preference_ =
        page_view->GetViewContext()->GetNativeViewCompositionPreference(
            GetName());
  }
  Puppet<Owner::kUI, NativeViewService> native_view_service =
      page_view->GetServiceManager()->GetService<NativeViewService>();
  native_view_plugin_ = native_view_service.CreateObjectInActorThread(
      [id, self_ptr = this](auto& service) {
        return service.CreateNativeViewPlugin(id, self_ptr);
      });
  native_view_plugin_.Act(
      [tag = GetName()](auto& plugin)
          -> std::tuple<fml::RefPtr<SharedImageSink>, bool, bool, bool> {
        if (!plugin.OnCreate(tag)) {
          return std::make_tuple(nullptr, false, false, false);
        }
        return std::make_tuple(plugin.GetSharedImageSink(),
                               plugin.SupportHybridComposition(),
                               plugin.SupportScrolling(), true);
      },
      [weak_self = fml::WeakPtr<NativeView>(GetWeakPtr())](
          std::tuple<fml::RefPtr<SharedImageSink>, bool, bool, bool> ret) {
        if (weak_self) {
          auto& [image_sink, support_hybrid_composition, support_scrolling,
                 available] = ret;
          auto content =
              static_cast<RenderExternalContent*>(weak_self->render_object());
          if (image_sink) {
            weak_self->BindExternalTexture(image_sink);
          } else if (support_hybrid_composition) {
            content->SetViewId(weak_self->id());
          }
          weak_self->is_scroll_enabled_ = support_scrolling;
          weak_self->is_available_ = available;
#if OS_HARMONY
          weak_self->platform_gesture_recognizer_ =
              std::make_unique<PlatformViewGestureRecognizer>(
                  weak_self->page_view()->gesture_manager()->arena_manager());
#endif
        }
      });
  SetFocusable(true);
}

void NativeView::BindExternalTexture(fml::RefPtr<SharedImageSink> image_sink) {
  if (!image_sink || tex_id_.has_value()) {
    return;
  }
  std::shared_ptr<SharedDrawableImage> drawable_image;
#if OS_LINUX
  if (page_view()->UseTextureBackend()) {
    drawable_image = std::make_shared<SharedImageExternalTexture>(image_sink);
  } else {
    drawable_image = std::make_shared<SharedImageExternalBitmap>(image_sink);
  }
#else
  drawable_image = std::make_shared<SharedImageExternalTexture>(image_sink);
#endif
  page_view()->RegisterDrawableImage(drawable_image);
  tex_id_ = drawable_image->Id();
  auto content = static_cast<RenderExternalContent*>(render_object());
  content->SetDrawableImageId(*tex_id_);
  content->SetFitMode(DrawableImage::FitMode::kClipToBounds);
  content->SetRenderMode(RenderExternalContent::RenderMode::kExternalTexture);
  // Ensure a UI commit creates the DrawableImageLayer even if the first texture
  // frame arrived before the current layer tree contained this drawable image.
  MarkDirty();
}

bool NativeView::ShouldIgnoreForTouchHitTest(int platform_try_hit_id) const {
  return ignore_for_touch_hit_test_ && platform_try_hit_id != id();
}

bool NativeView::HitTest(const PointerEvent& event, HitTestResult& result) {
  if (exclude_from_hit_testing_ || (IsTouchLikePointerDevice(event.device) &&
                                    ShouldIgnoreForTouchHitTest())) {
    return false;
  }
  return BaseView::HitTest(event, result);
}

BaseView* NativeView::GetTopViewToAcceptEvent(const FloatPoint& position,
                                              FloatPoint* relative_position,
                                              int platform_try_hit_id) {
  if (exclude_from_hit_testing_ ||
      ShouldIgnoreForTouchHitTest(platform_try_hit_id)) {
    return nullptr;
  }
  return BaseView::GetTopViewToAcceptEvent(position, relative_position,
                                           platform_try_hit_id);
}

void NativeView::FocusHasChanged(bool focused, bool is_leaf) {
  if (!focused && is_leaf && is_editing_) {
    ResignFirstResponder();
  }
  native_view_plugin_.Act([focused, is_leaf](auto& plugin) {
    plugin.OnFocusChanged(focused, is_leaf);
  });
  BaseView::FocusHasChanged(focused, is_leaf);
}

void NativeView::Invalidate() {
  BaseView::Invalidate();
  native_view_plugin_.Act([](auto& plugin) { plugin.Invalidate(); });
}

void NativeView::SendMotionEvent(const PointerEvent& point_event,
                                 const FloatPoint& transformed_postion) {
  native_view_plugin_.Act(
      [point_event,
       transformed_postion = page_view()->ConvertTo<kPixelTypePlatform>(
           transformed_postion)](auto& plugin) {
        return plugin.OnTouchEvent(point_event, transformed_postion);
      });
}

// This function is easily confused with the destructor.
// Although 'Destroy' will be called first then the destructor  second
// currently. Maybe we can reactor this and make the destruction process more
// unified.
void NativeView::OnDestroy() {
#if OS_HARMONY
  if (platform_gesture_recognizer_) {
    platform_gesture_recognizer_->CancelAll();
  }
#endif
#if OS_IOS
  CancelPendingPlatformFocus();
#endif
  UpdateTouchDispatchState(true, /* action= */ 3);
  native_view_plugin_.Act([](auto& plugin) { return plugin.OnDestroy(); });
  if (tex_id_.has_value()) {
    page_view_->UnregisterDrawableImage(*tex_id_);
  }
}

void NativeView::UpdateTouchDispatchState(bool handled, int action) {
  constexpr int kActionDown = 0;
  constexpr int kActionUp = 1;
  constexpr int kActionCancel = 3;
  constexpr int kActionPointerDown = 5;
  constexpr int kActionPointerUp = 6;

  switch (action) {
    case kActionDown:
    case kActionPointerDown:
      ignore_for_touch_hit_test_ = !handled;
      break;
    case kActionUp:
    case kActionPointerUp:
    case kActionCancel:
      ignore_for_touch_hit_test_ = false;
      break;
    default:
      break;
  }
}

void NativeView::SetPaddings(float padding_left, float padding_top,
                             float padding_right, float padding_bottom) {
  // we set padding to platform view to avoid hit zone too small when we add
  // paddings. platform unit , we just pass it to platform
  native_view_plugin_.Act(
      [padding_left, padding_top, padding_right, padding_bottom](auto& plugin) {
        plugin.UpdatePaddings(padding_left, padding_top, padding_right,
                              padding_bottom);
      });
}

void NativeView::DidUpdateAttributes() {
  // TODO(liuguoliang): Should strip render properties like border, padding to
  // prevent Lynx renders border again.
  BaseView::DidUpdateAttributes();
  // Apply all attributes which in the cache once.
  clay::Value::Array events;
  if (events_) {
    for (const auto& event : *events_) {
      events.emplace_back(event);
    }
  }
  native_view_plugin_.Act(
      [staging_attrs = std::move(staging_attrs_), events = std::move(events),
       weak_self = fml::WeakPtr<NativeView>(GetWeakPtr())](auto& plugin) {
        plugin.UpdatePlatformAttributes(staging_attrs, events);

        // Try to create SharedImageSink if necessary.
        if (weak_self && !weak_self->tex_id_.has_value()) {
          fml::RefPtr<SharedImageSink> image_sink = plugin.GetSharedImageSink();
          if (image_sink) {
            weak_self->BindExternalTexture(image_sink);
          }
        }
      });
}

void NativeView::HandleEvent(const PointerEvent& event) {
#if OS_HARMONY
  if (event.type == PointerEvent::EventType::kDownEvent &&
      event.device == PointerEvent::DeviceType::kTouch &&
      platform_gesture_recognizer_) {
    platform_gesture_recognizer_->AddPointer(event);
  }
#endif
  if (!IsScrollEnabled()) {
    return;
  }
  BaseView::HandleEvent(event);
  if (event.type == PointerEvent::EventType::kSignalEvent) {
    page_view()->gesture_manager()->RegisterSignalRoute(
        [weak = this->GetWeakPtr()](const PointerEvent& event) {
          // eat signal event
        });
  }
}

#if OS_HARMONY
bool NativeView::HasPendingPlatformGesture(int pointer_id) const {
  return platform_gesture_recognizer_ &&
         platform_gesture_recognizer_->HasPendingPointer(pointer_id);
}

bool NativeView::UpdatePlatformGestureDecision(int pointer_id,
                                               GestureDisposition disposition) {
  return platform_gesture_recognizer_ &&
         platform_gesture_recognizer_->UpdateDecision(pointer_id, disposition);
}

#endif

void NativeView::InvokePlatformMethod(const std::string& method_name,
                                      clay::Value::Map args,
                                      const LynxUIMethodCallback& callback) {
  native_view_plugin_.Act(
      [method_name, args = std::move(args), callback](auto& plugin) {
        plugin.InvokePlatformMethod(method_name, args, callback);
      });
}

void NativeView::SetAttribute(const char* attr, const clay::Value& value) {
#if OS_IOS
  if (ShouldDeferFocusAttribute(attr)) {
    if (attribute_utils::GetBool(value)) {
      DeferPlatformFocus();
      return;
    }
    CancelPendingPlatformFocus();
  }
#endif
  if (!HandleCommonAttribute(attr, value)) {
    staging_attrs_.emplace(attr, CloneClayValue(value));
  } else if (GetKeywordID(attr) == KeywordID::kName) {
    staging_attrs_.emplace(attr, CloneClayValue(value));
  }
}

void NativeView::ApplyUpdateChanged() {
  if (attach_to_tree()) {
    FloatRect bounds = ContentBoundsInViewport();
    float ratio = page_view()->DevicePixelRatio();
    // Need to update the size & position of platform view.
    // It's necessary for some cases of platform view, we should apply the
    // right layout information. For example, the platform input may show the
    // overlay depends on the layout information.
    if (bounds == bounds_ && ratio == device_pixel_ratio_) {
      return;
    }
    bounds_ = bounds;
    device_pixel_ratio_ = ratio;
    native_view_plugin_.Act(
        [bounds =
             page_view()->ConvertTo<kPixelTypePlatform>(bounds)](auto& plugin) {
          plugin.LayoutChanged(bounds.x(), bounds.y(), bounds.width(),
                               bounds.height());
        });
  }
}

void NativeView::OnPainting() {
  // We have no idea to know whether the content bounds has changed or not.
  // Refer to Android SurfaceView, it use the ViewTreeObserver.onPreDraw to
  // update surface.
  // We check it before global Painting event.
  ApplyUpdateChanged();
}

void NativeView::OnAttachToTree() {
  BaseView::OnAttachToTree();

  native_view_plugin_.Act([](auto& plugin) { return plugin.OnAttach(); });

  page_view_->GetViewTreeObserver()->AddOnPaintingListener(this);
}

void NativeView::OnDetachFromTree() {
#if OS_HARMONY
  if (platform_gesture_recognizer_) {
    platform_gesture_recognizer_->CancelAll();
  }
#endif
  BaseView::OnDetachFromTree();
#if OS_IOS
  CancelPendingPlatformFocus();
  has_layout_finished_ = false;
#endif
  native_view_plugin_.Act([](auto& plugin) { return plugin.OnDetach(); });
  page_view_->GetViewTreeObserver()->RemoveOnPaintingListener(this);
}

void NativeView::OnLayoutFinish() {
  ApplyUpdateChanged();
  native_view_plugin_.Act([](auto& plugin) { plugin.OnLayoutFinish(); });
#if OS_IOS
  has_layout_finished_ = true;
  if (pending_platform_focus_) {
    SchedulePendingPlatformFocus();
  }
#endif
}

void NativeView::OnNodeReady() {
  // Re-run the layout sync in case node-ready is triggered without a preceding
  // layout-finish flush for this native view.
  ApplyUpdateChanged();
  native_view_plugin_.Act([](auto& plugin) { plugin.OnNodeReady(); });
}

#if OS_IOS
bool NativeView::ShouldDeferFocusAttribute(const char* attr) const {
  // On iOS, x-input focus calls into UIKit to make a UITextField first
  // responder. Keyboard startup can be expensive and may contend with Clay
  // layout transitions when the platform view itself is moving. Keep this
  // deferral scoped to x-input so other native views keep their immediate
  // attribute semantics.
  return attr != nullptr && GetKeywordID(attr) == KeywordID::kFocus &&
         GetName() == "x-input";
}

void NativeView::CancelPendingPlatformFocus() {
  pending_platform_focus_ = false;
  platform_focus_scheduled_ = false;
}

void NativeView::DeferPlatformFocus() {
  pending_platform_focus_ = true;
  platform_focus_scheduled_ = false;
  if (has_layout_finished_) {
    SchedulePendingPlatformFocus();
    return;
  }
  // Wait for the native view's first layout finish. That keeps focus from
  // racing ahead of layout transitions created by the same update.
}

void NativeView::SchedulePendingPlatformFocus() {
  if (!has_layout_finished_ || platform_focus_scheduled_) {
    return;
  }
  platform_focus_scheduled_ = true;
  RunAfterBoundsTransitionEnd(
      [weak_self = fml::WeakPtr<NativeView>(GetWeakPtr())]() {
        if (!weak_self) {
          return;
        }
        weak_self->FlushPlatformFocus();
      });
}

void NativeView::FlushPlatformFocus() {
  if (!pending_platform_focus_) {
    return;
  }
  pending_platform_focus_ = false;
  platform_focus_scheduled_ = false;
  // Replay the x-input `focus` prop through the original platform-attribute
  // path.
  native_view_plugin_.Act([](auto& plugin) {
    clay::Value::Map attrs;
    attrs.emplace("focus", clay::Value(true));
    plugin.UpdatePlatformAttributes(attrs, clay::Value::Array{});
  });
}
#endif

MeasureResult NativeView::Measure(const MeasureConstraint& constraint) {
  MeasureConstraint platform_constraint = constraint;
  if (constraint.width.has_value()) {
    platform_constraint.width =
        page_view()->ConvertTo<kPixelTypePlatform>(*constraint.width);
  }
  if (constraint.height.has_value()) {
    platform_constraint.height =
        page_view()->ConvertTo<kPixelTypePlatform>(*constraint.height);
  }
  auto result = native_view_plugin_
                    .ActWithPromise([platform_constraint](auto& plugin) {
                      return plugin.Measure(platform_constraint);
                    })
                    .get()
                    .value_or(MeasureResult{});
  result.width = page_view()->ConvertFrom<kPixelTypePlatform>(result.width);
  result.height = page_view()->ConvertFrom<kPixelTypePlatform>(result.height);
  result.baseline =
      page_view()->ConvertFrom<kPixelTypePlatform>(result.baseline);
  return result;
}

void NativeView::MarkLayoutDirty() {
  auto shadow_node = page_view()->GetShadowNodeById(id());
  if (shadow_node) {
    shadow_node->MarkDirty();
  } else {
    FML_DCHECK(false) << "NativeViewShadowNode not found: " << id();
  }
}

void NativeView::RequestSubtreeRasterSnapshot(float scale,
                                              RasterSnapshotCallback callback) {
  if (!callback) {
    return;
  }
  if (scale <= 0.f || scale > 1.f || !page_view() || Width() <= 0.f ||
      Height() <= 0.f) {
    callback(nullptr, 0, 0, false);
    return;
  }

  auto* render_object = this->render_object();
  const bool snapshot_only =
      render_object && !render_object->ShouldBuildIntoLayerTree();
  if (!render_object || render_object->NeedsPaint() ||
      render_object->NeedsEffect() || !render_object->IsRepaintBoundary() ||
      !render_object->GetLayer()) {
    callback(nullptr, 0, 0, snapshot_only);
    return;
  }

  page_view()->MakeRasterSnapshot(
      this, /*compress_jpeg=*/false, scale,
      [callback = std::move(callback), snapshot_only](
          GrDataPtr data, int32_t width, int32_t height) mutable {
        callback(std::move(data), width, height, snapshot_only);
      });
}

void NativeView::MarkAsEditing() {
  if (!is_editing_) {
    is_editing_ = true;
  }
  RequestFocus();
}

void NativeView::OnInsert(int parent_id, int index) {
  native_view_plugin_.Act(
      [parent_id, index](auto& plugin) { plugin.OnInsert(parent_id, index); });
}

void NativeView::ResignFirstResponder() {
  if (!is_editing_) {
    return;
  }
  is_editing_ = false;
  native_view_plugin_.Act([](auto& plugin) { plugin.ResignFirstResponder(); });
}

}  // namespace clay
