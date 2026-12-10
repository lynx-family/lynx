// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_LIST_DECOUPLED_ITEM_HOLDER_H_
#define CORE_LIST_DECOUPLED_ITEM_HOLDER_H_

#include <array>
#include <limits>
#include <string>
#include <utility>

#include "base/include/flex_optional.h"
#include "base/include/fml/memory/weak_ptr.h"
#include "core/list/animation/animation_target.h"
#include "core/list/decoupled_list_types.h"

namespace lynx {
namespace list {

class ItemElementDelegate;
class ListOrientationHelper;

class ItemHolder : public AnimationTarget,
                   public fml::EnableWeakFromThis<ItemHolder> {
 public:
  class AnimationDelegate {
   public:
    virtual ~AnimationDelegate() = default;
    // Animation running currently.
    virtual ListAnimationType AnimationType() const = 0;
    virtual void DeferredDestroyItemHolder(ItemHolder* holder) = 0;
    virtual void RecycleItemHolder(ItemHolder* holder) = 0;
    virtual ItemElementDelegate* GetItemElementDelegate(ItemHolder* holder) = 0;
    // Whether enable update animation in frontend, distinguish this from
    // `AnimationType()` plz.
    virtual bool UpdateAnimation() const = 0;
  };

  // Note: The comparator of ItemHolder should allow objects with the same
  // index but different addresses to exist and it should meet the
  // requirements that the comparator of std::set should possess, specifically,
  // it needs to determine that there's a strict weak ordering among elements.
  class Compare {
   public:
    bool operator()(const ItemHolder* lhs, const ItemHolder* rhs) const {
      if (lhs && rhs) {
        if (lhs == rhs) {
          return false;
        } else if (lhs->index_ == rhs->index_) {
          return lhs < rhs;
        } else {
          return lhs->index_ < rhs->index_;
        }
      } else if (!lhs) {  // nullptr is less than any non-null pointer
        return rhs != nullptr;
      } else {  // any non-null pointer is not less than nullptr
        return false;
      }
    }
  };

  class WeakCompare {
   public:
    bool operator()(const fml::WeakPtr<ItemHolder>& lhs,
                    const fml::WeakPtr<ItemHolder>& rhs) const {
      return Compare()(lhs.get(), rhs.get());
    }
  };

  ItemHolder(int index, const std::string& item_key,
             AnimationDelegate* delegate);
  virtual ~ItemHolder() = default;

  void UpdateLayoutFromItemDelegate();
  void UpdateLayoutFromItemDelegate(ItemElementDelegate* item_delegate);
  void UpdateLayoutToPlatform(float content_size, float container_width);
  void UpdateLayoutToPlatform(float content_size, float container_width,
                              ItemElementDelegate* item_delegate);
  void UpdateLayoutFromManager(float left, float top);
  bool IsAtStickyPosition(float content_offset, float list_height,
                          float content_size, float sticky_offset, float start,
                          float end) const;
  bool VisibleInList(ListOrientationHelper* orientation_helper,
                     float content_offset) const;
  bool VisibleInList(ListOrientationHelper* orientation_helper,
                     float content_offset, float start, float end) const;

  // Animation
  void DoAnimationFrame(float progress);
  void EndAnimation();
  void RecycleAfterAnimation(ItemHolderAnimationType type);
  void MarkInsertOpacity();

  // AnimationTarget implementation for the new update-animation pipeline.
  const std::string& GetAnimationKey() const override { return item_key_; }
  int GetAnimationIndex() const override { return index_; }
  float GetAnimationLeft() const override { return left_; }
  float GetAnimationTop() const override { return top_; }
  float GetAnimationWidth() const override { return width_; }
  float GetAnimationHeight() const override { return height_; }
  fml::WeakPtr<AnimationTarget> GetWeakAnimationTarget() const override {
    fml::WeakPtr<ItemHolder> weak_holder =
        fml::EnableWeakFromThis<ItemHolder>::WeakFromThis();
    return fml::WeakPtr<AnimationTarget>(std::move(weak_holder));
  }
  void PrepareForAnimation(ItemAnimationType animation_type) override;
  void FinishAnimation() override;
  void UpdateAnimationOpacity(float opacity, bool flush_immediately) override;
  void UpdateAnimationPosition(float left, float top,
                               bool flush_immediately) override;

  float GetBorder(FrameDirection frame_direction) const;
  float GetPadding(FrameDirection frame_direction) const;
  float GetMargin(FrameDirection frame_direction) const;
  void SetIndex(int index) { index_ = index; }
  void SetItemKey(const std::string& item_key) { item_key_ = item_key; }
  void SetItemSpanSize(int item_span_size) { item_span_size_ = item_span_size; }
  void SetItemColIndex(int item_col_index) { item_col_index_ = item_col_index; }
  void SetItemFullSpan(bool item_full_span) {
    item_full_span_ = item_full_span;
  }
  void SetMainAxisGap(float main_axis_gap) { main_axis_gap_ = main_axis_gap; }
  void SetTop(float top) { top_ = top; }
  void SetLeft(float left) { left_ = left; }
  void SetEstimatedSize(float estimated_size) {
    estimated_size_ = estimated_size;
  }
  void SetContainerSize(float container_size) {
    container_size_ = container_size;
  }
  void SetOrientation(Orientation orientation) { orientation_ = orientation; }
  void SetDirection(Direction direction) { direction_ = direction; }
  void SetSticky(bool sticky_top, bool sticky_bottom) {
    sticky_top_ = sticky_top;
    sticky_bottom_ = sticky_bottom;
  }
  void SetWeakAnchorRef(ItemHolder* item_holder) {
    weak_anchor_ref_ = base::make_flex_optional(
        item_holder ? item_holder->WeakFromThis() : fml::WeakPtr<ItemHolder>());
  }
  void ResetWeakAnchorRef() { weak_anchor_ref_.reset(); }
  ItemHolder* GetAnchorRefHolder() const {
    return weak_anchor_ref_ && (*weak_anchor_ref_) ? (*weak_anchor_ref_).get()
                                                   : nullptr;
  }
  void SetRecyclable(bool recyclable) { recyclable_ = recyclable; }

  const std::string& item_key() const { return item_key_; }
  int index() const { return index_; }
  int item_col_index() const { return item_col_index_; }
  int item_span_size() const { return item_span_size_; }
  bool item_full_span() const { return item_full_span_; }
  float main_axis_gap() const { return main_axis_gap_; }
  float left() const { return left_; }
  float top() const { return top_; }
  float height() const;
  float width() const;
  bool sticky() const { return sticky_top_ || sticky_bottom_; }
  bool sticky_top() const { return sticky_top_; }
  bool sticky_bottom() const { return sticky_bottom_; }
  base::flex_optional<fml::WeakPtr<ItemHolder>> weak_anchor_ref() const {
    return weak_anchor_ref_;
  }
  bool recyclable() const {
    return recyclable_ && !defer_recycle_for_animation_;
  }

 private:
  float GetRTLLeft(float content_size, float container_width, float left,
                   float width) const;
  float GetSizeInMainAxis() const;
  void SetItemDelegate(ItemElementDelegate* item_delegate) {
    item_delegate_ = item_delegate;
  }
  void SetOperationId(int64_t operation_id) { operation_id_ = operation_id; }
  void MarkDiffStatus(DiffStatus status) { diff_status_ = status; }
  void MarkRemoved(bool value) { removed_ = value; }
  void MarkDirty(bool value) { dirty_ = value; }
  void MarkVirtualDomPreloaded(bool value) { virtual_dom_preloaded_ = value; }
  bool removed() const { return removed_; }
  bool is_updated() const { return diff_status_ == DiffStatus::kUpdateTo; }
  bool BoundWithItemDelegate() {
    return !dirty_ && item_delegate_ && operation_id_ == 0;
  }
  bool BoundWithoutItemDelegate() {
    return !dirty_ && !item_delegate_ && operation_id_ == 0;
  }
  bool dirty() const { return dirty_; }
  int64_t operation_id() const { return operation_id_; }
  bool virtual_dom_preloaded() const { return virtual_dom_preloaded_; }

 private:
  friend class DefaultListAdapter;
  // All status Info of item holder.
  // Whether the ItemHolder is need to bind in the next layout. If the
  // ItemHolder is bound, the dirty_ will be set to false.
  bool dirty_{true};
  // Whether the ItemHolder is removed.
  bool removed_{false};
  // kValid / kRemoved / kUpdateTo / kUpdatedFrom / kMoveTo / kMoveFrom
  DiffStatus diff_status_{DiffStatus::kValid};
  // The id of every binding operation, which is used to determine the binding
  // relationship with ItemHolder and child element.
  int64_t operation_id_{0};
  // The ItemElementDelegate's ptr bound with ItemHolder. If the ItemHolder is
  // recycled, the element_ will be reset to nullptr;
  ItemElementDelegate* item_delegate_{nullptr};
  bool virtual_dom_preloaded_{false};

  // All layout Info of item holder.
  // The ItemHolder's index in data source.
  int index_{kInvalidIndex};
  base::flex_optional<fml::WeakPtr<ItemHolder>> weak_anchor_ref_;
  // The ItemHold's key.
  std::string item_key_;
  // Whether the ItemHolder can be recycled.
  bool recyclable_{true};
  // Whether the ItemHolder is a sticky top item.
  bool sticky_top_{false};
  // Whether the ItemHolder is a sticky bottom item.
  bool sticky_bottom_{false};
  // Whether the ItemHolder is full span item.
  bool item_full_span_{false};
  // The ItemHolder's column index.
  int item_col_index_{0};
  // The number of columns occupied by each ItemHolder. For example, a full-span
  // ItemHolder, the span_size is equal to the list's column count.
  int item_span_size_{1};
  float left_{0.f};
  float top_{0.f};
  float width_{kInvalidDimensionSize};
  float height_{kInvalidDimensionSize};
  // The ItemHolder's main axis-gap.
  float main_axis_gap_{0.f};
  // The container's size in main axis.
  float container_size_{kInvalidDimensionSize};
  // The ItemHolder's estimated size (ppx).
  float estimated_size_{kInvalidDimensionSize};
  // The layout's orientation. (kVertical / kHorizontal)
  Orientation orientation_{Orientation::kVertical};
  // The layout's direction. (kNormal / kRTL)
  Direction direction_{Direction::kNormal};
  std::array<float, 4> paddings_{};
  std::array<float, 4> borders_{};
  std::array<float, 4> margins_{};

  // Animation
  AnimationDelegate* animation_delegate_{nullptr};
  float animation_origin_left_{std::numeric_limits<float>::quiet_NaN()};
  float animation_origin_top_{std::numeric_limits<float>::quiet_NaN()};
  // Note: 1.f means the opacity animation of 1 -> 0, and the 0.f is the
  // opposite.
  float animation_origin_opacity_{std::numeric_limits<float>::quiet_NaN()};
  float content_size_{std::numeric_limits<float>::quiet_NaN()};
  float container_width_{std::numeric_limits<float>::quiet_NaN()};
  ItemHolderAnimationType animation_type_{ItemHolderAnimationType::kNone};

  // The new update-animation pipeline uses separate flags to defer normal
  // recycling and layout updates. It does not reuse the legacy animation_type_
  // or its starting-state fields above.
  bool defer_recycle_for_animation_{false};
  bool defer_layout_flush_for_animation_{false};
};

}  // namespace list
}  // namespace lynx

#endif  // CORE_LIST_DECOUPLED_ITEM_HOLDER_H_
