// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/runtime/lepus/json_parser.h"

#define private public
#define protected public

#include "core/list/decoupled_circular_linear_layout_manager.h"
#include "core/list/decoupled_list_container_impl.h"
#include "core/public/pipeline_option.h"
#include "core/value_wrapper/value_impl_lepus.h"
#include "testing/fiber_data_source.h"
#include "testing/mock_list_element.h"
#include "testing/utils.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace list {

class CircularLinearLayoutManagerTest : public ::testing::Test {
 protected:
  static constexpr float kContentSize = 1048576.f;
  static constexpr float kInitialOffset = 524288.f;

  void SetUp() override {
    value_factory_ = std::make_shared<pub::PubValueFactoryDefault>();
    mock_list_element_ = std::make_unique<MockListElement>();
    mock_list_element_->layouts_unit_per_px_ = 1.f;
    list_container_impl_ = std::make_unique<ListContainerImpl>(
        mock_list_element_.get(), value_factory_);
    list_adapter_ = list_container_impl_->list_adapter();
  }

  void SetCircularLayoutEnabled(bool enabled) {
    auto key = value_factory_->CreateString("enable-circular-layout");
    auto value = value_factory_->CreateBool(enabled);
    EXPECT_FALSE(list_container_impl_->ResolveAttribute(*key, *value));
  }

  void ApplyFiberDataSource(const testing::FiberDataSource& data_source) {
    LIST_CONTAINER_DEFINE_PROP_LEPUS_VALUE(FiberUpdateListInfo,
                                           lepus::Value(data_source.Resolve()));
    EXPECT_FALSE(list_container_impl_->ResolveAttribute(*key, value));
    list_container_impl_->PropsUpdateFinish();
  }

  void Layout() {
    list_container_impl_->OnLayoutChildren(
        std::make_shared<tasm::PipelineOptions>());
  }

  void BindSynchronouslyWithHeight(uint32_t target_index, float height) {
    ON_CALL(*mock_list_element_,
            ComponentAtIndex(target_index, ::testing::_, ::testing::_))
        .WillByDefault(
            [this, height](uint32_t index, int64_t operation_id, bool) {
              const auto& key =
                  list_adapter_->GetItemHolderForIndex(index)->item_key();
              auto item = std::make_unique<MockListItemElement>(100 + index);
              item->height_ = height;
              mock_list_element_->AddListItemElement(key, std::move(item));
              auto options = std::make_shared<tasm::PipelineOptions>();
              options->operation_id = operation_id;
              options->has_layout = true;
              list_container_impl_->FinishBindItemHolder(
                  mock_list_element_->GetListItemElement(key), options);
              return true;
            });
  }

  CircularLinearLayoutManager* GetCircularLayoutManager() const {
    return static_cast<CircularLinearLayoutManager*>(
        list_container_impl_->list_layout_manager());
  }

  void InitAnchorTestLayout() {
    mock_list_element_->height_ = 150.f;
    SetCircularLayoutEnabled(true);
    ApplyFiberDataSource({
        .insert_action_ = {.insert_ops_ = {{0, "A", 100},
                                           {1, "B", 120},
                                           {2, "C", 80}}},
    });
    Layout();
  }

  bool FindScrollAnchorAt(float offset, ListAnchorManager::AnchorInfo& anchor) {
    auto* manager = GetCircularLayoutManager();
    manager->SetContentOffset(offset);
    manager->OnScrollBefore();
    return manager->InitScrollAnchor(anchor);
  }

  void ExpectFrame(size_t frame_index, int item_index, float start, float end) {
    auto* manager = GetCircularLayoutManager();
    ASSERT_LT(frame_index, manager->frames_.size());
    const auto& frame = manager->frames_[frame_index];
    EXPECT_EQ(manager->GetItemHolderFromFrame(frame),
              list_adapter_->GetItemHolderForIndex(item_index));
    EXPECT_FLOAT_EQ(frame.start, start);
    EXPECT_FLOAT_EQ(frame.end, end);
  }

  std::unique_ptr<MockListElement> mock_list_element_;
  std::unique_ptr<ListContainerImpl> list_container_impl_;
  std::shared_ptr<pub::PubValueFactoryDefault> value_factory_;
  ListAdapter* list_adapter_{nullptr};
};

// 验证请求解析和布局切换分别发生在两个阶段，关闭请求后恢复有限布局。
// 有限 --解析 true--> 有限 --PropsUpdateFinish--> 循环
// 循环 --解析 false 并完成属性更新--> 有限
TEST_F(CircularLinearLayoutManagerTest,
       SwitchesCircularLayoutAfterPropsUpdate) {
  // 默认使用有限布局。启用请求在属性解析完成后生效，关闭时恢复有限布局。
  EXPECT_FALSE(list_container_impl_->circular_layout_active_);
  EXPECT_FALSE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  EXPECT_TRUE(list_container_impl_->list_layout_manager()
                  ->ShouldSendScrollBoundaryEvents());

  SetCircularLayoutEnabled(true);
  EXPECT_FALSE(list_container_impl_->circular_layout_active_);
  list_container_impl_->PropsUpdateFinish();
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);
  EXPECT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  EXPECT_FALSE(list_container_impl_->list_layout_manager()
                   ->ShouldSendScrollBoundaryEvents());

  SetCircularLayoutEnabled(false);
  list_container_impl_->PropsUpdateFinish();
  EXPECT_FALSE(list_container_impl_->circular_layout_active_);
  EXPECT_FALSE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  EXPECT_TRUE(list_container_impl_->list_layout_manager()
                  ->ShouldSendScrollBoundaryEvents());
}

// 开启请求保持 true，改变布局类型及 sticky 配置，验证每一步选择的布局。
// flow --> 有限        single + sticky --> 有限
// single + 关闭 sticky --> 循环        waterfall --> 有限
TEST_F(CircularLinearLayoutManagerTest,
       CircularLayoutRequiresSingleWithoutSticky) {
  // 保持开启请求，依次改变布局类型和 sticky，只有关闭 sticky 的单列可以循环。
  SetCircularLayoutEnabled(true);
  auto list_type = value_factory_->CreateString(kPropListType);
  auto sticky = value_factory_->CreateString(kPropSticky);
  list_container_impl_->ResolveAttribute(
      *list_type, *value_factory_->CreateString(kPropValueListTypeFlow));
  list_container_impl_->PropsUpdateFinish();
  EXPECT_FALSE(list_container_impl_->circular_layout_active_);

  list_container_impl_->ResolveAttribute(
      *list_type, *value_factory_->CreateString(kPropValueListTypeSingle));
  list_container_impl_->ResolveAttribute(*sticky,
                                         *value_factory_->CreateBool(true));
  list_container_impl_->PropsUpdateFinish();
  EXPECT_FALSE(list_container_impl_->circular_layout_active_);

  list_container_impl_->ResolveAttribute(*sticky,
                                         *value_factory_->CreateBool(false));
  list_container_impl_->PropsUpdateFinish();
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);

  list_container_impl_->ResolveAttribute(
      *list_type, *value_factory_->CreateString(kPropValueListTypeWaterFall));
  list_container_impl_->PropsUpdateFinish();
  EXPECT_FALSE(list_container_impl_->circular_layout_active_);
}

// 数据更新前只有可回收项，插入不可回收项后，布局策略回退。
// [A 可回收]          --> 循环
// [A 可回收][B 不可回收] --> 有限
TEST_F(CircularLinearLayoutManagerTest,
       LeavesCircularLayoutWhenAddingUnrecyclableItem) {
  // 先用可回收项启用循环，再插入不可回收项，验证数据更新后回退到有限布局。
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource({.insert_action_ = {.insert_ops_ = {{0, "A"}}}});
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);

  ApplyFiberDataSource({
      .insert_action_ = {.insert_ops_ = {{.position_ = 1,
                                          .item_key_ = "B",
                                          .recyclable_ = false}}},
  });
  ASSERT_EQ(list_container_impl_->GetDataCount(), 2);
  EXPECT_FALSE(list_adapter_->IsRecyclableAtIndex(1));
  EXPECT_FALSE(list_container_impl_->circular_layout_active_);
}

// 关闭循环布局后，首项前不再有上一圈的末项。保留两项之间的间距，
// 并检查复用的首项不会把循环布局的 gap 带到列表顶部。
//
// 循环   ... [ B ]--10--[ A ]--10--[ B ] ...
// 普通       [ A ]--10--[ B ]
// y          0   100    110 210
TEST_F(CircularLinearLayoutManagerTest,
       ClearsFirstItemGapWhenLeavingCircularLayout) {
  mock_list_element_->height_ = 150.f;
  list_container_impl_->ResolveListAxisGap(
      tasm::CSSPropertyID::kPropertyIDListMainAxisGap, 10.f);
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource(
      {.insert_action_ = {.insert_ops_ = {{0, "A", 100}, {1, "B", 100}}}});
  Layout();
  ASSERT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  auto* first = list_adapter_->GetItemHolderForIndex(0);
  ASSERT_NE(first, nullptr);
  ASSERT_FLOAT_EQ(first->main_axis_gap(), 10.f);

  // 只切换布局策略，数据和 main-axis-gap 均保持不变。
  SetCircularLayoutEnabled(false);
  list_container_impl_->PropsUpdateFinish();
  Layout();
  ASSERT_FALSE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  ASSERT_EQ(list_adapter_->GetItemHolderForIndex(0), first);
  EXPECT_FLOAT_EQ(first->main_axis_gap(), 0.f);
  EXPECT_FLOAT_EQ(first->top(), 0.f);
  auto* second = list_adapter_->GetItemHolderForIndex(1);
  ASSERT_NE(second, nullptr);
  EXPECT_FLOAT_EQ(second->main_axis_gap(), 10.f);
  EXPECT_FLOAT_EQ(second->top(), 110.f);
}

// 首屏从物理范围的中点放置索引 2，回绕后用索引 0 填充。
//
// 相对中点     Frame
//       0     +-------+     视口起点，索引 2 开始
//             |   2   |     高 80，尾随 gap 10
//      90     +-------+     索引回绕到 0
//             |   0   |
//     150     |.......|.... 视口末端
//     200     +-------+
TEST_F(CircularLinearLayoutManagerTest,
       InitializesCircularRangeAndWrapsFromInitialIndex) {
  // 首屏从索引 2 开始。三项跨度为 110、130、90，一圈共 330。
  mock_list_element_->height_ = 150.f;
  mock_list_element_->layouts_unit_per_px_ = 1.f;
  list_container_impl_->ResolveListAxisGap(
      tasm::CSSPropertyID::kPropertyIDListMainAxisGap, 10.f);
  LIST_CONTAINER_DEFINE_PROP_VALUE(InitialScrollIndex, Number, 2);
  EXPECT_FALSE(list_container_impl_->ResolveAttribute(*key, *value));
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource({
      .insert_action_ = {.insert_ops_ = {{0, "A", 100},
                                         {1, "B", 120},
                                         {2, "C", 80}}},
  });
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);

  // 索引 2 填入后还有 60 的可见空间，下一项应回绕到索引 0。
  ::testing::InSequence sequence;
  EXPECT_CALL(*mock_list_element_,
              ComponentAtIndex(2, ::testing::_, ::testing::_));
  EXPECT_CALL(*mock_list_element_,
              ComponentAtIndex(0, ::testing::_, ::testing::_));
  list_container_impl_->OnLayoutChildren(
      std::make_shared<tasm::PipelineOptions>());

  auto* layout_manager = list_container_impl_->list_layout_manager();
  EXPECT_FLOAT_EQ(layout_manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(layout_manager->content_offset(), kInitialOffset);
  auto* anchor = list_adapter_->GetItemHolderForIndex(2);
  auto* wrapped_item = list_adapter_->GetItemHolderForIndex(0);
  ASSERT_NE(anchor, nullptr);
  ASSERT_NE(wrapped_item, nullptr);
  EXPECT_FLOAT_EQ(anchor->top(), kInitialOffset);
  EXPECT_FLOAT_EQ(wrapped_item->top(), kInitialOffset + 90.f);
}

// 修改预估尺寸不改变物理范围。清空后偏移归零，重新插入数据从中点开始。
// 数据        [80][120] -> [160][120] -> [60][120] -> [] -> [50][70]
// 视口起点       524288       524288       524288      0      524288
TEST_F(CircularLinearLayoutManagerTest, KeepsCircularRangeUntilDataIsCleared) {
  mock_list_element_->height_ = 80.f;
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource(
      {.insert_action_ = {.insert_ops_ = {{0, "A", 80}, {1, "B", 120}}}});
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);
  auto* layout_manager = list_container_impl_->list_layout_manager();
  Layout();
  EXPECT_FLOAT_EQ(layout_manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(layout_manager->content_offset(), kInitialOffset);

  auto* item_holder = list_adapter_->GetItemHolderForIndex(0);
  ASSERT_NE(item_holder, nullptr);
  item_holder->SetEstimatedSize(160.f);
  Layout();
  EXPECT_FLOAT_EQ(layout_manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(layout_manager->content_offset(), kInitialOffset);

  // 预估尺寸缩小也不应改变物理范围。
  item_holder->SetEstimatedSize(60.f);
  Layout();
  EXPECT_FLOAT_EQ(layout_manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(layout_manager->content_offset(), kInitialOffset);

  // 空列表没有 padding，内容长度和偏移都应归零。
  ApplyFiberDataSource({.remove_action_ = {.remove_ops_ = {0, 1}}});
  ASSERT_EQ(list_container_impl_->GetDataCount(), 0);
  Layout();
  EXPECT_FLOAT_EQ(layout_manager->content_size(), 0.f);
  EXPECT_FLOAT_EQ(layout_manager->content_offset(), 0.f);

  ApplyFiberDataSource(
      {.insert_action_ = {.insert_ops_ = {{0, "C", 50}, {1, "D", 70}}}});
  Layout();
  EXPECT_FLOAT_EQ(layout_manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(layout_manager->content_offset(), kInitialOffset);
}

// 跳过 4 圈和 A、B、C，距中点 4 * 500 + 300 = 2300，正好落在 D 的起点。
// D 从预估 200 缩至 100。向 start 滚动 100 后，仍能向 end 滚回 D。
//
// 相对中点   2200      2300      2400      2500
// 测量后                |--- D ---|--- A ---|
// 向 start    |--- C ---|--- D ---|
// 向 end                |--- D ---|--- A ---|
TEST_F(CircularLinearLayoutManagerTest, CanScrollBackToEndAfterItemShrinks) {
  mock_list_element_->height_ = 200.f;
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource({
      .insert_action_ = {.insert_ops_ = {{0, "A", 100},
                                         {1, "B", 100},
                                         {2, "C", 100},
                                         {3, "D", 200}}},
  });
  Layout();
  ASSERT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  auto* manager = GetCircularLayoutManager();
  ASSERT_FLOAT_EQ(manager->content_size(), kContentSize);

  // 绑定后按实测高度布局 D，剩余的 100 由下一圈的 A 填充。
  constexpr float kItemDStart = kInitialOffset + 2300.f;
  constexpr float kItemCStart = kItemDStart - 100.f;
  BindSynchronouslyWithHeight(3, 100.f);
  list_container_impl_->ScrollByPlatformContainer(0.f, kItemDStart, 0.f,
                                                  kItemDStart);
  EXPECT_FLOAT_EQ(manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(manager->content_offset(), kItemDStart);
  ExpectFrame(0, 3, kItemDStart, kItemDStart + 100.f);
  ExpectFrame(1, 0, kItemDStart + 100.f, kItemDStart + 200.f);

  list_container_impl_->ScrollByPlatformContainer(0.f, kItemCStart, 0.f,
                                                  kItemCStart);
  ASSERT_FLOAT_EQ(manager->content_offset(), kItemCStart);
  ASSERT_FLOAT_EQ(manager->content_size(), kContentSize);
  ExpectFrame(0, 2, kItemCStart, kItemDStart);

  list_container_impl_->ScrollByPlatformContainer(0.f, kItemDStart, 0.f,
                                                  kItemDStart);
  EXPECT_FLOAT_EQ(manager->content_offset(), kItemDStart);
  ExpectFrame(0, 3, kItemDStart, kItemDStart + 100.f);
  ExpectFrame(1, 0, kItemDStart + 100.f, kItemDStart + 200.f);
}

// 纵向先滚到 B，切换到横向后从中点重新填充 A 和 B。
// B 尚未测量宽度，只有先同步 Holder 的主轴方向，才会使用预估宽度 200。
//
// 相对中点      A           B
// y      0 |--- 100 ---|--- 120 ---| 220    视口起点 100
// x      0 |--- 150 ---|--- 200 ---| 350    视口起点 0
TEST_F(CircularLinearLayoutManagerTest,
       ResetsOffsetToMidpointAfterOrientationChange) {
  mock_list_element_->height_ = 100.f;
  mock_list_element_->width_ = 180.f;
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource(
      {.insert_action_ = {.insert_ops_ = {{0, "A"}, {1, "B", 200}}}});
  auto* first = list_adapter_->GetItemHolderForIndex(0);
  auto* second = list_adapter_->GetItemHolderForIndex(1);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  first->height_ = 100.f;
  first->width_ = 150.f;
  second->height_ = 120.f;
  Layout();
  ASSERT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  ASSERT_FLOAT_EQ(GetCircularLayoutManager()->content_size(), kContentSize);
  ExpectFrame(0, 0, kInitialOffset, kInitialOffset + 100.f);
  constexpr float kItemBStart = kInitialOffset + 100.f;
  list_container_impl_->ScrollByPlatformContainer(0.f, kItemBStart, 0.f,
                                                  kItemBStart);
  ASSERT_FLOAT_EQ(GetCircularLayoutManager()->content_offset(), kItemBStart);

  LIST_CONTAINER_DEFINE_PROP_VALUE(ScrollOrientation, String,
                                   kPropValueScrollOrientationHorizontal);
  list_container_impl_->ResolveAttribute(*key, *value);
  list_container_impl_->PropsUpdateFinish();
  Layout();

  // 横向视口宽 180，A 只占 150，还需填入 B。
  ASSERT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  auto* manager = GetCircularLayoutManager();
  EXPECT_FLOAT_EQ(manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(manager->content_offset(), kInitialOffset);
  ASSERT_EQ(manager->frames_.size(), 2u);
  ExpectFrame(0, 0, kInitialOffset, kInitialOffset + 150.f);
  ExpectFrame(1, 1, kInitialOffset + 150.f, kInitialOffset + 350.f);
}

// 唯一一项的实测高度为 0，非空列表仍从固定范围的中点开始布局。
// 物理范围  0 --------- 524288（初始视口） --------- 1048576
TEST_F(CircularLinearLayoutManagerTest, UsesFixedRangeForZeroHeightItem) {
  mock_list_element_->height_ = 300.f;
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource({.insert_action_ = {.insert_ops_ = {{0, "A"}}}});
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);
  auto* item_holder = list_adapter_->GetItemHolderForIndex(0);
  ASSERT_NE(item_holder, nullptr);
  item_holder->height_ = 0.f;

  auto* layout_manager = list_container_impl_->list_layout_manager();
  list_container_impl_->OnLayoutChildren(
      std::make_shared<tasm::PipelineOptions>());
  EXPECT_FLOAT_EQ(layout_manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(layout_manager->content_offset(), kInitialOffset);
}

// 新视口仍与两个旧 Frame 相交。两项均未完成绑定，因此优先使用起点在视口内的索引
// 1。
//
// 相对中点     旧 Frame
//       0     +--------+     索引 0 起点已被新视口裁掉
//             |   0    |
//      50     |........|.... 新视口起点
//     100     +--------+     索引 1 起点，屏内偏移为 50
//             |   1    |
//     200     |........|.... 新视口末端
//     220     +--------+
TEST_F(CircularLinearLayoutManagerTest, ReusesFrameStartingInsideNewViewport) {
  InitAnchorTestLayout();
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);

  ListAnchorManager::AnchorInfo anchor;
  ASSERT_TRUE(FindScrollAnchorAt(kInitialOffset + 50.f, anchor));
  EXPECT_EQ(anchor.item_holder_, list_adapter_->GetItemHolderForIndex(1));
  EXPECT_EQ(anchor.index_, 1);
  EXPECT_FLOAT_EQ(anchor.start_offset_, kInitialOffset + 100.f);
  EXPECT_FLOAT_EQ(anchor.start_alignment_delta_, 50.f);
}

// 从中点向前跳 450，已越过旧 Frame。450 折回一圈后为 150，
// 落在索引 1 的圈内区间 [100, 220)。锚点距中点 300 + 100 = 400。
//
// 相对中点     区间
//       0     +--- 0 --+     旧 Frame，参考周期起点
//     100     +--- 1 --+     旧 Frame
//     220     +--------+     旧 Frame 结束
//       ...
//     400     +--- 1 --+     目标圈锚点起点
//     450     |........|.... 新视口起点
//     520     +--------+
TEST_F(CircularLinearLayoutManagerTest, FindsAnchorAfterForwardJump) {
  InitAnchorTestLayout();
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);
  ASSERT_EQ(GetCircularLayoutManager()->frames_.size(), 2u);

  ListAnchorManager::AnchorInfo anchor;
  ASSERT_TRUE(FindScrollAnchorAt(kInitialOffset + 450.f, anchor));
  EXPECT_EQ(anchor.index_, 1);
  EXPECT_FLOAT_EQ(anchor.start_offset_, kInitialOffset + 400.f);
  EXPECT_FLOAT_EQ(anchor.start_alignment_delta_, -50.f);
}

// 首次布局后将 gap 从 0 改为 10，不重排就从中点向前跳 420。旧 Frame 均已离屏，
// 以索引 0 的旧起点为参照，按新跨度 330 定位到下一圈的索引 0。
//
// 相对中点    gap = 0      gap = 10
//    300     +--- 0 ---+
//    330     |         |  +--- 0 ---+
//    400     +--- 1 ---+  |         |
//    420     |.........|..|.........|  新视口起点
//    440     |         |  +--- 1 ---+
TEST_F(CircularLinearLayoutManagerTest,
       RebuildsScrollAnchorWithUpdatedMainAxisGap) {
  InitAnchorTestLayout();
  ASSERT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  list_container_impl_->ResolveListAxisGap(
      tasm::CSSPropertyID::kPropertyIDListMainAxisGap, 10.f);

  // 若滚动前未同步 gap，420 会落在旧的索引 1 区间 [400, 520)。
  ListAnchorManager::AnchorInfo anchor;
  ASSERT_TRUE(FindScrollAnchorAt(kInitialOffset + 420.f, anchor));
  EXPECT_EQ(anchor.index_, 0);
  EXPECT_FLOAT_EQ(anchor.start_offset_, kInitialOffset + 330.f);
  EXPECT_FLOAT_EQ(anchor.start_alignment_delta_, -90.f);
}

// 新视口相对中点的区间 [-350, -200) 早于旧 Frame。-350 取模得到 -50，
// 加一圈得到 250，落在索引 2 的圈内区间 [220, 300)。
//
// 相对中点     区间
//    -380     +--- 2 --+     目标圈锚点起点
//    -350     |........|.... 新视口起点
//    -300     +--- 0 --+     下一圈起点
//    -200     +--- 1 --+.... 新视口末端
//       ...
//       0     +--- 0 --+     旧 Frame，参考周期起点
TEST_F(CircularLinearLayoutManagerTest, FindsAnchorAfterBackwardJump) {
  InitAnchorTestLayout();
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);

  ListAnchorManager::AnchorInfo anchor;
  ASSERT_TRUE(FindScrollAnchorAt(kInitialOffset - 350.f, anchor));
  EXPECT_EQ(anchor.index_, 2);
  EXPECT_FLOAT_EQ(anchor.start_offset_, kInitialOffset - 380.f);
  EXPECT_FLOAT_EQ(anchor.start_alignment_delta_, -30.f);
}

// 首屏只显示 A。末端预加载 B 时，高度从预估 100 变为 200。
// B 的 Frame 应使用实测高度，物理范围保持不变，视口仍在中点。
//
// 相对中点   -100        0        100                 300
//             |--- C ---|--- A ---|-------- B --------|
//               预加载     可见          预加载
TEST_F(CircularLinearLayoutManagerTest,
       KeepsCircularRangeWhenPreloadMeasuresItem) {
  mock_list_element_->height_ = 100.f;
  LIST_CONTAINER_DEFINE_PROP_VALUE(PreloadBufferCount, Number, 1);
  list_container_impl_->ResolveAttribute(*key, *value);
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource({
      .insert_action_ = {.insert_ops_ = {{0, "A", 100},
                                         {1, "B", 100},
                                         {2, "C", 100}}},
  });
  BindSynchronouslyWithHeight(1, 200.f);
  Layout();

  ASSERT_TRUE(list_container_impl_->list_layout_manager()->IsCircularLayout());
  auto* manager = GetCircularLayoutManager();
  ExpectFrame(2, 1, kInitialOffset + 100.f, kInitialOffset + 300.f);
  EXPECT_FLOAT_EQ(manager->content_size(), kContentSize);
  EXPECT_FLOAT_EQ(manager->content_offset(), kInitialOffset);
}

// 5 项各占 100，从索引 4 开始的视口高 180，跨过索引回绕。
// 两侧各预加载一项。收尾应按物理顺序保存 Frame，并保留占用集合内的 Holder。
//
// 相对中点     Frame
//    -100     +--- 3 --+     起点侧预加载
//       0     +--- 4 --+.... 视口起点
//     100     +--- 0 --+     数据索引回绕
//     180     |........|.... 视口末端
//     200     +--- 1 --+     末端侧预加载
//     300     +--------+
TEST_F(CircularLinearLayoutManagerTest, PreloadsBothSidesOfWrappedViewport) {
  mock_list_element_->height_ = 180.f;
  LIST_CONTAINER_DEFINE_PROP_VALUE(InitialScrollIndex, Number, 4);
  EXPECT_FALSE(list_container_impl_->ResolveAttribute(*key, *value));
  auto preload = value_factory_->CreateString(kPropPreloadBufferCount);
  list_container_impl_->ResolveAttribute(*preload,
                                         *value_factory_->CreateNumber(1));
  SetCircularLayoutEnabled(true);
  ApplyFiberDataSource({
      .insert_action_ = {.insert_ops_ = {{0, "A", 100},
                                         {1, "B", 100},
                                         {2, "C", 100},
                                         {3, "D", 100},
                                         {4, "E", 100}}},
  });
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);
  Layout();

  auto* manager = GetCircularLayoutManager();
  ASSERT_EQ(manager->frames_.size(), 4u);
  ExpectFrame(0, 3, kInitialOffset - 100.f, kInitialOffset);
  ExpectFrame(1, 4, kInitialOffset, kInitialOffset + 100.f);
  ExpectFrame(2, 0, kInitialOffset + 100.f, kInitialOffset + 200.f);
  ExpectFrame(3, 1, kInitialOffset + 200.f, kInitialOffset + 300.f);
  const auto& preload_children =
      list_container_impl_->list_children_helper()->in_preload_children();
  EXPECT_EQ(preload_children.count(list_adapter_->GetItemHolderForIndex(3)),
            1u);
  EXPECT_EQ(preload_children.count(list_adapter_->GetItemHolderForIndex(1)),
            1u);
  EXPECT_FALSE(manager->ShouldRecycleItemHolder(
      list_adapter_->GetItemHolderForIndex(3)));
  EXPECT_TRUE(manager->ShouldRecycleItemHolder(
      list_adapter_->GetItemHolderForIndex(2)));
}

// 数据索引可以回绕，物理范围仍是 [0, 1048576)。向两端尝试填充时，合法的数据索引
// 也应在各自的物理边界提前结束，且本轮不生成 Frame。
//
// 索引 2 <--- | 0 ------------------------- 1048576 | ---> 索引 0
//          Frame 终点                           Frame 起点
TEST_F(CircularLinearLayoutManagerTest, StopsFillingAtBothPhysicalEdges) {
  InitAnchorTestLayout();
  ASSERT_TRUE(list_container_impl_->circular_layout_active_);
  auto* manager = GetCircularLayoutManager();
  ASSERT_FLOAT_EQ(manager->content_size(), kContentSize);
  manager->OnScrollBefore();

  CircularLinearLayoutManager::LayoutState state;
  CircularLinearLayoutManager::LayoutChunkResult result;
  state.next_bind_index_ = 0;
  state.next_layout_offset_ = manager->content_size();
  state.layout_direction_ = LayoutDirection::kLayoutToEnd;
  manager->LayoutChunk(result, state);
  EXPECT_TRUE(result.finished_);

  result.Reset();
  state.next_bind_index_ = 2;
  state.next_layout_offset_ = 0.f;
  state.layout_direction_ = LayoutDirection::kLayoutToStart;
  manager->LayoutChunk(result, state);
  EXPECT_TRUE(result.finished_);
  EXPECT_TRUE(manager->next_frames_.empty());
}

}  // namespace list
}  // namespace lynx
