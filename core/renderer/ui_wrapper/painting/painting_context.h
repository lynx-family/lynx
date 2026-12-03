// Copyright 2019 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_UI_WRAPPER_PAINTING_PAINTING_CONTEXT_H_
#define CORE_RENDERER_UI_WRAPPER_PAINTING_PAINTING_CONTEXT_H_

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/include/log/log_context.h"
#include "base/include/vector.h"
#include "base/trace/native/trace_event.h"
#include "core/public/painting_ctx_platform_impl.h"
#include "core/public/performance_controller_platform_impl.h"
#include "core/public/pipeline_option.h"
#include "core/public/platform_extra_bundle.h"
#include "core/public/platform_renderer_type.h"
#include "core/public/prop_bundle.h"
#include "core/renderer/css/css_font_face_token.h"
#include "core/renderer/css/css_fragment.h"
#include "core/renderer/css/css_keyframes_token.h"
#include "core/renderer/trace/renderer_trace_event_def.h"
#include "core/services/performance/performance_controller.h"
#include "core/services/timing_handler/timing.h"
#include "core/services/timing_handler/timing_constants.h"
#include "core/shell/dynamic_ui_operation_queue.h"

namespace lynx {
namespace tasm {

class LayoutNode;

class PaintingContext {
 public:
  constexpr static size_t kPatchingNodeVectorReserveSizeBig = 128;
  constexpr static size_t kPatchingNodeVectorReserveSizeSmall = 32;

  PaintingContext(std::unique_ptr<PaintingCtxPlatformImpl> platform_impl)
      : platform_impl_(std::move(platform_impl)) {
    patching_node_ready_ids_.reserve(kPatchingNodeVectorReserveSizeBig);
    patching_node_reload_ids_.reserve(kPatchingNodeVectorReserveSizeSmall);
    patching_node_remove_ids_.reserve(kPatchingNodeVectorReserveSizeSmall);
  }
  virtual ~PaintingContext() = default;

  PaintingCtxPlatformImpl* impl() { return platform_impl_.get(); }

  void SetLogContext(const base::LogContext& log_context) {
    log_context_ = log_context;
  }

  const base::LogContext& GetLogContext() const { return log_context_; }

  void SetConfig(PaintingCtxPlatformImplConfig&& config) {
    platform_impl_->SetConfig(std::move(config));
  }

  void SetEnableExternalMemoryReport(bool enable) {
    enable_external_memory_report_ = enable;
  }

  inline void GetAbsolutePosition(int id, float* position) {
    platform_impl_->getAbsolutePosition(id, position);
  }
  inline void GetRectToScreen(int id, float* rect) {
    platform_impl_->GetRectToScreen(id, rect);
  }

  bool GetRootViewLocationInWindow(float location[2]);

  inline void CreatePaintingNode(int id, const std::string& tag,
                                 const fml::RefPtr<PropBundle>& painting_data,
                                 bool flatten, bool create_node_async,
                                 uint32_t node_index) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, PAINTING_CONTEXT_CREATE_NODE, "tag", tag);
    platform_impl_->CreatePaintingNode(id, tag, painting_data, flatten,
                                       create_node_async, node_index);
  }

  void InsertPaintingNode(int parent, int child, int index);
  // The `is_move` flag indicates that this is a part of a move operation. For
  // move operations, we can skip the detach lifecycle and maintain the view
  // state without resetting it (such as the focus state).
  //
  // To move a painting node, you are required to promptly add the view back.
  // For example:
  //   RemovePaintingNode(parent, child, index, true);
  //   InsertPaintingNode(new_parent, child, new_index);
  void RemovePaintingNode(int parent, int child, int index, bool is_move);
  void DestroyPaintingNode(int parent, int child, int index);

  inline void UpdatePaintingNode(int id, bool tend_to_flatten,
                                 const fml::RefPtr<PropBundle>& painting_data) {
    platform_impl_->UpdatePaintingNode(id, tend_to_flatten, painting_data);
  }

  inline void UpdateLayout(int tag, float x, float y, float width, float height,
                           const float* paddings, const float* margins,
                           const float* borders, const float* bounds,
                           const float* sticky, float max_height,
                           uint32_t node_index, bool display_none) {
    platform_impl_->UpdateLayout(tag, x, y, width, height, paddings, margins,
                                 borders, bounds, sticky, max_height,
                                 node_index, display_none);
  }

  inline void RecordInitialLynxUITreeForReplay(
      std::vector<InitialLynxUITreeNodeForReplay> nodes) {
    platform_impl_->RecordInitialLynxUITreeForReplay(std::move(nodes));
  }

  void SetFrameAppBundle(int tag,
                         const std::shared_ptr<LynxTemplateBundle>& bundle) {
    platform_impl_->SetFrameAppBundle(tag, bundle);
  }

  inline void SetKeyframes(fml::RefPtr<PropBundle> keyframes_data) {
    platform_impl_->SetKeyframes(std::move(keyframes_data));
  }

  inline void ApplyPlatformAnimationCommands(
      int id, fml::RefPtr<gfx::PlatformAnimationCommandBatch> commands) {
    platform_impl_->ApplyPlatformAnimationCommands(id, std::move(commands));
  }

  inline void FinishTasmOperation(
      const std::shared_ptr<PipelineOptions>& options) {
    TRACE_EVENT(LYNX_TRACE_CATEGORY, PAINTING_CONTEXT_FINISH_TASM_OPERATION);
    platform_impl_->FinishTasmOperation(options);
  }

  void OnNodeReady(int tag);
  void OnPaintOnlyNodeReady(int tag);
  void OnNodeReload(int tag);
  bool HasPendingNodeReadyPatching() const {
    return !patching_node_ready_ids_.empty() ||
           !patching_paint_only_node_ready_ids_.empty();
  }
  void UpdateNodeReadyPatching();
  void UpdateNodeReloadPatching();

  inline void UpdateLayoutPatching() { platform_impl_->UpdateLayoutPatching(); }

  void UpdatePlatformExtraBundle(int32_t id, PlatformExtraBundle* bundle) {
    platform_impl_->UpdatePlatformExtraBundle(id, bundle);
  }

  inline void Flush() { platform_impl_->Flush(); }

  inline void FlushImmediately() { platform_impl_->FlushImmediately(); }

  inline void HandleValidate(int tag) { platform_impl_->HandleValidate(tag); }

  inline std::vector<float> getBoundingClientOrigin(int id) {
    return platform_impl_->getBoundingClientOrigin(id);
  }

  inline std::vector<float> getWindowSize(int id) {
    return platform_impl_->getWindowSize(id);
  }

  inline std::vector<float> GetRectToWindow(int id) {
    return platform_impl_->GetRectToWindow(id);
  }
  inline void ConsumeGesture(int64_t id, int32_t gesture_id,
                             const pub::Value& params) {
    platform_impl_->ConsumeGesture(id, gesture_id, params);
  }

  inline void EnqueueInvoke(
      int64_t id, const std::string& method, const pub::Value& params,
      const std::function<void(int32_t code, const pub::Value& data)>&
          callback) {
    platform_impl_->EnqueueInvoke(id, method, params, callback);
  }

  inline int32_t GetTagInfo(const std::string& tag_name) {
    return platform_impl_->GetTagInfo(tag_name);
  }

  inline bool IsFlatten(base::MoveOnlyClosure<bool, bool> func) {
    return platform_impl_->IsFlatten(std::move(func));
  }

  inline std::vector<float> GetRectToLynxView(int64_t id) {
    return platform_impl_->GetRectToLynxView(id);
  }

  inline std::vector<float> ScrollBy(int64_t id, float width, float height) {
    return platform_impl_->ScrollBy(id, width, height);
  }

  inline void Invoke(
      int64_t id, const std::string& method, const pub::Value& params,
      const std::function<void(int32_t code, const pub::Value& data)>&
          callback) {
    return platform_impl_->Invoke(id, method, params, callback);
  }

  inline void OnFirstMeaningfulLayout() {
    platform_impl_->OnFirstMeaningfulLayout();
  }

  inline void SetEnableVsyncAlignedFlush(bool enabled) {
    platform_impl_->SetEnableVsyncAlignedFlush(enabled);
  }

  inline void InvokeUIMethod(int32_t view_id, const std::string& method,
                             fml::RefPtr<tasm::PropBundle> args,
                             int32_t callback_id) {
    platform_impl_->InvokeUIMethod(view_id, method, std::move(args),
                                   callback_id);
  }

  void OnFirstScreen() { has_first_screen_ = true; }

  // Pass the opions to the tasm thread through the tasm queue, and mount them
  // on the PaintingContext. The UI Flush stage reads the opions from the
  // PaintingContext for collecting timing, and clears the opions at the end.
  void AppendOptionsForTiming(const std::shared_ptr<PipelineOptions>& options) {
    options_for_timing_.emplace_back(options);
  }

  void ClearOptionsForTiming() { options_for_timing_.clear(); }

  inline bool NeedAnimationProps() {
    return platform_impl_->NeedAnimationProps();
  }

  inline const gfx::AnimationBackendCapabilities&
  GetPlatformAnimationCapabilities() {
    return platform_impl_->GetPlatformAnimationCapabilities();
  }

  inline bool DefaultOverflowAlwaysVisible() {
    return platform_impl_->DefaultOverflowAlwaysVisible();
  }

  void SetUIOperationQueue(
      const std::shared_ptr<shell::DynamicUIOperationQueue>& queue);

  void UpdateScrollInfo(int32_t container_id, bool smooth,
                        float estimated_offset, bool scrolling);

  void SetGestureDetectorState(int64_t id, int32_t gesture_id, int32_t state);

  void UpdateEventInfo(bool has_touch_pseudo);
  void SetTapSlop(const std::string& tap_slop);
  void SetRawInputEnabled(bool enabled);
  void SetEventScreenWidth(float screen_width);
  void SetPositionEventConfig(int observer_frame_rate);
  void SetEventThroughConfig(bool enable_event_through,
                             bool enable_event_through_inherit_from_page);
  void UpdateFlattenStatus(int id, bool flatten);

  void ListReusePaintingNode(int id, const base::String& item_key);
  void ListCellWillAppear(int id, const base::String& item_key);
  void ListCellDisappear(int id, bool isExist, const base::String& item_key);
  void InsertListItemPaintingNode(int32_t list_id, int32_t child_id);
  void RemoveListItemPaintingNode(int32_t list_id, int32_t child_id);
  void UpdateContentOffsetForListContainer(int32_t container_id,
                                           float content_size, float delta_x,
                                           float delta_y,
                                           bool is_init_scroll_offset,
                                           bool from_layout);
  void RequestInputFocus(int32_t anchor_sign, bool focused,
                         const std::string& request_token);
  void ApplyListScrollState(int32_t container_id, float scroll_x,
                            float scroll_y, float content_width,
                            float content_height, bool cmp_managed);
  void ApplyScrollViewState(int32_t sign, float scroll_x, float scroll_y,
                            float content_width, float content_height);

  void FinishLayoutOperation(const std::shared_ptr<PipelineOptions>& options);
  void SetNeedMarkPaintEndTiming(const tasm::PipelineID& pipeline_id);
  void MarkUIOperationQueueFlushTiming(tasm::TimingKey key,
                                       const tasm::PipelineID& pipeline_id);
  void MarkUIOperationQueueFlushForRecreateEngine(
      bool flush_for_recreate_engine);
  void MarkLayoutUIOperationQueueFlushStartIfNeed();
  void SetContextHasAttached();
  inline void SetPerfActor(
      const std::shared_ptr<
          shell::LynxActor<performance::PerformanceController>>&
          perf_controller_actor) {
    perf_controller_actor_ = perf_controller_actor;
  };

  LayoutResult MeasureText(Element* element, float width, int width_mode,
                           float height, int height_mode) {
    return platform_impl_->MeasureText(element, width, width_mode, height,
                                       height_mode);
  }

  std::optional<LayoutResult> MeasureDetached(Element* element, float width,
                                              int width_mode, float height,
                                              int height_mode) {
    return platform_impl_->MeasureDetached(element, width, width_mode, height,
                                           height_mode);
  }

  void DispatchLayoutBefore(Element* element) {
    platform_impl_->DispatchLayoutBefore(element);
  };

  void AlignText(Element* element) { platform_impl_->AlignText(element); };

  void DestroyText(Element* element) { platform_impl_->DestroyText(element); }

  void DestroyDetachedText(Element* element) {
    platform_impl_->DestroyDetachedText(element);
  }

 private:
  void Enqueue(shell::UIOperation op, bool high_priority = false);
  void EnqueueExternalMemoryReportRequest(int64_t delay_ms);
  void EnqueueHighPriorityUIOperation(shell::UIOperation op) {
    Enqueue(std::move(op), true);
  }

  std::unique_ptr<PaintingCtxPlatformImpl> platform_impl_;

  base::LogContext log_context_;

  PaintingContext(const PaintingContext&) = delete;
  PaintingContext& operator=(const PaintingContext&) = delete;

  std::shared_ptr<shell::DynamicUIOperationQueue> ui_operation_queue_;

  std::vector<int> patching_node_ready_ids_{};
  base::InlineVector<int, 4> patching_paint_only_node_ready_ids_;
  std::vector<int> patching_node_remove_ids_{};
  std::vector<int> patching_node_reload_ids_{};

  bool enable_external_memory_report_{true};

  bool has_first_screen_ = false;
  // Pass the opions to the tasm thread through the tasm queue, and mount them
  // on the PaintingContext. The UI Flush stage reads the opions from the
  // PaintingContext for collecting timing, and clears the opions at the end.
  base::InlineVector<std::shared_ptr<PipelineOptions>, 1> options_for_timing_;
  std::shared_ptr<shell::LynxActor<performance::PerformanceController>>
      perf_controller_actor_;  // on Reporter runner
};
}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_UI_WRAPPER_PAINTING_PAINTING_CONTEXT_H_
