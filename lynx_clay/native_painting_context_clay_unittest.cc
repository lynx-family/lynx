// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "lynx_clay/native_painting_context_clay.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/fml/message_loop.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/page_element.h"
#include "core/renderer/dom/fiber/view_element.h"
#include "core/renderer/dom/fragment/display_list_builder.h"
#include "core/renderer/dom/fragment/fragment.h"
#include "core/renderer/ui_wrapper/common/testing/prop_bundle_mock.h"
#include "core/renderer/ui_wrapper/painting/empty/painting_context_implementation.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context.h"
#include "core/renderer/ui_wrapper/painting/painting_context.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"
#include "core/shell/dynamic_ui_operation_queue.h"
#include "core/shell/testing/mock_tasm_delegate.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx::tasm {
namespace {

class TestQueue final : public shell::UIOperationQueueInterface {
 public:
  void Enqueue(base::closure task) override {
    tasks.emplace_back(std::move(task));
  }
  void Flush() override {
    std::vector<base::closure> batch;
    batch.swap(tasks);
    for (auto& task : batch) task();
  }
  std::vector<base::closure> tasks;
};

class TestProps final : public PropBundleMock {
 public:
  fml::RefPtr<PropBundle> ShallowCopy() override {
    return fml::MakeRefCounted<TestProps>();
  }
};

struct Calls {
  std::vector<int> created;
  std::vector<int> content;
  std::vector<int> properties;
  std::vector<int> inserted;
  std::vector<int> parents;
  std::vector<int> indices;
  std::vector<int> list_insertions;
  std::vector<int> list_removals;
  std::unordered_map<int, float> positions;
  std::vector<int> removed;
  std::vector<bool> moves;
  std::vector<int> destroyed;
  std::vector<int> ready;
  std::vector<int> views;
  std::vector<std::string> view_tags;
  std::vector<int> laid_out;
  std::vector<int> updated;
  std::vector<PipelineID> timings;
  float padding = 0;
};

class TestRenderer final : public PlatformRendererImpl {
 public:
  TestRenderer(int id, PlatformRendererType type, Calls& calls)
      : PlatformRendererImpl(id, type, base::String()), calls_(calls) {
    calls_.created.push_back(id);
  }
  void OnUpdateDisplayList(DisplayList list) override {
    if (list.GetContentItemsSize()) calls_.content.push_back(GetId());
    if (list.GetSubtreePropertiesSize()) calls_.properties.push_back(GetId());
  }
  void OnUpdateLayoutMetrics() override {
    calls_.padding = GetLayoutPaddings()[0];
  }
  void OnUpdateAttributes(const fml::RefPtr<PropBundle>&) override {}
  void OnAddChild(PlatformRenderer*, int, bool) override {}
  void OnRemoveFromParent(bool) override {}
  void OnUpdateSubtreeProperties(const DisplayList&) override {}

 private:
  Calls& calls_;
};

class TestFactory final : public PlatformRendererFactory {
 public:
  explicit TestFactory(Calls& calls) : calls_(calls) {}
  fml::RefPtr<PlatformRenderer> CreateRenderer(
      int id, PlatformRendererType type, const fml::RefPtr<PropBundle>&,
      const PlatformRendererInitConfig&) override {
    return fml::MakeRefCounted<TestRenderer>(id, type, calls_);
  }
  fml::RefPtr<PlatformRenderer> CreateExtendedRenderer(
      int id, const base::String&, const fml::RefPtr<PropBundle>&,
      const PlatformRendererInitConfig&) override {
    return fml::MakeRefCounted<TestRenderer>(
        id, PlatformRendererType::kExtended, calls_);
  }

 private:
  Calls& calls_;
};

class TestRef final : public PaintingCtxPlatformRef {
 public:
  explicit TestRef(Calls& calls) : calls_(calls) {}
  void InsertListItemPaintingNode(int, int child) override {
    calls_.list_insertions.push_back(child);
  }
  void RemoveListItemPaintingNode(int, int child) override {
    calls_.list_removals.push_back(child);
  }
  void InsertPaintingNode(int parent, int child, int index) override {
    calls_.parents.push_back(parent);
    calls_.indices.push_back(index);
    calls_.inserted.push_back(child);
  }
  void RemovePaintingNode(int, int child, int, bool move) override {
    calls_.removed.push_back(child);
    calls_.moves.push_back(move);
  }
  void DestroyPaintingNode(int, int child, int) override {
    calls_.destroyed.push_back(child);
  }
  void SetNeedMarkPaintEndTiming(const PipelineID& id) override {
    calls_.timings.push_back(id);
  }
  void UpdateNodeReadyPatching(std::vector<int32_t> ready, std::vector<int32_t>,
                               bool) override {
    calls_.ready = std::move(ready);
  }

 private:
  Calls& calls_;
};

class TestContext final : public PaintingContextPlatformImpl {
 public:
  explicit TestContext(Calls& calls) : calls_(calls) {
    platform_ref_ = std::make_shared<TestRef>(calls);
  }
  void SetUIOperationQueue(
      const std::shared_ptr<shell::UIOperationQueueInterface>& queue) override {
    queue_ = queue;
  }
  bool DefaultOverflowAlwaysVisible() override { return true; }
  void CreatePaintingNode(int id, const std::string& tag,
                          const fml::RefPtr<PropBundle>& data, bool, bool,
                          uint32_t) override {
    queue_->Enqueue([calls = &calls_, id, tag, data] {
      if (data) data->SetProps("consumed", true);
      calls->views.push_back(id);
      calls->view_tags.push_back(tag);
    });
  }
  void UpdateLayout(int id, float x, float, float, float, const float*,
                    const float*, const float*, const float*, const float*,
                    float, uint32_t, bool) override {
    queue_->Enqueue([calls = &calls_, id, x] {
      calls->laid_out.push_back(id);
      calls->positions[id] = x;
    });
  }
  void UpdatePaintingNode(int id, bool,
                          const fml::RefPtr<PropBundle>& data) override {
    queue_->Enqueue([calls = &calls_, id, data] {
      if (data) data->SetProps("consumed", true);
      calls->updated.push_back(id);
    });
  }

 private:
  Calls& calls_;
  std::shared_ptr<shell::UIOperationQueueInterface> queue_;
};

class TestLayout final : public TextLayoutImpl {
 public:
  void DispatchLayoutBefore(Element*) override {}
  LayoutResult Measure(Element*, float, int, float, int) override {
    return {12, 34};
  }
  void Align(Element*) override {}
};

class NativePaintingContextClayTest : public ::testing::Test {
 protected:
  void SetUp() override { BindPage(); }
  void BindPage() {
    fml::MessageLoop::EnsureInitializedForCurrentThread();
    context = CreateNativePaintingContextClay(
        std::make_unique<TestContext>(calls),
        std::make_unique<TestFactory>(calls), std::make_unique<TestLayout>(),
        fml::MessageLoop::GetCurrent().GetTaskRunner());
    ASSERT_NE(context, nullptr);
    context->SetUIOperationQueue(queue);
    native = context->CastToNativeCtx();
    ASSERT_NE(native, nullptr);
    ASSERT_TRUE(context->GetPlatformRef()->IsNativePaintingCtxPlatformRef());
  }
  Calls calls;
  std::shared_ptr<TestQueue> queue = std::make_shared<TestQueue>();
  std::unique_ptr<PaintingCtxPlatformImpl> context;
  NativePaintingContext* native = nullptr;
};

TEST_F(NativePaintingContextClayTest,
       PreservesIncrementalUpdatesAndBatchOrder) {
  native->CreatePlatformRenderer(1, PlatformRendererType::kView, nullptr);
  native->CreatePlatformRenderer(2, PlatformRendererType::kView, nullptr);
  float padding[] = {7, 2, 3, 4};
  context->UpdateLayout(1, 0, 0, 50, 50, padding, nullptr, nullptr, nullptr,
                        nullptr, 0, 0, false);
  padding[0] = 99;
  ASSERT_EQ(queue->tasks.size(), 3u);
  {
    NativePaintingContext::ScopedDisplayListBatch batch(native, 2);
    native->UpdateDisplayList(1, DisplayListBuilder().Fill(0xff00ff00).Build());
    native->UpdateDisplayList(2, DisplayListBuilder().Fill(0xffff0000).Build());
    EXPECT_EQ(queue->tasks.size(), 3u);
  }
  EXPECT_EQ(queue->tasks.size(), 4u);
  native->UpdateDisplayList(1, DisplayListBuilder().Opacity(0.5f).Build());
  EXPECT_TRUE(calls.created.empty());
  context->Flush();
  EXPECT_EQ(calls.created, (std::vector<int>{1, 2}));
  EXPECT_EQ(calls.content, (std::vector<int>{1, 2}));
  EXPECT_EQ(calls.properties, (std::vector<int>{1}));
  EXPECT_EQ(calls.padding, 7);
  EXPECT_TRUE(calls.views.empty());
  EXPECT_TRUE(queue->tasks.empty());
}

TEST_F(NativePaintingContextClayTest, CreatesClayViewsForComponentHostsOnly) {
  native->CreatePlatformRenderer(kRootId, PlatformRendererType::kPage, nullptr);
  native->CreatePlatformRenderer(1, PlatformRendererType::kView, nullptr);
  native->CreatePlatformRenderer(2, PlatformRendererType::kText, nullptr);
  native->CreatePlatformRenderer(3, PlatformRendererType::kImage, nullptr);
  native->CreatePlatformRenderer(4, PlatformRendererType::kScroll, nullptr);
  PlatformRendererInitConfig config;
  config.is_direct_child_of_compatible_component = true;
  native->CreatePlatformRenderer(5, PlatformRendererType::kView, nullptr,
                                 config);
  native->CreatePlatformRenderer(6, PlatformRendererType::kText, nullptr,
                                 config);
  native->CreatePlatformRenderer(7, PlatformRendererType::kImage, nullptr,
                                 config);
  EXPECT_TRUE(calls.views.empty());
  context->Flush();
  EXPECT_EQ(calls.created, (std::vector<int>{kRootId, 1, 2, 3, 4, 5, 6, 7}));
  EXPECT_EQ(calls.views, (std::vector<int>{kRootId, 4, 5, 6, 7}));
  EXPECT_EQ(calls.view_tags,
            (std::vector<std::string>{"page", "scroll-view", "view", "text",
                                      "image"}));
  context->GetPlatformRef()->DestroyPaintingNode(0, kRootId, -1);
  EXPECT_TRUE(calls.destroyed.empty());
}

TEST_F(NativePaintingContextClayTest, ForwardsListAndItemLifecycleToClay) {
  auto props = fml::MakeRefCounted<TestProps>();
  native->CreatePlatformRenderer(1, PlatformRendererType::kList, nullptr);
  native->CreatePlatformRenderer(2, PlatformRendererType::kListItem, props);
  context->UpdatePaintingNode(2, false, nullptr);
  context->UpdateLayout(2, 0, 20, 80, 40, nullptr, nullptr, nullptr, nullptr,
                        nullptr, 0, 0, false);
  context->Flush();
  EXPECT_EQ(calls.view_tags,
            (std::vector<std::string>{"list-container", "list-item"}));
  EXPECT_EQ(calls.created, (std::vector<int>{1, 2}));
  EXPECT_FALSE(props->Contains("consumed"));
  EXPECT_EQ(calls.updated, (std::vector<int>{2}));
  EXPECT_EQ(calls.laid_out, (std::vector<int>{2}));

  auto ref = context->GetPlatformRef();
  ref->InsertListItemPaintingNode(1, 2);
  ref->RemoveListItemPaintingNode(1, 2);
  EXPECT_EQ(calls.list_insertions, (std::vector<int>{2}));
  EXPECT_EQ(calls.list_removals, (std::vector<int>{2}));
  EXPECT_TRUE(calls.inserted.empty());
  ref->UpdateNodeReadyPatching({1, 2}, {}, false);
  EXPECT_EQ(calls.ready, (std::vector<int>{1, 2}));
  ref->DestroyPaintingNode(1, 2, 0);
  ref->DestroyPaintingNode(kRootId, 1, 0);
  EXPECT_EQ(calls.destroyed, (std::vector<int>{2, 1}));
}

TEST_F(NativePaintingContextClayTest, DetachesLiveItemsBeforeDestroyingList) {
  native->CreatePlatformRenderer(1, PlatformRendererType::kList, nullptr);
  native->CreatePlatformRenderer(2, PlatformRendererType::kListItem, nullptr);
  context->Flush();
  auto ref = context->GetPlatformRef();
  ref->InsertListItemPaintingNode(1, 2);
  ref->DestroyPaintingNode(kRootId, 1, 0);
  EXPECT_EQ(calls.list_removals, (std::vector<int>{2}));
  EXPECT_TRUE(calls.removed.empty());
  EXPECT_EQ(calls.destroyed, (std::vector<int>{1}));
  ref->DestroyPaintingNode(1, 2, 0);
  EXPECT_EQ(calls.destroyed, (std::vector<int>{1, 2}));
}

class FragmentMountClayTest : public NativePaintingContextClayTest {
 protected:
  void SetUp() override {
    NativePaintingContextClayTest::SetUp();
    base::UIThread::Init();
    PageOptions options;
    options.SetEmbeddedMode(static_cast<EmbeddedMode>(
        EmbeddedMode::EMBEDDED_MODE_BASE | EmbeddedMode::FRAGMENT_LAYER_RENDER |
        EmbeddedMode::LAYOUT_IN_ELEMENT));
    manager = std::make_unique<ElementManager>(
        std::move(context), &delegate, LynxEnvConfig(400, 600, 1, 1), options);
    auto config = std::make_shared<PageConfig>();
    config->SetEnableZIndex(true);
    config->SetEnableFiberArch(true);
    manager->SetConfig(config);
    manager->painting_context()->SetUIOperationQueue(
        std::make_shared<shell::DynamicUIOperationQueue>(
            base::ALL_ON_UI, fml::MessageLoop::GetCurrent().GetTaskRunner()));
    page = manager->CreateFiberPage("0", 0);
  }

  void Layout() {
    page->FlushActionsAsRoot();
    page->Layout(std::make_shared<PipelineOptions>());
    page->fragment_impl()->Draw();
    manager->painting_context()->UpdateNodeReadyPatching();
    manager->painting_context()->Flush();
  }

  ::testing::NiceMock<test::MockTasmDelegate> delegate;
  std::unique_ptr<ElementManager> manager;
  fml::RefPtr<PageElement> page;
};

TEST_F(FragmentMountClayTest, MountsLogicalChildrenAcrossPaintLayers) {
  auto scroll = manager->CreateFiberNode("scroll-view");
  auto host = manager->CreateFiberView();
  auto gap = manager->CreateFiberView();
  auto child = manager->CreateFiberNode("input");
  page->InsertNode(scroll);
  scroll->InsertNode(host);
  host->InsertNode(gap);
  gap->InsertNode(child);
  gap->SetStyle(kPropertyIDMarginLeft, lepus::Value("12px"));
  child->SetStyle(kPropertyIDMarginLeft, lepus::Value("5px"));
  child->SetStyle(kPropertyIDZIndex, lepus::Value(2));
  Layout();
  const int host_id = host->impl_id(), child_id = child->impl_id();
  ASSERT_EQ(calls.inserted.size(), 3u);
  auto parent_of = [&](int id) {
    for (size_t i = calls.inserted.size(); i > 0; --i) {
      if (calls.inserted[i - 1] == id) return calls.parents[i - 1];
    }
    return -1;
  };
  EXPECT_EQ(parent_of(scroll->impl_id()), page->impl_id());
  EXPECT_EQ(parent_of(host_id), scroll->impl_id());
  EXPECT_EQ(calls.positions.count(scroll->impl_id()), 1u);
  EXPECT_EQ(parent_of(child_id), host_id);
  EXPECT_NE(child->fragment_impl()->fragment_parent(), host->fragment_impl());
  EXPECT_FLOAT_EQ(calls.positions.at(child_id), 17.f);
  gap->SetStyle(kPropertyIDMarginLeft, lepus::Value("20px"));
  Layout();
  EXPECT_FLOAT_EQ(calls.positions.at(child_id), 25.f);
  child->SetStyle(kPropertyIDZIndex, lepus::Value(0));
  page->FlushActionsAsRoot();
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options);
  page->fragment_impl()->Draw();
  manager->painting_context()->Flush();
  EXPECT_EQ(child->fragment_impl()->fragment_parent(), gap->fragment_impl());
  EXPECT_FLOAT_EQ(calls.positions.at(child_id), 25.f);
  EXPECT_EQ(calls.inserted.size(), 3u);
  EXPECT_TRUE(calls.removed.empty());

  auto sibling = manager->CreateFiberNode("input");
  host->InsertNode(sibling, 0);
  Layout();
  EXPECT_EQ(calls.inserted.back(), sibling->impl_id());
  EXPECT_EQ(calls.indices.back(), 0);
  page->MoveNodeToIndex(child, 1);
  Layout();
  EXPECT_EQ(parent_of(child_id), page->impl_id());
  EXPECT_EQ(calls.removed, (std::vector<int>{child_id}));
  EXPECT_FLOAT_EQ(calls.positions.at(child_id), 5.f);
  EXPECT_EQ(calls.moves, (std::vector<bool>{true}));
  page->RemoveNode(child, false);
  Layout();
  EXPECT_EQ(calls.removed, (std::vector<int>{child_id, child_id}));
  EXPECT_EQ(calls.moves, (std::vector<bool>{true, false}));
  EXPECT_TRUE(calls.destroyed.empty());
  page->InsertNode(child);
  Layout();
  EXPECT_EQ(calls.inserted.back(), child_id);
  EXPECT_EQ(calls.parents.back(), page->impl_id());

  page->MoveNodeToIndex(child, 0);
  Layout();
  ASSERT_EQ(calls.removed.size(), 3u);
  EXPECT_EQ(calls.removed.back(), child_id);
  EXPECT_EQ(calls.inserted.back(), child_id);
  EXPECT_EQ(calls.indices.back(), 0);
  EXPECT_TRUE(calls.destroyed.empty());
}

TEST_F(FragmentMountClayTest, MovesFlattenedGroupBeforeLayout) {
  auto group = manager->CreateFiberView();
  auto input = manager->CreateFiberNode("input");
  auto scroll = manager->CreateFiberNode("scroll-view");
  auto nested = manager->CreateFiberView();
  auto target = manager->CreateFiberNode("scroll-view");
  auto host = manager->CreateFiberView();
  auto tail = manager->CreateFiberView();
  auto anchor = manager->CreateFiberNode("input");
  page->InsertNode(group);
  group->InsertNode(input);
  group->InsertNode(scroll);
  scroll->InsertNode(nested);
  page->InsertNode(target);
  target->InsertNode(host);
  host->InsertNode(tail);
  tail->InsertNode(manager->CreateFiberView());
  tail->InsertNode(anchor);
  group->SetStyle(kPropertyIDMarginLeft, lepus::Value("10px"));
  Layout();

  calls.inserted.clear();
  calls.parents.clear();
  calls.indices.clear();
  host->MoveNodeToIndex(group, 0);
  page->FlushActionsAsRoot();
  manager->painting_context()->Flush();
  const std::vector<int> moved{input->impl_id(), scroll->impl_id()};
  EXPECT_EQ(calls.removed, moved);
  EXPECT_EQ(calls.inserted, moved);
  EXPECT_EQ(calls.parents,
            (std::vector<int>{host->impl_id(), host->impl_id()}));
  EXPECT_EQ(calls.indices, (std::vector<int>{0, 1}));
  EXPECT_TRUE(calls.destroyed.empty());

  page->fragment_impl()->UpdateLayoutWithoutChange();
  group->SetStyle(kPropertyIDMarginLeft, lepus::Value("24px"));
  Layout();
  EXPECT_FLOAT_EQ(calls.positions.at(input->impl_id()), 24.f);
  EXPECT_EQ(calls.inserted, moved);
  EXPECT_EQ(calls.removed, moved);
}

TEST_F(NativePaintingContextClayTest, KeepsRendererAttributesIndependent) {
  EXPECT_TRUE(context->DefaultOverflowAlwaysVisible());
  auto initial = fml::MakeRefCounted<TestProps>();
  auto update = fml::MakeRefCounted<TestProps>();
  native->CreatePlatformExtendedRenderer(1, base::String("custom"), initial);
  EXPECT_EQ(queue->tasks.size(), 2u);
  context->UpdatePaintingNode(1, false, update);
  context->Flush();
  EXPECT_EQ(calls.views, (std::vector<int>{1}));
  EXPECT_EQ(calls.updated, (std::vector<int>{1}));
  EXPECT_FALSE(initial->Contains("consumed"));
  EXPECT_FALSE(update->Contains("consumed"));
}

TEST_F(NativePaintingContextClayTest, QueueTransferPreservesPendingOperations) {
  auto runner = fml::MessageLoop::GetCurrent().GetTaskRunner();
  auto first =
      std::make_shared<shell::DynamicUIOperationQueue>(base::ALL_ON_UI, runner);
  auto next =
      std::make_shared<shell::DynamicUIOperationQueue>(base::ALL_ON_UI, runner);
  PaintingContext page(std::move(context));
  page.SetUIOperationQueue(first);
  native->CreatePlatformExtendedRenderer(1, base::String("custom"), nullptr);
  page.InsertPaintingNode(0, 1, 0);
  first->Destroy();
  page.SetUIOperationQueue(next);
  page.UpdatePaintingNode(1, false, nullptr);
  native->UpdateDisplayList(1, DisplayListBuilder().Fill(1).Build());
  first->Flush();
  EXPECT_TRUE(calls.views.empty());
  EXPECT_TRUE(calls.created.empty());
  EXPECT_TRUE(calls.inserted.empty());
  EXPECT_TRUE(calls.updated.empty());
  page.Flush();
  EXPECT_EQ(calls.views, (std::vector<int>{1}));
  EXPECT_EQ(calls.created, (std::vector<int>{1}));
  EXPECT_EQ(calls.inserted, (std::vector<int>{1}));
  EXPECT_EQ(calls.updated, (std::vector<int>{1}));
  EXPECT_EQ(calls.content, (std::vector<int>{1}));
}

TEST_F(NativePaintingContextClayTest, OnlyComponentsReachClayRef) {
  auto ref = context->GetPlatformRef();
  native->CreatePlatformRenderer(1, PlatformRendererType::kView, nullptr);
  native->CreatePlatformExtendedRenderer(2, base::String("custom"), nullptr);
  context->Flush();
  EXPECT_EQ(calls.views, (std::vector<int>{2}));
  ref->InsertPaintingNode(10, 1, 0);
  ref->InsertPaintingNode(10, 2, 1);
  ref->UpdateNodeReadyPatching({1, 2}, {}, false);
  ref->RemovePaintingNode(10, 2, 1, true);
  ref->InsertPaintingNode(10, 2, 0);
  ref->DestroyPaintingNode(10, 1, 0);
  ref->DestroyPaintingNode(10, 2, 0);
  ref->SetNeedMarkPaintEndTiming("first");
  EXPECT_EQ(calls.inserted, (std::vector<int>{2, 2}));
  EXPECT_EQ(calls.ready, (std::vector<int>{2}));
  EXPECT_EQ(calls.removed, (std::vector<int>{2}));
  EXPECT_EQ(calls.destroyed, (std::vector<int>{2}));
  EXPECT_EQ(calls.timings, (std::vector<PipelineID>{"first"}));
  native->UpdateDisplayList(2, DisplayListBuilder().Fill(1).Build());
  context->Flush();
  EXPECT_TRUE(calls.content.empty());
}

TEST_F(NativePaintingContextClayTest, DestroyRetiresOnlyTheOldComponent) {
  auto ref = context->GetPlatformRef();
  native->CreatePlatformExtendedRenderer(1, base::String("custom"), nullptr);
  queue->Enqueue(context->ExecuteOperationSafely(
      [ref] { ref->DestroyPaintingNode(0, 1, 0); }));
  native->CreatePlatformExtendedRenderer(1, base::String("custom"), nullptr);
  context->Flush();
  context->UpdatePaintingNode(1, false, nullptr);
  context->Flush();
  EXPECT_EQ(calls.updated, (std::vector<int>{1}));
  ref->DestroyPaintingNode(0, 1, 0);
  context->UpdatePaintingNode(1, false, nullptr);
  context->Flush();
  EXPECT_EQ(calls.updated, (std::vector<int>{1}));
  EXPECT_EQ(calls.destroyed, (std::vector<int>{1, 1}));
}

TEST_F(NativePaintingContextClayTest, OldRefCannotUpdateReusedPage) {
  bool ran = false;
  queue->Enqueue(context->ExecuteOperationSafely([&ran] { ran = true; }));
  auto old = context->GetPlatformRef();
  native->CreatePlatformExtendedRenderer(1, base::String("custom"), nullptr);
  context.reset();
  BindPage();
  native->CreatePlatformRenderer(1, PlatformRendererType::kView, nullptr);
  old->SetNeedMarkPaintEndTiming("stale");
  context->GetPlatformRef()->SetNeedMarkPaintEndTiming("current");
  context->Flush();
  EXPECT_EQ(calls.created, (std::vector<int>{1}));
  EXPECT_TRUE(calls.views.empty());
  EXPECT_FALSE(ran);
  EXPECT_EQ(calls.timings, (std::vector<PipelineID>{"current"}));
}

}  // namespace
}  // namespace lynx::tasm
