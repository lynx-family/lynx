// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_EVENT_TARGET_HELPER_H_
#define CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_EVENT_TARGET_HELPER_H_

#include <array>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "base/include/vector.h"
#include "core/renderer/dom/fragment/event/platform_event_target.h"
#include "core/value_wrapper/value_impl_lepus.h"

namespace lynx {
namespace tasm {
class PlatformRendererImpl;
class NativePaintingCtxPlatformRef;

enum class CoordinateSpace { kScreen, kWindow };

// Shared conversion for event-target state and native host synchronization.
LynxEventPropStatus EventPropValueToStatus(const lepus::Value& value);

// Keep partial hit-slop updates in the snapshot used to rebuild event targets.
void MergeHitSlopEventProp(PlatformEventBundle* bundle,
                           const PlatformEventBundle* previous);

class PlatformEventTargetHelper {
 public:
  explicit PlatformEventTargetHelper(NativePaintingCtxPlatformRef* platform_ref)
      : platform_ref_(platform_ref) {}

  fml::RefPtr<PlatformEventTarget> GetRootEventTarget();
  fml::RefPtr<PlatformEventTarget> GetEventTarget(int32_t id);
  const auto& GetEventTargets() const { return event_targets_; }
  void RefreshScrollOffsets();
  void RefreshScrollOffsets(const fml::RefPtr<PlatformEventTarget>& root);
  void ClearEventTargets();
  void InvalidateScrollContainerCache(int32_t sign);
  // Remove cached targets belonging to an event root.
  void RemoveEventTargetsInEventRoot(int32_t root_id);
  bool IsActiveEventRoot(int32_t root_id) const;
  void AddActiveEventRoot(int32_t root_id);
  fml::RefPtr<PlatformEventTarget> RemoveActiveEventRoot(int32_t root_id);
  void ClearActiveEventRoots();
  bool SetEventRootOffsetToPageRoot(int32_t root_id, float offset_x,
                                    float offset_y);
  bool SetEventRootSize(int32_t root_id, float width, float height);
  fml::RefPtr<PlatformEventTarget> GetEventRootTree(int32_t root_id) const;
  void SetEventRootTree(int32_t root_id,
                        const fml::RefPtr<PlatformEventTarget>& root);
  const std::unordered_set<int32_t>& GetActiveEventRootIds() const {
    return active_event_root_ids_;
  }
  const auto& GetEventRootTrees() const { return event_target_trees_; }

  fml::RefPtr<PlatformEventTarget> ReconstructEventTargetTreeRecursively(
      fml::RefPtr<PlatformRendererImpl> page_renderer);

  bool TargetIsParentOfAnotherTarget(
      const fml::RefPtr<PlatformEventTarget>& target,
      const fml::RefPtr<PlatformEventTarget>& another);

  // point: [x, y]
  // Returns false if a transform in the path is not invertible.
  bool ConvertPointFromAncestorToDescendant(
      float res[2], const fml::RefPtr<PlatformEventTarget>& ancestor,
      const fml::RefPtr<PlatformEventTarget>& descendant, float point[2]);

  void ConvertPointFromDescendantToAncestor(
      float res[2], const fml::RefPtr<PlatformEventTarget>& descendant,
      const fml::RefPtr<PlatformEventTarget>& ancestor, float point[2]);

  void ConvertPointFromTargetToAnotherTarget(
      float res[2], const fml::RefPtr<PlatformEventTarget>& target,
      const fml::RefPtr<PlatformEventTarget>& another, float point[2]);

  void ConvertPointFromTargetToRootTarget(
      float res[2], const fml::RefPtr<PlatformEventTarget>& target,
      float point[2]);

  void ConvertPointFromTargetToPageRootTarget(
      float res[2], const fml::RefPtr<PlatformEventTarget>& target,
      float point[2]);

  void ConvertPointFromTargetToScreen(
      float res[2], const fml::RefPtr<PlatformEventTarget>& target,
      float point[2]);

  // rect: [left, top, right, bottom]
  void ConvertRectFromAncestorToDescendant(
      float res[4], const fml::RefPtr<PlatformEventTarget>& ancestor,
      const fml::RefPtr<PlatformEventTarget>& descendant, float rect[4]);

  void ConvertRectFromDescendantToAncestor(
      float res[4], const fml::RefPtr<PlatformEventTarget>& descendant,
      const fml::RefPtr<PlatformEventTarget>& ancestor, float rect[4]);

  void ConvertRectFromTargetToAnotherTarget(
      float res[4], const fml::RefPtr<PlatformEventTarget>& target,
      const fml::RefPtr<PlatformEventTarget>& another, float rect[4]);

  void ConvertRectFromTargetToRootTarget(
      float res[4], const fml::RefPtr<PlatformEventTarget>& target,
      float rect[4]);

  // Returns false if the target is not in an event target tree.
  bool ConvertRectFromTargetToPageRootTarget(
      float res[4], const fml::RefPtr<PlatformEventTarget>& target,
      float rect[4]);

  void ConvertRectFromTargetToScreen(
      float res[4], const fml::RefPtr<PlatformEventTarget>& target,
      float rect[4]);

  bool CheckViewportIntersectWithRatio(float rect[4], float another[4],
                                       float ratio);

  bool GetTreeRootOffsetToPageRootTarget(
      const fml::RefPtr<PlatformEventTarget>& target, float offset[2]);

  void OffsetPoint(float point[2], const float offset[2]);
  void OffsetRect(float rect[4], const float offset[2]);

  void SetLayoutsUnitPerPx(float layouts_unit_per_px) {
    layouts_unit_per_px_ = layouts_unit_per_px;
  }

  float GetLayoutsUnitPerPx() const { return layouts_unit_per_px_; }

  void SetPhysicalPixelsPerLayoutUnit(float physical_pixels_per_layout_unit) {
    physical_pixels_per_layout_unit_ = physical_pixels_per_layout_unit;
  }
  float GetPhysicalPixelsPerLayoutUnit() const {
    return physical_pixels_per_layout_unit_;
  }

  void SetScreenWidthForRpx(float screen_width) {
    layouts_unit_per_rpx_ = screen_width / 750.f;
  }
  float GetLayoutsUnitPerRpx() const { return layouts_unit_per_rpx_; }

  using RootOrigin = std::optional<std::array<float, 2>>;
  using RootOrigins = base::InlineOrderedFlatMap<int32_t, RootOrigin, 2>;
  bool GetRootViewLocationOnScreen(float location[2],
                                   int32_t root_id = kRootId);
  const float* GetCachedRootOrigin(int32_t root_id, CoordinateSpace space,
                                   const float page_origin[2],
                                   RootOrigins& origins) const;
  // Uses the same coordinate units as the display list and pointer events:
  // physical pixels on Android, points on iOS, and vp on Harmony.
  void GetScreenSize(float size[2]);
  void GetPlatformRendererScrollOffset(int32_t sign, float offset[2]);

  void InvokeMethod(
      int32_t id, const std::string& method, const lepus::Value& params,
      base::MoveOnlyClosure<void, int32_t, const lepus::Value&> callback);

 private:
  bool IsScrollContainer(PlatformRendererType type, int32_t sign);

  void ApplyEventBundle(const fml::RefPtr<PlatformEventTarget>& target,
                        const PlatformEventBundle* bundle);
  void AppendInlineTextEventTargets(
      const fml::RefPtr<PlatformEventTarget>& text_target);
  void RefreshScrollOffsetsRecursively(
      const fml::RefPtr<PlatformEventTarget>& target);
  fml::RefPtr<PlatformEventTarget> GetTreeRoot(
      const fml::RefPtr<PlatformEventTarget>& target);
  fml::RefPtr<PlatformEventTarget> ReconstructEventTargetTreeRecursively(
      fml::RefPtr<PlatformRendererImpl> page_renderer, int32_t tree_root_id);
  void UpdateExposureTargetRegistration(
      const fml::RefPtr<PlatformEventTarget>& target, bool has_custom_event,
      bool has_global_event);

  // owned by NativePaintingCtxPlatformRef
  NativePaintingCtxPlatformRef* platform_ref_{nullptr};
  // map from id to the EventTarget.
  std::unordered_map<int32_t, fml::RefPtr<PlatformEventTarget>> event_targets_;
  std::unordered_set<int32_t> active_event_root_ids_;
  // map from tree root id to the root EventTarget of each event target tree.
  std::unordered_map<int32_t, fml::RefPtr<PlatformEventTarget>>
      event_target_trees_;
  struct EventRootGeometry {
    std::optional<std::array<float, 2>> offset_to_page_root;
    std::optional<std::array<float, 2>> size;
  };
  std::unordered_map<int32_t, EventRootGeometry> event_root_geometry_;
  // Layout units per CSS px, not the device pixel ratio. Native UI rendering
  // uses density on Android and 1 on iOS/Harmony.
  float layouts_unit_per_px_{1.0f};
  // Physical pixels per layout unit: 1 on Android, density on iOS/Harmony.
  // Multiplying this by layouts_unit_per_px_ gives the device pixel ratio.
  float physical_pixels_per_layout_unit_{1.0f};
  // Derived from LynxEnvConfig's final page screen width, not the physical
  // screen bounds used by exposure. Updated through the UI operation queue.
  float layouts_unit_per_rpx_{0.f};
  // Keep platform query results across event-tree rebuilds until the renderer
  // is destroyed. Cache both scrollable and non-scrollable hosts.
  std::unordered_map<int32_t, bool> scroll_container_cache_;
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_DOM_FRAGMENT_EVENT_PLATFORM_EVENT_TARGET_HELPER_H_
