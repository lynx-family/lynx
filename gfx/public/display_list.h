// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef GFX_PUBLIC_DISPLAY_LIST_H_
#define GFX_PUBLIC_DISPLAY_LIST_H_

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <utility>

#include "base/include/auto_create_optional.h"
#include "base/include/fml/memory/ref_ptr.h"
#include "base/include/vector.h"
#include "core/renderer/ui_wrapper/painting/public/paint_image.h"
#include "gfx/public/path.h"

namespace lynx {
namespace tasm {

// NOTE: This enum is serialized into the cross-platform DisplayList protocol.
// Any addition/renumbering MUST be synchronized with all consumers
// (C++/Android/iOS/etc.). Consumers MUST tolerate unknown op types by
// skipping the corresponding fixed-size DisplayListItem.
enum class DisplayListOpType : int32_t {
  kBegin = 0,
  kEnd = 1,
  kFill = 2,
  kDrawView = 3,
  kText = 6,
  kImage = 7,
  kCustom = 8,
  kBorder = 9,
  kClipRect = 10,
  kRecordBox = 11,
  kLinearGradient = 12,
  kBoxShadow = 13,
  kBackgroundImage = 14,
  kRadialGradient = 15,
  kClipPath = 17,
  kConicGradient = 18,
};

enum class DisplayListSubtreePropertyOpType : int32_t {
  kTransform = 0,
  kOpacity = 1,
  kFilter = 2,
  kClipPath = 3,
};

// Serialized background sizing modes. Keep these values in sync with platform
// readers. Values 0-3 preserve the previous auto-axis encoding.
enum class BackgroundSizeMode : int32_t {
  kResolved = 0,
  kAutoWidth = 1,
  kAutoHeight = 2,
  kAutoBoth = 3,
  kCover = 4,
  kContain = 5,
};

enum class DisplayListOpCategory : int8_t {
  kContent = 0,
  kSubtreeProperty = 1,
};

template <DisplayListOpCategory category>
struct DisplayListOpCategoryTraits {
  using OpType = DisplayListOpType;
};

template <>
struct DisplayListOpCategoryTraits<DisplayListOpCategory::kSubtreeProperty> {
  using OpType = DisplayListSubtreePropertyOpType;
};

/**
 * @brief DisplayList is a data structure that stores the display list of a
 * fragment.
 *
 * The DisplayList separates content operations from subtree-influencing group
 * properties (transform, opacity, filter, clip-path) to optimize animation
 * performance.
 * Group
 * properties affect the entire subtree and only apply to owner layers, making
 * them special operations that can be updated independently.
 *
 * Data Layout:
 * - content_items_: Array of DisplayListItem structs (fixed-size, tagged union)
 * - content_data_: Trailing variable-length data region (gradient colors/stops)
 * - subtree_properties_: Subtree-influencing group properties
 */

extern "C" {
typedef struct SubtreeProperty {
  DisplayListSubtreePropertyOpType type;
  union Data {
    float transform[16];
    float opacity;
    struct {
      int32_t type;
      float amount;
    } filter;
    struct {
      // UINT32_MAX clears the owner layer's clip.
      uint32_t path_index;
      gfx::PathFillRule fill_rule;
      float x;
      float y;
    } clip_path;
  } data;
} SubtreeProperty;

// Once the size and offset changed, should change all related buffer based
// operations. (e.g. On android we use this in DirectByteBuffer to sync data.)
static_assert(sizeof(SubtreeProperty) == 68,
              "SubtreeProperty size must be 68 bytes (4 + 64)");
static_assert(offsetof(SubtreeProperty, type) == 0,
              "type field must be at offset 0");
static_assert(offsetof(SubtreeProperty, data) == 4,
              "data field must be at offset 4");
static_assert(offsetof(SubtreeProperty, data.transform) == 4,
              "transform array must start at offset 4");
static_assert(offsetof(SubtreeProperty, data.opacity) == 4,
              "opacity must be at offset 4 (union shared)");
static_assert(offsetof(SubtreeProperty, data.filter.type) == 4,
              "filter.type must be at offset 4 (union shared)");
static_assert(offsetof(SubtreeProperty, data.filter.amount) == 8,
              "filter.amount must be at offset 8");
static_assert(offsetof(SubtreeProperty, data.clip_path.path_index) == 4);
static_assert(offsetof(SubtreeProperty, data.clip_path.fill_rule) == 8);
static_assert(offsetof(SubtreeProperty, data.clip_path.x) == 12);
static_assert(offsetof(SubtreeProperty, data.clip_path.y) == 16);
static_assert(std::is_standard_layout<SubtreeProperty>::value,
              "SubtreeProperty must be standard layout for JNI");
static_assert(
    std::is_trivially_copyable<SubtreeProperty>::value,
    "SubtreeProperty must be trivially copyable for DirectByteBuffer");

// Only independent movement or clipping needs extra display list data.
// The common case is one viewport. A sticky box adds one range per axis
// with a non-auto inset. Only rounded clips append a pair of radius
// records. All payloads fit in the same 24-byte record.
struct ScrollParent {
  enum class Mode : int32_t {
    kFollow,        // The paint parent does not scroll with this viewport.
    kCompensate,    // The paint parent scrolls but this layer must stay put.
    kClipOnly,      // Only some children inherit the native clip.
    kOverflowClip,  // A non-scrolling ancestor. May have no native layer.
    kStickyX,
    kStickyY,
    kCancelStickyX,
    kCancelStickyY,
    kRadiiX,  // Follow a viewport, in top-left through bottom-left order.
    kRadiiY,
    kAncestorStickyX,  // Movement already inherited from the paint parent.
    kAncestorStickyY,
  };

  struct Viewport {
    float x, y, width, height;
  };
  struct StickyRange {
    // Scroll offsets where the start/end edges touch the sticky view
    // rectangle, and the translations allowed by the containing block.
    float start, end, min_shift, max_shift;

    float Shift(float position) const {
      return std::clamp(position - std::clamp(position, end, start), min_shift,
                        max_shift);
    }
  };

  int32_t id;
  Mode mode;
  union {
    Viewport viewport;
    StickyRange sticky;
    std::array<float, 4> radii;
  };

  ScrollParent() = default;
  ScrollParent(int32_t id, Mode mode, float x, float y, float w, float h)
      : id(id), mode(mode), viewport{x, y, w, h} {}
  ScrollParent(int32_t id, Mode mode, StickyRange range)
      : id(id), mode(mode), sticky(range) {}

  static ScrollParent Radii(int32_t id, Mode mode,
                            std::array<float, 4> values) {
    ScrollParent item;
    item.id = id;
    item.mode = mode;
    item.radii = values;
    return item;
  }

  bool IsSticky() const {
    return (mode >= Mode::kStickyX && mode <= Mode::kCancelStickyY) ||
           mode == Mode::kAncestorStickyX || mode == Mode::kAncestorStickyY;
  }
  int StickyAxis() const {
    return mode == Mode::kStickyX || mode == Mode::kCancelStickyX ||
                   mode == Mode::kAncestorStickyX
               ? 0
               : 1;
  }
  bool IsRadii() const {
    return mode == Mode::kRadiiX || mode == Mode::kRadiiY;
  }
  bool HasClip() const {
    return mode <= Mode::kOverflowClip && mode != Mode::kCompensate;
  }
  // A stationary scrollport (including the page) has no scroll source.
  // Complement its id to keep nested stationary scrollports distinct.
  bool NeedsSource() const {
    return mode != Mode::kOverflowClip && !IsRadii() && id >= 0;
  }

  bool operator==(const ScrollParent& other) const {
    if (id != other.id || mode != other.mode) return false;
    if (IsRadii()) return radii == other.radii;
    if (IsSticky()) {
      return sticky.start == other.sticky.start &&
             sticky.end == other.sticky.end &&
             sticky.min_shift == other.sticky.min_shift &&
             sticky.max_shift == other.sticky.max_shift;
    }
    return viewport.x == other.viewport.x && viewport.y == other.viewport.y &&
           viewport.width == other.viewport.width &&
           viewport.height == other.viewport.height;
  }
};
static_assert(sizeof(ScrollParent) == 24);
static_assert(std::is_trivially_copyable<ScrollParent>::value);

// A local split clips each child to the scrollport's padding edge. Keep
// the outer viewport on the host unless a descendant also escapes it.
enum class ScrollClipSplit : uint8_t { kNone, kAll, kLocal };

typedef struct DisplayListItem {
  DisplayListOpType type;  // 4 bytes, offset 0
  union Payload {
    struct {
      int32_t id;
      int32_t type;
      float x;
      float y;
      float w;
      float h;
      int32_t overflow_x;
      int32_t overflow_y;
      int32_t is_layout_only;
      uint32_t scroll_parent_offset;
      uint16_t scroll_parent_count;
      uint8_t is_scroll_container;
      uint8_t split_scroll_clip;
      float scroll_content_width;
      float scroll_content_height;
    } begin;
    struct {
      uint32_t color;
      int32_t clip_index;
    } fill;
    struct {
      int32_t view_id;
      float offset_x;
      float offset_y;
    } draw_view;
    struct {
      int32_t text_id;
      int32_t box_index;
    } text;
    struct {
      int32_t image_id;
      int32_t box_index;
    } image;
    struct {
      int32_t image_id;
      int32_t tiling_index;
      int32_t clip_index;
      int32_t repeat_x;
      int32_t repeat_y;
      // Lengths and percentages are resolved in tiling_index. Other modes
      // retain a fallback box until the consumer has intrinsic image sizes.
      BackgroundSizeMode size_mode;
      // Percentage position coefficients (percentage / 100), or 0 for lengths.
      float position_x;
      float position_y;
    } background_image;
    struct {
      int32_t out_index;
      int32_t inner_index;
      uint32_t colors[4];
      int32_t styles[4];
    } border;
    struct {
      float x;
      float y;
      float w;
      float h;
      float radii[8];
      uint32_t has_radii;
    } record_box;
    struct {
      float x;
      float y;
      float w;
      float h;
      float radii[8];
      uint32_t has_radii;
    } clip_rect;
    struct {
      uint32_t path_index;
      gfx::PathFillRule fill_rule;
      float x;
      float y;
    } clip_path;
    struct {
      uint32_t color_count_offset;
      uint32_t color_count;
      uint32_t stop_count_offset;
      uint32_t stop_count;
      int32_t tiling_index;
      int32_t clip_index;
      int32_t repeat_x;
      int32_t repeat_y;
      float angle;
      // Zero preserves legacy fills; positive values reference box index + 1.
      int32_t inner_clip_index_plus_one;
    } linear_gradient;
    struct {
      uint32_t color_count_offset;
      uint32_t color_count;
      uint32_t stop_count_offset;
      uint32_t stop_count;
      int32_t tiling_index;
      int32_t clip_index;
      int32_t repeat_x;
      int32_t repeat_y;
      float center_x;
      float center_y;
      union {
        float radius_x;
        float angle;  // Conic: clockwise CSS degrees, zero at the top.
      };
      float radius_y;
    } radial_gradient, conic_gradient;
    struct {
      int32_t shadow_box_index;
      int32_t clip_box_index;
      uint32_t color;
      float blur_radius;
      int32_t clip_mode;
    } box_shadow;
  } payload;
} DisplayListItem;

// DisplayListItem is exposed to platform code as a DirectByteBuffer. Keep this
// ABI in sync with every platform reader.
static_assert(sizeof(DisplayListItem) == 56,
              "DisplayListItem size must be 56 bytes");
static_assert(offsetof(DisplayListItem, payload.conic_gradient.angle) == 44);
static_assert(alignof(DisplayListItem) == alignof(int32_t),
              "DisplayListItem alignment must match its 32-bit fields");
static_assert(offsetof(DisplayListItem, type) == 0,
              "type field must be at offset 0");
static_assert(offsetof(DisplayListItem, payload) == 4,
              "payload must start at offset 4");
static_assert(offsetof(DisplayListItem, payload.begin.id) == 4);
static_assert(offsetof(DisplayListItem, payload.begin.type) == 8);
static_assert(offsetof(DisplayListItem, payload.begin.x) == 12);
static_assert(offsetof(DisplayListItem, payload.begin.y) == 16);
static_assert(offsetof(DisplayListItem, payload.begin.w) == 20);
static_assert(offsetof(DisplayListItem, payload.begin.h) == 24);
static_assert(offsetof(DisplayListItem, payload.begin.overflow_x) == 28);
static_assert(offsetof(DisplayListItem, payload.begin.overflow_y) == 32);
static_assert(offsetof(DisplayListItem, payload.begin.is_layout_only) == 36);
static_assert(offsetof(DisplayListItem, payload.begin.scroll_parent_offset) ==
              40);
static_assert(offsetof(DisplayListItem, payload.begin.scroll_parent_count) ==
              44);
static_assert(offsetof(DisplayListItem, payload.begin.is_scroll_container) ==
              46);
static_assert(offsetof(DisplayListItem, payload.begin.split_scroll_clip) == 47);
static_assert(offsetof(DisplayListItem, payload.begin.scroll_content_width) ==
              48);
static_assert(offsetof(DisplayListItem, payload.begin.scroll_content_height) ==
              52);
static_assert(offsetof(DisplayListItem, payload.fill.color) == 4);
static_assert(offsetof(DisplayListItem, payload.fill.clip_index) == 8);
static_assert(offsetof(DisplayListItem, payload.draw_view.view_id) == 4);
static_assert(offsetof(DisplayListItem, payload.draw_view.offset_x) == 8);
static_assert(offsetof(DisplayListItem, payload.draw_view.offset_y) == 12);
static_assert(offsetof(DisplayListItem, payload.text.text_id) == 4);
static_assert(offsetof(DisplayListItem, payload.text.box_index) == 8);
static_assert(offsetof(DisplayListItem, payload.image.image_id) == 4);
static_assert(offsetof(DisplayListItem, payload.image.box_index) == 8);
static_assert(offsetof(DisplayListItem, payload.background_image.image_id) ==
              4);
static_assert(offsetof(DisplayListItem,
                       payload.background_image.tiling_index) == 8);
static_assert(offsetof(DisplayListItem, payload.background_image.clip_index) ==
              12);
static_assert(offsetof(DisplayListItem, payload.background_image.repeat_x) ==
              16);
static_assert(offsetof(DisplayListItem, payload.background_image.repeat_y) ==
              20);
static_assert(offsetof(DisplayListItem, payload.background_image.size_mode) ==
              24);
static_assert(offsetof(DisplayListItem, payload.background_image.position_x) ==
              28);
static_assert(offsetof(DisplayListItem, payload.background_image.position_y) ==
              32);
static_assert(offsetof(DisplayListItem, payload.border.out_index) == 4);
static_assert(offsetof(DisplayListItem, payload.border.inner_index) == 8);
static_assert(offsetof(DisplayListItem, payload.border.colors) == 12);
static_assert(offsetof(DisplayListItem, payload.border.styles) == 28);
static_assert(offsetof(DisplayListItem, payload.record_box.x) == 4);
static_assert(offsetof(DisplayListItem, payload.record_box.y) == 8);
static_assert(offsetof(DisplayListItem, payload.record_box.w) == 12);
static_assert(offsetof(DisplayListItem, payload.record_box.h) == 16);
static_assert(offsetof(DisplayListItem, payload.record_box.radii) == 20);
static_assert(offsetof(DisplayListItem, payload.record_box.has_radii) == 52);
static_assert(offsetof(DisplayListItem, payload.clip_rect.x) == 4);
static_assert(offsetof(DisplayListItem, payload.clip_rect.y) == 8);
static_assert(offsetof(DisplayListItem, payload.clip_rect.w) == 12);
static_assert(offsetof(DisplayListItem, payload.clip_rect.h) == 16);
static_assert(offsetof(DisplayListItem, payload.clip_rect.radii) == 20);
static_assert(offsetof(DisplayListItem, payload.clip_rect.has_radii) == 52);
static_assert(offsetof(DisplayListItem,
                       payload.linear_gradient.color_count_offset) == 4);
static_assert(offsetof(DisplayListItem, payload.linear_gradient.color_count) ==
              8);
static_assert(offsetof(DisplayListItem,
                       payload.linear_gradient.stop_count_offset) == 12);
static_assert(offsetof(DisplayListItem, payload.linear_gradient.stop_count) ==
              16);
static_assert(offsetof(DisplayListItem, payload.linear_gradient.tiling_index) ==
              20);
static_assert(offsetof(DisplayListItem, payload.linear_gradient.clip_index) ==
              24);
static_assert(offsetof(DisplayListItem, payload.linear_gradient.repeat_x) ==
              28);
static_assert(offsetof(DisplayListItem, payload.linear_gradient.repeat_y) ==
              32);
static_assert(offsetof(DisplayListItem, payload.linear_gradient.angle) == 36);
static_assert(offsetof(DisplayListItem,
                       payload.linear_gradient.inner_clip_index_plus_one) ==
              40);
static_assert(offsetof(DisplayListItem,
                       payload.radial_gradient.color_count_offset) == 4);
static_assert(offsetof(DisplayListItem, payload.radial_gradient.color_count) ==
              8);
static_assert(offsetof(DisplayListItem,
                       payload.radial_gradient.stop_count_offset) == 12);
static_assert(offsetof(DisplayListItem, payload.radial_gradient.stop_count) ==
              16);
static_assert(offsetof(DisplayListItem, payload.radial_gradient.tiling_index) ==
              20);
static_assert(offsetof(DisplayListItem, payload.radial_gradient.clip_index) ==
              24);
static_assert(offsetof(DisplayListItem, payload.radial_gradient.repeat_x) ==
              28);
static_assert(offsetof(DisplayListItem, payload.radial_gradient.repeat_y) ==
              32);
static_assert(offsetof(DisplayListItem, payload.radial_gradient.center_x) ==
              36);
static_assert(offsetof(DisplayListItem, payload.radial_gradient.center_y) ==
              40);
static_assert(offsetof(DisplayListItem, payload.radial_gradient.radius_x) ==
              44);
static_assert(offsetof(DisplayListItem, payload.radial_gradient.radius_y) ==
              48);
static_assert(offsetof(DisplayListItem, payload.box_shadow.shadow_box_index) ==
              4);
static_assert(offsetof(DisplayListItem, payload.box_shadow.clip_box_index) ==
              8);
static_assert(offsetof(DisplayListItem, payload.box_shadow.color) == 12);
static_assert(offsetof(DisplayListItem, payload.box_shadow.blur_radius) == 16);
static_assert(offsetof(DisplayListItem, payload.box_shadow.clip_mode) == 20);
static_assert(offsetof(DisplayListItem, payload.clip_path.path_index) == 4);
static_assert(offsetof(DisplayListItem, payload.clip_path.fill_rule) == 8);
static_assert(offsetof(DisplayListItem, payload.clip_path.x) == 12);
static_assert(offsetof(DisplayListItem, payload.clip_path.y) == 16);
static_assert(std::is_standard_layout<DisplayListItem>::value,
              "DisplayListItem must be standard layout for JNI");
static_assert(
    std::is_trivially_copyable<DisplayListItem>::value,
    "DisplayListItem must be trivially copyable for DirectByteBuffer");
}  // extern "C"

// A backend may record paint as the producer emits commands. The finished
// recording travels with the list, including through batched UI updates.
class DisplayListRecorder {
 public:
  virtual ~DisplayListRecorder() = default;
  virtual void Record(const DisplayListItem& item) = 0;
  virtual void Finish(bool clip_bounds) = 0;
};

class DisplayList {
 public:
  DisplayList() = default;
  DisplayList(float dx, float dy) : render_offset_{dx, dy} {}
  ~DisplayList() = default;

  // Once the display list is built up by display list builder, it should be
  // move only.
  DisplayList(const DisplayList&) = delete;
  DisplayList& operator=(const DisplayList&) = delete;

  DisplayList(DisplayList&&) = default;
  DisplayList& operator=(DisplayList&&) = default;

  // Indices belong to this list. Lookup borrows a reference until Clear or
  // destruction; retaining the list preserves immutable Path sources.
  uint32_t RetainPath(fml::RefPtr<gfx::Path> path);
  const gfx::Path* GetPath(uint32_t index) const;
  size_t GetPathCount() const;

  void Reserve(int32_t capacity);

  // New zero-copy buffer access
  const uint8_t* GetContentItemsData() const {
    return content_items_.has_value()
               ? reinterpret_cast<const uint8_t*>(content_items_->data())
               : nullptr;
  }
  size_t GetContentItemsSize() const {
    return content_items_.has_value() ? content_items_->size() : 0;
  }
  size_t GetContentItemsByteSize() const {
    return GetContentItemsSize() * sizeof(DisplayListItem);
  }
  const uint8_t* GetContentData() const {
    return content_data_.has_value() ? content_data_->data() : nullptr;
  }
  size_t GetContentDataSize() const {
    return content_data_.has_value() ? content_data_->size() : 0;
  }

  const float* GetRenderOffset() const { return render_offset_; }

  size_t GetSubtreePropertiesSize() const {
    return subtree_properties_.has_value() ? subtree_properties_->size() : 0;
  }

  const SubtreeProperty* GetSubtreePropertiesData() const {
    return subtree_properties_.has_value() ? subtree_properties_->data()
                                           : nullptr;
  }

  void MarkRootNeedClipBounds() { root_need_clip_bounds_ = true; }

  bool RootNeedClipBounds() const { return root_need_clip_bounds_; }

  void Clear();

  void ClearSubtreeProperties();

  void AddLinearGradient(float angle, const base::Vector<uint32_t>& colors,
                         const base::Vector<float>& stops, int32_t tiling_index,
                         int32_t clip_index, int32_t repeat_x, int32_t repeat_y,
                         int32_t inner_clip_index = -1);

  void AddRadialGradient(float center_x, float center_y, float radius_x,
                         float radius_y, const base::Vector<uint32_t>& colors,
                         const base::Vector<float>& stops, int32_t tiling_index,
                         int32_t clip_index, int32_t repeat_x,
                         int32_t repeat_y);

  void AddConicGradient(float center_x, float center_y, float angle,
                        const base::Vector<uint32_t>& colors,
                        const base::Vector<float>& stops, int32_t tiling_index,
                        int32_t clip_index, int32_t repeat_x, int32_t repeat_y);

  // Store an owning image reference, moving it when the caller transfers it.
  void AddBackgroundImage(
      fml::RefPtr<PaintImage> image, int32_t tiling_index, int32_t clip_index,
      int32_t repeat_x, int32_t repeat_y,
      BackgroundSizeMode size_mode = BackgroundSizeMode::kResolved,
      float position_x = 0.f, float position_y = 0.f);

  void SetRecorder(std::unique_ptr<DisplayListRecorder> recorder) {
    content_items_->recorder = std::move(recorder);
  }
  DisplayListRecorder* GetRecorder() const {
    return content_items_ ? content_items_->recorder.get() : nullptr;
  }

  void AppendItem(const DisplayListItem& item);
  void SetRootScrollInfo(const ScrollParent* parents, size_t count, float width,
                         float height, bool is_scroll_container,
                         ScrollClipSplit split);
  const ScrollParent* GetScrollParents(size_t& count,
                                       bool* clip_self_only = nullptr) const;
  // Append validated decoder-owned drawing content or its immutable cached
  // copy. Source is distinct from this list and has no owner properties or
  // resources; box_index_base is the destination builder's nonnegative box
  // count. Capacity failure preserves this list and appended_box_count.
  bool AppendDrawingContent(const DisplayList& source, int32_t box_index_base,
                            size_t& appended_box_count);
  // Fill the zero-initialized item before another append can invalidate it.
  DisplayListItem& EmplaceItem(DisplayListOpType type) {
    auto& item = content_items_->emplace_back();
    item.type = type;
    return item;
  }

  void AddSubLayer(int id) { sub_layers_.emplace_back(id); }
  const auto& SubLayers() const { return sub_layers_; }

  void AddSubtreeProperty(const SubtreeProperty& prop) {
    subtree_properties_->push_back(prop);
  }

  base::InlineVector<fml::RefPtr<PaintImage>, 16>& Images() { return images_; }

 private:
  void AppendCenteredGradient(DisplayListItem& item,
                              const base::Vector<uint32_t>& colors,
                              const base::Vector<float>& stops,
                              int32_t tiling_index, int32_t clip_index,
                              int32_t repeat_x, int32_t repeat_y);
  base::auto_create_optional<base::InlineVector<fml::RefPtr<gfx::Path>, 1>>
      paths_;
  // Content operations (stable during animations) - lazy allocated
  struct ContentItems : base::InlineVector<DisplayListItem, 8> {
    std::unique_ptr<DisplayListRecorder> recorder;
  };
  base::auto_create_optional<ContentItems> content_items_;

  // Trailing variable-length data region for gradient colors/stops
  base::auto_create_optional<base::Vector<uint8_t>> content_data_;

  // Subtree-influencing group properties (frequently updated during animations)
  // These operations affect the entire subtree and only apply to owner layers -
  // lazy allocated
  base::auto_create_optional<base::InlineVector<SubtreeProperty, 1>>
      subtree_properties_;

  // Platform renderers that belongs to the layer holds this displayList. Used
  // for re-construct ot update the platform renderer hierachy.
  base::InlineVector<int, 16> sub_layers_;

  base::InlineVector<fml::RefPtr<PaintImage>, 16> images_;

  float render_offset_[2] = {0, 0};

  bool root_need_clip_bounds_{false};
};

struct DisplayListUpdate {
  int id;
  DisplayList display_list;
};

using DisplayListUpdateBatch = base::Vector<DisplayListUpdate>;

}  // namespace tasm
}  // namespace lynx

#endif  // GFX_PUBLIC_DISPLAY_LIST_H_
