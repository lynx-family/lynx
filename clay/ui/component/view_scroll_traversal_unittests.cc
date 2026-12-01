// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <string>
#include <vector>

#include "clay/ui/common/painting_order.h"
#include "clay/ui/component/view_callback/scroll_event_callback_manager.h"
#include "clay/ui/semantics/semantics_update_builder.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {
namespace {

TEST(PaintingOrderTest, EqualKeysPreserveSiblingOrderAcrossGroups) {
  struct Node {
    float z;
    int order;
    float GetTranslateZ() const { return z; }
    int GetPaintingOrder() const { return order; }
  };
  Node nodes[] = {{1, -9}, {0, 2},  {0, 1}, {-1, 9}, {0, 1},
                  {0, 2},  {1, -9}, {0, 1}, {-1, 9}, {0, 2},
                  {0, 1},  {0, 2},  {0, 1}, {1, -9}, {-1, 9}};
  std::vector<Node*> siblings;
  for (auto& node : nodes) {
    siblings.push_back(&node);
  }
  painting_order::Sort(siblings);
  std::vector<int> order;
  for (auto* sibling : siblings) {
    order.push_back(static_cast<int>(sibling - nodes));
  }
  EXPECT_EQ(order, (std::vector<int>{3, 8, 14, 2, 4, 7, 10, 12, 1, 5, 9, 11, 0,
                                     6, 13}));
}

class ScrollEventFields : public ScrollEventCallbackManager {
 public:
  using ScrollEventCallbackManager::BuildScrollEvent;
};

TEST(ScrollEventFieldsTest, KeepsSignedDeltasSeparateFromOffsetsAndDimensions) {
  for (bool dragging : {false, true}) {
    const auto event = ScrollEventFields::BuildScrollEvent(
        {-3.5f, 4.25f}, {12.5f, 31.f}, {101.f, 203.f}, dragging);
    ASSERT_EQ(event.size(), 7u);
    const auto check = [&](const char* key, float expected) {
      SCOPED_TRACE(key);
      auto it = event.find(key);
      ASSERT_NE(it, event.end());
      ASSERT_TRUE(it->second.IsFloat());
      EXPECT_FLOAT_EQ(it->second.GetFloat(), expected);
    };
    check("scrollLeft", 12.5f);
    check("scrollTop", 31.f);
    check("scrollWidth", 101.f);
    check("scrollHeight", 203.f);
    check("deltaX", -3.5f);
    check("deltaY", 4.25f);
    ASSERT_NE(event.find("isDragging"), event.end());
    ASSERT_TRUE(event.at("isDragging").IsBool());
    EXPECT_EQ(event.at("isDragging").GetBool(), dragging);
  }
}

#ifdef ENABLE_ACCESSIBILITY
TEST(SemanticsUpdateBuilderTest, IncrementalBatchDoesNotAlterPreviousBatch) {
  SemanticsUpdateBuilder builder;
  const auto update = [&](int id, const std::u16string& label,
                          const std::vector<int>& children) {
    builder.UpdateNode(id, 0, 0, 0, 0, 0, 0, FloatRect(), label, "", {},
                       Transform(), children);
  };
  update(7, u"parent", {9, 8});
  update(8, u"child", {});
  const auto first = builder.TakeSemanticsNodeUpdates();
  update(7, u"updated", {8});
  const auto second = builder.TakeSemanticsNodeUpdates();
  ASSERT_EQ(first.size(), 2u);
  ASSERT_EQ(second.size(), 1u);
  EXPECT_EQ(first.at(7).label, u"parent");
  EXPECT_EQ(first.at(7).children_in_hittest_order, (std::vector<int>{9, 8}));
  EXPECT_EQ(second.at(7).label, u"updated");
  EXPECT_EQ(second.at(7).children_in_hittest_order, (std::vector<int>{8}));
}
#endif

}  // namespace
}  // namespace clay
