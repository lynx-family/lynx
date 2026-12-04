// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_UI_WRAPPER_PAINTING_NATIVE_PAINTING_CONTEXT_PLATFORM_REF_H_
#define CORE_RENDERER_UI_WRAPPER_PAINTING_NATIVE_PAINTING_CONTEXT_PLATFORM_REF_H_

#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "base/include/fml/task_runner.h"
#include "base/include/value/base_string.h"
#include "base/include/vector.h"
#include "core/public/event/pseudo_status.h"
#include "core/public/painting_ctx_platform_impl.h"
#include "core/public/prop_bundle.h"
#include "core/renderer/dom/fragment/event/platform_event_bundle.h"
#include "core/renderer/dom/fragment/event/platform_event_emitter.h"
#include "core/renderer/dom/fragment/event/platform_event_handler.h"
#include "core/renderer/dom/fragment/event/platform_event_target_helper.h"
#include "core/renderer/dom/fragment/event/platform_position_change_observer.h"
#include "core/renderer/dom/fragment/event/platform_text_event_target.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer.h"
#include "gfx/public/display_list.h"

namespace lynx {

namespace shell {
class LynxEngine;
}

namespace event {
class Event;
}

namespace tasm {

class PlatformEventTargetExposure;

class NativePaintingCtxPlatformRef
    : public PaintingCtxPlatformRef,
      public std::enable_shared_from_this<NativePaintingCtxPlatformRef> {
 public:
  explicit NativePaintingCtxPlatformRef(
      std::unique_ptr<PlatformRendererFactory> view_factory);
  ~NativePaintingCtxPlatformRef() override = default;

  void Destroy();
  void ScheduleDestroyImage(int32_t image_key);

  void CreatePlatformRenderer(int id, PlatformRendererType type,
                              const fml::RefPtr<PropBundle> &init_data,
                              const PlatformRendererInitConfig &init_config =
                                  PlatformRendererInitConfig());
  void CreatePlatformExtendedRenderer(
      int id, const base::String &tag_name,
      const fml::RefPtr<PropBundle> &init_data,
      const PlatformRendererInitConfig &init_config =
          PlatformRendererInitConfig());
  void UpdateDisplayList(int id, DisplayList &&display_list);
  void UpdateDisplayLists(DisplayListUpdateBatch &&batch);
  void UpdateLayoutMetrics(int id, float left, float top, float width,
                           float height, const float *paddings,
                           const float *margins, const float *borders);

  void RemovePaintingNode(int parent, int child, int index,
                          bool is_move) override;
  void DestroyPaintingNode(int parent, int child, int index) override;
  void UpdateEventInfo(bool has_touch_pseudo) override;
  void SetTapSlop(const std::string &tap_slop) override;
  void SetRawInputEnabled(bool enabled) override;
  void SetEventScreenWidth(float screen_width) override;
  void SetPositionEventConfig(int observer_frame_rate) override;
  void UpdateAttributes(int id, const fml::RefPtr<PropBundle> &attributes);
  void UpdateNodeReadyPatching(
      std::vector<int32_t> ready_ids, std::vector<int32_t> remove_ids,
      bool should_cache_external_memory_candidates) override;

  // Set the engine actor for the painting context ref.
  void SetLynxEngineActorForPlatformContextRef(
      std::shared_ptr<shell::LynxActor<shell::LynxEngine>> engine_actor);
  // The event data from the platform layer is forwarded to PlatformEventHandler
  // for subsequent event processing.
  // DOWN/UP contain only affected pointers, with actions normalized by the
  // platform adapter.
  // time_stamp is the platform sample time in monotonic milliseconds; zero
  // preserves dispatch-time timestamps for callers without sample times.
  bool DispatchPlatformInputEvent(int int_event_data[],
                                  float float_event_data[],
                                  int32_t event_target_root_id,
                                  int64_t time_stamp = 0);
  bool IsRawInputEnabled() const { return event_handler_->IsRawInputEnabled(); }
  // Includes an editor receiving focus so a root-to-editor transfer retains
  // the event root's focus ownership.
  bool HasFocusedInputEditor(int32_t root_id) const {
    return input_focused_editor_sign_ != 0 &&
           input_focused_event_root_ == root_id;
  }
  // Notify Compose of native root availability without changing input
  // ownership.
  void NotifyInputRootStateChanged(int32_t root_id, bool attached,
                                   bool focused);
  void RequestInputFocus(int32_t anchor_sign, bool focused,
                         const std::string &request_token) override;
  // Returns RawInputExclusive when enabled, otherwise the cached behavior.
  uint32_t GetCachedPlatformEventBehavior() const {
    return event_handler_->EventBehavior();
  }
  const std::vector<float> &GetCachedConsumeSlideEventAngles() const {
    return event_handler_->ConsumeSlideEventAngles();
  }
  // Dispatch a longpress recognized by the platform layer. The event payload is
  // derived from the active platform pointer state in PlatformEventHandler.
  void DispatchPlatformLongPress();
  // Dispatch a tap recognized by the platform layer. The event payload is
  // derived from the pending platform pointer state in PlatformEventHandler.
  void DispatchPlatformTap();
  void DispatchPlatformTap(bool allow_tap);
  // Caches preflight behavior for the next pointer-down sequence on this root.
  uint32_t HitTestAndCachePlatformEventBehavior(int32_t event_target_root_id,
                                                float point_x, float point_y);
  // Returns [hit target sign, renderer host sign] for platform-side caching.
  std::array<int32_t, 2> GetPlatformEventTargetInfo() const;
  bool CanRespondPlatformFocus();
  // Send event to the target element.
  void SendEvent(int32_t target_id, fml::RefPtr<event::Event> event);
  // Send a global event payload; the runtime wraps it as one listener argument.
  void SendGlobalEvent(const std::string &name, const lepus::Value &params);
  // Update pseudo statuses for a batch of target elements.
  void UpdatePseudoStatuses(std::vector<event::PseudoStatusChange> changes);
  // Get PlatformEventEmitter instance.
  PlatformEventEmitter *GetEventEmitter();
  // Get PlatformEventTargetHelper instance.
  PlatformEventTargetHelper *GetEventTargetHelper();
  // Get [x, y, width, height] in the page root's platform layout units.
  std::vector<float> GetRectToLynxView(int32_t id);
  // Update the platform event bundle of the target element.
  void UpdatePlatformEventBundle(int32_t id, PlatformEventBundle bundle);
  // Get the platform event bundle of the target element.
  const PlatformEventBundle *GetPlatformEventBundle(int32_t id) const;
  void SetEventThroughConfig(
      bool enable_event_through,
      bool enable_event_through_inherit_from_page) override;
  const PlatformEventThroughConfig &GetEventThroughConfig() const {
    return event_through_config_;
  }
  void UpdateTextEventTargetRanges(
      int32_t id, std::vector<PlatformTextEventTargetRange> ranges);
  const std::vector<PlatformTextEventTargetRange> *GetTextEventTargetRanges(
      int32_t text_sign) const {
    auto it = text_event_target_ranges_.find(text_sign);
    return it != text_event_target_ranges_.end() ? &it->second : nullptr;
  }
  // Ensure the event target tree for the given root is available. It rebuilds
  // only when the cached tree is missing or dirty, and refreshes scroll
  // offsets.
  fml::RefPtr<PlatformEventTarget> EnsureEventTargetTree(
      int32_t root_id, bool refresh_scroll_offsets = true);
  void ScheduleEnsureEventTargetTree(int32_t root_id);
  bool HasScheduledEventTargetTreeUpdate() const {
    return scheduled_event_target_tree_update_.load();
  }
  fml::RefPtr<PlatformEventTarget> ReconstructEventTargetTreeRecursively();
  bool IsEventTargetRootDirty(int32_t root_id) const;
  std::vector<int32_t> CollectMeaningfulPaintingAreaRecords();
  // Add the target element to the exposure target map.
  void AddPlatformEventTargetToExposure(
      const fml::RefPtr<PlatformEventTarget> &target,
      const lepus::Value &option);
  // Remove the target element from the exposure target map.
  void RemovePlatformEventTargetFromExposure(
      const fml::RefPtr<PlatformEventTarget> &target,
      const lepus::Value &option);
  void SetPlatformEventRootActive(int32_t root_id, bool active);
  void SetPlatformEventRootOffset(int32_t root_id, float offset_x,
                                  float offset_y);
  void StopExposure(const lepus::Value &options);
  void ResumeExposure();
  // Recheck positionchange targets after layout or scroll offsets change.
  void RequestPositionChangeCheck();
  // Refresh positions before input callbacks consume them.
  void DispatchPositionChangeEvents();
  int GetExposureIntervalMs() const;
  // Invoke the method of the ui element.
  void InvokeUIMethod(
      int32_t id, const std::string &method, const lepus::Value &params,
      base::MoveOnlyClosure<void, int32_t, const pub::Value &> callback);

  // Get the location of the root view on the screen.
  virtual void GetRootViewLocationOnScreen(float location[2]) {}

  // Get the size of the screen.
  virtual void GetScreenSize(float size[2]) {}

  // Get the scroll offset of the platform renderer host.
  virtual void GetPlatformRendererScrollOffset(int32_t sign, float offset[2]) {}

  virtual PlatformTextEventTargetRegions GetTextEventTargetRegions(
      int32_t text_id) {
    return {};
  }

  // Whether the platform renderer host is scrollable.
  virtual bool IsPlatformRendererScrollable(int32_t sign) { return false; }

  bool IsNativePaintingCtxPlatformRef() override { return true; }

 protected:
  void PublishPlatformEventRootOffset(
      int32_t root_id, std::optional<std::array<float, 2>> offset);

  virtual bool RequestRootFocus(int32_t sign, bool focused) { return false; }

  // Query on the platform thread. Returns content, padding, border and margin
  // quads with the root's platform position, or an empty result when
  // unavailable. Shared by platform GetTransformValue overrides.
  std::vector<float> GetTransformValueForEventTarget(
      int32_t sign, const std::vector<float> &offsets);

  virtual void NotifyNodeReady(const std::vector<int32_t> &) {}

  bool TryInvokePlatformRendererUIMethod(
      int32_t id, const std::string &method, const lepus::Value &params,
      base::MoveOnlyClosure<void, int32_t, const pub::Value &> &callback);

  virtual void InvokePlatformViewUIMethod(
      int32_t id, const std::string &method, const lepus::Value &params,
      base::MoveOnlyClosure<void, int32_t, const pub::Value &> callback);
  virtual void DestroyImageOnPlatformThread(int32_t image_key) {}

  void RebuildSubLayers(const fml::RefPtr<PlatformRenderer> &renderer,
                        const base::InlineVector<int, 16> &new_children);
  bool EnsureEventTargetTreeForTarget(int32_t target_id,
                                      bool refresh_scroll_offsets = true);
  int32_t GetEventTargetRootIdForRenderer(int32_t renderer_id);
  void MarkEventTargetTreeDirty(int32_t renderer_id);
  void MarkEventTargetRootDirty(int32_t root_id);
  void ClearEventTargetRootDirty(int32_t root_id);
  fml::RefPtr<PlatformEventTarget> ReconstructEventTargetTreeForRoot(
      int32_t root_id);

  std::unique_ptr<PlatformRendererFactory> view_factory_;
  base::InlineOrderedFlatMap<int32_t, fml::RefPtr<PlatformRenderer>, 64>
      renderers_;
  std::shared_ptr<shell::LynxActor<shell::LynxEngine>> engine_actor_{nullptr};
  PlatformEventThroughConfig event_through_config_;
  std::unique_ptr<PlatformEventHandler> event_handler_ =
      std::make_unique<PlatformEventHandler>(this);
  int32_t input_focused_event_root_{0};
  // The native editor owned by the current or pending focus request.
  int32_t input_focused_editor_sign_{0};
  // Invalidates late UI-method replies after a newer request or root teardown.
  uint64_t input_focus_request_id_{0};
  std::unique_ptr<PlatformEventEmitter> event_emitter_ =
      std::make_unique<PlatformEventEmitter>(this);
  std::unique_ptr<PlatformEventTargetHelper> event_target_helper_ =
      std::make_unique<PlatformEventTargetHelper>(this);
  fml::RefPtr<fml::TaskRunner> event_target_task_runner_;
  std::shared_ptr<PlatformEventTargetExposure> event_target_exposure_;
  PlatformPositionChangeObserver position_change_observer_;
  base::InlineOrderedFlatMap<int32_t, PlatformEventBundle, 64>
      platform_event_bundles_;
  base::InlineOrderedFlatMap<int32_t, std::vector<PlatformTextEventTargetRange>,
                             4>
      text_event_target_ranges_;
  std::atomic_bool scheduled_event_target_tree_update_{false};
  std::atomic_bool destroyed_{false};
  std::unordered_set<int32_t> dirty_event_root_ids_;
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_UI_WRAPPER_PAINTING_NATIVE_PAINTING_CONTEXT_PLATFORM_REF_H_
