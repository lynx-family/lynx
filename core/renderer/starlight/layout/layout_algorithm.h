// Copyright 2017 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_STARLIGHT_LAYOUT_LAYOUT_ALGORITHM_H_
#define CORE_RENDERER_STARLIGHT_LAYOUT_LAYOUT_ALGORITHM_H_

#include <array>
#include <optional>

#include "core/renderer/starlight/layout/box_info.h"
#include "core/renderer/starlight/layout/direction_selector.h"
#include "core/renderer/starlight/layout/layout_object.h"
#include "core/renderer/starlight/layout/logic_direction_utils.h"

namespace lynx {
namespace starlight {
class LayoutComputedStyle;

class LayoutAlgorithm : public DirectionSelector {
 public:
  LayoutAlgorithm(LayoutObject* container);
  virtual ~LayoutAlgorithm();

  void SetupRoot(const Constraints& root_constraints);

  LayoutUnit PercentBase(Dimension dimension) const {
    return container_constraints_[dimension].ToPercentBase();
  }

  Constraints GenerateDefaultConstraint(const LayoutObject& child) const;
  bool IsInflowSubTreeInSync() const;

  const LayoutComputedStyle* GetCSSStyle() const { return container_style_; }

  void Initialize(const Constraints& constraints,
                  const SLNodeSet* fixed_node_set = nullptr);
  virtual void InitializeWithCompose(const ComposeConstraints& constraints);
  virtual void UpdateWithCompose(const ComposeConstraints& constraints);
  void HandleDisplayContents(LayoutObject* const item, bool& need_order);
  void CollectLayoutableChildren(LayoutObject* const item, bool& need_order);

  FloatSize SizeDetermination();
  virtual void Alignment();

  void Update(const Constraints& constraints);

  virtual void SetContainerBaseline() = 0;

  float CalculateFloatSizeFromLength(const NLength& length,
                                     const LayoutUnit& percent_base);

  const NLength& GapStyle(Dimension dimension) const;

  LayoutItems& GetInflowItems() { return inflow_items_; }

 protected:
  virtual void Reset(){};
  void UpdateAvailableSizeAndMode(const Constraints& constraints);
  FloatSize PostLayoutProcessingAndResultBorderBoxSize();
  virtual void AfterResultBorderBoxSize();

  virtual BoxPositions GetAbsoluteOrFixedItemInitialPosition(
      LayoutObject* absolute_or_fixed_item) {
    return BoxPositions{Position::kStart, Position::kStart};
  };

  // Absolute | Fixed
  virtual void MeasureAbsoluteAndFixed();
  bool DeferFixedMeasurement(const LayoutObject* item) const;
  void MeasureAbsoluteOrFixedItem(LayoutObject* item,
                                  const Constraints& containing_block,
                                  float area_left);
  struct StaticPositionItem {
    LayoutObject* item;
    // Only auto widths whose insets are both auto need deferred measurement.
    std::optional<Constraints> measure_constraints;
    float area_left = 0.f;  // Physical left in the owner's padding coordinates.
  };
  void MeasureAtStaticPosition(const StaticPositionItem& entry,
                               BoundType parent_bound, Position position);
  virtual void AlignStaticPositionItem(const StaticPositionItem& entry);

  virtual void AlignInFlowItems() = 0;

  // Initialize layout environment,init some relevant parameters
  virtual void InitializeAlgorithmEnv() = 0;

  // TODO(zzz):unified handle process
  virtual void SizeDeterminationByAlgorithm() = 0;

  LayoutObject* container_;
  const LayoutComputedStyle* container_style_;

  Constraints container_constraints_;
  // Content-box bounds retained for Compose measurement and placement.
  std::optional<ComposeConstraints> compose_constraints_;

  LayoutItems sticky_items;
  // All absolute/fixed boxes measured and aligned by this containing block,
  // including absolute descendants crossing static boxes or measure callbacks.
  LayoutItems absolute_or_fixed_items_;
  // The owner passes its resolved constraints when the static position is
  // needed for auto sizing. Other items arrive here already measured.
  base::InlineVector<StaticPositionItem, 1> absolute_items_for_static_position_;
  LayoutItems inflow_items_;

 private:
  LayoutAlgorithm();

  // relative
  void HandleRelativePosition();

  virtual void AlignAbsoluteAndFixedItem(size_t index);

  void ItemsUpdateAlignment();

  void InitializeChildren(const SLNodeSet* fixed_node_set = nullptr);
  bool CollectAbsoluteDescendants(LayoutObject* item,
                                  LayoutObject* layout_parent);
  void InitializeFixedNode(const SLNodeSet* fixed_node_set);
  void CollectLocalFixedDescendants(LayoutObject* parent);
  void AddFixedItem(LayoutObject* item);
};
}  // namespace starlight
}  // namespace lynx

#endif  // CORE_RENDERER_STARLIGHT_LAYOUT_LAYOUT_ALGORITHM_H_
