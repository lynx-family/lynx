// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_PUBLIC_PAINTING_CTX_PLATFORM_IMPL_H_
#define CORE_PUBLIC_PAINTING_CTX_PLATFORM_IMPL_H_

#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/include/closure.h"
#include "base/include/lynx_actor.h"
#include "core/public/layout_node_value.h"
#include "core/public/pipeline_option.h"
#include "core/public/platform_extra_bundle.h"
#include "core/public/platform_renderer_type.h"
#include "core/public/prop_bundle.h"
#include "core/public/text_layout_impl.h"
#include "core/public/timing_key.h"
#include "core/public/ui_operation_queue_interface.h"
#include "gfx/animation/platform_animation.h"

namespace lynx {

namespace shell {
class DynamicUIOperationQueue;
}  // namespace shell

namespace tasm {

class LynxTemplateBundle;
class NativePaintingContext;
class RecordedPageContext;

#if ENABLE_CLAY_INSPECTOR
enum class CompositingQuery { kFrame, kScene, kPicture, kEndInspection };
enum class PaintOverlay { kPaintRects, kLayerBorders, kAll };
#endif

// painting context platform object ref.
class PaintingCtxPlatformRef {
 public:
  virtual ~PaintingCtxPlatformRef() = default;

  virtual void InsertPaintingNode(int parent, int child, int index) {}
  virtual void RemovePaintingNode(int parent, int child, int index,
                                  bool is_move) {}
  virtual void DestroyPaintingNode(int parent, int child, int index) {}

  // update the data of the method of "scrolling"
  virtual void UpdateScrollInfo(int32_t container_id, bool smooth,
                                float estimated_offset, bool scrolling) {}

  virtual void SetGestureDetectorState(int64_t id, int32_t gesture_id,
                                       int32_t state) {}

  virtual void UpdateNodeReadyPatching(
      std::vector<int32_t> ready_ids, std::vector<int32_t> remove_ids,
      bool should_cache_external_memory_candidates) {}
  // TODO(songshourui.null): Implement platform-specific reporting in follow-up
  // changes.
  // Requests a delayed, coalesced external-memory report from the UI backend.
  virtual void RequestExternalMemoryReport(int64_t) {}
  virtual void UpdateNodeReloadPatching(std::vector<int32_t> reload_ids) {}
  virtual void UpdateEventInfo(bool has_touch_pseudo) {}
  virtual void SetTapSlop(const std::string& tap_slop) {}
  virtual void SetRawInputEnabled(bool enabled) {}
  // The page's configured screen width in layout units, for event-region rpx.
  // This is independent of the physical window used by exposure checks.
  virtual void SetEventScreenWidth(float screen_width) {}
  virtual void SetPositionEventConfig(int observer_frame_rate) {}
  virtual void SetEventThroughConfig(
      bool enable_event_through, bool enable_event_through_inherit_from_page) {}
  // Results are delivered through the registered Page's focusresult event.
  virtual void RequestInputFocus(int32_t anchor_sign, bool focused,
                                 const std::string& request_token) {}
  virtual void UpdateFlattenStatus(int id, bool flatten) {}

  virtual void ListReusePaintingNode(int id, const std::string& item_key){};
  virtual void ListCellWillAppear(int sign, const std::string& item_key){};
  virtual void ListCellDisappear(int sign, bool isExist,
                                 const std::string& item_key){};
  // insert the child's painting node of the list
  virtual void InsertListItemPaintingNode(int32_t list_id, int32_t child_id) {}
  // remove the child's painting node of the list
  virtual void RemoveListItemPaintingNode(int32_t list_id, int32_t child_id) {}
  // update the listContainer's contentOffset and contentSize
  virtual void UpdateContentOffsetForListContainer(int32_t container_id,
                                                   float content_size,
                                                   float delta_x, float delta_y,
                                                   bool is_init_scroll_offset,
                                                   bool from_layout) {}
  // A CMP-managed list projects Engine-owned scroll state to its host. All
  // values use layout units; offsets already include any horizontal RTL
  // mapping. Applying this state must not feed a platform scroll callback back
  // to Engine. A false cmp_managed projects the final absolute state and
  // returns scroll ownership to the platform.
  virtual void ApplyListScrollState(int32_t container_id, float scroll_x,
                                    float scroll_y, float content_width,
                                    float content_height, bool cmp_managed) {}
  // A Compose modifier scroll projects absolute layout-unit state. Platform
  // callbacks must not feed this projection back into Engine scrolling.
  virtual void ApplyScrollViewState(int32_t sign, float scroll_x,
                                    float scroll_y, float content_width,
                                    float content_height) {}
  virtual void SetNeedMarkPaintEndTiming(const tasm::PipelineID& pipeline_id) {}

  virtual void MarkUIOperationQueueFlushForRecreateEngine(bool enable) {}

  virtual bool IsNativePaintingCtxPlatformRef() { return false; }

  // Called on the UI thread. The origin uses platform layout units.
  // Android uses physical pixels; iOS/Harmony use points/vp. Convert to
  // physical pixels with the engine's PhysicalPixelsPerLayoutUnit(), not device
  // density. Returns false while the host is detached or the platform is
  // unsupported.
  virtual bool GetRootViewLocationInWindow(float location[2]) { return false; }

  // Called on the UI thread. Returns content, padding, border and margin quads
  // in screen coordinates, or an empty result when unavailable.
  virtual std::vector<float> GetTransformValue(
      int32_t sign, const std::vector<float>& offsets) {
    return {};
  }

#if ENABLE_CLAY_INSPECTOR
  // Inspector queries run on the UI thread. An empty reply denotes an
  // unsupported renderer; a supported renderer returns a JSON object.
  virtual bool SetPaintOverlay(PaintOverlay, bool) { return false; }
  virtual std::string QueryCompositing(CompositingQuery, uint64_t) {
    return {};
  }
#endif
};

struct PaintingCtxPlatformImplConfig {
  bool enable_native_schedule_create_view_async{false};
  bool enable_new_sticky{false};
};

struct InitialLynxUITreeNodeForReplay {
  int id = 0;
  std::string tag;
  fml::RefPtr<PropBundle> painting_data;

  bool has_parent = false;
  int parent = 0;
  int index = 0;

  float x = 0.0f;
  float y = 0.0f;
  float width = 0.0f;
  float height = 0.0f;
  std::array<float, 4> paddings = {};
  std::array<float, 4> margins = {};
  std::array<float, 4> borders = {};
  std::array<float, 4> bounds = {};
  bool has_bounds = false;
  std::array<float, 4> sticky = {};
  bool has_sticky = false;
  float max_height = 0.0f;
};

class PaintingCtxPlatformImpl {
 public:
  virtual ~PaintingCtxPlatformImpl() {}

  void SetConfig(PaintingCtxPlatformImplConfig&& config) {
    config_ = std::move(config);
  }

  virtual void SetUIOperationQueue(
      const std::shared_ptr<shell::UIOperationQueueInterface>& queue){};
  virtual void SetInstanceId(const int32_t instance_id){};
  virtual void CreatePaintingNode(int id, const std::string& tag,
                                  const fml::RefPtr<PropBundle>& painting_data,
                                  bool flatten, bool create_node_async,
                                  uint32_t node_index) = 0;
  virtual void InsertPaintingNode(int parent, int child, int index) {}
  virtual void RemovePaintingNode(int parent, int child, int index,
                                  bool is_move){};
  virtual void DestroyPaintingNode(int parent, int child, int index){};
  virtual void UpdatePaintingNode(
      int id, bool tend_to_flatten,
      const fml::RefPtr<PropBundle>& painting_data) = 0;

  virtual std::unique_ptr<pub::Value> GetTextInfo(const std::string& content,
                                                  const pub::Value& info) = 0;

  virtual void StopExposure(const pub::Value& options) = 0;
  virtual void ResumeExposure() = 0;

  virtual void SetFrameAppBundle(
      int tag, const std::shared_ptr<LynxTemplateBundle>& bundle){};

  virtual void UpdateLayout(int tag, float x, float y, float width,
                            float height, const float* paddings,
                            const float* margins, const float* borders,
                            const float* bounds, const float* sticky,
                            float max_height, uint32_t node_index,
                            bool display_none) = 0;
  virtual void RecordInitialLynxUITreeForReplay(
      std::vector<InitialLynxUITreeNodeForReplay> nodes) {}
  virtual void UpdatePlatformExtraBundle(int32_t id,
                                         PlatformExtraBundle* bundle) {}

  virtual void SetKeyframes(fml::RefPtr<PropBundle> keyframes_data) = 0;
  // Submit after the target node's creation and property updates, on the same
  // UI operation queue. Backends without animation routing ignore commands.
  virtual void ApplyPlatformAnimationCommands(
      int id, fml::RefPtr<gfx::PlatformAnimationCommandBatch> commands) {}
  virtual void Flush() = 0;
  virtual void FlushImmediately() { Flush(); };
  virtual void HandleValidate(int tag) = 0;
  virtual void FinishTasmOperation(
      const std::shared_ptr<PipelineOptions>& options) = 0;
  virtual void FinishLayoutOperation(
      const std::shared_ptr<PipelineOptions>& options) = 0;

  virtual std::vector<float> getBoundingClientOrigin(int id) = 0;
  virtual std::vector<float> getWindowSize(int id) = 0;
  virtual std::vector<float> GetRectToWindow(int id) = 0;

  virtual std::vector<float> GetRectToLynxView(int64_t id) = 0;
  virtual std::vector<float> ScrollBy(int64_t id, float width,
                                      float height) = 0;
  // TODO(liting.src): remove later.
  virtual void ConsumeGesture(int64_t id, int32_t gesture_id,
                              const pub::Value& params){};
  virtual void Invoke(
      int64_t id, const std::string& method, const pub::Value& params,
      const std::function<void(int32_t code, const pub::Value& data)>&
          callback) = 0;
  virtual void EnqueueInvoke(
      int64_t id, const std::string& method, const pub::Value& params,
      const std::function<void(int32_t code, const pub::Value& data)>&
          callback) = 0;

  virtual int32_t GetTagInfo(const std::string& tag_name) = 0;
  virtual bool IsFlatten(base::MoveOnlyClosure<bool, bool> func) = 0;

  virtual bool NeedAnimationProps() = 0;

  virtual const gfx::AnimationBackendCapabilities&
  GetPlatformAnimationCapabilities() {
    static const gfx::AnimationBackendCapabilities capabilities;
    return capabilities;
  }

  virtual void UpdateLayoutPatching() {}
  virtual void OnFirstScreen() {}
  virtual void OnFirstMeaningfulLayout() {}

  virtual void SetContextHasAttached() {}
  virtual void SetEnableVsyncAlignedFlush(bool enabled) {}

  virtual void InvokeUIMethod(int32_t view_id, const std::string& method,
                              fml::RefPtr<tasm::PropBundle> args,
                              int32_t callback_id) {}
  // Legacy root-origin query. Prefer GetRectToLynxView or GetRectToScreen for
  // new code that needs an explicit coordinate space.
  virtual void getAbsolutePosition(int id, float* position) {}
  // Synchronously writes the node border-box rect in screen coordinates as
  // [x, y, width, height].
  virtual void GetRectToScreen(int id, float* rect) {
    if (rect == nullptr) {
      return;
    }
    rect[0] = 0.f;
    rect[1] = 0.f;
    rect[2] = -1.f;
    rect[3] = -1.f;
  }

  virtual bool DefaultOverflowAlwaysVisible() { return false; }

  // TODO(chenyouhui): remove this method after ui operation queue refactor.
  virtual bool EnableParallelElement() { return true; }

  virtual bool EnableUIOperationQueue() { return false; }

  // platform object ref.
  const std::shared_ptr<PaintingCtxPlatformRef>& GetPlatformRef() {
    return platform_ref_;
  }

  // TODO(liting.src): remove this method after ui operation queue refactor.
  virtual base::closure ExecuteOperationSafely(base::closure op) { return op; }

  virtual LayoutResult MeasureText(Element* element, float width,
                                   int width_mode, float height,
                                   int height_mode) {
    return text_layout_impl_->Measure(element, width, width_mode, height,
                                      height_mode);
  }

  virtual void DispatchLayoutBefore(Element* element) {
    if (text_layout_impl_) {
      text_layout_impl_->DispatchLayoutBefore(element);
    }
  }

  virtual void AlignText(Element* element) {
    text_layout_impl_->Align(element);
  }

  virtual void DestroyText(Element* element) {
    if (text_layout_impl_) {
      text_layout_impl_->Destroy(element);
    }
  }

  void DestroyDetachedText(Element* element) {
    if (text_layout_impl_) {
      text_layout_impl_->DestroyDetached(element);
    }
  }

  virtual void UpdateTextBundle(int id, intptr_t bundle) {}

  virtual void DestroyTextBundle(int id) {}

  virtual NativePaintingContext* CastToNativeCtx() { return nullptr; }

  // Renderers that need a recording adapter provide a binding for this page.
  virtual std::shared_ptr<RecordedPageContext> CreateRecordedPageContext() {
    return nullptr;
  }

  std::optional<LayoutResult> MeasureDetached(Element* element, float width,
                                              int width_mode, float height,
                                              int height_mode) {
    if (!text_layout_impl_) {
      return std::nullopt;
    }
    return text_layout_impl_->MeasureDetached(element, width, width_mode,
                                              height, height_mode);
  }

  void MarkUIOperationQueueFlushForRecreateEngine(bool enable);

  bool IsLayoutFinish() { return is_layout_finish_; }

  void ResetLayoutStatus() { is_layout_finish_ = false; }

  void MarkLayoutFinish() { is_layout_finish_ = true; }

 protected:
  std::atomic<bool> is_layout_finish_ = {false};

  std::shared_ptr<PaintingCtxPlatformRef> platform_ref_;
  std::unique_ptr<TextLayoutImpl> text_layout_impl_;
  PaintingCtxPlatformImplConfig config_;
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_PUBLIC_PAINTING_CTX_PLATFORM_IMPL_H_
