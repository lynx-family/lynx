// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_UI_BASE_H_
#define PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_UI_BASE_H_

#include <arkui/native_gesture.h>
#include <arkui/native_node.h>
#include <arkui/native_type.h>
#include <native_drawing/drawing_types.h>

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/fml/memory/ref_ptr.h"
#include "base/include/fml/memory/weak_ptr.h"
#include "base/include/value/base_value.h"
#include "core/base/harmony/harmony_function_loader.h"
#include "core/base/lynx_export.h"
#include "core/public/prop_bundle.h"
#include "core/renderer/ui_wrapper/common/harmony/platform_extra_bundle_harmony.h"
#include "core/renderer/ui_wrapper/painting/harmony/path_harmony_node.h"
#include "gfx/public/path.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/animation/keyframe_animator.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/animation/keyframe_manager.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/custom_event.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/event/event_target.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/gesture/gesture_arena_member.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/gesture/gesture_handler_delegate.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/background/background_drawable.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/lynx_image_config.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/base/native_node_content.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/ui_exposure.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/basic_shape.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/border_radius.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/lynx_offset_calculator.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/ui/utils/transform.h"

namespace lynx {
namespace tasm {
class DisplayList;
class PlatformRenderer;
class PropBundleHarmony;

namespace harmony {
class LynxContext;
class GestureArenaManager;
class LynxRenderer;
class LynxRendererContext;
class UIStickyScroller;

static constexpr const char* const kFluencyScrollEvent = "scroll";

struct OverflowValue {
  bool overflow_x;
  bool overflow_y;
};

struct StickyRange {
  bool valid{false};
  float start{0.f};
  float end{0.f};
};

struct StickyInfo {
  float left{0.f};
  float top{0.f};
  float right{0.f};
  float bottom{0.f};
  // Sticky translate already applied to NODE_TRANSLATE.
  float translate_x{0.f};
  float translate_y{0.f};
  float parent_width{0.f};
  float parent_height{0.f};
  float relative_left{0.f};
  float relative_top{0.f};
  float parent_relative_left{0.f};
  float parent_relative_top{0.f};
  // Sticky translate calculated from the current scroll/layout state.
  float new_translate_x{0.f};
  float new_translate_y{0.f};
};

class LYNX_EXPORT UIBase : public std::enable_shared_from_this<UIBase>,
                           public EventTarget,
                           public GestureArenaMember,
                           public GestureHandlerDelegate {
 public:
  UIBase(LynxContext* context, ArkUI_NodeType type, int sign,
         const std::string& tag, bool has_customized_layout = false);
  UIBase(LynxContext* context, ArkUI_NodeType type, int sign,
         const std::string& tag, bool has_customized_layout,
         bool observe_invalidation);
  void InitNode(ArkUI_NodeHandle node);
  ~UIBase() override;
  static bool CanDrawBehind();
  ArkUI_NodeHandle Node() const { return node_; }
  ArkUI_NodeHandle DrawNode() const { return draw_node_ ? draw_node_ : node_; }
  virtual void AttachToNodeContent(NativeNodeContent* content);
  void DetachFromNodeContent();
  const std::string& Tag() const { return tag_; }
  int Sign() const override { return sign_; }
  virtual int64_t GetMemoryUsageBytes() const;
  const std::string& IdSelector() const { return id_selector_; }
  const std::string& TestTag() const { return test_tag_; }
  const std::string& AccessibilityLabel() const {
    return GetAccessibilityLabel();
  }
  bool IsComponent() const { return is_component_; }
  virtual void UpdateLayout(float left, float top, float width, float height,
                            const float* paddings, const float* margins,
                            const float* sticky, float max_height,
                            uint32_t node_index);
  virtual void OnLayoutUpdated() {}
  virtual void SetParent(UIBase* parent);
  UIBase* Parent() const { return parent_; };
  virtual void AddChild(UIBase* child, int index);
  virtual void RemoveChild(UIBase* child);
  virtual void UpdateExtraData(
      const fml::RefPtr<fml::RefCountedThreadSafeStorage>& extra_data) {}
  virtual void OnMeasure(ArkUI_LayoutConstraint* layout_constraint) {}
  virtual void OnLayout() {}
  virtual void FinishLayoutOperation() {}
  virtual void OnDraw(OH_Drawing_Canvas* canvas, ArkUI_NodeHandle node);
  virtual void OnDrawBehind(OH_Drawing_Canvas* canvas, ArkUI_NodeHandle node);
  virtual void OnOverlayDraw(OH_Drawing_Canvas* canvas, ArkUI_NodeHandle node);
  void AttachFragmentLayerRenderer(std::shared_ptr<LynxRendererContext> context,
                                   int32_t sign);
  void DetachFragmentLayerRenderer();
  void SetPlatformRenderer(const fml::WeakPtr<PlatformRenderer>& renderer) {
    platform_renderer_ = renderer;
  }
  PlatformRenderer* GetPlatformRenderer() const {
    return renderer_ ? platform_renderer_.get() : nullptr;
  }
  void UpdateFragmentLayerDisplayList(const DisplayList* display_list);
  void SetFragmentLayerClipBounds(bool need_clip, bool overflow_x,
                                  bool overflow_y);
  void UpdateFragmentLayerSubtreeProperties(const DisplayList& display_list);
  void OnAttachedToFragmentLayerTree();
  void UpdateFragmentLayerOffset(float left, float top);
  void ApplyFragmentLayerOwnerClip();
  virtual void UpdateProps(PropBundleHarmony* props);
  virtual void OnNodeEvent(ArkUI_NodeEvent* event);
  virtual void OnNodeReady();
  virtual void OnNodeReload() {}
  virtual bool NotifyParent() { return false; }

  virtual void OnDestroy() {}
  void DestroyForegroundFilter();
  virtual LynxContext* GetContext() { return context_; };
  virtual void OnLayoutFinish(UIBase* base, int64_t operation_id) {}
  virtual void UpdateSticky(const float* sticky);
  virtual void OnListCellAppear(const std::string& item_key, UIBase* ui_list);
  virtual void OnListCellDisAppear(const std::string& item_key, UIBase* ui_list,
                                   bool is_exist);
  virtual void OnListCellPrepareForReuse(const std::string& item_key,
                                         UIBase* ui_list);
  virtual void WillRemoveFromUIParent();
  virtual void OnEnterForeground() {}
  virtual void OnEnterBackground() {}
  virtual bool NeedWindowStateChangeEvent() const { return false; }
  virtual void OnNodeRemoved();
  bool CheckStickyOnParentScroll(float scroll_left, float scroll_top);
  void RemoveFromParent();
  void RequestLayout();
  void Invalidate();
  PlatformLength ToVPFromUnitValue(const std::string& value);
  virtual void SetEvents(const std::vector<lepus::Value>& events);
  void SendPositionChangeEvent();
  virtual void InvokeMethod(
      const std::string& method, const lepus::Value& args,
      base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback);
  UIBase* FindViewById(const std::string& id, bool by_ref_id,
                       bool traverse_children = true);
  void SetIsComponent(bool value) { is_component_ = value; }
  std::vector<UIBase*> Children() const { return children_; }
  const std::vector<UIBase*>& ChildrenRef() const { return children_; }
  void SetVisibility(bool visible);
  std::weak_ptr<EventTarget> WeakTarget() override { return weak_from_this(); }

  // for gesture handler
  void SetGestureDetectorState(int gesture_id, int state) override;
  void ConsumeGesture(int gesture_id, const lepus::Value& params) override;
  bool CanConsumeGesture(float deltaX, float deltaY) override { return false; };
  std::vector<float> GestureScrollBy(float delta_x, float delta_y) override;
  std::vector<float> ScrollBy(float delta_x, float delta_y) override;
  int GestureArenaMemberId() override { return gesture_arena_member_id_; };
  bool IsAtBorder(bool isStart) override { return false; };
  const GestureMap& GetGestureDetectorMap() override {
    return gesture_detectors_;
  };
  const GestureHandlerMap& GetGestureHandlers() override;
  bool IsEnableNewGesture() { return gesture_arena_member_id_ > 0; }
  virtual void SetGestureDetectors(const GestureMap& gestureDetectors);
  bool ShouldConsumeGesture() const { return consume_gesture_; }
  std::shared_ptr<GestureArenaManager> GetGestureArenaManager();

  virtual bool IsVerticalScrollView() { return false; };
  EventTarget* HitTest(float point[2]) override;
  EventTarget* HitTestExcluding(float point[2],
                                const std::vector<UIBase*>& excluded_roots);
  bool ShouldHitTest() override;
  bool ContainsPoint(float point[2]) override;
  bool IsOnResponseChain() override { return is_on_response_chain_; };
  virtual void GetOriginRect(float origin_rect[4]);
  void GetTargetPoint(float target_point[2], float point[2], float scroll[2],
                      float target_origin_rect[4], Transform* target_transform);
  Transform* GetTransform() { return transform_.get(); }
  float TranslateZ() const;
  virtual float ViewLeft() const;
  virtual float ViewTop() const;
  float GetBorderLeftWidth() const {
    return background_drawable_ ? background_drawable_->GetBorderLeftWidth()
                                : 0.f;
  }
  float GetBorderRightWidth() const {
    return background_drawable_ ? background_drawable_->GetBorderRightWidth()
                                : 0.f;
  }
  float GetBorderTopWidth() const {
    return background_drawable_ ? background_drawable_->GetBorderTopWidth()
                                : 0.f;
  }
  float GetBorderBottomWidth() const {
    return background_drawable_ ? background_drawable_->GetBorderBottomWidth()
                                : 0.f;
  }
  uint32_t GetBorderLeftColor() const {
    return background_drawable_ ? background_drawable_->GetBorderLeftColor()
                                : 0;
  }
  uint32_t GetBorderRightColor() const {
    return background_drawable_ ? background_drawable_->GetBorderRightColor()
                                : 0;
  }
  uint32_t GetBorderTopColor() const {
    return background_drawable_ ? background_drawable_->GetBorderTopColor() : 0;
  }
  uint32_t GetBorderBottomColor() const {
    return background_drawable_ ? background_drawable_->GetBorderBottomColor()
                                : 0;
  }
  bool HasCustomizedLayout() const { return has_customized_layout_; }
  virtual bool HasJSObject() { return false; }
  NativeNodeContent* NodeContent() const { return node_content_.get(); }
  const OverflowValue& Overflow() { return overflow_; }
  float ScrollX() override { return 0; }
  int8_t GetScrollContainerDirection() override {
    return GestureConstants::DIRECTION_UNDETERMINED;
  }
  float ScrollY() override { return 0; }
  bool IsInterceptGesture() override;
  virtual float OffsetXForCalcPosition();
  virtual float OffsetYForCalcPosition();
  void CalculateStickyTranslateWithOffset(float offset, bool is_vertical,
                                          float scroller_size,
                                          float max_offset);
  void ApplyStickyTranslate();
  void ResetStickyTranslate();
  virtual bool IsVisible();
  virtual bool IsScrollable();
  virtual bool IsList() const { return false; }
  virtual bool IsOverlayContent() const { return is_overlay_content_; }
  void SetIsOverlayContent(bool is_overlay_content) {
    is_overlay_content_ = is_overlay_content;
  }
  void SetOverlayContentActive(bool active) {
    overlay_content_active_ = active;
  }
  void GestureRecognized();
  const std::string& ExposureID() { return exposure_id_; }
  const std::string& ExposureScene() { return exposure_scene_; }
  float ExposureScreenMarginLeft() { return exposure_screen_margin_left_; }
  float ExposureScreenMarginRight() { return exposure_screen_margin_right_; }
  float ExposureScreenMarginTop() { return exposure_screen_margin_top_; }
  float ExposureScreenMarginBottom() { return exposure_screen_margin_bottom_; }
  float ExposureUIMarginLeft() { return exposure_ui_margin_left_; }
  float ExposureUIMarginRight() { return exposure_ui_margin_right_; }
  float ExposureUIMarginTop() { return exposure_ui_margin_top_; }
  float ExposureUIMarginBottom() { return exposure_ui_margin_bottom_; }
  float ExposureArea() { return exposure_area_; }
  LynxEventPropStatus EnableExposureUIClip() {
    return enable_exposure_ui_clip_;
  }
  const lepus::Value& Dataset() { return dataset_; }
  bool HasAppearEvent() { return has_appear_event_; }
  bool HasDisappearEvent() { return has_disappear_event_; }
  std::string ExposureUIKey(const std::string& unique_id,
                            bool is_add = true) const;
  void GetExposureUIRect(float rect[4]);
  void GetExposureWindowRect(float rect[4]);
  bool IsVisibleForExposure(
      std::unordered_map<int, UIExposure::CommonAncestorUIRect>&
          common_ancestor_ui_rect_map,
      float offset_screen[2]);
  EventTarget* ParentTarget() override;
  void GetPointInTarget(float res[2], EventTarget* parent_target,
                        float point[2]) override;
  LynxPointerEventsValue PointerEvents() override;
  bool NativeInteractionEnabled() override;
  bool BlockNativeEvent(float point[2]) override;
  bool EventThrough(float point[2]) override;
  bool IgnoreFocus() override;
  ConsumeSlideDirection ConsumeSlideEvent() override;
  bool TouchPseudoPropagation() override;
  void OnPseudoStatusChanged(PseudoStatus pre_status,
                             PseudoStatus current_status) override;
  PseudoStatus GetPseudoStatus() override;
  bool HasUI() override { return true; };
  std::weak_ptr<EventTarget> ParentLynxPageUI() override;
  void SetParentLynxPageUI(std::weak_ptr<EventTarget> parent) override;
  EventTarget::LynxPageUIMap* ChildrenLynxPageUI() override;
  void SetChildrenLynxPageUI(EventTarget::LynxPageUIMap children) override;
  std::weak_ptr<EventTarget> RootLynxPageUI() override;
  void SetEventID(int64_t event_id) override;
  void StartEventCapture(int64_t event_id) override;
  void OnEventCapture(bool is_catch, int64_t event_id) override;
  void StartEventBubble(int64_t event_id) override;
  void OnEventBubble(bool is_catch, int64_t event_id) override;
  void StartEventFire(bool is_stop, int64_t event_id) override;
  void OnEventFire(bool is_stop, int64_t event_id) override;
  std::vector<std::string> EventSet() override { return events_; };
  bool HasResponseChainEvent(const std::string& event_name) const;
  void OnResponseChain() override { is_on_response_chain_ = true; };
  void OffResponseChain() override { is_on_response_chain_ = false; };
  starlight::ImageRenderingType RenderingType();
  bool SkipRedirection() const { return skip_redirection_; }

  ArkUI_NodeHandle RootNode() override {
    return is_overlay_content_ ? node_ : nullptr;
  };

  float left_{0};
  float top_{0};
  float width_{0};
  float height_{0};
  float padding_left_{0};
  float padding_top_{0};
  float padding_right_{0};
  float padding_bottom_{0};
  float margin_left_{0};
  float margin_top_{0};
  float margin_right_{0};
  float margin_bottom_{0};
  std::optional<StickyInfo> sticky_info_{std::nullopt};
  float opacity_{1.f};
  bool overlap_{true};
  void GetTransformValue(float left, float right, float top, float bottom,
                         std::vector<float>& point);
  void GetLocationOnScreen(std::pair<float, float>& point);
  virtual bool IsRoot() { return false; };
  void GetBoundingClientRect(float* res, bool to_screen = false);
  void GetBoundingClientRect(const lepus::Value& args, float result[4]);
  void ResetAccessibilityAttrs();
  virtual void OnKeyboardWillShow(float height) {}
  virtual void OnKeyboardWillHide() {}
  bool NeedClip() const {
    return !overflow_.overflow_x && !overflow_.overflow_y;
  }
  virtual bool HasContent() { return false; }
  void OnResourceLoadCallback(const lepus::Value& value);
  void SetAnimation(const lepus::Value& value);
  const lepus::Value& GetKeyframes(const std::string& name);
  float GetArkUIProperty(AnimationProperty type) const;
  void SetAnimationProperty(AnimationProperty type, float value);
  void SendAnimationEvent(const char* event, const std::string& name);

  // UIOwner dispatches UI operations at the end of UpdateNodeReadyPatching.
  virtual void OnDescendantInvalidated() {}
  bool IsInvalidationObserver() const { return observe_invalidation_; }
  int GetInvalidationObserverSign() const {
    return invalidation_observer_sign_;
  }
  void SetInvalidationObserverSign(int observer_sign) {
    invalidation_observer_sign_ = observer_sign;
  }
  // Report an asynchronous image change without flushing pending UI operations.
  void NotifyInvalidationObserver();

 protected:
  static int64_t EstimateRasterMemoryUsageBytes(float width, float height);
  static int64_t AddMemoryUsageBytes(int64_t current_size, int64_t extra_size);
  int64_t GetBackgroundImageMemoryUsageBytes() const;

  EventTarget* HitTestInternal(float point[2],
                               const std::vector<UIBase*>* excluded_roots);

  static void EventReceiver(ArkUI_NodeEvent* event);
  static void CustomEventReceiver(ArkUI_NodeCustomEvent* event);
  virtual void OnPropUpdate(const std::string& name, const lepus::Value& value);
  virtual void InsertNode(UIBase* child, int index);
  virtual void RemoveNode(UIBase* child);
  virtual bool DefaultOverflowValue() { return false; }
  virtual void FrameDidChanged();
  virtual void ScrollIntoView(bool smooth, const UIBase* target,
                              const std::string& block,
                              const std::string& inline_value) {}
  virtual UIStickyScroller* AsUIStickyScroller() { return nullptr; }
  virtual void SetImageRendering(const lepus::Value& value);
  void SendLayoutChangeEvent();
  void SendPositionEvent(const char* event_name, bool require_window_position);
  bool NeedDrawNode();
  bool NeedDraw(ArkUI_NodeHandle node);
  void SetAccessibilityLabelDirtyFlag();
  virtual const std::string& GetAccessibilityLabel() const {
    return accessibility_label_;
  }
  void Destroy();

  ArkUI_NodeHandle node_{nullptr};
  UIBase* parent_{nullptr};
  std::vector<UIBase*> children_;
  LynxContext* context_;
  OverflowValue overflow_ = {false, false};
  std::unique_ptr<NativeNodeContent> node_content_{nullptr};
  LynxPointerEventsValue pointer_events_{LynxPointerEventsValue::kUnset};
  bool block_native_event_{false};
  ConsumeSlideDirection consume_slide_event_{ConsumeSlideDirection::kNone};
  LynxEventPropStatus ignore_focus_{LynxEventPropStatus::kUndefined};
  LynxEventPropStatus event_through_{LynxEventPropStatus::kUndefined};
  std::vector<std::vector<PlatformLength>> event_through_active_regions_;
  std::vector<std::vector<PlatformLength>> block_native_event_areas_;
  /** Used to control whether the viewport clipping of this node is considered
   * during exposure detection.  */
  LynxEventPropStatus enable_exposure_ui_clip_{LynxEventPropStatus::kUndefined};

  std::unique_ptr<BackgroundDrawable> background_drawable_{nullptr};
  std::unique_ptr<BackgroundDrawable> mask_drawable_{nullptr};
  std::shared_ptr<const DisplayList> fragment_mask_;
  bool fragment_has_mask_{false};
  bool mask_overlay_registered_{false};
  std::unique_ptr<LynxRenderer> renderer_;
  fml::WeakPtr<PlatformRenderer> platform_renderer_;
  fml::RefPtr<const gfx::Path> fragment_owner_path_;
  gfx::PathFillRule fragment_owner_fill_{gfx::PathFillRule::kNonzero};
  float fragment_owner_x_{0}, fragment_owner_y_{0};
  ArkUI_NodeHandle fragment_owner_clip_node_{nullptr};
  using FragmentOwnerClipRequest =
      std::pair<std::shared_ptr<const HarmonyNodePathDescriptor>,
                std::array<float, 4>>;
  std::optional<FragmentOwnerClipRequest> fragment_owner_request_;
  std::optional<bool> fragment_clip_bounds_;
  // Clip native descendants separately from the host background and border.
  std::string fragment_content_clip_path_;
  // Applied directional clip in physical pixels.
  std::optional<std::array<float, 4>> fragment_clip_rect_;
  std::vector<std::string> events_;
  std::vector<std::string> response_chain_events_;
  ArkUI_NodeType node_type_;
  starlight::ImageRenderingType rendering_type_{
      starlight::ImageRenderingType::kAuto};
  int gesture_arena_member_id_{0};
  bool consume_gesture_{true};
  bool block_list_event_{false};
  bool skip_redirection_{false};
  LynxInterceptGestureStatus gesture_status_{
      LynxInterceptGestureStatus::LynxInterceptGestureStateUnset};
  enum class LynxAccessibilityMode {
    kAuto,
    kEnable,
    kDisable,
    kDisableForDescendants
  };
  void InitAccessibilityAttrs(LynxAccessibilityMode mode,
                              const std::string& traits);
  // Returns whether this view has content which overlaps.
  virtual bool HasOverlappingRendering() { return overlap_; }
  bool HasBackground() const {
    return background_drawable_ || has_background_color_;
  }

 private:
  void SetIdSelector(const lepus::Value& value);
  void SetReactRef(const lepus::Value& value);
  void SetTestTag(const lepus::Value& value);
  void SetBackgroundColor(const lepus::Value& value);
  void SetOpacity(const lepus::Value& value);
  void SetOverlap(const lepus::Value& value);
  void SetVisibility(const lepus::Value& value);
  void CreateOrUpdateBackground();
  void CreateOrUpdateMask();
  void UpdateMaskIsolation(bool enabled);
  void EnsureMaskOverlay();
  void UpdateFragmentLayerMask(std::shared_ptr<const DisplayList> mask);
  void SetTransform(const lepus::Value& value);
  void SetTransformOrigin(const lepus::Value& value);
  void ApplyTransform();
  void SetBorderRadius(const lepus::Value& value);
  void SetBorderTopLeftRadius(const lepus::Value& value);
  void SetBorderTopRightRadius(const lepus::Value& value);
  void SetBorderBottomRightRadius(const lepus::Value& value);
  void SetBorderBottomLeftRadius(const lepus::Value& value);
  bool ComputeOverflowValue(const lepus::Value& value);
  void SetBorderStyle(const lepus::Value& value);
  void SetBorderLeftStyle(const lepus::Value& value);
  void SetBorderRightStyle(const lepus::Value& value);
  void SetBorderTopStyle(const lepus::Value& value);
  void SetBorderBottomStyle(const lepus::Value& value);
  void SetBorderColor(const lepus::Value& value);
  void SetBorderLeftColor(const lepus::Value& value);
  void SetBorderRightColor(const lepus::Value& value);
  void SetBorderTopColor(const lepus::Value& value);
  void SetBorderWidth(const lepus::Value& value);
  void SetBorderBottomColor(const lepus::Value& value);
  void SetBorderLeftWidth(const lepus::Value& value);
  void SetBorderRightWidth(const lepus::Value& value);
  void SetBorderTopWidth(const lepus::Value& value);
  void SetBorderBottomWidth(const lepus::Value& value);
  void SetBackgroundClip(const lepus::Value& value);
  void SetBackgroundOrigin(const lepus::Value& value);
  void SetBackgroundImage(const lepus::Value& value);
  void SetBackgroundSize(const lepus::Value& value);
  void SetBackgroundPosition(const lepus::Value& value);
  void SetBackgroundRepeat(const lepus::Value& value);
  void SetMaskClip(const lepus::Value& value);
  void SetMaskOrigin(const lepus::Value& value);
  void SetMaskImage(const lepus::Value& value);
  void SetMaskSize(const lepus::Value& value);
  void SetMaskPosition(const lepus::Value& value);
  void SetMaskRepeat(const lepus::Value& value);
  void SetOverflow(const lepus::Value& value);
  void SetOverflowX(const lepus::Value& value);
  void SetOverflowY(const lepus::Value& value);
  void SetBoxShadow(const lepus::Value& value);
  void SetFilter(const lepus::Value& value);
  void SetUseForegroundFilter(const lepus::Value& value);
  void ApplyFilter();
  bool TryApplyForegroundFilter();
  ArkUI_NodeHandle NativeFilterTarget() const;
  void ClearNativeFiltersIfNeeded(ArkUI_NodeHandle previous_target = nullptr);
  void ApplyNativeFilter(ArkUI_NodeHandle target);
  void UpdateFragmentLayerContentClip(const DisplayList& display_list);
  void ApplyFragmentLayerContentClip();
  void ApplyOverflowClip();
  enum class DrawNodeReason { kDefault, kForegroundFilter };
  void InitDrawNode(DrawNodeReason reason = DrawNodeReason::kDefault);
  bool ShouldDrawOverlayShadowWithDrawNode() const;
  std::array<float, 4> GetOverlayShadowOutset() const;
  void UpdateDrawNodeFrame();
  void DestroyDrawNode();
  UIBase* GetRelativeUI(const std::string& relativeId);
  void GetBoundingClientRect(
      const lepus::Value& args,
      base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback);
  void ScrollIntoView(
      const lepus::Value& args,
      base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback);
  void TakeScreenshot(
      const lepus::Value& args,
      base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback);
  void UpdateNewSticky(const float* sticky);
  UIStickyScroller* GetParentUIStickyScroller();
  void BindUIStickyScrollerIfNeeded(UIStickyScroller* ui_sticky_scroller);
  void RemoveSelfFromStickyScrollerIfNeeded();

  void SetPointerEvents(const lepus::Value& value);
  void SetUserInteractionEnabled(const lepus::Value& value);
  void SetNativeInteractionEnabled(const lepus::Value& value);
  void SetHitSlop(const lepus::Value& value);
  void SetIgnoreFocus(const lepus::Value& value);
  void SetEventThrough(const lepus::Value& value);
  void SetEventThroughActiveRegions(const lepus::Value& value);
  void SetBlockNativeEvent(const lepus::Value& value);
  void SetBlockNativeEventAreas(const lepus::Value& value);
  void SetConsumeSlideEvent(const lepus::Value& value);
  void SetEnableTouchPseudoPropagation(const lepus::Value& value);
  void SetExposureID(const lepus::Value& value);
  void SetExposureScene(const lepus::Value& value);
  void SetExposureScreenMarginLeft(const lepus::Value& value);
  void SetExposureScreenMarginRight(const lepus::Value& value);
  void SetExposureScreenMarginTop(const lepus::Value& value);
  void SetExposureScreenMarginBottom(const lepus::Value& value);
  void SetExposureUIMarginLeft(const lepus::Value& value);
  void SetExposureUIMarginRight(const lepus::Value& value);
  void SetExposureUIMarginTop(const lepus::Value& value);
  void SetExposureUIMarginBottom(const lepus::Value& value);
  void SetExposureArea(const lepus::Value& value);
  void SetEnableExposureUIClip(const lepus::Value& value);
  void SetDataset(const lepus::Value& value);
  void SetClipPath(const lepus::Value& value);
  void SetOffsetPath(const lepus::Value& value);
  void SetOffsetDistance(const lepus::Value& value);
  void SetOffsetRotate(const lepus::Value& value);
  void UpdateOffsetPathCacheIfNeeded();
  std::optional<gfx::Matrix44> GetOffsetMatrix() const;
  void SetPerspective(const lepus::Value& value);
  void SetBlockListEvent(const lepus::Value& value);
  void SetSkipRedirection(const lepus::Value& value);
  float GetPerspectiveValue();
  void SetAccessibilityElement(const lepus::Value& value);
  void SetAccessibilityLabel(const lepus::Value& value);
  void SetAccessibilityDescription(const lepus::Value& value);
  void SetAccessibilityTraits(const lepus::Value& value);
  void SetAccessibilityElementsHidden(const lepus::Value& value);
  void SetAccessibilityExclusiveFocus(const lepus::Value& value);
  void SetAccessibilityId(const lepus::Value& value);
  void SetPlatformAccessibilityId(const lepus::Value& value);
  void SetCrossLanguageOption(const lepus::Value& value);
  static bool SetCrossLanguageAttributeAccess(ArkUI_NodeHandle node,
                                              bool enabled);
  void OnNodeReadyForAccessibility();
  const char* GetAccessibilityClickEventName() const;
  void UpdateAccessibilityClick(bool accessible);
  bool HandleAccessibilityAction(ArkUI_NodeEvent* event);
  bool IsImportantForAccessibility();
  bool IsUserInteractionEnabledInHierarchy() const;
  ArkUI_NodeType GetAccessibilityType(const std::string& traits);
  void ApplyOverflowClipPath(float width, float height,
                             const std::string& path);
  void ApplyClipPath(ArkUI_NodeHandle node, float width, float height,
                     const std::string& path);
  void ApplyOverflowClipRectangle(float width, float height, float left,
                                  float top);
  void ParseRegionArray(const lepus::Value& value,
                        std::vector<std::vector<PlatformLength>>& regions);

  int sign_;
  using PropSetter = void (UIBase::*)(const lepus::Value& value);
  static std::unordered_map<std::string, PropSetter> prop_setters_;
  using UIMethod = void (UIBase::*)(
      const lepus::Value& args,
      base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback);
  static std::unordered_map<std::string, UIMethod> ui_method_map_;
  std::unique_ptr<BorderRadius> border_radius_;
  std::unique_ptr<Transform> transform_;
  std::unique_ptr<std::array<float, 16>> fragment_transform_;
  std::string tag_;
  uint32_t dirty_flags_{0};
  float requested_filter_amount_{0.f};
  std::string id_selector_;
  struct PlatformAccessibilityId {
    std::string value;
    std::optional<std::string> original;
  };
  std::unique_ptr<PlatformAccessibilityId> platform_accessibility_id_;
  std::string react_ref_id_;
  bool is_component_{false};
  enum class FilterPresence : uint8_t { kRemoved, kNone, kValue };
  FilterPresence filter_presence_{FilterPresence::kRemoved};
  bool has_native_filter_{false};
  bool use_foreground_filter_{false};
  bool draw_node_created_for_filter_{false};
  ArkUI_NodeAttributeType requested_filter_type_{NODE_BLUR};
  ArkUI_NodeHandle draw_node_{nullptr};
  struct ForegroundFilter;
  std::unique_ptr<ForegroundFilter> foreground_filter_;
  uint32_t background_color_{};
  bool has_background_color_{false};
  bool needs_native_filter_clear_{false};

  bool user_interaction_enabled_{true};
  bool is_overlay_content_{false};
  bool overlay_content_active_{true};
  bool native_interaction_enabled_{true};
  float hit_slop_left_{0};
  float hit_slop_right_{0};
  float hit_slop_top_{0};
  float hit_slop_bottom_{0};
  bool enable_touch_pseudo_propagation_{true};
  PseudoStatus pseudo_status_{PseudoStatus::kNone};
  bool is_on_response_chain_{false};
  const bool has_customized_layout_;
  // Fixed at construction. Observers never nest, and their descendants never
  // move to another observer, even after detaching.
  const bool observe_invalidation_;
  // The sole observing ancestor; -1 on observers and unobserved nodes.
  // Moves retain this ID until insertion updates the observing ancestor.
  int invalidation_observer_sign_{-1};
  std::string exposure_id_;
  std::string exposure_scene_;
  float exposure_screen_margin_left_{0};
  float exposure_screen_margin_right_{0};
  float exposure_screen_margin_top_{0};
  float exposure_screen_margin_bottom_{0};
  float exposure_ui_margin_left_{0};
  float exposure_ui_margin_right_{0};
  float exposure_ui_margin_top_{0};
  float exposure_ui_margin_bottom_{0};
  float exposure_area_{0};
  lepus::Value perspective_{};
  // TODO(hexionghui): use optional to optimize
  std::unordered_map<std::string, lepus::Value> old_exposure_props_;
  std::unordered_map<std::string, lepus::Value> new_exposure_props_;
  bool has_appear_event_{false};
  bool has_disappear_event_{false};
  bool exposure_event_updated_{false};
  std::optional<TransformOrigin> transform_origin_ = std::nullopt;
  bool has_layout_change_event_{false};
  std::optional<std::array<float, 4>> last_position_change_rect_;
  float translation_z_{.0f};
  lepus::Value dataset_{lepus::Value(lepus::Dictionary::Create())};
  bool has_transform_applied_{false};
  // for gesture handler
  GestureMap gesture_detectors_;
  GestureHandlerMap gesture_handlers_;
  std::unique_ptr<BasicShape> basic_shape_{nullptr};
  static constexpr float kOffsetRotateAuto = -1024.0f;
  static constexpr int kInvalidStickySign = -1;
  std::unique_ptr<BasicShape> offset_basic_shape_{nullptr};
  std::unique_ptr<LynxOffsetCalculator> lynx_offset_calculator_{nullptr};
  float offset_distance_{0.f};
  float offset_rotate_{kOffsetRotateAuto};
  float offset_rotate_angle_{0.f};
  bool is_auto_offset_rotate_{true};
  std::string accessibility_id_;
  std::string accessibility_label_;
  std::string accessibility_description_;
  ArkUI_NodeHandle accessibility_click_node_{nullptr};
  LynxAccessibilityMode accessibility_mode_{LynxAccessibilityMode::kDisable};
  std::string accessibility_traits_{"none"};
  enum class LynxAccessibilityStatus {
    kDefault,
    kFocus,
    kDisable,
  };
  LynxAccessibilityStatus accessibility_status_{
      LynxAccessibilityStatus::kDefault};
  int sticky_scroller_sign_{kInvalidStickySign};

  std::unique_ptr<KeyframeManager> keyframe_manager_;
  std::string test_tag_;
};

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

#endif  // PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_UI_UI_BASE_H_
