// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_UI_WRAPPER_PAINTING_PLATFORM_RENDERER_H_
#define CORE_RENDERER_UI_WRAPPER_PAINTING_PLATFORM_RENDERER_H_

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/include/closure.h"
#include "base/include/fml/memory/ref_counted.h"
#include "base/include/fml/memory/ref_ptr.h"
#include "base/include/fml/memory/weak_ptr.h"
#include "base/include/vector.h"
#include "core/public/platform_renderer_type.h"
#include "core/public/prop_bundle.h"
#include "core/public/pub_value.h"
#include "core/renderer/utils/base/base_def.h"
#include "core/renderer/web_positioning.h"
#include "gfx/geometry/matrix44.h"
#include "gfx/geometry/rounded_clip.h"

namespace lynx::lepus {
class Value;
}

namespace lynx::tasm {

class DisplayList;
class PropBundle;
class PlatformExtraBundle;

// A paint layer can follow a different set of scroll views than its native
// parent. Coordinates are relative to the layer before its CSS transform.
struct ScrollProjection {
  std::array<float, 2> offset{};
  // Left, top, right and bottom relative to the untransformed border box.
  std::optional<std::array<float, 4>> clip;
  bool clip_self_only{false};
  // Source geometry changes with the display list. A scroll tick moves
  // only the origins, in the same local space as the rectangular clip.
  using Point = std::array<float, 2>;
  using Outline = std::vector<Point>;
  struct RoundedClips {
    std::vector<Point> origins;
    std::vector<gfx::RoundedClip> shapes;
    // Only backends that require a single mask materialize a contour.
    const Outline* outline{nullptr};
  };
  bool shapes_changed{false};
  const RoundedClips* rounded{nullptr};

  const Outline* GetOutline() const {
    return rounded ? rounded->outline : nullptr;
  }

  bool Contains(float x, float y) const;
};

// Published and consumed on the platform thread. Position is in the parent
// content coordinates, excluding CSS transforms and parent scrolling.
struct PlatformRendererState {
  std::optional<std::array<float, 2>> layout_position;
  // Only scrolling hosts publish an offset, including when both axes are zero.
  std::optional<std::array<float, 2>> scroll_offset;
  std::array<float, 2> sticky_offset = {0.f, 0.f};
  // Unknown membership preserves behavior for hosts that do not publish state.
  std::optional<bool> is_on_tree;
  // Back-to-front drawing order among siblings, published by the native parent.
  std::optional<int32_t> sibling_order;
  // Complete local-to-parent View transform, replacing the CSS transform when
  // a native component also transforms its child host.
  std::unique_ptr<gfx::Matrix44> view_transform;
  // Native host bounds before applying the view transform.
  std::optional<std::array<float, 2>> view_size;
};

// Only the scroll position crosses threads. Point conversion on the engine
// thread must never access a platform renderer or its UI-thread state.
using ScrollOffsetSnapshot = std::atomic<std::array<float, 2>>;

// Initialization metadata consumed only by the C++ PlatformRenderer creation
// path. Platform-specific props should still be passed through PropBundle.
struct PlatformRendererInitConfig {
  int32_t fragment_parent_id = -1;
  bool is_direct_child_of_compatible_component = false;
  std::shared_ptr<ScrollOffsetSnapshot> scroll_offset;
};

// Abstract base class for platform-specific UI rendering operations.
// Provides a common interface for cross-platform UI element management.
class PlatformRenderer : public fml::RefCountedThreadSafeStorage,
                         public fml::EnableWeakFromThis<PlatformRenderer> {
 public:
  ~PlatformRenderer() override = default;
  // Update the display list for this renderer
  virtual void UpdateDisplayList(DisplayList display_list) = 0;

  // Update attribute bundle for this renderer. Default implementation is
  // provided in PlatformRendererImpl.
  virtual void UpdateAttributes(const fml::RefPtr<PropBundle>& attributes) = 0;
  // Add a child renderer
  virtual void AddChild(fml::RefPtr<PlatformRenderer> child,
                        int index = -1) = 0;

  virtual void OnRebuildSubRenderers() {}

  // Remove this renderer from its parent
  virtual void RemoveFromParent() = 0;

  // Get the unique identifier for this renderer
  virtual int GetId() const = 0;

  virtual const base::InlineVector<fml::RefPtr<PlatformRenderer>,
                                   kChildrenInlineVectorSize>&
  Children() const = 0;

  virtual base::String GetExtendedRendererTagName() const = 0;

  const PlatformRendererState* GetPlatformState() const {
    return &platform_state_;
  }
  // The host moves in its parent's content space. Its own scroll offset
  // affects only descendants, even when the host itself is projected.
  virtual const ScrollProjection* GetScrollProjection() const {
    return nullptr;
  }
  float GetPlatformPosition(int axis, float fallback) const {
    const auto& position = platform_state_.layout_position;
    float value = (position ? (*position)[axis] : fallback) +
                  platform_state_.sticky_offset[axis];
    if constexpr (kSupportsWebPositioning) {
      if (const auto* projection = GetScrollProjection()) {
        value += projection->offset[axis];
      }
    }
    return value;
  }
  void UpdateLayoutPosition(float x, float y) {
    platform_state_.layout_position = {x, y};
  }
  void UpdateScrollOffset(float x, float y) {
    if (kSupportsWebPositioning && platform_state_.scroll_offset &&
        (*platform_state_.scroll_offset)[0] == x &&
        (*platform_state_.scroll_offset)[1] == y)
      return;
    platform_state_.scroll_offset = {x, y};
    if constexpr (kSupportsWebPositioning) OnScrollOffsetChanged();
  }
  void UpdateViewTransform(const float* matrix) {
    if (!matrix) {
      platform_state_.view_transform.reset();
      return;
    }
    if (!platform_state_.view_transform) {
      platform_state_.view_transform = std::make_unique<gfx::Matrix44>();
    }
    // Embed the projected 2D homography, so inversion preserves perspective.
    *platform_state_.view_transform = gfx::Matrix44(
        matrix[0], matrix[1], 0, matrix[2], matrix[3], matrix[4], 0, matrix[5],
        0, 0, 1, 0, matrix[6], matrix[7], 0, matrix[8]);
  }
  void UpdateViewSize(float width, float height) {
    platform_state_.view_size = {width, height};
  }
  void ClearViewSize() { platform_state_.view_size.reset(); }
  void UpdateStickyOffset(float x, float y, bool sticky) {
    platform_state_.sticky_offset =
        sticky ? std::array<float, 2>{x, y} : std::array<float, 2>{0.f, 0.f};
  }
  void UpdateSiblingOrder(int32_t order) {
    platform_state_.sibling_order = order;
  }
  void UpdateIsOnTree(bool is_on_tree) {
    if (!is_on_tree) {
      const bool was_scrolled = platform_state_.scroll_offset.has_value();
      platform_state_ = {};
      if (kSupportsWebPositioning && was_scrolled) OnScrollOffsetChanged();
    }
    platform_state_.is_on_tree = is_on_tree;
  }
  // Logical removal resets geometry; the native parent owns membership and
  // order.
  void ClearPlatformState() {
    platform_state_.layout_position.reset();
    if (platform_state_.scroll_offset) {
      platform_state_.scroll_offset.reset();
      if constexpr (kSupportsWebPositioning) OnScrollOffsetChanged();
    }
    platform_state_.sticky_offset = {0.f, 0.f};
    platform_state_.view_transform.reset();
    ClearViewSize();
  }

  // Invoke a UI method on the platform renderer host. Return true only when the
  // renderer handled the method and will own the callback; return false to let
  // the caller fall back to the platform UI implementation.
  virtual bool InvokeUIMethod(
      const std::string& method, const lepus::Value& params,
      base::MoveOnlyClosure<void, int32_t, const pub::Value&>& callback) {
    return false;
  }

  void ReleaseSelf() const override = 0;

 protected:
  virtual void OnScrollOffsetChanged() {}

 private:
  PlatformRendererState platform_state_;
};

// Factory interface for creating platform-specific renderers
class PlatformRendererFactory {
 public:
  virtual ~PlatformRendererFactory() = default;

  // Create a new platform renderer with the given ID
  virtual fml::RefPtr<PlatformRenderer> CreateRenderer(
      int id, PlatformRendererType type,
      const fml::RefPtr<PropBundle>& init_data,
      const PlatformRendererInitConfig& init_config =
          PlatformRendererInitConfig()) = 0;

  virtual fml::RefPtr<PlatformRenderer> CreateExtendedRenderer(
      int id, const base::String& tag_name,
      const fml::RefPtr<PropBundle>& init_data,
      const PlatformRendererInitConfig& init_config =
          PlatformRendererInitConfig()) = 0;
};

}  // namespace lynx::tasm

#endif  // CORE_RENDERER_UI_WRAPPER_PAINTING_PLATFORM_RENDERER_H_
