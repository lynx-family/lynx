// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "lynx_clay/platform_renderer_clay.h"

#include <memory>
#include <utility>
#include <vector>

#include "base/include/fml/message_loop.h"
#include "core/renderer/dom/fragment/display_list_builder.h"
#include "core/renderer/ui_wrapper/painting/empty/painting_context_implementation.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context.h"
#include "core/shell/dynamic_ui_operation_queue.h"
#include "lynx_clay/native_painting_context_clay.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx::tasm {
namespace {

struct PageContext final : RecordedPageContext {
  fml::RefPtr<fml::TaskRunner> GetUIRunner() const override {
    return fml::MessageLoop::GetCurrent().GetTaskRunner();
  }
  std::vector<int> DetachChildren(int) override { return {}; }
  void SetRootRenderer(fml::WeakPtr<RecordedLayerClay> renderer) override {
    root = std::move(renderer);
  }
  std::unique_ptr<DisplayListRecorder> CreateRecorder() const override {
    return nullptr;
  }
  void RequestPaint() override { ++paints; }

  fml::WeakPtr<PlatformRendererClay> root;
  int paints = 0;
};

struct Layout final : TextLayoutImpl {
  void DispatchLayoutBefore(Element*) override {}
  LayoutResult Measure(Element*, float, int, float, int) override {
    return {0, 0};
  }
  void Align(Element*) override {}
};

class PlatformRendererClayTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fml::MessageLoop::EnsureInitializedForCurrentThread();
    auto runner = fml::MessageLoop::GetCurrent().GetTaskRunner();
    context = CreateNativePaintingContextClay(
        std::make_unique<PaintingContextPlatformImpl>(), nullptr,
        std::make_unique<Layout>(), page_context);
    queue = std::make_shared<shell::DynamicUIOperationQueue>(base::ALL_ON_UI,
                                                             runner);
    context->SetUIOperationQueue(queue);
    native = context->CastToNativeCtx();
    native->CreatePlatformRenderer(kRootId, PlatformRendererType::kPage,
                                   nullptr);
    EXPECT_FALSE(page_context->root);
    context->Flush();
    ASSERT_TRUE(page_context->root);
    EXPECT_EQ(page_context->paints, 0);
  }

  std::shared_ptr<PageContext> page_context = std::make_shared<PageContext>();
  std::shared_ptr<shell::DynamicUIOperationQueue> queue;
  std::unique_ptr<PaintingCtxPlatformImpl> context;
  NativePaintingContext* native = nullptr;
};

TEST_F(PlatformRendererClayTest, PropertyUpdatesRetainContentAndResources) {
  auto image = fml::MakeRefCounted<PaintImage>(7);
  auto* root = page_context->root.get();
  EXPECT_FLOAT_EQ(root->GetOpacity(), 1.f);
  native->UpdateDisplayList(
      kRootId, DisplayListBuilder().DrawImage(image, 0).Opacity(0.8f).Build());
  context->Flush();
  ASSERT_EQ(page_context->paints, 1);
  EXPECT_FLOAT_EQ(root->GetOpacity(), 0.8f);
  EXPECT_EQ(root->GetDisplayList().GetSubtreePropertiesSize(), 0u);
  EXPECT_FALSE(image->HasOneRef());
  const auto* items = root->GetDisplayList().GetContentItemsData();
  ASSERT_NE(items, nullptr);

  DisplayList properties = DisplayListBuilder().Opacity(0.5f).Build();
  SubtreeProperty filter{};
  filter.type = DisplayListSubtreePropertyOpType::kFilter;
  filter.data.filter = {1, 4.f};
  properties.AddSubtreeProperty(filter);
  native->UpdateDisplayList(kRootId, std::move(properties));
  context->Flush();
  EXPECT_EQ(page_context->paints, 2);
  EXPECT_EQ(root->GetDisplayList().GetContentItemsData(), items);
  EXPECT_FLOAT_EQ(root->GetOpacity(), 0.5f);
  ASSERT_NE(root->GetFilter(), nullptr);
  EXPECT_FLOAT_EQ(root->GetFilter()->data.filter.amount, 4.f);

  native->UpdateDisplayList(kRootId, DisplayListBuilder().Fill(1).Build());
  context->Flush();
  EXPECT_TRUE(image->HasOneRef());
  EXPECT_FLOAT_EQ(root->GetOpacity(), 0.5f);
  ASSERT_NE(root->GetFilter(), nullptr);
  EXPECT_EQ(root->GetFilter()->data.filter.type, 1);
}

TEST_F(PlatformRendererClayTest, DrawViewOrderSurvivesPropertyOnlyUpdates) {
  native->CreatePlatformRenderer(1, PlatformRendererType::kView, nullptr);
  native->CreatePlatformExtendedRenderer(2, base::String("overlay"), nullptr);
  {
    NativePaintingContext::ScopedDisplayListBatch batch(native, 2);
    native->UpdateDisplayList(
        kRootId,
        DisplayListBuilder().DrawView(1, 0, 0).DrawView(2, 3, 4).Build());
    native->UpdateDisplayList(1, DisplayListBuilder().Fill(1).Build());
  }
  context->Flush();
  const auto& children = page_context->root->Children();
  ASSERT_EQ(children.size(), 2u);
  auto* overlay = static_cast<PlatformRendererClay*>(children[1].get());
  EXPECT_TRUE(overlay->IsOverlay());
  EXPECT_EQ(overlay->GetExtendedRendererTagName().str(), "overlay");
  native->UpdateDisplayList(
      kRootId,
      DisplayListBuilder().DrawView(2, 3, 4).DrawView(1, 0, 0).Build());
  native->UpdateDisplayList(kRootId,
                            DisplayListBuilder().Opacity(0.4f).Build());
  context->Flush();
  ASSERT_EQ(children.size(), 2u);
  EXPECT_EQ(children[0].get(), overlay);
  EXPECT_EQ(children[1]->GetId(), 1);

  const int paints = page_context->paints;
  context->GetPlatformRef()->RemovePaintingNode(kRootId, 1, 1, false);
  ASSERT_EQ(children.size(), 1u);
  EXPECT_EQ(children[0].get(), overlay);
  EXPECT_EQ(page_context->paints, paints + 1);

  native->UpdateDisplayList(
      kRootId, DisplayListBuilder()
                   .Begin(kRootId, PlatformRendererType::kPage, 0, 0, 0, 0)
                   .End()
                   .Build());
  context->Flush();
  EXPECT_TRUE(children.empty());
  EXPECT_TRUE(page_context->root->GetDisplayList().SubLayers().empty());
}

TEST_F(PlatformRendererClayTest,
       ListControlsItemMembershipIndependentlyOfDrawView) {
  native->CreatePlatformRenderer(1, PlatformRendererType::kList, nullptr);
  native->CreatePlatformRenderer(2, PlatformRendererType::kListItem, nullptr);
  native->UpdateDisplayList(kRootId,
                            DisplayListBuilder().DrawView(1, 0, 0).Build());
  native->UpdateDisplayList(1, DisplayListBuilder().DrawView(2, 0, 0).Build());
  context->Flush();
  ASSERT_EQ(page_context->root->Children().size(), 1u);
  const auto& items = page_context->root->Children()[0]->Children();
  ASSERT_EQ(items.size(), 1u);
  const auto* state = items[0]->GetPlatformState();
  EXPECT_EQ(state->is_on_tree, false);
  auto ref = context->GetPlatformRef();
  ref->InsertListItemPaintingNode(1, 2);
  EXPECT_EQ(state->is_on_tree, true);
  ref->RemoveListItemPaintingNode(1, 2);
  EXPECT_EQ(state->is_on_tree, false);
}

TEST_F(PlatformRendererClayTest, RetainedRendererDoesNotKeepPageAlive) {
  auto renderer = fml::Ref(page_context->root.get());
  std::weak_ptr<PageContext> binding = page_context;
  context.reset();
  page_context.reset();
  EXPECT_TRUE(binding.expired());
  renderer->UpdateDisplayList(DisplayListBuilder().Fill(1).Build());
}

TEST_F(PlatformRendererClayTest, DetachDropsPendingUpdatesAndReleasesRoot) {
  native->UpdateDisplayList(kRootId, DisplayListBuilder().Fill(1).Build());
  context.reset();
  queue->Flush();
  EXPECT_FALSE(page_context->root);
  EXPECT_EQ(page_context->paints, 0);
}

}  // namespace
}  // namespace lynx::tasm
