// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#define protected public
#include "core/public/painting_ctx_platform_impl.h"
#undef protected

#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <tuple>

#include "base/include/debug/lynx_error.h"
#include "base/include/vector.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/compose_element_handle.h"
#include "core/renderer/dom/fiber/compose_modifier_applicator.h"
#include "core/renderer/dom/fiber/compose_view.h"
#include "core/renderer/dom/fiber/element_utils.h"
#include "core/renderer/dom/fiber/image_element.h"
#include "core/renderer/dom/fiber/modifier_element.h"
#include "core/renderer/dom/fiber/page_element.h"
#include "core/renderer/dom/fiber/text_element.h"
#include "core/renderer/dom/fiber/tree_resolver.h"
#include "core/renderer/dom/fiber/view_element.h"
#include "core/renderer/dom/fragment/fragment.h"
#include "core/renderer/dom/testing/fiber_element_test.h"
#include "core/renderer/dom/testing/fiber_mock_text_layout.h"
#include "core/renderer/template_assembler.h"
#include "core/runtime/lepus/bindings/renderer.h"
#include "core/runtime/lepus/json_parser.h"
#include "core/runtime/lepusng/quick_context.h"
#include "core/shell/runtime/mts/mts_runtime.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {
namespace testing {

namespace {

class WrapTextLayoutProbe : public TextLayoutMock {
 public:
  LayoutResult Measure(Element*, float width, int width_mode, float,
                       int) override {
    ++calls;
    last_width_mode = width_mode;
    last_width = width;
    const float measured_width =
        width_mode == SLMeasureModeIndefinite ? 300.f : std::min(300.f, width);
    return {measured_width, measured_width < 300 ? 40.f : 20.f, 16.f};
  }
  int calls{0};
  int last_width_mode{-1};
  float last_width{0};
};

class BaselineTextLayoutProbe : public TextLayoutMock {
 public:
  LayoutResult Measure(Element*, float, int, float, int) override {
    return {20.f, 24.f, 18.f};
  }
};

class MutableBaselineTextLayoutProbe : public TextLayoutMock {
 public:
  LayoutResult Measure(Element* element, float, int, float, int) override {
    if (element != target) return {20.f, 24.f, 18.f};
    ++target_measurements;
    return {20.f, 24.f, target_baseline};
  }
  Element* target{nullptr};
  float target_baseline{18};
  int target_measurements{0};
};

fml::RefPtr<ComposeElementHandle> CreateComposeHandle(
    ElementManager* manager,
    ComposeElementKind kind = ComposeElementKind::kView,
    const base::String& tag = base::String()) {
  return fml::AdoptRef<ComposeElementHandle>(
      new ComposeElementHandle(manager, kind, tag));
}

base::Vector<ModifierElement*> CollectModifierFrames(Element* root,
                                                     Element* owner) {
  base::Vector<ModifierElement*> frames;
  for (auto* element = root; element != owner;) {
    if (element == nullptr || !element->is_modifier() ||
        element->GetChildCount() != 1) {
      return {};
    }
    frames.push_back(static_cast<ModifierElement*>(element));
    element = element->GetChildAt(0);
  }
  return frames;
}

void ExpectRenderSubtreeMatchesLogical(Element* parent) {
  auto* rendered = parent->first_render_child();
  for (size_t index = 0; index < parent->GetChildCount(); ++index) {
    auto* child = parent->GetChildAt(index);
    ASSERT_EQ(rendered, child);
    EXPECT_EQ(child->render_parent(), parent);
    ExpectRenderSubtreeMatchesLogical(child);
    rendered = child->next_render_sibling();
  }
  EXPECT_EQ(rendered, nullptr);
}

lepus::Value MakePaddingChain(size_t frame_count, double value) {
  lepus::Value previous;
  for (size_t index = 0; index < frame_count; ++index) {
    auto background = lepus::Dictionary::Create();
    background->SetValue("op", lepus::Value(3));
    background->SetValue(
        "propertyId",
        lepus::Value(static_cast<int32_t>(kPropertyIDBackgroundColor)));
    background->SetValue("value", lepus::Value("#010101"));
    if (!previous.IsEmpty()) {
      background->SetValue("previous", previous);
    }

    auto padding = lepus::Dictionary::Create();
    padding->SetValue("op", lepus::Value(7));
    padding->SetValue("start", lepus::Value(value + index));
    padding->SetValue("top", lepus::Value(value + index));
    padding->SetValue("end", lepus::Value(value + index));
    padding->SetValue("bottom", lepus::Value(value + index));
    padding->SetValue("previous", lepus::Value(background));
    previous = lepus::Value(padding);
  }
  return previous;
}

lepus::Value AppendTestStyle(const lepus::Value& previous, CSSPropertyID id,
                             const char* value) {
  auto node = lepus::Dictionary::Create();
  node->SetValue("op", lepus::Value(3));
  node->SetValue("propertyId", lepus::Value(static_cast<int32_t>(id)));
  node->SetValue("value", lepus::Value(value));
  node->SetValue("previous", previous);
  return lepus::Value(node);
}

lepus::Value AppendTestBoxData(const lepus::Value& previous,
                               const char* horizontal, const char* vertical,
                               bool match_parent) {
  return AppendTestStyle(
      AppendTestStyle(AppendTestStyle(previous, kPropertyIDXBoxMatchParentSize,
                                      match_parent ? "true" : "false"),
                      kPropertyIDJustifySelf, horizontal),
      kPropertyIDAlignSelf, vertical);
}

lepus::Value AppendTestPadding(const lepus::Value& previous) {
  auto node = lepus::Dictionary::Create();
  node->SetValue("op", lepus::Value(7));
  for (const auto* side : {"start", "top", "end", "bottom"}) {
    node->SetValue(side, lepus::Value(8.0));
  }
  node->SetValue("previous", previous);
  return lepus::Value(node);
}

lepus::Value AppendTestWeightFill(const lepus::Value& previous,
                                  const lepus::Value& fill) {
  auto node = lepus::Dictionary::Create();
  node->SetValue("op", lepus::Value(13));
  node->SetValue("fill", fill);
  node->SetValue("previous", previous);
  return lepus::Value(node);
}

lepus::Value AppendTestOffset(const lepus::Value& previous, double x,
                              double y) {
  auto node = lepus::Dictionary::Create();
  node->SetValue("op", lepus::Value(14));
  node->SetValue("x", lepus::Value(x));
  node->SetValue("y", lepus::Value(y));
  node->SetValue("previous", previous);
  return lepus::Value(node);
}

lepus::Value AppendTestSizeRange(const lepus::Value& previous, int axes,
                                 double min_width = 0, double min_height = 0,
                                 double max_width = -1,
                                 double max_height = -1) {
  auto node = lepus::Dictionary::Create();
  node->SetValue("op", lepus::Value(15));
  node->SetValue("specifiedAxes", lepus::Value(axes));
  node->SetValue("minWidth", lepus::Value(min_width));
  node->SetValue("minHeight", lepus::Value(min_height));
  node->SetValue("maxWidth", lepus::Value(max_width));
  node->SetValue("maxHeight", lepus::Value(max_height));
  node->SetValue("previous", previous);
  return lepus::Value(node);
}

lepus::Value AppendTestSize(const lepus::Value& previous, double width,
                            double height) {
  auto node = lepus::Dictionary::Create();
  node->SetValue("op", lepus::Value(8));
  node->SetValue("specifiedAxes", lepus::Value(3));
  node->SetValue("width", lepus::Value(width));
  node->SetValue("height", lepus::Value(height));
  node->SetValue("previous", previous);
  return lepus::Value(node);
}

lepus::Value AppendTestWrapWidth(const lepus::Value& previous,
                                 const char* align = "center",
                                 bool unbounded = false) {
  return AppendTestStyle(
      AppendTestStyle(previous, kPropertyIDWidth,
                      unbounded ? "max-content" : "fit-content"),
      kPropertyIDJustifyItems, align);
}

lepus::Value AppendTestWrapHeight(const lepus::Value& previous,
                                  const char* align = "center",
                                  bool unbounded = false) {
  return AppendTestStyle(
      AppendTestStyle(previous, kPropertyIDHeight,
                      unbounded ? "max-content" : "fit-content"),
      kPropertyIDAlignItems, align);
}

lepus::Value AppendTestWrapSize(const lepus::Value& previous,
                                const char* horizontal = "center",
                                const char* vertical = "center",
                                bool unbounded = false) {
  const char* value = unbounded ? "max-content" : "fit-content";
  return AppendTestStyle(
      AppendTestStyle(
          AppendTestStyle(AppendTestStyle(previous, kPropertyIDWidth, value),
                          kPropertyIDHeight, value),
          kPropertyIDJustifyItems, horizontal),
      kPropertyIDAlignItems, vertical);
}

lepus::Value AppendTestWidthFill(const lepus::Value& previous,
                                 double fraction) {
  auto node = lepus::Dictionary::Create();
  node->SetValue("op", lepus::Value(9));
  node->SetValue("specifiedAxes", lepus::Value(1));
  node->SetValue("fraction", lepus::Value(fraction));
  node->SetValue("previous", previous);
  return lepus::Value(node);
}

lepus::Value AppendTestAspectRatio(const lepus::Value& previous, double ratio) {
  auto node = lepus::Dictionary::Create();
  node->SetValue("op", lepus::Value(10));
  node->SetValue("ratio", lepus::Value(ratio));
  node->SetValue("previous", previous);
  return lepus::Value(node);
}

lepus::Value RawStyle(Element* element, CSSPropertyID id) {
  const auto& styles = element->GetCurrentRawInlineStyles();
  if (styles.has_value()) {
    const auto it = styles->find(id);
    if (it != styles->end()) {
      return it->second;
    }
  }
  return lepus::Value();
}

float LeftFromAncestor(starlight::LayoutObject* node,
                       starlight::LayoutObject* ancestor) {
  float left = 0;
  while (node != ancestor && node->ParentLayoutObject()) {
    auto* parent = node->ParentLayoutObject();
    left += node->GetBoundLeftFrom(parent, starlight::BoundType::kBorder,
                                   starlight::BoundType::kBorder);
    node = parent;
  }
  EXPECT_EQ(ancestor, node);
  return left;
}

float TopFromAncestor(starlight::LayoutObject* node,
                      starlight::LayoutObject* ancestor) {
  float top = 0;
  while (node != ancestor && node->ParentLayoutObject()) {
    auto* parent = node->ParentLayoutObject();
    top += node->GetBoundTopFrom(parent, starlight::BoundType::kBorder,
                                 starlight::BoundType::kBorder);
    node = parent;
  }
  EXPECT_EQ(ancestor, node);
  return top;
}

Element* WrappedContent(Element* root) {
  while (root->is_modifier()) root = root->GetChildAt(0);
  return root;
}

}  // namespace

class ModifierElementTest : public FiberElementTest {
 protected:
  fml::RefPtr<PageElement> CreateComposePage(float scale = 1,
                                             double physical_scale = 1) {
    PageOptions options;
    options.SetEmbeddedMode(EmbeddedMode::LAYOUT_IN_ELEMENT);
    tasm->SetPageOptions(options);
    manager->GetConfig()->SetEnableCSSInheritance(true);
    // Compose templates target SDK 3.2, with CSS relative positioning enabled.
    manager->GetConfig()->SetQuirksModeByVersion(base::Version(3, 2));
    manager->SetConfig(manager->GetConfig());
    manager->GetLynxEnvConfig() =
        LynxEnvConfig(kWidth, kHeight, scale, physical_scale);
    manager->SetLayoutTick(
        [this](const auto& pipeline) { manager->RequestLayout(pipeline); });
    auto page = manager->CreateFiberPage("page", 0);
    page->MarkAsComposeLayout();
    page->SetStyle(kPropertyIDDisplay, lepus::Value("-x-box"));
    return page;
  }

  void FlushAndLayout(const fml::RefPtr<PageElement>& page) {
    page->FlushActionsAsRoot();
    if (page->EnableLayoutInElementMode()) {
      page->Layout(std::make_shared<PipelineOptions>());
    }
  }

  fml::RefPtr<ComposeElementHandle> CreateBaselineRow(float height = 72) {
    auto row = CreateComposeHandle(manager);
    EXPECT_TRUE(ComposeModifierApplicator::Apply(
                    row.get(), AppendTestSize({}, 260, height), nullptr)
                    .success);
    // Applying a modifier clears the owner's inline styles. Component
    // configuration follows it so these tests exercise Compose Row.
    row->content_element()->SetStyle(kPropertyIDDisplay,
                                     lepus::Value("linear"));
    row->content_element()->SetStyle(kPropertyIDLinearOrientation,
                                     lepus::Value("row"));
    row->content_element()->SetStyle(kPropertyIDAlignItems,
                                     lepus::Value("center"));
    return row;
  }
};

TEST_P(ModifierElementTest, DirectComposeViewCommitsResolvedBox) {
  PageOptions options;
  options.SetEmbeddedMode(EmbeddedMode::FRAGMENT_LAYER_RENDER);
  tasm->SetPageOptions(options);
  for (bool simple_style : {false, true}) {
    manager->SetEnableSimpleStyle(simple_style);
    ComposeView::Box box{120, 60, 8, 4, 6, 2};
    auto root = ComposeView::Create(manager, box);
    auto child = ComposeView::Create(manager, {20, 10});
    ASSERT_TRUE(root && child);
    ASSERT_TRUE(root->InsertBefore(*child, nullptr));
    const auto& owner = root->element();
    auto* layout = owner.slnode();
    auto* inner = child->element().slnode();
    ASSERT_NE(layout, nullptr);
    ASSERT_NE(inner, nullptr);
    EXPECT_TRUE(owner.IsComposeLayout());
    EXPECT_TRUE(owner.GetParsedStylesMap().empty());
    EXPECT_EQ(0, owner.dirty());
    EXPECT_EQ(0, child->element().dirty());
    ASSERT_TRUE(root->Layout());
    EXPECT_FLOAT_EQ(120, layout->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(60, layout->GetBorderBoundHeight());
    EXPECT_FLOAT_EQ(20, inner->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(10, inner->GetBorderBoundHeight());
    EXPECT_FLOAT_EQ(8, LeftFromAncestor(inner, layout));
    EXPECT_FLOAT_EQ(4, TopFromAncestor(inner, layout));

    const auto* fragment =
        static_cast<const Fragment*>(owner.element_container());
    EXPECT_FLOAT_EQ(120, fragment->LayoutResult().GetBorderBoxWidth());
    EXPECT_FALSE(child->Layout());
    ASSERT_TRUE(root->Update(box));
    EXPECT_FALSE(root->Layout());
    box.width = 96;
    box.left = 12;
    ASSERT_TRUE(root->Update(box));
    EXPECT_TRUE(layout->IsDirty());
    ASSERT_TRUE(root->Layout());
    EXPECT_FLOAT_EQ(96, layout->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(96, fragment->LayoutResult().GetBorderBoxWidth());
    EXPECT_FLOAT_EQ(12, LeftFromAncestor(inner, layout));

    ASSERT_TRUE(root->Update({}));
    ASSERT_TRUE(root->Layout());
    EXPECT_FLOAT_EQ(20, layout->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(10, layout->GetBorderBoundHeight());
    EXPECT_FLOAT_EQ(0, LeftFromAncestor(inner, layout));
    EXPECT_FLOAT_EQ(0, TopFromAncestor(inner, layout));
    EXPECT_EQ(layout, owner.slnode());
    EXPECT_EQ(inner, child->element().slnode());
    EXPECT_EQ(0, owner.dirty());
    ASSERT_TRUE(root->Remove(*child));
  }
}

TEST_P(ModifierElementTest, DirectComposeViewPropagatesOnlyFrameConstraints) {
  PageOptions options;
  options.SetEmbeddedMode(EmbeddedMode::FRAGMENT_LAYER_RENDER);
  tasm->SetPageOptions(options);
  ComposeView::Box box{100, 50, 8, 8, 8, 8};
  auto root = ComposeView::Create(manager, box);
  auto content = ComposeView::Create(manager, {});
  ASSERT_TRUE(root && content);
  ASSERT_TRUE(root->InsertBefore(*content, nullptr));
  auto* layout = content->element().slnode();
  const auto* fragment =
      static_cast<const Fragment*>(content->element().element_container());

  ASSERT_TRUE(root->Layout());
  EXPECT_FLOAT_EQ(0, layout->GetBorderBoundWidth());
  EXPECT_FLOAT_EQ(0, layout->GetBorderBoundHeight());

  // A padding carrier passes the remaining constraints to its content.
  box.propagate_min_constraints = true;
  ASSERT_TRUE(root->Update(box));
  ASSERT_TRUE(root->Layout());
  EXPECT_FLOAT_EQ(84, layout->GetBorderBoundWidth());
  EXPECT_FLOAT_EQ(34, layout->GetBorderBoundHeight());
  EXPECT_FLOAT_EQ(84, fragment->LayoutResult().GetBorderBoxWidth());
  EXPECT_FLOAT_EQ(34, fragment->LayoutResult().GetBorderBoxHeight());
  ASSERT_TRUE(root->Update(box));
  EXPECT_FALSE(root->Layout());

  box.propagate_min_constraints = false;
  ASSERT_TRUE(root->Update(box));
  ASSERT_TRUE(root->Layout());
  EXPECT_FLOAT_EQ(0, layout->GetBorderBoundWidth());
  EXPECT_FLOAT_EQ(0, layout->GetBorderBoundHeight());
  ASSERT_TRUE(root->Remove(*content));
}

TEST_P(ModifierElementTest, DirectComposeViewMountsWithoutFiberFlush) {
  PageOptions options;
  options.SetEmbeddedMode(EmbeddedMode::FRAGMENT_LAYER_RENDER);
  tasm->SetPageOptions(options);
  auto root = ComposeView::Create(manager, {120, 60});
  auto first = ComposeView::Create(manager, {20, 10});
  auto last = ComposeView::Create(manager, {30, 15});
  ASSERT_TRUE(root && first && last);
  const auto& owner = root->element();
  auto* first_layout = first->element().slnode();
  auto* first_fragment = first->element().element_container();
  ASSERT_NE(first_fragment, nullptr);
  ASSERT_TRUE(root->InsertBefore(*last, nullptr));
  ASSERT_TRUE(root->InsertBefore(*first, &*last));
  ASSERT_EQ(2u, owner.children().size());
  ASSERT_EQ(2u, owner.logical_children().size());
  EXPECT_EQ(&first->element(), owner.children()[0].get());
  EXPECT_EQ(&last->element(), owner.logical_children()[1].get());
  EXPECT_EQ(&owner, first->element().parent());
  EXPECT_EQ(owner.slnode(), first_layout->ParentLayoutObject());
  EXPECT_EQ(owner.element_container(), first_fragment->parent());
  EXPECT_EQ(&last->element(), owner.children()[0]->next_render_sibling());
  EXPECT_EQ(0, owner.dirty());
  EXPECT_FALSE(root->InsertBefore(*first, nullptr));
  EXPECT_FALSE(first->InsertBefore(*root, nullptr));
  EXPECT_FALSE(last->Remove(*first));

  ASSERT_TRUE(root->Layout());
  ASSERT_TRUE(first->Update({25, 10}));
  ASSERT_TRUE(root->Layout());
  EXPECT_FLOAT_EQ(25, first_layout->GetBorderBoundWidth());
  ASSERT_TRUE(root->Remove(*first));
  ASSERT_TRUE(root->Layout());
  EXPECT_EQ(nullptr, first->element().parent());
  EXPECT_EQ(nullptr, first_layout->ParentLayoutObject());
  EXPECT_EQ(nullptr, first_fragment->parent());
  EXPECT_FALSE(root->Remove(*first));
  EXPECT_FALSE(first->InsertBefore(*root, &*last));
  ASSERT_TRUE(last->InsertBefore(*first, nullptr));
  EXPECT_EQ(last->element().slnode(), first_layout->ParentLayoutObject());
  EXPECT_EQ(last->element().element_container(), first_fragment->parent());
  EXPECT_EQ(0, owner.dirty());
  EXPECT_EQ(0, last->element().dirty());
  ASSERT_TRUE(last->Remove(*first));
  ASSERT_TRUE(root->Remove(*last));
  EXPECT_TRUE(owner.children().empty());
  EXPECT_TRUE(owner.logical_children().empty());
}

TEST_P(ModifierElementTest, DirectComposeViewValidatesBeforeCommit) {
  CreateComposePage();
  EXPECT_FALSE(ComposeView::Create(manager, {}));
  PageOptions options;
  options.SetEmbeddedMode(EmbeddedMode::FRAGMENT_LAYER_RENDER);
  tasm->SetPageOptions(options);
  EXPECT_FALSE(ComposeView::Create(manager, {-1, 0}));
  auto view = ComposeView::Create(manager, {40, 30});
  ASSERT_TRUE(view);
  EXPECT_FALSE(view->Update({50, 60, -1}));
  EXPECT_FALSE(view->Update({std::numeric_limits<float>::infinity(), 60}));
  EXPECT_FALSE(view->Update({50, std::numeric_limits<float>::quiet_NaN()}));
  auto* layout = view->element().slnode();
  ASSERT_TRUE(view->Layout());
  EXPECT_FLOAT_EQ(40, layout->GetBorderBoundWidth());
  EXPECT_FLOAT_EQ(30, layout->GetBorderBoundHeight());
}

TEST_P(ModifierElementTest, RowTextBaselinesFollowPaddingParentDataAndReset) {
  platform_impl_->text_layout_impl_ =
      std::make_unique<BaselineTextLayoutProbe>();
  auto page = CreateComposePage();
  auto row = CreateBaselineRow(72);
  auto first = CreateComposeHandle(manager, ComposeElementKind::kText);
  auto second = CreateComposeHandle(manager, ComposeElementKind::kText);
  first->content_element()->SetAttribute("text", lepus::Value("H"));
  second->content_element()->SetAttribute("text", lepus::Value("H"));
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  first.get(),
                  AppendTestStyle({}, kPropertyIDAlignSelf, "baseline"),
                  nullptr)
                  .success);
  row->content_element()->InsertNode(first->mount_root());
  row->content_element()->InsertNode(second->mount_root());
  page->InsertNode(row->mount_root());
  for (bool baseline_first : {false, true}) {
    for (float top : {12.f, 4.f, 0.f}) {
      auto modifier =
          baseline_first ? AppendTestStyle({}, kPropertyIDAlignSelf, "baseline")
                         : lepus::Value();
      if (top != 0) {
        modifier = AppendTestPadding(modifier);
        modifier.Table()->SetValue("start", lepus::Value(0));
        modifier.Table()->SetValue("top", lepus::Value(top));
        modifier.Table()->SetValue("end", lepus::Value(0));
        modifier.Table()->SetValue("bottom", lepus::Value(0));
      }
      if (!baseline_first) {
        modifier = AppendTestStyle(modifier, kPropertyIDAlignSelf, "baseline");
      }
      ASSERT_TRUE(
          ComposeModifierApplicator::Apply(second.get(), modifier, nullptr)
              .success);
      FlushAndLayout(page);
      auto* parent = row->content_element()->slnode();
      EXPECT_EQ(starlight::FlexAlignType::kBaseline,
                second->mount_root()->slnode()->GetCSSStyle()->GetAlignSelf());
      // Match the Compose fixture: identical glyphs, a center-aligned Row,
      // and a 12px top inset on only the second text. The two text content
      // origins coincide, while their mount roots differ by the inset.
      EXPECT_FLOAT_EQ(
          top, TopFromAncestor(first->content_element()->slnode(), parent));
      EXPECT_FLOAT_EQ(
          top, TopFromAncestor(second->content_element()->slnode(), parent));
      EXPECT_FLOAT_EQ(0,
                      TopFromAncestor(second->mount_root()->slnode(), parent));
      EXPECT_FLOAT_EQ(18 + top, parent->GetOffsetFromTopMarginEdgeToBaseline());
    }
  }
}

TEST_P(ModifierElementTest, RowTextBaselinesFollowOffsetUpdatesAndRemoval) {
  platform_impl_->text_layout_impl_ =
      std::make_unique<BaselineTextLayoutProbe>();
  auto page = CreateComposePage();
  auto row = CreateBaselineRow(72);
  auto first = CreateComposeHandle(manager, ComposeElementKind::kText);
  auto second = CreateComposeHandle(manager, ComposeElementKind::kText);
  for (auto* handle : {first.get(), second.get()}) {
    handle->content_element()->SetAttribute("text", lepus::Value("H"));
  }
  const auto baseline = AppendTestStyle({}, kPropertyIDAlignSelf, "baseline");
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(first.get(), baseline, nullptr).success);
  row->content_element()->InsertNode(first->mount_root());
  row->content_element()->InsertNode(second->mount_root());
  page->InsertNode(row->mount_root());
  for (bool baseline_first : {false, true}) {
    for (float y : {12.f, -24.f, 0.f}) {
      SCOPED_TRACE(y);
      auto modifier =
          AppendTestOffset(baseline_first ? baseline : lepus::Value(), 0, y);
      if (!baseline_first) {
        modifier = AppendTestStyle(modifier, kPropertyIDAlignSelf, "baseline");
      }
      ASSERT_TRUE(
          ComposeModifierApplicator::Apply(second.get(), modifier, nullptr)
              .success);
      FlushAndLayout(page);
      auto* parent = row->content_element()->slnode();
      auto* frame = second->mount_root()->slnode();
      EXPECT_FLOAT_EQ(18 + y, frame->GetBaseline());
      // A negative nonzero line (y=-24, line=-6) remains available.
      EXPECT_FLOAT_EQ(
          std::max(y, 0.f),
          TopFromAncestor(first->content_element()->slnode(), parent));
      EXPECT_FLOAT_EQ(
          std::max(y, 0.f),
          TopFromAncestor(second->content_element()->slnode(), parent));
      EXPECT_FLOAT_EQ(std::max(-y, 0.f), TopFromAncestor(frame, parent));
    }
    ASSERT_TRUE(
        ComposeModifierApplicator::Apply(second.get(), baseline, nullptr)
            .success);
    FlushAndLayout(page);
    EXPECT_EQ(second->content_element(), second->mount_root());
    EXPECT_FLOAT_EQ(18, row->content_element()->slnode()->GetBaseline());
  }
}

TEST_P(ModifierElementTest,
       RowTextBaselinesCombinePaddingAndOffsetInBothOrders) {
  platform_impl_->text_layout_impl_ =
      std::make_unique<BaselineTextLayoutProbe>();
  auto page = CreateComposePage();
  auto row = CreateBaselineRow(90);
  auto first = CreateComposeHandle(manager, ComposeElementKind::kText);
  auto second = CreateComposeHandle(manager, ComposeElementKind::kText);
  for (auto* handle : {first.get(), second.get()}) {
    handle->content_element()->SetAttribute("text", lepus::Value("H"));
  }
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  first.get(),
                  AppendTestStyle({}, kPropertyIDAlignSelf, "baseline"),
                  nullptr)
                  .success);
  row->content_element()->InsertNode(first->mount_root());
  row->content_element()->InsertNode(second->mount_root());
  page->InsertNode(row->mount_root());
  for (bool rtl : {false, true}) {
    row->content_element()->SetStyle(kPropertyIDDirection,
                                     lepus::Value(rtl ? "rtl" : "ltr"));
    for (bool offset_first : {false, true}) {
      for (float y : {12.f, -12.f, -36.f}) {
        auto modifier =
            offset_first ? AppendTestOffset({}, 5, y) : lepus::Value();
        modifier = AppendTestPadding(modifier);
        modifier.Table()->SetValue("start", lepus::Value(3));
        modifier.Table()->SetValue("end", lepus::Value(7));
        modifier.Table()->SetValue("top", lepus::Value(12));
        modifier.Table()->SetValue("bottom", lepus::Value(4));
        if (!offset_first) modifier = AppendTestOffset(modifier, 5, y);
        modifier = AppendTestStyle(modifier, kPropertyIDAlignSelf, "baseline");
        ASSERT_TRUE(
            ComposeModifierApplicator::Apply(second.get(), modifier, nullptr)
                .success);
        FlushAndLayout(page);
        auto* parent = row->content_element()->slnode();
        const float expected_top = std::max(12 + y, 0.f);
        EXPECT_FLOAT_EQ(30 + y, second->mount_root()
                                    ->slnode()
                                    ->GetOffsetFromTopMarginEdgeToBaseline());
        EXPECT_FLOAT_EQ(
            expected_top,
            TopFromAncestor(first->content_element()->slnode(), parent));
        EXPECT_FLOAT_EQ(
            expected_top,
            TopFromAncestor(second->content_element()->slnode(), parent));
        EXPECT_FLOAT_EQ(18 + expected_top,
                        parent->GetOffsetFromTopMarginEdgeToBaseline());
      }
    }
  }
}

TEST_P(ModifierElementTest, MatchParentTextBaselineTracksNativeRemeasurement) {
  auto probe = std::make_unique<MutableBaselineTextLayoutProbe>();
  auto* measurement = probe.get();
  platform_impl_->text_layout_impl_ = std::move(probe);
  auto page = CreateComposePage();
  auto row = CreateBaselineRow(90);
  auto first = CreateComposeHandle(manager, ComposeElementKind::kText);
  auto text = CreateComposeHandle(manager, ComposeElementKind::kText);
  auto box = CreateComposeHandle(manager);
  measurement->target = text->content_element().get();
  for (auto* handle : {first.get(), text.get()}) {
    handle->content_element()->SetAttribute("text", lepus::Value("H"));
  }
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  first.get(),
                  AppendTestStyle({}, kPropertyIDAlignSelf, "baseline"),
                  nullptr)
                  .success);
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(
          text.get(), AppendTestBoxData({}, "center", "center", true), nullptr)
          .success);
  box->content_element()->InsertNode(text->mount_root());
  row->content_element()->InsertNode(first->mount_root());
  row->content_element()->InsertNode(box->mount_root());
  page->InsertNode(row->mount_root());
  int step = 0;
  for (float baseline : {18.f, 8.f, 0.f, 18.f}) {
    measurement->target_baseline = baseline;
    const float top = step == 3 ? 4 : 12;
    const float height = step == 3 ? 72 : 60;
    auto modifier = AppendTestPadding(AppendTestSize({}, 60, height));
    modifier.Table()->SetValue("start", lepus::Value(3));
    modifier.Table()->SetValue("end", lepus::Value(7));
    modifier.Table()->SetValue("top", lepus::Value(top));
    modifier.Table()->SetValue("bottom", lepus::Value(4));
    modifier = AppendTestStyle(modifier, kPropertyIDAlignSelf, "baseline");
    ASSERT_TRUE(
        ComposeModifierApplicator::Apply(box.get(), modifier, nullptr).success);
    box->content_element()->SetStyle(kPropertyIDDisplay,
                                     lepus::Value("-x-box"));
    const char* fonts[] = {"24px", "25px", "26px", "27px"};
    text->content_element()->SetStyle(kPropertyIDFontSize,
                                      lepus::Value(fonts[step++]));
    const int previous_measurements = measurement->target_measurements;
    FlushAndLayout(page);
    EXPECT_GT(measurement->target_measurements, previous_measurements);
    auto* parent = row->content_element()->slnode();
    auto* target = text->content_element()->slnode();
    EXPECT_FLOAT_EQ(height - top - 4, target->GetBorderBoundHeight());
    const float text_baseline = baseline == 0 ? height - top - 4 : baseline;
    const float expected_top = std::max(top + text_baseline - 18, 0.f);
    EXPECT_FLOAT_EQ(
        expected_top,
        TopFromAncestor(first->content_element()->slnode(), parent));
    EXPECT_FLOAT_EQ(18 + expected_top,
                    TopFromAncestor(target, parent) + text_baseline);
  }
}

TEST_P(ModifierElementTest,
       InvalidDrawingResolverDoesNotReplaceExistingTopology) {
  auto handle = CreateComposeHandle(manager);
  ASSERT_TRUE(ComposeModifierApplicator::Apply(handle.get(),
                                               MakePaddingChain(1, 4), nullptr)
                  .success);
  auto root = handle->mount_root();
  for (int op : {11, 12, 17, 18, 19}) {
    auto node = lepus::Dictionary::Create();
    node->SetValue("op", lepus::Value(op));
    node->SetValue("resolve", lepus::Value(42));
    const auto result = ComposeModifierApplicator::Apply(
        handle.get(), lepus::Value(node), nullptr);
    EXPECT_FALSE(result.success);
    EXPECT_EQ(handle->mount_root(), root);
    EXPECT_EQ(root->GetChildAt(0), handle->content_element().get());
  }
}

TEST_P(ModifierElementTest,
       WrapContentHeightAndSizeAlignAndPreserveOuterBounds) {
  for (bool both_axes : {false, true}) {
    for (bool unbounded : {false, true}) {
      for (bool rtl : {false, true}) {
        for (float scale : {1.f, 2.f}) {
          auto page = CreateComposePage(1, scale);
          for (const auto* horizontal : {"start", "center", "end"}) {
            for (const auto* vertical : {"start", "center", "end"}) {
              for (float height : {20.f, 21.f, 120.f, 121.f}) {
                auto handle = CreateComposeHandle(manager);
                auto prefix = AppendTestSize({}, 200, 80);
                auto source =
                    both_axes
                        ? AppendTestWrapSize(prefix, horizontal, vertical,
                                             unbounded)
                        : AppendTestWrapHeight(prefix, vertical, unbounded);
                source = AppendTestSize(source, 301, height);
                ASSERT_TRUE(ComposeModifierApplicator::Apply(handle.get(),
                                                             source, nullptr)
                                .success);
                handle->mount_root()->SetStyle(
                    kPropertyIDDirection, lepus::Value(rtl ? "rtl" : "ltr"));
                page->InsertNode(handle->mount_root());
                FlushAndLayout(page);
                auto* frame = handle->mount_root()->slnode();
                auto* child = handle->content_element()->slnode();
                const float width = both_axes && unbounded ? 301 : 200;
                const float child_height =
                    unbounded ? height : std::min(height, 80.f);
                EXPECT_FLOAT_EQ(200, frame->GetBorderBoundWidth());
                EXPECT_FLOAT_EQ(80, frame->GetBorderBoundHeight());
                EXPECT_FLOAT_EQ(width, child->GetBorderBoundWidth());
                EXPECT_FLOAT_EQ(child_height, child->GetBorderBoundHeight());
                float x = std::string(horizontal) == "center"
                              ? (200 - width) / 2
                          : std::string(horizontal) == "end" ? 200 - width
                                                             : 0;
                if (rtl) x = 200 - width - x;
                x = std::floor(x * scale + 0.5f) / scale;
                float y = std::string(vertical) == "center"
                              ? (80 - child_height) / 2
                          : std::string(vertical) == "end" ? 80 - child_height
                                                           : 0;
                y = std::floor(y * scale + 0.5f) / scale;
                EXPECT_FLOAT_EQ(x, LeftFromAncestor(child, frame));
                EXPECT_FLOAT_EQ(y, TopFromAncestor(child, frame));
                // A two-axis wrap is one boundary, not two nested axis wraps.
                EXPECT_EQ(2u,
                          CollectModifierFrames(handle->mount_root().get(),
                                                handle->content_element().get())
                              .size());
                EXPECT_EQ(nullptr, frame->GetSLMeasureFunc());
                EXPECT_EQ(nullptr, frame->GetSLAlignmentFunc());
                page->RemoveNode(handle->mount_root());
              }
            }
          }
        }
      }
    }
  }
}

TEST_P(ModifierElementTest,
       WrapContentHeightAndSizePreserveOtherAxisConstraints) {
  auto page = CreateComposePage();
  for (bool both_axes : {false, true})
    for (bool unbounded : {false, true}) {
      auto handle = CreateComposeHandle(manager);
      auto source = both_axes
                        ? AppendTestWrapSize({}, "center", "center", unbounded)
                        : AppendTestWrapHeight({}, "center", unbounded);
      ASSERT_TRUE(
          ComposeModifierApplicator::Apply(handle.get(), source, nullptr)
              .success);
      page->InsertNode(handle->mount_root());
      page->FlushActionsAsRoot();
      auto* child = handle->content_element()->slnode();
      starlight::ComposeConstraints observed;
      void* context = child->GetContext();
      child->SetContext(&observed);
      child->SetSLComposeMeasureFunc(
          [](void* context, const starlight::ComposeConstraints& range, bool) {
            *static_cast<starlight::ComposeConstraints*>(context) = range;
            return FloatSize(range.ConstrainWidth(60),
                             range.ConstrainHeight(20));
          });
      auto* frame = handle->mount_root()->slnode();
      frame->UpdateMeasureWithComposeConstraints({120, 200, 50, 80}, true);
      child->SetContext(context);
      child->SetSLComposeMeasureFunc(nullptr);
      EXPECT_FLOAT_EQ(both_axes ? 0 : 120, observed.min_width);
      EXPECT_FLOAT_EQ(0, observed.min_height);
      EXPECT_EQ(both_axes && unbounded, std::isinf(observed.max_width));
      EXPECT_EQ(unbounded, std::isinf(observed.max_height));
      EXPECT_FLOAT_EQ(120, frame->GetBorderBoundWidth());
      EXPECT_FLOAT_EQ(50, frame->GetBorderBoundHeight());
      EXPECT_FLOAT_EQ(both_axes ? 60 : 120, child->GetBorderBoundWidth());
      EXPECT_FLOAT_EQ(20, child->GetBorderBoundHeight());
      EXPECT_EQ(1u, CollectModifierFrames(handle->mount_root().get(),
                                          handle->content_element().get())
                        .size());
      page->RemoveNode(handle->mount_root());
    }
}

TEST_P(ModifierElementTest,
       WrapContentHeightAndSizeKeepPaddingRangeAndFillOrder) {
  auto fixed = AppendTestSize({}, 200, 80);
  auto width_only = AppendTestSize({}, 200, 0);
  width_only.Table()->SetValue("specifiedAxes", lepus::Value(1));
  struct Case {
    lepus::Value source;
    float width, height, x, y;
  };
  const Case cases[] = {
      {AppendTestSize(AppendTestWrapHeight(fixed), 60, 20), 200, 20, 0, 30},
      {AppendTestSize(AppendTestWrapSize(fixed), 60, 20), 60, 20, 70, 30},
      {AppendTestSize(AppendTestWrapHeight(AppendTestPadding(fixed)), 60, 20),
       184, 20, 8, 30},
      {AppendTestSize(AppendTestPadding(AppendTestWrapSize(fixed)), 60, 20), 60,
       20, 70, 30},
      {AppendTestSize(
           AppendTestWrapSize(AppendTestSizeRange(fixed, 3, 100, 40)), 60, 20),
       60, 20, 70, 30},
      {AppendTestSize(
           AppendTestSizeRange(AppendTestWrapSize(fixed), 3, 100, 40), 60, 20),
       100, 40, 50, 20},
      {AppendTestSize(AppendTestWrapHeight(AppendTestWrapWidth(fixed)), 60, 20),
       60, 20, 70, 30},
      {AppendTestSize(AppendTestWrapWidth(AppendTestWrapHeight(fixed)), 60, 20),
       60, 20, 70, 30},
      {AppendTestSize(AppendTestWrapSize(
                          AppendTestSize(AppendTestWrapSize(fixed), 60, 40)),
                      20, 10),
       20, 10, 90, 35},
      {AppendTestWidthFill(AppendTestWrapSize(fixed), 0.5), 100, 0, 50, 40},
      {AppendTestWrapHeight(width_only), 200, 0, 0, 0},
  };
  auto page = CreateComposePage();
  int index = 0;
  for (const auto& test : cases) {
    SCOPED_TRACE(index++);
    auto handle = CreateComposeHandle(manager);
    ASSERT_TRUE(
        ComposeModifierApplicator::Apply(handle.get(), test.source, nullptr)
            .success);
    page->InsertNode(handle->mount_root());
    FlushAndLayout(page);
    auto* child = handle->content_element()->slnode();
    auto* frame = handle->mount_root()->slnode();
    EXPECT_FLOAT_EQ(test.width, child->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(test.height, child->GetBorderBoundHeight());
    EXPECT_FLOAT_EQ(test.x, LeftFromAncestor(child, frame));
    EXPECT_FLOAT_EQ(test.y, TopFromAncestor(child, frame));
    page->RemoveNode(handle->mount_root());
  }
  // Full and fractional fills stop independently at each wrapped axis.
  for (bool both_axes : {false, true})
    for (double fraction : {1., 0.5}) {
      auto handle = CreateComposeHandle(manager);
      auto wrapped =
          both_axes ? AppendTestWrapSize(fixed) : AppendTestWrapHeight(fixed);
      auto fill = AppendTestWidthFill(wrapped, fraction);
      fill.Table()->SetValue("specifiedAxes", lepus::Value(3));
      ASSERT_TRUE(ComposeModifierApplicator::Apply(handle.get(), fill, nullptr)
                      .success);
      page->InsertNode(handle->mount_root());
      FlushAndLayout(page);
      auto* child = handle->content_element()->slnode();
      EXPECT_FLOAT_EQ(both_axes ? 200 * fraction : 200,
                      child->GetBorderBoundWidth());
      EXPECT_FLOAT_EQ(80 * fraction, child->GetBorderBoundHeight());
      EXPECT_FLOAT_EQ(200,
                      handle->mount_root()->slnode()->GetBorderBoundWidth());
      EXPECT_FLOAT_EQ(80,
                      handle->mount_root()->slnode()->GetBorderBoundHeight());
      page->RemoveNode(handle->mount_root());
    }
}

TEST_P(ModifierElementTest, WrapContentHeightAndSizeReplaceCloneAndRemove) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  for (bool both_axes : {false, true, false}) {
    ASSERT_TRUE(
        ComposeModifierApplicator::Apply(
            handle.get(),
            AppendTestSize(both_axes
                               ? AppendTestWrapSize(AppendTestSize({}, 200, 80),
                                                    "end", "end", true)
                               : AppendTestWrapHeight(
                                     AppendTestSize({}, 200, 80), "end", true),
                           300, 120),
            nullptr)
            .success);
    if (!handle->mount_root()->parent()) page->InsertNode(handle->mount_root());
    FlushAndLayout(page);
    EXPECT_EQ(owner, handle->content_element());
    EXPECT_FLOAT_EQ(
        -40, TopFromAncestor(owner->slnode(), handle->mount_root()->slnode()));
    for (bool resolved : {false, true}) {
      auto clone = TreeResolver::CloneElements(
          handle->mount_root(), handle->mount_root()->style_sheet_manager(),
          resolved, TreeResolver::CloningDepth::kTree);
      page->InsertNode(clone);
      FlushAndLayout(page);
      auto* content = WrappedContent(clone.get())->slnode();
      EXPECT_FLOAT_EQ(both_axes ? 300 : 200, content->GetBorderBoundWidth());
      EXPECT_FLOAT_EQ(120, content->GetBorderBoundHeight());
      EXPECT_FLOAT_EQ(-40, TopFromAncestor(content, clone->slnode()));
      page->RemoveNode(clone);
    }
  }
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  handle.get(), AppendTestSize({}, 60, 20), nullptr)
                  .success);
  FlushAndLayout(page);
  EXPECT_EQ(owner, handle->mount_root());
  EXPECT_FLOAT_EQ(20, owner->slnode()->GetBorderBoundHeight());
}

TEST_P(ModifierElementTest, WrapContentHeightAndSizeRejectInvalidAlignments) {
  auto handle = CreateComposeHandle(manager);
  auto root = handle->mount_root();
  for (auto source : {AppendTestWrapHeight({}, "invalid"),
                      AppendTestWrapSize({}, "invalid", "end"),
                      AppendTestWrapSize({}, "end", "invalid")}) {
    EXPECT_FALSE(ComposeModifierApplicator::Apply(handle.get(), source, nullptr)
                     .success);
    EXPECT_EQ(root, handle->mount_root());
  }
}

TEST_P(ModifierElementTest,
       WrapContentHeightAndSizeMeasureTextImageRowAndColumn) {
  platform_impl_->text_layout_impl_ = std::make_unique<WrapTextLayoutProbe>();
  auto page = CreateComposePage();
  for (int kind = 0; kind < 4; ++kind) {
    for (bool both_axes : {false, true})
      for (bool unbounded : {false, true}) {
        SCOPED_TRACE(kind);
        auto handle = CreateComposeHandle(
            manager, kind == 0   ? ComposeElementKind::kText
                     : kind == 1 ? ComposeElementKind::kImage
                                 : ComposeElementKind::kView);
        auto source = both_axes
                          ? AppendTestWrapSize(AppendTestSize({}, 200, 30),
                                               "end", "end", unbounded)
                          : AppendTestWrapHeight(AppendTestSize({}, 200, 30),
                                                 "end", unbounded);
        if (kind == 1) source = AppendTestSize(source, 300, 120);
        ASSERT_TRUE(
            ComposeModifierApplicator::Apply(handle.get(), source, nullptr)
                .success);
        auto content = handle->content_element();
        if (kind == 0)
          content->SetAttribute("text", lepus::Value("wrapped text"));
        if (kind == 1)
          content->SetAttribute("src", lepus::Value("wrap-content.png"));
        if (kind >= 2) {
          content->SetStyle(kPropertyIDDisplay, lepus::Value("linear"));
          content->SetStyle(kPropertyIDLinearOrientation,
                            lepus::Value(kind == 2 ? "row" : "column"));
          for (int i = 0; i < 2; ++i) {
            auto child = CreateComposeHandle(manager);
            ASSERT_TRUE(ComposeModifierApplicator::Apply(
                            child.get(),
                            AppendTestSize({}, kind == 2 ? 150 : 300, 60),
                            nullptr)
                            .success);
            content->InsertNode(child->mount_root());
          }
        }
        page->InsertNode(handle->mount_root());
        FlushAndLayout(page);
        auto* frame = handle->mount_root()->slnode();
        auto* child = content->slnode();
        const float width = both_axes && unbounded ? 300 : 200;
        const float natural_height = kind == 0   ? (width == 300 ? 20 : 40)
                                     : kind == 2 ? 60
                                                 : 120;
        const float height =
            unbounded ? natural_height : std::min(natural_height, 30.f);
        EXPECT_FLOAT_EQ(200, frame->GetBorderBoundWidth());
        EXPECT_FLOAT_EQ(30, frame->GetBorderBoundHeight());
        EXPECT_FLOAT_EQ(width, child->GetBorderBoundWidth());
        EXPECT_FLOAT_EQ(height, child->GetBorderBoundHeight());
        EXPECT_FLOAT_EQ(200 - width, LeftFromAncestor(child, frame));
        EXPECT_FLOAT_EQ(30 - height, TopFromAncestor(child, frame));
        if (kind >= 2) EXPECT_EQ(2u, content->GetChildCount());
        page->RemoveNode(handle->mount_root());
      }
  }
}

TEST_P(ModifierElementTest, WrapContentHeightAndSizeDoNotMoveColumnSibling) {
  auto page = CreateComposePage();
  auto column = CreateComposeHandle(manager)->content_element();
  column->SetStyle(kPropertyIDDisplay, lepus::Value("linear"));
  column->SetStyle(kPropertyIDLinearOrientation, lepus::Value("column"));
  for (bool both_axes : {false, true}) {
    auto handle = CreateComposeHandle(manager);
    auto tail = CreateComposeHandle(manager);
    auto prefix = AppendTestSize({}, 200, 80);
    auto wrap = both_axes ? AppendTestWrapSize(prefix, "center", "center", true)
                          : AppendTestWrapHeight(prefix, "center", true);
    ASSERT_TRUE(ComposeModifierApplicator::Apply(
                    handle.get(), AppendTestSize(wrap, 300, 120), nullptr)
                    .success);
    ASSERT_TRUE(ComposeModifierApplicator::Apply(
                    tail.get(), AppendTestSize({}, 20, 20), nullptr)
                    .success);
    column->InsertNode(handle->mount_root());
    column->InsertNode(tail->mount_root());
    page->InsertNode(column);
    FlushAndLayout(page);
    EXPECT_FLOAT_EQ(80, tail->mount_root()
                            ->slnode()
                            ->GetBorderBoundTopFromParentPaddingBound());
    EXPECT_FLOAT_EQ(80, handle->mount_root()->slnode()->GetBorderBoundHeight());
    EXPECT_FLOAT_EQ(
        120, handle->content_element()->slnode()->GetBorderBoundHeight());
    page->RemoveNode(column);
    column->RemoveNode(handle->mount_root());
    column->RemoveNode(tail->mount_root());
  }
}

TEST_P(ModifierElementTest, WrapContentWidthAlignsWithoutChangingRowSlot) {
  for (bool unbounded : {false, true}) {
    for (bool rtl : {false, true}) {
      for (const auto* align : {"start", "center", "end"}) {
        for (float requested_width : {60.f, 61.f, 300.f, 301.f}) {
          auto page = CreateComposePage();
          auto row = CreateComposeHandle(manager)->content_element();
          row->SetStyle(kPropertyIDDisplay, lepus::Value("linear"));
          row->SetStyle(kPropertyIDLinearOrientation, lepus::Value("row"));
          row->SetStyle(kPropertyIDWidth, lepus::Value("300px"));
          row->SetStyle(kPropertyIDDirection,
                        lepus::Value(rtl ? "rtl" : "ltr"));
          auto handle = CreateComposeHandle(manager);
          auto owner = handle->content_element();
          auto tail = CreateComposeHandle(manager);
          auto source = AppendTestWrapWidth(AppendTestSize({}, 200, 80), align,
                                            unbounded);
          source = AppendTestSize(source, requested_width, 20);
          ASSERT_TRUE(
              ComposeModifierApplicator::Apply(handle.get(), source, nullptr)
                  .success);
          ASSERT_TRUE(ComposeModifierApplicator::Apply(
                          tail.get(), AppendTestSize({}, 20, 20), nullptr)
                          .success);
          row->InsertNode(handle->mount_root());
          row->InsertNode(tail->mount_root());
          page->InsertNode(row);
          FlushAndLayout(page);

          auto* frame = handle->mount_root()->slnode();
          auto* child = owner->slnode();
          const float width =
              unbounded ? requested_width : std::min(requested_width, 200.f);
          float x = std::string(align) == "center" ? (200 - width) / 2
                    : std::string(align) == "end"  ? 200 - width
                                                   : 0;
          if (rtl) x = 200 - width - x;
          x = std::floor(x + 0.5f);
          EXPECT_FLOAT_EQ(200, frame->GetBorderBoundWidth());
          EXPECT_FLOAT_EQ(80, frame->GetBorderBoundHeight());
          EXPECT_FLOAT_EQ(width, child->GetBorderBoundWidth());
          EXPECT_FLOAT_EQ(80, child->GetBorderBoundHeight());
          EXPECT_FLOAT_EQ(x, LeftFromAncestor(child, frame));
          EXPECT_EQ(frame, child->ParentLayoutObject()->ParentLayoutObject());
          EXPECT_EQ(frame->FirstChild(), child->ParentLayoutObject());
          EXPECT_EQ(nullptr, frame->GetSLMeasureFunc());
          EXPECT_EQ(nullptr, frame->GetSLAlignmentFunc());
          EXPECT_FLOAT_EQ(rtl ? 80 : 200,
                          tail->mount_root()
                              ->slnode()
                              ->GetBorderBoundLeftFromParentPaddingBound());
          EXPECT_FALSE(
              handle->mount_root()->computed_css_style()->IsOverflowHidden());
          page->RemoveNode(row);
        }
      }
    }
  }
}

TEST_P(ModifierElementTest, WrapContentWidthPreservesHeightAndParentRanges) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  handle.get(), AppendTestSize(AppendTestWrapWidth({}), 60, 20),
                  nullptr)
                  .success);
  page->InsertNode(handle->mount_root());
  FlushAndLayout(page);
  auto* frame = handle->mount_root()->slnode();
  auto* child = handle->content_element()->slnode();
  for (const auto& constraints :
       {starlight::ComposeConstraints{120, 200, 50, 90},
        starlight::ComposeConstraints{0, 200, 10, 90},
        starlight::ComposeConstraints{200, 200, 50, 50}}) {
    frame->UpdateMeasureWithComposeConstraints(constraints, true);
    EXPECT_FLOAT_EQ(std::max(60.f, constraints.min_width),
                    frame->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(60, child->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(std::max(20.f, constraints.min_height),
                    child->GetBorderBoundHeight());
    EXPECT_FLOAT_EQ(child->GetBorderBoundHeight(),
                    frame->GetBorderBoundHeight());
  }
}

TEST_P(ModifierElementTest, WrapContentWidthCentersOnPhysicalPixels) {
  for (float physical_scale : {1.f, 2.f}) {
    auto page = CreateComposePage(1, physical_scale);
    for (bool rtl : {false, true}) {
      for (float width : {61.f, 301.f}) {
        auto handle = CreateComposeHandle(manager);
        auto source = AppendTestSize(
            AppendTestWrapWidth(AppendTestSize({}, 200, 40), "center", true),
            width, 20);
        ASSERT_TRUE(
            ComposeModifierApplicator::Apply(handle.get(), source, nullptr)
                .success);
        handle->mount_root()->SetStyle(kPropertyIDDirection,
                                       lepus::Value(rtl ? "rtl" : "ltr"));
        page->InsertNode(handle->mount_root());
        FlushAndLayout(page);
        const float x = std::floor((200 - width) * physical_scale / 2 + 0.5f) /
                        physical_scale;
        EXPECT_FLOAT_EQ(x, LeftFromAncestor(handle->content_element()->slnode(),
                                            handle->mount_root()->slnode()));
        page->RemoveNode(handle->mount_root());
      }
    }
  }
}

TEST_P(ModifierElementTest,
       WrapContentWidthMeasuresNaturalContentWithinHeight) {
  auto page = CreateComposePage();
  for (bool unbounded : {false, true}) {
    auto handle = CreateComposeHandle(manager);
    ASSERT_TRUE(ComposeModifierApplicator::Apply(
                    handle.get(),
                    AppendTestWrapWidth(AppendTestSize({}, 200, 80), "center",
                                        unbounded),
                    nullptr)
                    .success);
    page->InsertNode(handle->mount_root());
    page->FlushActionsAsRoot();
    auto* child = handle->content_element()->slnode();
    child->SetSLComposeMeasureFunc(
        [](void*, const starlight::ComposeConstraints& constraints, bool) {
          EXPECT_FLOAT_EQ(0, constraints.min_width);
          EXPECT_FLOAT_EQ(80, constraints.min_height);
          EXPECT_FLOAT_EQ(80, constraints.max_height);
          return FloatSize(constraints.ConstrainWidth(300),
                           constraints.ConstrainHeight(20));
        });
    page->Layout(std::make_shared<PipelineOptions>());
    auto* frame = handle->mount_root()->slnode();
    EXPECT_FLOAT_EQ(200, frame->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(unbounded ? 300 : 200, child->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(80, child->GetBorderBoundHeight());
    page->RemoveNode(handle->mount_root());
  }
}

TEST_P(ModifierElementTest, WrapContentWidthKeepsSizePaddingAndFillOrder) {
  const auto fixed_width = AppendTestSize({}, 200, 40);
  const struct {
    lepus::Value source;
    float outer_width;
    float content_width;
    float content_x;
  } cases[] = {
      {AppendTestSize(AppendTestWrapWidth(fixed_width), 60, 20), 200, 60, 70},
      {AppendTestSize(AppendTestWrapWidth(AppendTestPadding(fixed_width)), 60,
                      20),
       200, 60, 70},
      {AppendTestSize(AppendTestPadding(AppendTestWrapWidth(fixed_width)), 60,
                      20),
       200, 60, 70},
      {AppendTestSize(
           AppendTestWrapWidth(AppendTestSize(AppendTestPadding({}), 200, 40)),
           60, 20),
       216, 60, 78},
      {AppendTestSize(AppendTestWrapWidth(AppendTestSize(
                          AppendTestWrapWidth(fixed_width), 60, 20)),
                      20, 10),
       200, 20, 90},
      {AppendTestSize(
           AppendTestSizeRange(AppendTestWrapWidth(fixed_width), 1, 80), 60,
           20),
       200, 80, 60},
      {AppendTestSize(AppendTestWrapWidth(AppendTestSizeRange({}, 1, 120)), 60,
                      20),
       120, 60, 30},
      {AppendTestWidthFill(AppendTestPadding(AppendTestWrapWidth(fixed_width)),
                           1),
       200, 184, 8},
      {AppendTestWidthFill(AppendTestWrapWidth(fixed_width), 0.5), 200, 100,
       50},
  };
  auto page = CreateComposePage();
  int case_index = 0;
  for (const auto& test : cases) {
    SCOPED_TRACE(case_index++);
    auto handle = CreateComposeHandle(manager);
    ASSERT_TRUE(
        ComposeModifierApplicator::Apply(handle.get(), test.source, nullptr)
            .success);
    page->InsertNode(handle->mount_root());
    FlushAndLayout(page);
    auto* frame = handle->mount_root()->slnode();
    auto* child = handle->content_element()->slnode();
    EXPECT_FLOAT_EQ(test.outer_width, frame->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(test.content_width, child->GetBorderBoundWidth());
    float x = 0;
    for (auto* node = child; node != frame; node = node->ParentLayoutObject()) {
      ASSERT_NE(node->ParentLayoutObject(), nullptr);
      x += node->GetBoundLeftFrom(node->ParentLayoutObject(),
                                  starlight::BoundType::kBorder,
                                  starlight::BoundType::kBorder);
    }
    EXPECT_FLOAT_EQ(test.content_x, x);
    page->RemoveNode(handle->mount_root());
  }
}

TEST_P(ModifierElementTest, WrapContentWidthClonesAndClearsOnRemoval) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  handle.get(),
                  AppendTestSize(AppendTestWrapWidth(
                                     AppendTestSize({}, 200, 40), "end", true),
                                 300, 20),
                  nullptr)
                  .success);
  page->InsertNode(handle->mount_root());
  FlushAndLayout(page);
  for (bool resolved : {false, true}) {
    auto clone = TreeResolver::CloneElements(
        handle->mount_root(), handle->mount_root()->style_sheet_manager(),
        resolved, TreeResolver::CloningDepth::kTree);
    page->InsertNode(clone);
    FlushAndLayout(page);
    EXPECT_FLOAT_EQ(200, clone->slnode()->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(
        300, WrappedContent(clone.get())->slnode()->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(-100,
                    LeftFromAncestor(WrappedContent(clone.get())->slnode(),
                                     clone->slnode()));
    starlight::LayoutComputedStyle copy(1);
    copy.CopyFrom(*WrappedContent(clone.get())
                       ->slnode()
                       ->ParentLayoutObject()
                       ->GetCSSStyle());
    EXPECT_TRUE(copy.GetWidth().IsMaxContent());
    copy.Reset();
    EXPECT_TRUE(copy.GetWidth().IsAuto());
    page->RemoveNode(clone);
  }
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  handle.get(), AppendTestSize({}, 60, 20), nullptr)
                  .success);
  FlushAndLayout(page);
  EXPECT_EQ(owner, handle->mount_root());
  EXPECT_FLOAT_EQ(60, owner->slnode()->GetBorderBoundWidth());
  EXPECT_FALSE(owner->slnode()->GetCSSStyle()->GetWidth().IsIntrinsic());
}

TEST_P(ModifierElementTest, WrapContentWidthKeepsHeightOnSameFrame) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  auto height = AppendTestSize({}, 0, 40);
  height.Table()->SetValue("specifiedAxes", lepus::Value(2));
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  handle.get(),
                  AppendTestSize(AppendTestWrapWidth(height), 60, 20), nullptr)
                  .success);
  page->InsertNode(handle->mount_root());
  FlushAndLayout(page);
  auto* frame = handle->mount_root()->slnode();
  auto* child = handle->content_element()->slnode();
  EXPECT_EQ(frame, child->ParentLayoutObject());
  EXPECT_FLOAT_EQ(60, frame->GetBorderBoundWidth());
  EXPECT_FLOAT_EQ(40, frame->GetBorderBoundHeight());
  EXPECT_FLOAT_EQ(40, child->GetBorderBoundHeight());
}

TEST_P(ModifierElementTest, WrapContentWidthReplacesMountedFrames) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  for (bool unbounded : {false, true, false}) {
    ASSERT_TRUE(
        ComposeModifierApplicator::Apply(
            handle.get(),
            AppendTestSize(AppendTestWrapWidth(AppendTestSize({}, 200, 40),
                                               "end", unbounded),
                           300, 20),
            nullptr)
            .success);
    if (!handle->mount_root()->parent()) page->InsertNode(handle->mount_root());
    FlushAndLayout(page);
    EXPECT_EQ(owner, handle->content_element());
    EXPECT_EQ(handle->mount_root().get(), page->GetChildAt(0));
    EXPECT_FLOAT_EQ(200, handle->mount_root()->slnode()->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(unbounded ? 300 : 200,
                    owner->slnode()->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(
        unbounded ? -100 : 0,
        LeftFromAncestor(owner->slnode(), handle->mount_root()->slnode()));
  }
}

TEST_P(ModifierElementTest, WrapContentWidthRejectsInvalidIrBeforeMutation) {
  auto handle = CreateComposeHandle(manager);
  auto root = handle->mount_root();
  for (const auto& source :
       {AppendTestWrapWidth({}, "invalid"), AppendTestWrapWidth({}, "left")}) {
    EXPECT_FALSE(ComposeModifierApplicator::Apply(handle.get(), source, nullptr)
                     .success);
    EXPECT_EQ(root, handle->mount_root());
  }
  auto source = AppendTestWrapWidth({});
  source.Table()->SetValue("value", lepus::Value(1));
  EXPECT_FALSE(
      ComposeModifierApplicator::Apply(handle.get(), source, nullptr).success);
  EXPECT_EQ(root, handle->mount_root());
}

TEST_P(ModifierElementTest, WrapContentWidthMeasuresRealTextElement) {
  auto probe = std::make_unique<WrapTextLayoutProbe>();
  auto* measured_text = probe.get();
  platform_impl_->text_layout_impl_ = std::move(probe);
  auto page = CreateComposePage();
  for (bool unbounded : {false, true}) {
    for (bool rtl : {false, true}) {
      for (const auto* align : {"start", "center", "end"}) {
        auto handle = CreateComposeHandle(manager, ComposeElementKind::kText);
        auto width = AppendTestSize({}, 200, 0);
        width.Table()->SetValue("specifiedAxes", lepus::Value(1));
        ASSERT_TRUE(ComposeModifierApplicator::Apply(
                        handle.get(),
                        AppendTestWrapWidth(width, align, unbounded), nullptr)
                        .success);
        auto owner = handle->content_element();
        ASSERT_TRUE(owner->is_text());
        owner->SetAttribute("text", lepus::Value("wrap content measurement"));
        handle->mount_root()->SetStyle(kPropertyIDDirection,
                                       lepus::Value(rtl ? "rtl" : "ltr"));
        page->InsertNode(handle->mount_root());
        const int previous_calls = measured_text->calls;
        FlushAndLayout(page);
        EXPECT_GT(measured_text->calls, previous_calls);
        EXPECT_EQ(unbounded ? SLMeasureModeIndefinite : SLMeasureModeAtMost,
                  measured_text->last_width_mode);
        if (!unbounded) EXPECT_FLOAT_EQ(200, measured_text->last_width);
        auto* frame = handle->mount_root()->slnode();
        auto* content = owner->slnode();
        EXPECT_FLOAT_EQ(200, frame->GetBorderBoundWidth());
        EXPECT_FLOAT_EQ(unbounded ? 300 : 200, content->GetBorderBoundWidth());
        EXPECT_FLOAT_EQ(unbounded ? 20 : 40, frame->GetBorderBoundHeight());
        float x = !unbounded                       ? 0
                  : std::string(align) == "center" ? -50
                  : std::string(align) == "end"    ? -100
                                                   : 0;
        if (rtl) x = 200 - content->GetBorderBoundWidth() - x;
        EXPECT_FLOAT_EQ(x, LeftFromAncestor(content, frame));
        EXPECT_EQ(frame, content->ParentLayoutObject()->ParentLayoutObject());
        EXPECT_EQ("wrap content measurement",
                  static_cast<TextElement*>(owner.get())->content().str());
        page->RemoveNode(handle->mount_root());
      }
    }
  }
}

TEST_P(ModifierElementTest, WrapContentWidthUsesExistingCssStyleBindings) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  auto source = AppendTestSize(
      AppendTestWrapWidth(AppendTestSize({}, 200, 40), "end", true), 300, 20);
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(handle.get(), source, nullptr).success);
  page->InsertNode(handle->mount_root());
  FlushAndLayout(page);
  EXPECT_FLOAT_EQ(200, handle->mount_root()->slnode()->GetBorderBoundWidth());
  EXPECT_FLOAT_EQ(300,
                  handle->content_element()->slnode()->GetBorderBoundWidth());

  auto mts_runtime = runtime::MTSRuntime::CreateContext(
      runtime::ContextType::LepusNGContextType);
  mts_runtime->Initialize();
  mts_runtime->SetGlobalData(
      BASE_STATIC_STRING(tasm::kTemplateAssembler),
      lepus::Value(static_cast<runtime::MTSRuntime::Delegate*>(tasm.get())));
  Renderer::RegisterBuiltin(mts_runtime.get(), ArchOption::FIBER_ARCH);
  mts_runtime->SetGlobalData("wrapPage", lepus::Value(page));
  mts_runtime->SetGlobalData("wrapPageId", lepus::Value(page->impl_id()));
  mts_runtime->SetGlobalData("wrapWidthId",
                             lepus::Value(static_cast<int>(kPropertyIDWidth)));
  mts_runtime->SetGlobalData(
      "wrapJustifyId", lepus::Value(static_cast<int>(kPropertyIDJustifyItems)));
  const std::string script = R"JS(
    globalThis.wrapped = __CreateCompose(wrapPageId, 1);
    __SetComposeModifier(wrapped, {
      op: 8, specifiedAxes: 3, width: 300, height: 20, previous: {
        op: 3, propertyId: wrapJustifyId, value: 'center', previous: {
          op: 3, propertyId: wrapWidthId, value: 'max-content', previous: {
            op: 8, specifiedAxes: 3, width: 200, height: 40
          }
        }
      }
    });
    __InsertElementAt(wrapPage, wrapped, 1);
    wrapped;
  )JS";
  lepus::Value value;
  ASSERT_TRUE(runtime::MTSRuntime::ToQuickContext(mts_runtime.get())
                  ->EvalBuf(script.c_str(), script.size(), value,
                            "wrap-style-test.js"));
  auto root = GetComposeMountRootOrFiberElementFromValue(value);
  ASSERT_TRUE(root->is_modifier());
  FlushAndLayout(page);
  EXPECT_FLOAT_EQ(200, root->slnode()->GetBorderBoundWidth());
  auto* child = WrappedContent(root.get())->slnode();
  EXPECT_FLOAT_EQ(300, child->GetBorderBoundWidth());
  EXPECT_FLOAT_EQ(-50, LeftFromAncestor(child, root->slnode()));
}

TEST_P(ModifierElementTest, WrapContentWidthPreservesImageContentAndSize) {
  auto page = CreateComposePage();
  for (bool unbounded : {false, true}) {
    for (bool rtl : {false, true}) {
      for (const auto* align : {"start", "center", "end"}) {
        auto handle = CreateComposeHandle(manager, ComposeElementKind::kImage);
        ASSERT_TRUE(
            ComposeModifierApplicator::Apply(
                handle.get(),
                AppendTestSize(AppendTestWrapWidth(AppendTestSize({}, 200, 40),
                                                   align, unbounded),
                               300, 20),
                nullptr)
                .success);
        auto owner = handle->content_element();
        ASSERT_TRUE(owner->is_image());
        owner->SetAttribute("src", lepus::Value("wrap-content.png"));
        handle->mount_root()->SetStyle(kPropertyIDDirection,
                                       lepus::Value(rtl ? "rtl" : "ltr"));
        page->InsertNode(handle->mount_root());
        FlushAndLayout(page);
        auto* frame = handle->mount_root()->slnode();
        auto* content = owner->slnode();
        EXPECT_FLOAT_EQ(200, frame->GetBorderBoundWidth());
        EXPECT_FLOAT_EQ(unbounded ? 300 : 200, content->GetBorderBoundWidth());
        EXPECT_FLOAT_EQ(40, content->GetBorderBoundHeight());
        float x = !unbounded                       ? 0
                  : std::string(align) == "center" ? -50
                  : std::string(align) == "end"    ? -100
                                                   : 0;
        if (rtl) x = 200 - content->GetBorderBoundWidth() - x;
        EXPECT_FLOAT_EQ(x, LeftFromAncestor(content, frame));
        EXPECT_EQ("wrap-content.png",
                  static_cast<ImageElement*>(owner.get())->src().str());
        page->RemoveNode(handle->mount_root());
      }
    }
  }
}

TEST_P(ModifierElementTest, WrapContentWidthMeasuresRowAndColumnChildren) {
  auto page = CreateComposePage();
  for (bool row : {false, true}) {
    for (bool unbounded : {false, true}) {
      for (bool rtl : {false, true}) {
        for (const auto* align : {"start", "center", "end"}) {
          auto handle = CreateComposeHandle(manager);
          auto width = AppendTestSize({}, 200, 0);
          width.Table()->SetValue("specifiedAxes", lepus::Value(1));
          ASSERT_TRUE(ComposeModifierApplicator::Apply(
                          handle.get(),
                          AppendTestWrapWidth(width, align, unbounded), nullptr)
                          .success);
          auto owner = handle->content_element();
          owner->SetStyle(kPropertyIDDisplay, lepus::Value("linear"));
          owner->SetStyle(kPropertyIDLinearOrientation,
                          lepus::Value(row ? "row" : "column"));
          handle->mount_root()->SetStyle(kPropertyIDDirection,
                                         lepus::Value(rtl ? "rtl" : "ltr"));
          auto first = CreateComposeHandle(manager);
          auto second = CreateComposeHandle(manager);
          for (auto* child : {first.get(), second.get()}) {
            ASSERT_TRUE(
                ComposeModifierApplicator::Apply(
                    child, AppendTestSize({}, row ? 150 : 300, 20), nullptr)
                    .success);
            owner->InsertNode(child->mount_root());
          }
          page->InsertNode(handle->mount_root());
          FlushAndLayout(page);
          auto* frame = handle->mount_root()->slnode();
          auto* content = owner->slnode();
          EXPECT_EQ(starlight::DisplayType::kLinear,
                    content->GetCSSStyle()->GetDisplay(
                        content->GetLayoutConfigs(), content->attr_map()));
          EXPECT_EQ(2u, owner->GetChildCount());
          EXPECT_FLOAT_EQ(200, frame->GetBorderBoundWidth());
          EXPECT_FLOAT_EQ(unbounded ? 300 : 200,
                          content->GetBorderBoundWidth());
          EXPECT_FLOAT_EQ(row ? 20 : 40, frame->GetBorderBoundHeight());
          float x = !unbounded                       ? 0
                    : std::string(align) == "center" ? -50
                    : std::string(align) == "end"    ? -100
                                                     : 0;
          if (rtl) x = 200 - content->GetBorderBoundWidth() - x;
          EXPECT_FLOAT_EQ(x, LeftFromAncestor(content, frame));
          EXPECT_EQ(first->mount_root()->slnode(), content->FirstChild());
          EXPECT_FLOAT_EQ(row ? 0 : 20,
                          second->mount_root()
                              ->slnode()
                              ->GetBorderBoundTopFromParentPaddingBound());
          page->RemoveNode(handle->mount_root());
        }
      }
    }
  }
}

TEST_P(ModifierElementTest, GridPlacementParentDataFollowsModifierFrames) {
  auto page = CreateComposePage();
  auto grid = CreateComposeHandle(manager);
  auto grid_style = AppendTestStyle({}, kPropertyIDDisplay, "grid");
  grid_style = AppendTestStyle(grid_style, kPropertyIDGridTemplateColumns,
                               "60px 70px 80px");
  grid_style =
      AppendTestStyle(grid_style, kPropertyIDGridTemplateRows, "40px 50px");
  ASSERT_TRUE(ComposeModifierApplicator::Apply(grid.get(), grid_style, nullptr)
                  .success);
  page->InsertNode(grid->mount_root());
  auto item = CreateComposeHandle(manager);
  auto placement = AppendTestStyle({}, kPropertyIDGridColumnStart, "2");
  placement = AppendTestStyle(placement, kPropertyIDGridColumnEnd, "auto");
  placement = AppendTestStyle(placement, kPropertyIDGridColumnSpan, "2");
  placement = AppendTestStyle(placement, kPropertyIDGridRowStart, "1");
  placement = AppendTestStyle(placement, kPropertyIDGridRowSpan, "2");
  for (bool padding_first : {false, true}) {
    auto source = padding_first
                      ? AppendTestStyle(AppendTestPadding({}),
                                        kPropertyIDGridColumnStart, "2")
                      : AppendTestPadding(placement);
    if (padding_first) {
      source = AppendTestStyle(source, kPropertyIDGridColumnEnd, "auto");
      source = AppendTestStyle(source, kPropertyIDGridColumnSpan, "2");
      source = AppendTestStyle(source, kPropertyIDGridRowStart, "1");
      source = AppendTestStyle(source, kPropertyIDGridRowSpan, "2");
    }
    ASSERT_TRUE(
        ComposeModifierApplicator::Apply(item.get(), source, nullptr).success);
    grid->content_element()->InsertNode(item->mount_root());
    FlushAndLayout(page);
    const auto* root_style = item->mount_root()->slnode()->GetCSSStyle();
    EXPECT_EQ(2, root_style->GetGridColumnStart());
    EXPECT_EQ(2, root_style->GetGridColumnSpan());
    EXPECT_EQ(1, root_style->GetGridRowStart());
    EXPECT_EQ(2, root_style->GetGridRowSpan());
    EXPECT_FLOAT_EQ(60, item->mount_root()
                            ->slnode()
                            ->GetBorderBoundLeftFromParentPaddingBound());
    grid->content_element()->RemoveNode(item->mount_root());
  }
}

TEST_P(ModifierElementTest, ComposeParentLayoutAppliesGridCssBeforeMeasure) {
  for (bool new_style_pipeline : {false, true}) {
    SCOPED_TRACE(new_style_pipeline);
    manager->GetConfig()->SetEnableNewStylingPipeline(new_style_pipeline);
    auto page = CreateComposePage();
    auto runtime = runtime::MTSRuntime::CreateContext(
        runtime::ContextType::LepusNGContextType);
    runtime->Initialize();
    runtime->SetGlobalData(
        BASE_STATIC_STRING(tasm::kTemplateAssembler),
        lepus::Value(static_cast<runtime::MTSRuntime::Delegate*>(tasm.get())));
    Renderer::RegisterBuiltin(runtime.get(), ArchOption::FIBER_ARCH);
    runtime->SetGlobalData("gridPageId", lepus::Value(page->impl_id()));
    const std::pair<const char*, CSSPropertyID> style_properties[] = {
        {"gridRowStartId", kPropertyIDGridRowStart},
        {"gridColumnStartId", kPropertyIDGridColumnStart},
        {"gridRowSpanId", kPropertyIDGridRowSpan},
        {"gridColumnSpanId", kPropertyIDGridColumnSpan},
        {"gridJustifyId", kPropertyIDJustifySelf},
        {"gridAlignId", kPropertyIDAlignSelf},
    };
    for (const auto& [name, id] : style_properties) {
      runtime->SetGlobalData(name, lepus::Value(static_cast<int>(id)));
    }
    const std::string script = R"JS(
      globalThis.owner = __CreateCompose(gridPageId, 1);
      globalThis.grid = __CreateCompose(gridPageId, 1);
      globalThis.gridItem = __CreateCompose(gridPageId, 1);
      globalThis.positionedItem = __CreateCompose(gridPageId, 1);
      globalThis.gridFlow = 'row';
      globalThis.columnGap = 10;
      globalThis.rowGap = 0;
      globalThis.gridConfigCalls = 0;
      globalThis.gridConfigBounds = [];
      globalThis.gridItemColumn = '-2';
      let appliedGridItemColumn = gridItemColumn;
      __SetComposeModifier(owner, {op: 9, specifiedAxes: 3, fraction: 1});
      __SetCustomLayout(owner, (minW, maxW, minH, maxH) => {
        ++gridConfigCalls;
        gridConfigBounds = [minW, maxW, minH, maxH];
        __SetInlineStyles(grid, {
          'display': 'grid',
          'justify-items': 'start',
          'align-items': 'start',
          'grid-template-columns': maxW > 100 ? '40px 40px 40px' : '40px',
          'grid-template-rows': '30px 30px',
          'grid-column-gap': columnGap,
          'grid-row-gap': rowGap,
          'grid-auto-flow': gridFlow
        });
        if (gridItemColumn !== appliedGridItemColumn) {
          __SetComposeModifier(gridItem,
            gridItemStyles('1', gridItemColumn, 1, 'start', padding));
          appliedGridItemColumn = gridItemColumn;
        }
        __ResolveElementSubtree(grid);
        return __MeasureElement(owner, grid, minW, maxW, minH, maxH);
      }, () => {
        __PlaceElement(owner, grid, 0, 0, 0);
        return true;
      });
      globalThis.gridItemStyles = (row, column, span, alignment, previous) =>
        [
          [gridRowStartId, row],
          [gridColumnStartId, column],
          [gridRowSpanId, span],
          [gridColumnSpanId, span],
          [gridJustifyId, alignment],
          [gridAlignId, alignment]
        ].reduce((previous, [propertyId, value]) => ({
          op: typeof value === 'number' ? 2 : 3, propertyId, value, previous
        }), previous);
      const padding = {op: 7, start: 2, top: 2, end: 2, bottom: 2};
      __SetComposeModifier(gridItem, gridItemStyles('1', '-2', 1, 'start', padding));
      __SetComposeModifier(positionedItem, gridItemStyles('2', '2', 1, 'start'));
      __InsertElementAt(grid, gridItem, 0);
      __InsertElementAt(grid, positionedItem, 1);
      __InsertElementAt(grid, __CreateCompose(gridPageId, 1), 2);
      __InsertElementAt(grid, __CreateCompose(gridPageId, 1), 3);
      __InsertElementAt(owner, grid, 0);
      owner;
    )JS";
    auto eval = [&](const std::string& source) {
      lepus::Value value;
      EXPECT_TRUE(runtime::MTSRuntime::ToQuickContext(runtime.get())
                      ->EvalBuf(source.c_str(), source.size(), value,
                                "compose-grid-parent-data.js"));
      return value;
    };
    auto owner = GetComposeMountRootOrFiberElementFromValue(eval(script));
    ASSERT_TRUE(owner);
    ASSERT_EQ(1, owner->GetChildCount());
    auto* grid = owner->GetChildAt(0);
    page->InsertNode(owner);

    auto flush = [&] {
      auto options = std::make_shared<PipelineOptions>();
      manager->OnPatchFinish(options, page.get());
    };
    auto resize = [&](float width) {
      manager->UpdateViewport(width, SLMeasureModeDefinite, 100,
                              SLMeasureModeDefinite, false);
      flush();
    };
    resize(80);
    auto* child = grid->GetChildAt(0)->slnode();
    auto* positioned_child = grid->GetChildAt(1)->slnode();
    auto* auto_child = grid->GetChildAt(3)->slnode();
    ASSERT_TRUE(grid->GetChildAt(0)->is_modifier());
    EXPECT_EQ(-2, child->GetCSSStyle()->GetGridColumnStart());
    EXPECT_EQ(2, positioned_child->GetCSSStyle()->GetGridRowStart());
    EXPECT_EQ(2, positioned_child->GetCSSStyle()->GetGridColumnStart());
    EXPECT_EQ(1, positioned_child->GetCSSStyle()->GetGridRowSpan());
    EXPECT_EQ(1, positioned_child->GetCSSStyle()->GetGridColumnSpan());
    EXPECT_EQ(starlight::JustifyType::kStart,
              positioned_child->GetCSSStyle()->GetJustifySelfType());
    EXPECT_EQ(starlight::FlexAlignType::kStart,
              positioned_child->GetCSSStyle()->GetAlignSelf());
    for (const float width : {80.f, 160.f, 80.f}) {
      SCOPED_TRACE(width);
      resize(width);
      EXPECT_FLOAT_EQ(width > 100 ? 100.f : 0.f,
                      child->GetBorderBoundLeftFromParentPaddingBound());
      EXPECT_EQ(child, grid->GetChildAt(0)->slnode());
    }

    resize(160);
    EXPECT_FLOAT_EQ(
        50, positioned_child->GetBorderBoundLeftFromParentPaddingBound());
    EXPECT_FLOAT_EQ(
        30, positioned_child->GetBorderBoundTopFromParentPaddingBound());
    EXPECT_FLOAT_EQ(50, auto_child->GetBorderBoundLeftFromParentPaddingBound());
    EXPECT_FLOAT_EQ(0, auto_child->GetBorderBoundTopFromParentPaddingBound());
    const auto config_calls = eval("gridConfigCalls").Number();
    const auto bounds = eval("gridConfigBounds.join(',')").StdString();
    ASSERT_EQ("160,160,100,100", bounds);
    EXPECT_FLOAT_EQ(160, grid->slnode()->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(100, grid->slnode()->GetBorderBoundHeight());
    eval("gridFlow = 'column'; columnGap = 14; rowGap = 7.5;");
    flush();
    EXPECT_EQ(config_calls, eval("gridConfigCalls").Number());
    eval("__InvalidateLayout(owner);");
    EXPECT_EQ(config_calls, eval("gridConfigCalls").Number());
    flush();
    EXPECT_GT(eval("gridConfigCalls").Number(), config_calls);
    EXPECT_EQ(bounds, eval("gridConfigBounds.join(',')").StdString());
    EXPECT_FLOAT_EQ(
        54, positioned_child->GetBorderBoundLeftFromParentPaddingBound());
    EXPECT_FLOAT_EQ(
        37.5, positioned_child->GetBorderBoundTopFromParentPaddingBound());
    EXPECT_FLOAT_EQ(108, child->GetBorderBoundLeftFromParentPaddingBound());
    EXPECT_FLOAT_EQ(0, auto_child->GetBorderBoundLeftFromParentPaddingBound());
    EXPECT_FLOAT_EQ(37.5,
                    auto_child->GetBorderBoundTopFromParentPaddingBound());
    EXPECT_FLOAT_EQ(160, grid->slnode()->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(100, grid->slnode()->GetBorderBoundHeight());
    EXPECT_EQ(positioned_child, grid->GetChildAt(1)->slnode());
    const auto* grid_style = grid->slnode()->GetCSSStyle();
    EXPECT_EQ(3U, grid_style->GetGridTemplateColumns().size());
    EXPECT_EQ(starlight::GridAutoFlowType::kColumn,
              grid_style->GetGridAutoFlow());

    // A child style update must also invalidate placement at the same size.
    const auto previous_calls = eval("gridConfigCalls").Number();
    eval(
        "__SetComposeModifier(positionedItem, gridItemStyles('2', 'auto', 1, "
        "'end'));");
    flush();
    EXPECT_GT(eval("gridConfigCalls").Number(), previous_calls);
    EXPECT_EQ(bounds, eval("gridConfigBounds.join(',')").StdString());
    EXPECT_EQ(0, positioned_child->GetCSSStyle()->GetGridColumnStart());
    EXPECT_FLOAT_EQ(
        40, positioned_child->GetBorderBoundLeftFromParentPaddingBound());
    EXPECT_FLOAT_EQ(
        67.5, positioned_child->GetBorderBoundTopFromParentPaddingBound());

    // Modifier replacement clears the old styles on the retained carrier.
    eval("__SetComposeModifier(positionedItem, null);");
    flush();
    EXPECT_EQ(0, positioned_child->GetCSSStyle()->GetGridRowStart());
    EXPECT_EQ(0, positioned_child->GetCSSStyle()->GetGridColumnStart());
    EXPECT_EQ(starlight::JustifyType::kAuto,
              positioned_child->GetCSSStyle()->GetJustifySelfType());
    EXPECT_FLOAT_EQ(
        0, positioned_child->GetBorderBoundTopFromParentPaddingBound());

    // A measure-time placement change reuses the content of a padded item.
    const auto content =
        GetComposeContentOrFiberElementFromValue(eval("gridItem"));
    eval("gridItemColumn = 'auto'; __InvalidateLayout(owner);");
    flush();
    auto* mount = grid->GetChildAt(0);
    ASSERT_TRUE(mount->is_modifier());
    EXPECT_EQ(content.get(), mount->GetChildAt(0));
    EXPECT_EQ(0, mount->slnode()->GetCSSStyle()->GetGridColumnStart());
    EXPECT_FLOAT_EQ(
        0, mount->slnode()->GetBorderBoundLeftFromParentPaddingBound());
    eval("gridItemColumn = '-2'; __InvalidateLayout(owner);");
    flush();
    mount = grid->GetChildAt(0);
    EXPECT_EQ(content.get(), mount->GetChildAt(0));
    EXPECT_EQ(-2, mount->slnode()->GetCSSStyle()->GetGridColumnStart());
    EXPECT_FLOAT_EQ(
        108, mount->slnode()->GetBorderBoundLeftFromParentPaddingBound());
    EXPECT_EQ(bounds, eval("gridConfigBounds.join(',')").StdString());
    eval("__SetCustomLayout(owner, null, null);");
    page->RemoveNode(owner);
  }
}

TEST_P(ModifierElementTest, SizeRangePreservesSizePaddingAndRepeatedOrder) {
  auto page = CreateComposePage();
  struct Case {
    lepus::Value source;
    float width;
    float height;
  };
  const std::vector<Case> cases{
      {AppendTestSizeRange(AppendTestSize({}, 100, 30), 1, 0, 0, 50), 100, 30},
      {AppendTestSize(AppendTestSizeRange({}, 1, 0, 0, 50), 100, 30), 50, 30},
      {AppendTestSize(AppendTestSizeRange({}, 1, 80), 20, 30), 80, 30},
      {AppendTestSize(
           AppendTestSizeRange(AppendTestSizeRange({}, 1, 0, 0, 50), 1, 80), 20,
           30),
       50, 30},
      {AppendTestSize(
           AppendTestSizeRange(AppendTestSizeRange({}, 1, 80), 1, 0, 0, 50), 20,
           30),
       80, 30},
      {AppendTestSizeRange(AppendTestSize({}, 20, 100), 2, 0, 0, -1, 50), 20,
       100},
      {AppendTestSize(AppendTestSizeRange({}, 2, 0, 0, -1, 50), 20, 100), 20,
       50},
      {AppendTestSize(AppendTestPadding(AppendTestSizeRange({}, 1, 80)), 20,
                      10),
       80, 26},
      {AppendTestSize(AppendTestSizeRange(AppendTestPadding({}), 1, 80), 20,
                      10),
       96, 26},
      {AppendTestSize(AppendTestSizeRange({}, 3, 80, 40, 100, 70), 200, 100),
       100, 70},
  };
  for (size_t index = 0; index < cases.size(); ++index) {
    SCOPED_TRACE(index);
    auto handle = CreateComposeHandle(manager);
    const auto result = ComposeModifierApplicator::Apply(
        handle.get(), cases[index].source, nullptr);
    ASSERT_TRUE(result.success) << result.error_message;
    page->InsertNode(handle->mount_root());
    FlushAndLayout(page);
    EXPECT_FLOAT_EQ(cases[index].width,
                    handle->mount_root()->slnode()->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(cases[index].height,
                    handle->mount_root()->slnode()->GetBorderBoundHeight());
    for (auto* frame : CollectModifierFrames(handle->mount_root().get(),
                                             handle->content_element().get())) {
      EXPECT_EQ(nullptr, frame->slnode()->GetSLMeasureFunc());
      EXPECT_EQ(nullptr, frame->slnode()->GetSLAlignmentFunc());
    }
    page->RemoveNode(handle->mount_root());
  }
}

TEST_P(ModifierElementTest, SizeRangeRespectsParentConstraints) {
  auto page = CreateComposePage();
  for (bool fixed : {false, true}) {
    for (bool minimum : {false, true}) {
      SCOPED_TRACE(fixed);
      SCOPED_TRACE(minimum);
      auto parent = CreateComposeHandle(manager);
      auto* box = parent->content_element().get();
      ASSERT_TRUE(ComposeModifierApplicator::Apply(
                      parent.get(), AppendTestSize({}, 50, 40), nullptr)
                      .success);
      box->SetStyle(kPropertyIDDisplay, lepus::Value("-x-box"));
      box->SetStyle(kPropertyIDXBoxPropagateMinConstraints,
                    lepus::Value(fixed));
      auto child = CreateComposeHandle(manager);
      auto source = minimum ? AppendTestSizeRange({}, 3, 80, 70)
                            : AppendTestSizeRange({}, 3, 0, 0, 20, 10);
      source = AppendTestSize(source, 100, 100);
      ASSERT_TRUE(ComposeModifierApplicator::Apply(child.get(), source, nullptr)
                      .success);
      box->InsertNode(child->mount_root());
      page->InsertNode(parent->mount_root());
      FlushAndLayout(page);
      EXPECT_FLOAT_EQ(minimum || fixed ? 50 : 20,
                      child->mount_root()->slnode()->GetBorderBoundWidth());
      EXPECT_FLOAT_EQ(minimum || fixed ? 40 : 10,
                      child->mount_root()->slnode()->GetBorderBoundHeight());
      page->RemoveNode(parent->mount_root());
    }
  }
}

TEST_P(ModifierElementTest, SizeRangeRoundsBoundsBeforeCssMeasurement) {
  for (const auto& units :
       std::array<std::array<float, 2>, 4>{{{1, 1}, {2, 1}, {1, 2}, {1, 3}}}) {
    auto page = CreateComposePage(units[0], units[1]);
    auto handle = CreateComposeHandle(manager);
    ASSERT_TRUE(
        ComposeModifierApplicator::Apply(
            handle.get(),
            AppendTestSize(AppendTestSizeRange({}, 3, 1.5, 2.5, 4.25, 5.25), 0,
                           100),
            nullptr)
            .success);
    page->InsertNode(handle->mount_root());
    FlushAndLayout(page);
    const auto round = [&](float value) {
      return std::floor(value * units[0] * units[1] + 0.5f) / units[1];
    };
    EXPECT_FLOAT_EQ(round(1.5),
                    handle->mount_root()->slnode()->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(round(5.25),
                    handle->mount_root()->slnode()->GetBorderBoundHeight());
    EXPECT_TRUE(RawStyle(handle->content_element().get(), kPropertyIDMinWidth)
                    .IsString());
    EXPECT_TRUE(RawStyle(handle->content_element().get(), kPropertyIDMaxHeight)
                    .IsString());
    page->RemoveNode(handle->mount_root());
  }
}

TEST_P(ModifierElementTest, SizeRangeCloneAndRemovalPreserveOwner) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(
          handle.get(),
          AppendTestSize(AppendTestSizeRange({}, 3, 80, 40, 100, 70), 20, 100),
          nullptr)
          .success);
  page->InsertNode(handle->mount_root());
  FlushAndLayout(page);
  for (bool resolved : {false, true}) {
    auto clone = TreeResolver::CloneElements(
        handle->mount_root(), handle->mount_root()->style_sheet_manager(),
        resolved, TreeResolver::CloningDepth::kTree);
    page->InsertNode(clone);
    FlushAndLayout(page);
    EXPECT_FLOAT_EQ(80, clone->slnode()->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(70, clone->slnode()->GetBorderBoundHeight());
    page->RemoveNode(clone);
  }
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  handle.get(), AppendTestSize({}, 20, 10), nullptr)
                  .success);
  FlushAndLayout(page);
  EXPECT_EQ(owner, handle->mount_root());
  EXPECT_FLOAT_EQ(20, owner->slnode()->GetBorderBoundWidth());
  EXPECT_FLOAT_EQ(10, owner->slnode()->GetBorderBoundHeight());
  EXPECT_TRUE(RawStyle(owner.get(), kPropertyIDMinWidth).IsEmpty());
  EXPECT_TRUE(RawStyle(owner.get(), kPropertyIDMaxHeight).IsEmpty());
}

TEST_P(ModifierElementTest, SizeRangeRejectsInvalidIrBeforeChangingTopology) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  handle.get(), AppendTestSizeRange({}, 1, 20), nullptr)
                  .success);
  auto root = handle->mount_root();
  for (const auto& invalid :
       {AppendTestSizeRange({}, 0), AppendTestSizeRange({}, 4),
        AppendTestSizeRange({}, 1, -2), AppendTestSizeRange({}, 1, 20, 0, 10),
        AppendTestSizeRange({}, 1, 0, 0, -2),
        AppendTestSizeRange({}, 1, std::numeric_limits<double>::infinity())}) {
    EXPECT_FALSE(
        ComposeModifierApplicator::Apply(handle.get(), invalid, nullptr)
            .success);
    EXPECT_EQ(root, handle->mount_root());
  }
}

TEST_P(ModifierElementTest, OffsetPreservesRowSlotAcrossUpdatesAndDirection) {
  for (const auto& units : std::array<std::array<float, 2>, 5>{
           {{1, 1}, {2, 1}, {1, 2}, {1, 1.5}, {1, 3}}}) {
    const float scale = units[0];
    const float physical_scale = units[1];
    auto page = CreateComposePage(scale, physical_scale);
    auto row = CreateComposeHandle(manager)->content_element();
    row->SetStyle(kPropertyIDDisplay, lepus::Value("linear"));
    row->SetStyle(kPropertyIDLinearOrientation, lepus::Value("row"));
    row->SetStyle(kPropertyIDBoxSizing, lepus::Value("border-box"));
    row->SetStyle(kPropertyIDWidth, lepus::Value("200px"));
    row->SetStyle(kPropertyIDHeight, lepus::Value("80px"));
    row->SetStyle(kPropertyIDPaddingLeft, lepus::Value("3px"));
    row->SetStyle(kPropertyIDPaddingRight, lepus::Value("7px"));
    row->SetStyle(kPropertyIDPaddingTop, lepus::Value("5px"));
    row->SetStyle(kPropertyIDPaddingBottom, lepus::Value("9px"));
    row->SetStyle(kPropertyIDBorderLeftWidth, lepus::Value("1px"));
    row->SetStyle(kPropertyIDBorderRightWidth, lepus::Value("2px"));
    row->SetStyle(kPropertyIDBorderTopWidth, lepus::Value("3px"));
    row->SetStyle(kPropertyIDBorderBottomWidth, lepus::Value("4px"));
    auto handle = CreateComposeHandle(manager);
    auto owner = handle->content_element();
    auto tail = CreateComposeHandle(manager);
    ASSERT_TRUE(ComposeModifierApplicator::Apply(
                    handle.get(),
                    AppendTestOffset(AppendTestSize({}, 20, 10), 0, 0), nullptr)
                    .success);
    ASSERT_TRUE(ComposeModifierApplicator::Apply(
                    tail.get(), AppendTestSize({}, 30, 12), nullptr)
                    .success);
    row->InsertNode(handle->mount_root());
    row->InsertNode(tail->mount_root());
    page->InsertNode(row);
    for (bool rtl : {false, true}) {
      row->SetStyle(kPropertyIDDirection, lepus::Value(rtl ? "rtl" : "ltr"));
      std::array<float, 4> original{};
      bool first = true;
      for (const auto& delta :
           std::array<std::array<double, 2>, 8>{{{0, 0},
                                                 {8, -5},
                                                 {-4, 7},
                                                 {8, -5},
                                                 {1.5, -1.5},
                                                 {-1.5, 1.5},
                                                 {1.25, -0.75},
                                                 {123456.5, -123456.5}}}) {
        auto result = ComposeModifierApplicator::Apply(
            handle.get(),
            AppendTestOffset(AppendTestSize({}, 20, 10), delta[0], delta[1]),
            nullptr);
        ASSERT_TRUE(result.success) << result.error_message;
        FlushAndLayout(page);
        auto* frame = handle->mount_root()->slnode();
        auto* child = owner->slnode();
        ASSERT_NE(frame, nullptr);
        ASSERT_NE(child, nullptr);
        EXPECT_EQ(rtl, frame->GetCSSStyle()->IsAnyRtl());
        EXPECT_EQ(nullptr, frame->GetSLAlignmentFunc());
        EXPECT_EQ(nullptr, child->GetSLAlignmentFunc());
        EXPECT_EQ(starlight::PositionType::kRelative,
                  child->GetCSSStyle()->GetPosition());
        EXPECT_FLOAT_EQ(20 * scale, frame->GetBorderBoundWidth());
        EXPECT_FLOAT_EQ(10 * scale, frame->GetBorderBoundHeight());
        EXPECT_FLOAT_EQ(20 * scale, child->GetBorderBoundWidth());
        EXPECT_FLOAT_EQ(10 * scale, child->GetBorderBoundHeight());
        // Round in device pixels first, then mirror x for RTL.
        const float x = std::floor(delta[0] * scale * physical_scale + 0.5) /
                        physical_scale;
        const float y = std::floor(delta[1] * scale * physical_scale + 0.5) /
                        physical_scale;
        EXPECT_FLOAT_EQ(
            (rtl ? -1 : 1) * x,
            child->GetBoundLeftFrom(frame, starlight::BoundType::kBorder,
                                    starlight::BoundType::kBorder));
        EXPECT_FLOAT_EQ(
            y, child->GetBoundTopFrom(frame, starlight::BoundType::kBorder,
                                      starlight::BoundType::kBorder));
        const std::array<float, 4> positions{
            frame->GetBorderBoundLeftFromParentPaddingBound(),
            frame->GetBorderBoundTopFromParentPaddingBound(),
            tail->mount_root()
                ->slnode()
                ->GetBorderBoundLeftFromParentPaddingBound(),
            tail->mount_root()
                ->slnode()
                ->GetBorderBoundTopFromParentPaddingBound()};
        if (first) {
          original = positions;
          first = false;
        } else {
          EXPECT_EQ(original, positions);
        }
      }
    }
    page->RemoveNode(row);
  }
}

TEST_P(ModifierElementTest,
       RejectsInvalidOperationIntegersWithoutChangingRoot) {
  auto handle = CreateComposeHandle(manager);
  ASSERT_TRUE(ComposeModifierApplicator::Apply(handle.get(),
                                               AppendTestPadding({}), nullptr)
                  .success);
  auto root = handle->mount_root();
  for (double op :
       {14.5, std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity(),
        static_cast<double>(std::numeric_limits<int32_t>::max()) + 1,
        static_cast<double>(std::numeric_limits<int32_t>::min()) - 1}) {
    auto node = lepus::Dictionary::Create();
    node->SetValue("op", lepus::Value(op));
    const auto result = ComposeModifierApplicator::Apply(
        handle.get(), lepus::Value(node), nullptr);
    EXPECT_FALSE(result.success);
    EXPECT_EQ("op should be an integer", result.error_message);
    EXPECT_EQ(root, handle->mount_root());
  }
  auto node = lepus::Dictionary::Create();
  node->SetValue("op", lepus::Value(-0.0));
  const auto result = ComposeModifierApplicator::Apply(
      handle.get(), lepus::Value(node), nullptr);
  EXPECT_FALSE(result.success);
  EXPECT_NE("op should be an integer", result.error_message);
  EXPECT_EQ(root, handle->mount_root());
}

TEST_P(ModifierElementTest, LayoutValuesKeepCssNumberFormatting) {
  auto handle = CreateComposeHandle(manager);
  struct TestCase {
    double value;
    const char* css_value;
  };
  const TestCase cases[] = {{1.23456789, "1.23457px"},
                            {0.00001, "1e-05px"},
                            {1000000, "1e+06px"},
                            {-0.0, "-0px"}};
  for (const auto& test : cases) {
    auto node = lepus::Dictionary::Create();
    node->SetValue("op", lepus::Value(7));
    for (const auto* side : {"start", "top", "end", "bottom"}) {
      node->SetValue(side, lepus::Value(test.value));
    }
    const auto result = ComposeModifierApplicator::Apply(
        handle.get(), lepus::Value(node), nullptr);
    ASSERT_TRUE(result.success) << result.error_message;
    EXPECT_EQ(lepus::Value(test.css_value),
              RawStyle(handle->mount_root().get(), kPropertyIDPaddingLeft));
  }
}

TEST_P(ModifierElementTest, OffsetKeepsModifierBoundariesAndClearsOnRemoval) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  const auto owner_id = owner->impl_id();
  auto source = AppendTestStyle({}, kPropertyIDBackgroundColor, "red");
  source = AppendTestOffset(source, 5, 7);
  source = AppendTestStyle(source, kPropertyIDBackgroundColor, "blue");
  source = AppendTestPadding(source);
  source = AppendTestOffset(source, -2, 3);
  source = AppendTestStyle(source, kPropertyIDBackgroundColor, "green");
  source = AppendTestSize(source, 20, 10);
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(handle.get(), source, nullptr).success);
  page->InsertNode(handle->mount_root());
  FlushAndLayout(page);
  const auto frames =
      CollectModifierFrames(handle->mount_root().get(), owner.get());
  ASSERT_EQ(3u, frames.size());
  EXPECT_EQ(lepus::Value("red"),
            RawStyle(frames[0], kPropertyIDBackgroundColor));
  EXPECT_EQ(lepus::Value("blue"),
            RawStyle(frames[1], kPropertyIDBackgroundColor));
  EXPECT_EQ(lepus::Value("green"),
            RawStyle(owner.get(), kPropertyIDBackgroundColor));
  EXPECT_FLOAT_EQ(36, frames[0]->slnode()->GetBorderBoundWidth());
  EXPECT_FLOAT_EQ(26, frames[0]->slnode()->GetBorderBoundHeight());
  // Direction changes resolve the existing logical inset without reapplying IR.
  for (bool rtl : {false, true, false}) {
    page->SetStyle(kPropertyIDDirection, lepus::Value(rtl ? "rtl" : "ltr"));
    FlushAndLayout(page);
    float x = 0, y = 0;
    for (auto* current = owner.get(); current != handle->mount_root().get();
         current = current->parent()) {
      EXPECT_EQ(nullptr, current->slnode()->GetSLAlignmentFunc());
      x += current->slnode()->GetBorderBoundLeftFromParentPaddingBound();
      y += current->slnode()->GetBorderBoundTopFromParentPaddingBound();
    }
    // Padding stays 8; the two offsets contribute +(5-2) in LTR and -(5-2) in
    // RTL.
    EXPECT_FLOAT_EQ(rtl ? 5 : 11, x);
    EXPECT_FLOAT_EQ(18, y);
  }
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  handle.get(), AppendTestSize({}, 20, 10), nullptr)
                  .success);
  FlushAndLayout(page);
  EXPECT_EQ(owner, handle->mount_root());
  EXPECT_EQ(owner_id, owner->impl_id());
  EXPECT_EQ(nullptr, owner->slnode()->GetSLAlignmentFunc());
  EXPECT_TRUE(RawStyle(owner.get(), kPropertyIDInsetInlineStart).IsEmpty());
  EXPECT_TRUE(RawStyle(owner.get(), kPropertyIDTop).IsEmpty());
  EXPECT_FLOAT_EQ(0,
                  owner->slnode()->GetBorderBoundLeftFromParentPaddingBound());
  EXPECT_FLOAT_EQ(0,
                  owner->slnode()->GetBorderBoundTopFromParentPaddingBound());
  EXPECT_FLOAT_EQ(20, owner->slnode()->GetBorderBoundWidth());
  EXPECT_FLOAT_EQ(10, owner->slnode()->GetBorderBoundHeight());
}

TEST_P(ModifierElementTest,
       OffsetRejectsInvalidCoordinatesBeforeChangingTopology) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  handle.get(), AppendTestOffset({}, 1, -2), nullptr)
                  .success);
  auto root = handle->mount_root();
  for (double invalid : {std::numeric_limits<double>::quiet_NaN(),
                         std::numeric_limits<double>::infinity(),
                         -std::numeric_limits<double>::infinity(),
                         std::numeric_limits<double>::max()}) {
    for (bool invalid_x : {false, true}) {
      auto result = ComposeModifierApplicator::Apply(
          handle.get(),
          AppendTestOffset({}, invalid_x ? invalid : 0,
                           invalid_x ? 0 : invalid),
          nullptr);
      EXPECT_FALSE(result.success);
      EXPECT_EQ(root, handle->mount_root());
    }
  }
  auto missing = lepus::Dictionary::Create();
  missing->SetValue("op", lepus::Value(14));
  missing->SetValue("x", lepus::Value(1));
  EXPECT_FALSE(ComposeModifierApplicator::Apply(handle.get(),
                                                lepus::Value(missing), nullptr)
                   .success);
  missing->SetValue("y", lepus::Value("2"));
  EXPECT_FALSE(ComposeModifierApplicator::Apply(handle.get(),
                                                lepus::Value(missing), nullptr)
                   .success);
  EXPECT_EQ(root, handle->mount_root());
}

TEST_P(ModifierElementTest, OffsetRequiresLayoutInElement) {
  auto handle = CreateComposeHandle(manager);
  auto root = handle->mount_root();
  ASSERT_FALSE(root->EnableLayoutInElementMode());
  EXPECT_FALSE(ComposeModifierApplicator::Apply(
                   handle.get(), AppendTestOffset({}, 1, 2), nullptr)
                   .success);
  EXPECT_EQ(root, handle->mount_root());
}

TEST_P(ModifierElementTest, SizingModifiersApplyCssWithoutLayoutInElement) {
  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  ASSERT_FALSE(owner->EnableLayoutInElementMode());

  // A fixed outer size constrains the content behind padding.
  auto source = AppendTestPadding(AppendTestSize({}, 100, 50));
  auto result = ComposeModifierApplicator::Apply(handle.get(), source, nullptr);
  ASSERT_TRUE(result.success) << result.error_message;
  auto root = handle->mount_root();
  ASSERT_NE(root, owner);
  EXPECT_EQ(lepus::Value("100px"), RawStyle(root.get(), kPropertyIDWidth));
  EXPECT_EQ(lepus::Value("50px"), RawStyle(root.get(), kPropertyIDHeight));
  EXPECT_EQ(lepus::Value("100%"), RawStyle(owner.get(), kPropertyIDWidth));
  EXPECT_EQ(lepus::Value("100%"), RawStyle(owner.get(), kPropertyIDHeight));

  // Inner size and visual styles are applied to the content.
  source = AppendTestSize(AppendTestPadding({}), 60, 40);
  source = AppendTestStyle(source, kPropertyIDBackgroundColor, "#ffffff");
  result = ComposeModifierApplicator::Apply(handle.get(), source, nullptr);
  ASSERT_TRUE(result.success) << result.error_message;
  EXPECT_TRUE(RawStyle(handle->mount_root().get(), kPropertyIDWidth).IsEmpty());
  EXPECT_EQ(lepus::Value("60px"), RawStyle(owner.get(), kPropertyIDWidth));
  EXPECT_EQ(lepus::Value("40px"), RawStyle(owner.get(), kPropertyIDHeight));
  EXPECT_EQ(lepus::Value("#ffffff"),
            RawStyle(owner.get(), kPropertyIDBackgroundColor));

  // A full inner fill propagates through both padding frames.
  source = AppendTestAspectRatio(
      AppendTestWidthFill(AppendTestPadding(AppendTestPadding({})), 1), 2);
  result = ComposeModifierApplicator::Apply(handle.get(), source, nullptr);
  ASSERT_TRUE(result.success) << result.error_message;
  const auto frames =
      CollectModifierFrames(handle->mount_root().get(), owner.get());
  ASSERT_EQ(frames.size(), 2u);
  for (auto* frame : frames) {
    EXPECT_EQ(lepus::Value("100%"), RawStyle(frame, kPropertyIDWidth));
  }
  EXPECT_EQ(lepus::Value("100%"), RawStyle(owner.get(), kPropertyIDWidth));
  EXPECT_EQ(lepus::Value(2.0), RawStyle(owner.get(), kPropertyIDAspectRatio));

  result = ComposeModifierApplicator::Apply(handle.get(), {}, nullptr);
  ASSERT_TRUE(result.success) << result.error_message;
  EXPECT_EQ(owner, handle->mount_root());
  EXPECT_TRUE(RawStyle(owner.get(), kPropertyIDWidth).IsEmpty());
  EXPECT_TRUE(RawStyle(owner.get(), kPropertyIDHeight).IsEmpty());
  EXPECT_TRUE(RawStyle(owner.get(), kPropertyIDAspectRatio).IsEmpty());
}

TEST_P(ModifierElementTest, CssSizingRejectsUnsupportedModifierChains) {
  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  ASSERT_FALSE(owner->EnableLayoutInElementMode());
  const auto valid = AppendTestPadding(AppendTestWidthFill({}, 0.5));
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(handle.get(), valid, nullptr).success);
  auto root = handle->mount_root();
  ASSERT_NE(root, owner);
  for (const auto& source : {AppendTestAspectRatio({}, 2),
                             AppendTestWidthFill(AppendTestPadding({}), 0.5)}) {
    const auto result =
        ComposeModifierApplicator::Apply(handle.get(), source, nullptr);
    EXPECT_FALSE(result.success);
    EXPECT_EQ(root, handle->mount_root());
    EXPECT_EQ(lepus::Value("50%"), RawStyle(root.get(), kPropertyIDWidth));
    EXPECT_EQ(lepus::Value("100%"), RawStyle(owner.get(), kPropertyIDWidth));
  }
}

TEST_P(ModifierElementTest, SizingStylesStayOnMountRoot) {
  auto page = CreateComposePage();
  struct TestCase {
    lepus::Value source;
    const char* root_width;
    float root_size[2];
    float content_size[2];
  };
  const TestCase cases[] = {
      // The outer size is what a CSS parent must see.
      {AppendTestPadding(AppendTestSize({}, 100, 50)),
       "100px",
       {100, 50},
       {84, 34}},
      // An inner size is measured from the ordered modifiers alone.
      {AppendTestSize(AppendTestPadding({}), 100, 50),
       nullptr,
       {116, 66},
       {100, 50}},
  };
  for (const auto& test : cases) {
    auto handle = CreateComposeHandle(manager);
    const auto result =
        ComposeModifierApplicator::Apply(handle.get(), test.source, nullptr);
    ASSERT_TRUE(result.success) << result.error_message;
    auto root = handle->mount_root();
    auto owner = handle->content_element();
    ASSERT_NE(root, owner);
    EXPECT_EQ(test.root_width ? lepus::Value(test.root_width) : lepus::Value(),
              RawStyle(root.get(), kPropertyIDWidth));
    for (auto id : {kPropertyIDWidth, kPropertyIDHeight}) {
      EXPECT_TRUE(RawStyle(owner.get(), id).IsEmpty());
    }
    page->InsertNode(root);
    FlushAndLayout(page);
    EXPECT_FLOAT_EQ(test.root_size[0], root->slnode()->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(test.root_size[1], root->slnode()->GetBorderBoundHeight());
    EXPECT_FLOAT_EQ(test.content_size[0],
                    owner->slnode()->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(test.content_size[1],
                    owner->slnode()->GetBorderBoundHeight());
    page->RemoveNode(root);
  }

  // A full fill behind padding still fills the mount root for CSS parents.
  auto handle = CreateComposeHandle(manager);
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(
          handle.get(), AppendTestWidthFill(AppendTestPadding({}), 1), nullptr)
          .success);
  EXPECT_EQ(lepus::Value("100%"),
            RawStyle(handle->mount_root().get(), kPropertyIDWidth));
  EXPECT_TRUE(
      RawStyle(handle->content_element().get(), kPropertyIDWidth).IsEmpty());
}

TEST_P(ModifierElementTest, FractionalFillBehindPaddingUsesInsetRange) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  // widthIn(max = 200).padding(8).fillMaxWidth(0.5)
  const auto result = ComposeModifierApplicator::Apply(
      handle.get(),
      AppendTestWidthFill(
          AppendTestPadding(AppendTestSizeRange({}, 1, 0, 0, 200)), 0.5),
      nullptr);
  ASSERT_TRUE(result.success) << result.error_message;
  page->InsertNode(handle->mount_root());
  FlushAndLayout(page);
  EXPECT_FLOAT_EQ(92,
                  handle->content_element()->slnode()->GetBorderBoundWidth());
  EXPECT_FLOAT_EQ(108, handle->mount_root()->slnode()->GetBorderBoundWidth());
}

TEST_P(ModifierElementTest, AspectRatioWithoutConstrainedAxisUsesRange) {
  auto page = CreateComposePage();
  for (double max_height : {300., 50.}) {
    auto handle = CreateComposeHandle(manager);
    // sizeIn(maxWidth = 200, maxHeight).aspectRatio(2)
    const auto result = ComposeModifierApplicator::Apply(
        handle.get(),
        AppendTestAspectRatio(AppendTestSizeRange({}, 3, 0, 0, 200, max_height),
                              2),
        nullptr);
    ASSERT_TRUE(result.success) << result.error_message;
    page->InsertNode(handle->mount_root());
    FlushAndLayout(page);
    auto* content = handle->content_element()->slnode();
    const float height = std::min<float>(100, max_height);
    EXPECT_FLOAT_EQ(height * 2, content->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(height, content->GetBorderBoundHeight());
    page->RemoveNode(handle->mount_root());
  }
}

TEST_P(ModifierElementTest, OffsetClonePreservesRelativeStyles) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  handle.get(),
                  AppendTestOffset(AppendTestSize({}, 20, 10), 8, -3), nullptr)
                  .success);
  page->InsertNode(handle->mount_root());
  FlushAndLayout(page);
  for (bool clone_resolved_props : {false, true}) {
    SCOPED_TRACE(clone_resolved_props);
    auto clone = TreeResolver::CloneElements(
        handle->mount_root(), handle->mount_root()->style_sheet_manager(),
        clone_resolved_props, TreeResolver::CloningDepth::kTree);
    auto* child = clone->GetChildAt(0);
    page->InsertNode(clone);
    for (bool rtl : {false, true, false}) {
      page->SetStyle(kPropertyIDDirection, lepus::Value(rtl ? "rtl" : "ltr"));
      FlushAndLayout(page);
      ASSERT_NE(clone->slnode(), nullptr);
      ASSERT_NE(child->slnode(), nullptr);
      EXPECT_EQ(nullptr, clone->slnode()->GetSLAlignmentFunc());
      EXPECT_EQ(nullptr, child->slnode()->GetSLAlignmentFunc());
      EXPECT_FLOAT_EQ(
          rtl ? -8 : 8,
          child->slnode()->GetBorderBoundLeftFromParentPaddingBound());
      EXPECT_FLOAT_EQ(
          -3, child->slnode()->GetBorderBoundTopFromParentPaddingBound());
    }
    page->RemoveNode(clone);
  }
}

TEST_P(ModifierElementTest,
       WeightFillParentDataFollowsAndClearsPhysicalCarrier) {
  PageOptions options;
  options.SetEmbeddedMode(EmbeddedMode::LAYOUT_IN_ELEMENT);
  tasm->SetPageOptions(options);
  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  for (bool before_padding : {false, true}) {
    auto source =
        before_padding
            ? AppendTestPadding(AppendTestWeightFill({}, lepus::Value(false)))
            : AppendTestWeightFill(AppendTestPadding({}), lepus::Value(false));
    auto result =
        ComposeModifierApplicator::Apply(handle.get(), source, nullptr);
    ASSERT_TRUE(result.success) << result.error_message;
    auto old_root = handle->mount_root();
    ASSERT_NE(old_root, owner);
    ASSERT_NE(old_root->slnode(), nullptr);
    EXPECT_FALSE(old_root->slnode()->GetCSSStyle()->GetComposeWeightFill());
    if (auto* node = owner->slnode())
      EXPECT_TRUE(node->GetCSSStyle()->GetComposeWeightFill());

    result = ComposeModifierApplicator::Apply(
        handle.get(), AppendTestWeightFill({}, lepus::Value(false)), nullptr);
    ASSERT_TRUE(result.success) << result.error_message;
    EXPECT_EQ(handle->mount_root(), owner);
    EXPECT_TRUE(old_root->slnode()->GetCSSStyle()->GetComposeWeightFill());
    ASSERT_NE(owner->slnode(), nullptr);
    EXPECT_FALSE(owner->slnode()->GetCSSStyle()->GetComposeWeightFill());

    // Invalid IR must leave the current topology and parent data untouched.
    for (const auto& invalid :
         {lepus::Value(), lepus::Value(0), lepus::Value("false"),
          lepus::Value(lepus::Dictionary::Create())}) {
      result = ComposeModifierApplicator::Apply(
          handle.get(), AppendTestWeightFill({}, invalid), nullptr);
      EXPECT_FALSE(result.success);
      EXPECT_EQ(handle->mount_root(), owner);
      EXPECT_FALSE(owner->slnode()->GetCSSStyle()->GetComposeWeightFill());
    }
    result = ComposeModifierApplicator::Apply(handle.get(), {}, nullptr);
    ASSERT_TRUE(result.success) << result.error_message;
    EXPECT_TRUE(owner->slnode()->GetCSSStyle()->GetComposeWeightFill());
  }
}

TEST_P(ModifierElementTest, ParentDataFirstValuesStayTogetherAcrossPadding) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  page->InsertNode(owner);
  for (bool reversed : {false, true, false}) {
    const char* weight = reversed ? "2" : "1";
    const char* alignment = reversed ? "end" : "start";
    auto source = AppendTestWeightFill(
        AppendTestStyle({}, kPropertyIDLinearWeight, weight),
        lepus::Value(reversed));
    source = AppendTestStyle(source, kPropertyIDAlignSelf, alignment);
    source = AppendTestPadding(source);
    source = AppendTestWeightFill(
        AppendTestStyle(source, kPropertyIDLinearWeight, reversed ? "1" : "2"),
        lepus::Value(!reversed));
    source = AppendTestStyle(source, kPropertyIDAlignSelf,
                             reversed ? "start" : "end");
    ASSERT_TRUE(ComposeModifierApplicator::Apply(handle.get(), source, nullptr)
                    .success);
    FlushAndLayout(page);
    auto root = handle->mount_root();
    EXPECT_EQ(lepus::Value(weight),
              RawStyle(root.get(), kPropertyIDLinearWeight));
    EXPECT_EQ(lepus::Value(alignment),
              RawStyle(root.get(), kPropertyIDAlignSelf));
    EXPECT_EQ(reversed, root->slnode()->GetCSSStyle()->GetComposeWeightFill());
    EXPECT_TRUE(RawStyle(owner.get(), kPropertyIDLinearWeight).IsEmpty());
    EXPECT_TRUE(RawStyle(owner.get(), kPropertyIDAlignSelf).IsEmpty());
  }
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(handle.get(), {}, nullptr).success);
  FlushAndLayout(page);
  EXPECT_EQ(owner, handle->mount_root());
  EXPECT_TRUE(RawStyle(owner.get(), kPropertyIDLinearWeight).IsEmpty());
  EXPECT_TRUE(owner->slnode()->GetCSSStyle()->GetComposeWeightFill());
}

TEST_P(ModifierElementTest, LegacyParentStylesKeepLastValue) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  const struct {
    CSSPropertyID id;
    const char* first;
    const char* last;
  } cases[] = {{kPropertyIDMinWidth, "10px", "20px"},
               {kPropertyIDMinHeight, "10px", "20px"},
               {kPropertyIDFlexGrow, "1", "2"},
               {kPropertyIDFlexShrink, "1", "2"},
               {kPropertyIDFlexBasis, "10px", "20px"}};
  for (const auto& test : cases) {
    SCOPED_TRACE(test.id);
    auto source = AppendTestStyle({}, test.id, test.first);
    source = AppendTestPadding(source);
    source = AppendTestStyle(source, test.id, test.last);
    ASSERT_TRUE(ComposeModifierApplicator::Apply(handle.get(), source, nullptr)
                    .success);
    EXPECT_EQ(lepus::Value(test.last),
              RawStyle(handle->mount_root().get(), test.id));
  }
}

TEST_P(ModifierElementTest, MatchParentPaddingUsesOuterCarrierAndResets) {
  auto page = CreateComposePage();
  auto parent = CreateComposeHandle(manager);
  auto* box = parent->content_element().get();
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  parent.get(), AppendTestSize({}, 60, 40), nullptr)
                  .success);
  box->SetStyle(kPropertyIDDisplay, lepus::Value("-x-box"));
  auto child = CreateComposeHandle(manager);
  auto owner = child->content_element();
  box->InsertNode(owner);
  page->InsertNode(parent->mount_root());
  for (bool before_padding : {false, true}) {
    for (int frame_count : {0, 1, 2, 0}) {
      SCOPED_TRACE(before_padding);
      SCOPED_TRACE(frame_count);
      lepus::Value source;
      if (before_padding)
        source = AppendTestBoxData(source, "center", "center", true);
      for (int i = 0; i < frame_count; ++i) source = AppendTestPadding(source);
      if (!before_padding)
        source = AppendTestBoxData(source, "center", "center", true);
      source = AppendTestStyle(source, kPropertyIDDisplay, "-x-box");
      ASSERT_TRUE(ComposeModifierApplicator::Apply(child.get(), source, nullptr)
                      .success);
      FlushAndLayout(page);
      auto root = child->mount_root();
      EXPECT_TRUE(root->slnode()->GetCSSStyle()->GetXBoxMatchParentSize());
      EXPECT_FLOAT_EQ(60, root->slnode()->GetBorderBoundWidth());
      EXPECT_FLOAT_EQ(40, root->slnode()->GetBorderBoundHeight());
      EXPECT_FLOAT_EQ(60 - 16 * frame_count,
                      owner->slnode()->GetBorderBoundWidth());
      EXPECT_FLOAT_EQ(40 - 16 * frame_count,
                      owner->slnode()->GetBorderBoundHeight());
      EXPECT_FLOAT_EQ(8 * frame_count,
                      LeftFromAncestor(owner->slnode(), box->slnode()));
      EXPECT_FLOAT_EQ(8 * frame_count,
                      TopFromAncestor(owner->slnode(), box->slnode()));
    }
  }
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  child.get(), AppendTestSize({}, 20, 10), nullptr)
                  .success);
  FlushAndLayout(page);
  EXPECT_EQ(owner, child->mount_root());
  EXPECT_FALSE(owner->slnode()->GetCSSStyle()->GetXBoxMatchParentSize());
  EXPECT_FLOAT_EQ(20, owner->slnode()->GetBorderBoundWidth());
  EXPECT_FLOAT_EQ(10, owner->slnode()->GetBorderBoundHeight());
}

TEST_P(ModifierElementTest, FirstCompleteBoxDataWinsAcrossPadding) {
  auto page = CreateComposePage();
  auto parent = CreateComposeHandle(manager);
  auto* box = parent->content_element().get();
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  parent.get(), AppendTestSize({}, 60, 40), nullptr)
                  .success);
  box->SetStyle(kPropertyIDDisplay, lepus::Value("-x-box"));
  auto child = CreateComposeHandle(manager);
  auto owner = child->content_element();
  box->InsertNode(owner);
  page->InsertNode(parent->mount_root());
  for (bool matching : {false, true, false}) {
    auto source = AppendTestBoxData({}, matching ? "center" : "start",
                                    matching ? "center" : "start", matching);
    source = AppendTestPadding(source);
    source = AppendTestBoxData(source, matching ? "end" : "center",
                               matching ? "end" : "center", !matching);
    source = AppendTestSize(source, 20, 20);
    source = AppendTestStyle(source, kPropertyIDDisplay, "-x-box");
    ASSERT_TRUE(
        ComposeModifierApplicator::Apply(child.get(), source, nullptr).success);
    FlushAndLayout(page);
    auto root = child->mount_root();
    EXPECT_EQ(matching,
              root->slnode()->GetCSSStyle()->GetXBoxMatchParentSize());
    EXPECT_EQ(lepus::Value(matching ? "center" : "start"),
              RawStyle(root.get(), kPropertyIDAlignSelf));
    EXPECT_EQ(lepus::Value(matching ? "center" : "start"),
              RawStyle(root.get(), kPropertyIDJustifySelf));
    EXPECT_FLOAT_EQ(matching ? 60 : 36, root->slnode()->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(matching ? 40 : 36, root->slnode()->GetBorderBoundHeight());
    EXPECT_FLOAT_EQ(matching ? 44 : 20, owner->slnode()->GetBorderBoundWidth());
    EXPECT_FLOAT_EQ(matching ? 24 : 20,
                    owner->slnode()->GetBorderBoundHeight());
  }
}

TEST_P(ModifierElementTest, WeightFillFirstOperationWinsWithoutCreatingFrames) {
  PageOptions options;
  options.SetEmbeddedMode(EmbeddedMode::LAYOUT_IN_ELEMENT);
  tasm->SetPageOptions(options);
  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  for (bool fill : {false, true, false}) {
    const auto source = AppendTestWeightFill(
        AppendTestWeightFill({}, lepus::Value(!fill)), lepus::Value(fill));
    auto result =
        ComposeModifierApplicator::Apply(handle.get(), source, nullptr);
    ASSERT_TRUE(result.success) << result.error_message;
    EXPECT_EQ(owner, handle->mount_root());
    EXPECT_EQ(0u, owner->GetChildCount());
    EXPECT_EQ(!fill, owner->computed_css_style()
                         ->GetConstLayoutComputedStyle()
                         ->GetComposeWeightFill());
  }
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(handle.get(), {}, nullptr).success);
  EXPECT_TRUE(owner->computed_css_style()
                  ->GetConstLayoutComputedStyle()
                  ->GetComposeWeightFill());
}

TEST_P(ModifierElementTest,
       WeightFillRequiresLayoutInElementWithoutChangingTopology) {
  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  ASSERT_FALSE(owner->EnableLayoutInElementMode());
  ASSERT_TRUE(ComposeModifierApplicator::Apply(handle.get(),
                                               AppendTestPadding({}), nullptr)
                  .success);
  auto old_root = handle->mount_root();
  ASSERT_NE(old_root, owner);
  const auto result = ComposeModifierApplicator::Apply(
      handle.get(), AppendTestWeightFill({}, lepus::Value(false)), nullptr);
  EXPECT_FALSE(result.success);
  EXPECT_EQ(old_root, handle->mount_root());
  EXPECT_EQ(1u, old_root->GetChildCount());
  EXPECT_EQ(owner.get(), old_root->GetChildAt(0));
  EXPECT_TRUE(old_root->computed_css_style()
                  ->GetConstLayoutComputedStyle()
                  ->GetComposeWeightFill());
}

TEST_P(ModifierElementTest, WeightFillUpdateInvalidatesMeasuredAncestor) {
  PageOptions options;
  options.SetEmbeddedMode(EmbeddedMode::LAYOUT_IN_ELEMENT);
  tasm->SetPageOptions(options);
  manager->SetLayoutTick(
      [this](const auto& pipeline) { manager->RequestLayout(pipeline); });
  auto page = manager->CreateFiberPage("page", 0);
  page->MarkAsComposeLayout();
  page->SetStyle(kPropertyIDDisplay, lepus::Value("-x-box"));
  auto parent = CreateComposeHandle(manager)->content_element();
  parent->SetStyle(kPropertyIDDisplay, lepus::Value("linear"));
  parent->SetStyle(kPropertyIDLinearOrientation, lepus::Value("row"));
  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  auto make_plan = [](bool fill) {
    auto weight = lepus::Dictionary::Create();
    weight->SetValue("op", lepus::Value(2));
    weight->SetValue(
        "propertyId",
        lepus::Value(static_cast<int32_t>(kPropertyIDLinearWeight)));
    weight->SetValue("value", lepus::Value(1.0));
    return AppendTestWeightFill(lepus::Value(weight), lepus::Value(fill));
  };
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(handle.get(), make_plan(false), nullptr)
          .success);
  parent->InsertNode(owner);
  page->InsertNode(parent);
  page->FlushActionsAsRoot();
  EXPECT_FALSE(owner->slnode()->GetCSSStyle()->GetComposeWeightFill());
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(handle.get(), make_plan(true), nullptr)
          .success);
  owner->slnode()->SetSLComposeMeasureFunc(
      [](void*, const starlight::ComposeConstraints& constraints, bool) {
        return FloatSize(constraints.ConstrainWidth(20),
                         constraints.ConstrainHeight(10));
      });
  owner->slnode()->MarkDirty();
  const starlight::ComposeConstraints range{0, 100, 0, 40};
  auto size =
      parent->slnode()->UpdateMeasureWithComposeConstraints(range, true);
  EXPECT_FLOAT_EQ(100, size.width_);
  EXPECT_FLOAT_EQ(100, owner->slnode()->GetBorderBoundWidth());
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(handle.get(), make_plan(false), nullptr)
          .success);
  // Modifier parent data is available immediately in the layout style.
  size = parent->slnode()->UpdateMeasureWithComposeConstraints(range, true);
  EXPECT_FLOAT_EQ(20, size.width_);
  EXPECT_FLOAT_EQ(20, owner->slnode()->GetBorderBoundWidth());
  // Rebuilding the CSS style must retain the Modifier's fill flag.
  owner->SetStyle(kPropertyIDOpacity, lepus::Value(0.5));
  page->FlushActionsAsRoot();
  EXPECT_FALSE(owner->slnode()->GetCSSStyle()->GetComposeWeightFill());
  size = parent->slnode()->UpdateMeasureWithComposeConstraints(range, true);
  EXPECT_FLOAT_EQ(20, size.width_);
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(handle.get(), make_plan(true), nullptr)
          .success);
  size = parent->slnode()->UpdateMeasureWithComposeConstraints(range, true);
  EXPECT_FLOAT_EQ(100, size.width_);
}

TEST_P(ModifierElementTest, GradientBackgroundUsesAuthoredPaddingBoundary) {
  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  constexpr char kGradient[] = "linear-gradient(180deg, red, blue)";

  // Move the same background before, between and after two padding modifiers.
  for (size_t background_position = 0; background_position <= 2;
       ++background_position) {
    SCOPED_TRACE(background_position);
    lepus::Value source;
    for (size_t position = 0; position <= 2; ++position) {
      if (position == background_position) {
        source = AppendTestStyle(source, kPropertyIDBackgroundImage, kGradient);
      }
      if (position < 2) {
        source = AppendTestPadding(source);
      }
    }
    const auto result =
        ComposeModifierApplicator::Apply(handle.get(), source, nullptr);
    ASSERT_TRUE(result.success) << result.error_message;
    const auto frames =
        CollectModifierFrames(handle->mount_root().get(), owner.get());
    ASSERT_EQ(frames.size(), 2u);
    for (size_t position = 0; position <= 2; ++position) {
      Element* target = position < 2 ? frames[position] : owner.get();
      EXPECT_EQ(RawStyle(target, kPropertyIDBackgroundImage),
                position == background_position ? lepus::Value(kGradient)
                                                : lepus::Value());
    }
  }
}

TEST_P(ModifierElementTest, ReplacingGradientClearsPreviousBackgroundImage) {
  constexpr char kGradient[] = "linear-gradient(180deg, red, blue)";
  for (const bool background_first : {true, false}) {
    SCOPED_TRACE(background_first);
    auto handle = CreateComposeHandle(manager);
    auto owner = handle->content_element();
    const auto source =
        background_first
            ? AppendTestPadding(AppendTestStyle(
                  lepus::Value(), kPropertyIDBackgroundImage, kGradient))
            : AppendTestStyle(AppendTestPadding(lepus::Value()),
                              kPropertyIDBackgroundImage, kGradient);
    auto result =
        ComposeModifierApplicator::Apply(handle.get(), source, nullptr);
    ASSERT_TRUE(result.success) << result.error_message;

    result = ComposeModifierApplicator::Apply(
        handle.get(),
        AppendTestStyle(lepus::Value(), kPropertyIDBackgroundColor, "#ffffff"),
        nullptr);
    ASSERT_TRUE(result.success) << result.error_message;
    EXPECT_EQ(handle->mount_root(), owner);
    EXPECT_TRUE(RawStyle(owner.get(), kPropertyIDBackgroundImage).IsEmpty());
    EXPECT_EQ(RawStyle(owner.get(), kPropertyIDBackgroundColor),
              lepus::Value("#ffffff"));
  }
}

TEST_P(ModifierElementTest, UsesViewIdentityForModifierAndItsChildren) {
  auto element = manager->CreateFiberModifierElement();

  EXPECT_TRUE(element->GetTag().IsEqual(kElementViewTag));
  EXPECT_TRUE(element->is_view());
  auto child = manager->CreateFiberView();
  element->InsertNode(child);
  EXPECT_FALSE(child->is_direct_child_of_compatible_component());
  EXPECT_FALSE(element->is_wrapper());

  const auto& styles = element->GetCurrentRawInlineStyles();
  ASSERT_TRUE(styles.has_value());
  EXPECT_EQ(styles->at(kPropertyIDDisplay), lepus::Value("-x-box"));
  EXPECT_EQ(styles->at(kPropertyIDBoxSizing), lepus::Value("border-box"));
}

TEST_P(ModifierElementTest, ResolvesFiberAndComposeElements) {
  auto element = manager->CreateFiberView();
  lepus::Value element_value{fml::RefPtr<Element>(element)};
  EXPECT_EQ(GetComposeContentOrFiberElementFromValue(element_value), element);
  EXPECT_EQ(GetComposeMountRootOrFiberElementFromValue(element_value), element);

  auto handle = CreateComposeHandle(manager);
  auto content = handle->content_element();
  lepus::Value handle_value{handle};
  EXPECT_EQ(GetComposeContentOrFiberElementFromValue(handle_value), content);
  EXPECT_EQ(GetComposeMountRootOrFiberElementFromValue(handle_value), content);

  auto result =
      ComposeModifierApplicator::Apply(handle.get(), MakePaddingChain(1, 1.0),
                                       /*registration_context=*/nullptr);
  ASSERT_TRUE(result.success) << result.error_message;
  EXPECT_EQ(GetComposeContentOrFiberElementFromValue(handle_value), content);
  EXPECT_EQ(GetComposeMountRootOrFiberElementFromValue(handle_value),
            handle->mount_root());
  EXPECT_NE(handle->mount_root(), content);
}

TEST_P(ModifierElementTest, MaterializesOnlyPaddingAsDetachedFrame) {
  auto page = CreateComposePage();
  auto padding = lepus::Dictionary::Create();
  padding->SetValue("op", lepus::Value(7));
  padding->SetValue("start", lepus::Value(1.0));
  padding->SetValue("top", lepus::Value(2.0));
  padding->SetValue("end", lepus::Value(3.0));
  padding->SetValue("bottom", lepus::Value(4.0));

  auto size = lepus::Dictionary::Create();
  size->SetValue("op", lepus::Value(8));
  size->SetValue("specifiedAxes", lepus::Value(3));
  size->SetValue("width", lepus::Value(100.0));
  size->SetValue("height", lepus::Value(50.0));
  size->SetValue("previous", lepus::Value(padding));

  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  auto result = ComposeModifierApplicator::Apply(
      handle.get(), lepus::Value(size), /*registration_context=*/nullptr);
  ASSERT_TRUE(result.success) << result.error_message;
  auto mount_root = handle->mount_root();
  ASSERT_NE(mount_root, nullptr);
  EXPECT_NE(mount_root.get(), owner.get());
  const auto frames = CollectModifierFrames(mount_root.get(), owner.get());
  ASSERT_EQ(frames.size(), 1u);
  EXPECT_EQ(frames[0]->parent(), nullptr);
  EXPECT_EQ(mount_root.get(), frames[0]);
  ASSERT_EQ(frames[0]->GetChildCount(), 1u);
  EXPECT_EQ(frames[0]->GetChildAt(0), owner.get());
  EXPECT_EQ(owner->parent(), frames[0]);

  const auto& owner_styles = owner->GetCurrentRawInlineStyles();
  ASSERT_TRUE(owner_styles.has_value());
  // The size behind padding is measured from the ordered modifiers; only the
  // mount root carries size styles for a CSS parent.
  EXPECT_EQ(owner_styles->count(kPropertyIDWidth), 0u);
  EXPECT_EQ(owner_styles->count(kPropertyIDHeight), 0u);
  EXPECT_EQ(owner_styles->at(kPropertyIDBoxSizing), lepus::Value("border-box"));
}

TEST_P(ModifierElementTest,
       PaddingUpdatesRetainMountedFramesAndEditorAncestry) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  owner->MarkCanBeLayoutOnly(false);
  auto editor = CreateComposeHandle(manager, ComposeElementKind::kInput);
  owner->InsertNode(editor->mount_root());
  ASSERT_TRUE(ComposeModifierApplicator::Apply(handle.get(),
                                               MakePaddingChain(2, 0), nullptr)
                  .success);
  page->InsertNode(handle->mount_root());
  FlushAndLayout(page);
  platform_impl_->Flush();
  const auto root = handle->mount_root();
  const auto frames = CollectModifierFrames(root.get(), owner.get());
  ASSERT_EQ(frames.size(), 2u);
  for (double padding : {24., 80., 0.}) {
    platform_impl_->ResetCapturedRemoveSigns();
    ASSERT_TRUE(ComposeModifierApplicator::Apply(
                    handle.get(), MakePaddingChain(2, padding), nullptr)
                    .success);
    FlushAndLayout(page);
    platform_impl_->Flush();
    EXPECT_EQ(root, handle->mount_root());
    EXPECT_EQ(frames, CollectModifierFrames(root.get(), owner.get()));
    EXPECT_EQ(owner.get(), editor->mount_root()->parent());
    EXPECT_EQ(frames.back(), owner->parent());
    EXPECT_EQ(page.get(), root->parent());
    EXPECT_EQ(RawStyle(frames[0], kPropertyIDPaddingBottom),
              lepus::Value(std::to_string(static_cast<int>(padding)) + "px"));
    EXPECT_TRUE(owner->IsAttached());
    EXPECT_TRUE(editor->mount_root()->IsAttached());
    EXPECT_FALSE(platform_impl_->HasCapturedRemoveSign(owner->impl_id()));
    EXPECT_FALSE(
        platform_impl_->HasCapturedRemoveSign(editor->mount_root()->impl_id()));
    for (const auto* frame : frames) {
      EXPECT_FALSE(platform_impl_->HasCapturedRemoveSign(frame->impl_id()));
    }
  }
}

TEST_P(ModifierElementTest, ReusedFramesClearPreviousStylesAndRestoreOverflow) {
  auto page = CreateComposePage();
  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  ASSERT_TRUE(ComposeModifierApplicator::Apply(handle.get(),
                                               MakePaddingChain(1, 8), nullptr)
                  .success);
  page->InsertNode(handle->mount_root());
  FlushAndLayout(page);
  const auto root = handle->mount_root();
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  handle.get(), AppendTestOffset({}, 12, 14), nullptr)
                  .success);
  FlushAndLayout(page);
  EXPECT_EQ(root, handle->mount_root());
  EXPECT_TRUE(RawStyle(root.get(), kPropertyIDPaddingBottom).IsEmpty());
  EXPECT_TRUE(RawStyle(root.get(), kPropertyIDBackgroundColor).IsEmpty());
  EXPECT_EQ(RawStyle(owner.get(), kPropertyIDTop), lepus::Value("14px"));
  EXPECT_FALSE(root->computed_css_style()->IsOverflowHidden());

  ASSERT_TRUE(ComposeModifierApplicator::Apply(handle.get(),
                                               MakePaddingChain(1, 4), nullptr)
                  .success);
  FlushAndLayout(page);
  EXPECT_EQ(root, handle->mount_root());
  EXPECT_TRUE(RawStyle(owner.get(), kPropertyIDTop).IsEmpty());
  EXPECT_TRUE(RawStyle(owner.get(), kPropertyIDInsetInlineStart).IsEmpty());
  EXPECT_EQ(root->computed_css_style()->IsOverflowHidden(),
            !manager->GetDefaultOverflowVisible());
  EXPECT_EQ(RawStyle(root.get(), kPropertyIDPaddingBottom),
            lepus::Value("4px"));
}

TEST_P(ModifierElementTest, KeepsPhysicalRootsPrivateToEachOwner) {
  auto padding = lepus::Dictionary::Create();
  padding->SetValue("op", lepus::Value(7));
  padding->SetValue("start", lepus::Value(1.0));
  padding->SetValue("top", lepus::Value(1.0));
  padding->SetValue("end", lepus::Value(1.0));
  padding->SetValue("bottom", lepus::Value(1.0));

  auto first_handle = CreateComposeHandle(manager);
  auto first_owner = first_handle->content_element();
  auto first_result = ComposeModifierApplicator::Apply(
      first_handle.get(), lepus::Value(padding),
      /*registration_context=*/nullptr);
  ASSERT_TRUE(first_result.success) << first_result.error_message;

  auto second_handle = CreateComposeHandle(manager);
  auto second_owner = second_handle->content_element();
  auto second_result = ComposeModifierApplicator::Apply(
      second_handle.get(), lepus::Value(padding),
      /*registration_context=*/nullptr);
  ASSERT_TRUE(second_result.success) << second_result.error_message;

  auto first_root = first_handle->mount_root();
  auto second_root = second_handle->mount_root();
  EXPECT_NE(first_root, second_root);
  EXPECT_EQ(CollectModifierFrames(first_root.get(), first_owner.get()).size(),
            1u);
  EXPECT_EQ(CollectModifierFrames(second_root.get(), second_owner.get()).size(),
            1u);
}

TEST_P(ModifierElementTest, ReusesInnerFramesAcrossCountChanges) {
  for (bool layout_in_element : {false, true}) {
    SCOPED_TRACE(layout_in_element);
    auto page = layout_in_element ? CreateComposePage()
                                  : manager->CreateFiberPage("page", 0);
    auto before = manager->CreateFiberView();
    auto after = manager->CreateFiberView();
    auto handle = CreateComposeHandle(manager);
    auto owner = handle->content_element();
    owner->MarkCanBeLayoutOnly(false);
    auto editor = CreateComposeHandle(manager, ComposeElementKind::kInput);
    owner->InsertNode(editor->mount_root());
    page->InsertNode(before);
    page->InsertNode(owner);
    page->InsertNode(after);
    FlushAndLayout(page);
    platform_impl_->Flush();

    for (size_t count : {3u, 5u, 2u, 2u, 1u, 0u, 3u, 0u}) {
      SCOPED_TRACE(count);
      const auto old_frames =
          CollectModifierFrames(handle->mount_root().get(), owner.get());
      base::Vector<int32_t> discarded_ids;
      base::Vector<fml::WeakPtr<Element>> discarded_frames;
      for (size_t i = 0; i + count < old_frames.size(); ++i) {
        discarded_ids.push_back(old_frames[i]->impl_id());
        discarded_frames.push_back(old_frames[i]->WeakFromThis());
      }
      platform_impl_->ResetCapturedRemoveSigns();
      ASSERT_TRUE(ComposeModifierApplicator::Apply(
                      handle.get(), MakePaddingChain(count, 12), nullptr)
                      .success);
      const auto frames =
          CollectModifierFrames(handle->mount_root().get(), owner.get());
      ASSERT_EQ(frames.size(), count);
      for (size_t i = 0; i < std::min(old_frames.size(), frames.size()); ++i) {
        EXPECT_EQ(old_frames[old_frames.size() - 1 - i],
                  frames[frames.size() - 1 - i]);
      }
      EXPECT_EQ(page->GetChildAt(0), before.get());
      EXPECT_EQ(page->GetChildAt(1), handle->mount_root().get());
      EXPECT_EQ(page->GetChildAt(2), after.get());
      EXPECT_EQ(owner->parent(), frames.empty()
                                     ? static_cast<Element*>(page.get())
                                     : frames.back());
      EXPECT_EQ(editor->mount_root()->parent(), owner.get());
      FlushAndLayout(page);
      platform_impl_->Flush();
      EXPECT_EQ(page->first_render_child(), before.get());
      EXPECT_EQ(before->next_render_sibling(), handle->mount_root().get());
      EXPECT_EQ(handle->mount_root()->next_render_sibling(), after.get());
      EXPECT_EQ(after->next_render_sibling(), nullptr);
      EXPECT_EQ(owner->render_parent(), owner->parent());
      EXPECT_EQ(platform_impl_->node_map_.at(owner->impl_id())->parent_->id_,
                owner->parent()->impl_id());
      EXPECT_FALSE(platform_impl_->HasCapturedRemoveSign(owner->impl_id()));
      EXPECT_FALSE(platform_impl_->HasCapturedRemoveSign(
          editor->mount_root()->impl_id()));
      for (size_t i = 0; i < frames.size(); ++i) {
        EXPECT_EQ(RawStyle(frames[i], kPropertyIDPaddingBottom),
                  lepus::Value(std::to_string(12 + i) + "px"));
        EXPECT_EQ(frames[i]->render_parent(), frames[i]->parent());
        EXPECT_EQ(
            platform_impl_->node_map_.at(frames[i]->impl_id())->parent_->id_,
            frames[i]->parent()->impl_id());
        EXPECT_FALSE(
            platform_impl_->HasCapturedRemoveSign(frames[i]->impl_id()));
      }
      for (int32_t id : discarded_ids) {
        EXPECT_EQ(platform_impl_->node_map_.count(id), 0u);
      }
      for (const auto& frame : discarded_frames) EXPECT_FALSE(frame);
    }
  }
}

TEST_P(ModifierElementTest, RetainsContentAcrossFrameCountChangesBeforeFlush) {
  for (bool layout_in_element : {false, true}) {
    SCOPED_TRACE(layout_in_element);
    auto page = layout_in_element ? CreateComposePage()
                                  : manager->CreateFiberPage("page", 0);
    auto handle = CreateComposeHandle(manager);
    auto owner = handle->content_element();
    owner->MarkCanBeLayoutOnly(false);
    auto editor = CreateComposeHandle(manager, ComposeElementKind::kInput);
    owner->InsertNode(editor->mount_root());
    auto before = manager->CreateFiberView();
    auto after = manager->CreateFiberView();
    page->InsertNode(before);
    page->InsertNode(owner);
    page->InsertNode(after);
    FlushAndLayout(page);
    platform_impl_->Flush();

    base::Vector<std::array<size_t, 3>> sequences;
    for (size_t first = 0; first <= 4; ++first) {
      for (size_t second = 0; second <= 4; ++second) {
        for (size_t third = 0; third <= 4; ++third) {
          sequences.push_back(std::array<size_t, 3>{first, second, third});
        }
      }
    }
    for (const auto& counts : sequences) {
      SCOPED_TRACE(::testing::PrintToString(counts));
      ASSERT_TRUE(ComposeModifierApplicator::Apply(
                      handle.get(), MakePaddingChain(2, 4), nullptr)
                      .success);
      FlushAndLayout(page);
      platform_impl_->Flush();
      platform_impl_->ResetCapturedRemoveSigns();
      base::Vector<int32_t> discarded_ids;
      base::Vector<fml::WeakPtr<Element>> discarded_frames;
      for (size_t count : counts) {
        SCOPED_TRACE(count);
        const auto old_frames =
            CollectModifierFrames(handle->mount_root().get(), owner.get());
        for (size_t i = 0; i + count < old_frames.size(); ++i) {
          discarded_ids.push_back(old_frames[i]->impl_id());
          discarded_frames.push_back(old_frames[i]->WeakFromThis());
        }
        ASSERT_TRUE(ComposeModifierApplicator::Apply(
                        handle.get(), MakePaddingChain(count, 12), nullptr)
                        .success);
        const auto frames =
            CollectModifierFrames(handle->mount_root().get(), owner.get());
        ASSERT_EQ(frames.size(), count);
        for (size_t i = 0; i < std::min(old_frames.size(), frames.size());
             ++i) {
          EXPECT_EQ(old_frames[old_frames.size() - 1 - i],
                    frames[frames.size() - 1 - i]);
        }
      }
      FlushAndLayout(page);
      platform_impl_->Flush();
      EXPECT_EQ(page->GetChildCount(), 3u);
      EXPECT_EQ(page->GetChildAt(0), before.get());
      EXPECT_EQ(page->GetChildAt(1), handle->mount_root().get());
      EXPECT_EQ(page->GetChildAt(2), after.get());
      EXPECT_EQ(page->first_render_child(), before.get());
      EXPECT_EQ(before->next_render_sibling(), handle->mount_root().get());
      EXPECT_EQ(handle->mount_root()->next_render_sibling(), after.get());
      EXPECT_EQ(after->next_render_sibling(), nullptr);
      EXPECT_EQ(owner->render_parent(), owner->parent());
      EXPECT_EQ(platform_impl_->node_map_.at(owner->impl_id())->parent_->id_,
                owner->parent()->impl_id());
      EXPECT_EQ(editor->mount_root()->parent(), owner.get());
      EXPECT_FALSE(platform_impl_->HasCapturedRemoveSign(owner->impl_id()));
      EXPECT_FALSE(platform_impl_->HasCapturedRemoveSign(
          editor->mount_root()->impl_id()));
      for (auto* frame :
           CollectModifierFrames(handle->mount_root().get(), owner.get())) {
        EXPECT_EQ(frame->render_parent(), frame->parent());
        EXPECT_EQ(platform_impl_->node_map_.at(frame->impl_id())->parent_->id_,
                  frame->parent()->impl_id());
      }
      for (int32_t id : discarded_ids) {
        EXPECT_EQ(platform_impl_->node_map_.count(id), 0u);
      }
      for (const auto& frame : discarded_frames) EXPECT_FALSE(frame);
    }
  }
}

TEST_P(ModifierElementTest, ReusesFramesBeforeInitialFlush) {
  for (bool insert_before_updates : {false, true}) {
    SCOPED_TRACE(insert_before_updates);
    auto page = CreateComposePage();
    auto handle = CreateComposeHandle(manager);
    auto owner = handle->content_element();
    owner->MarkCanBeLayoutOnly(false);
    if (insert_before_updates) page->InsertNode(owner);
    for (size_t count : {3u, 1u, 5u, 0u, 2u}) {
      const auto old_frames =
          CollectModifierFrames(handle->mount_root().get(), owner.get());
      ASSERT_TRUE(ComposeModifierApplicator::Apply(
                      handle.get(), MakePaddingChain(count, 8), nullptr)
                      .success);
      const auto frames =
          CollectModifierFrames(handle->mount_root().get(), owner.get());
      ASSERT_EQ(frames.size(), count);
      for (size_t i = 0; i < std::min(old_frames.size(), frames.size()); ++i) {
        EXPECT_EQ(old_frames[old_frames.size() - 1 - i],
                  frames[frames.size() - 1 - i]);
      }
      EXPECT_EQ(handle->mount_root()->parent(),
                insert_before_updates ? page.get() : nullptr);
    }
    if (!insert_before_updates) page->InsertNode(handle->mount_root());
    FlushAndLayout(page);
    platform_impl_->Flush();
    EXPECT_EQ(page->GetChildCount(), 1u);
    EXPECT_EQ(owner->render_parent(), owner->parent());
    EXPECT_EQ(platform_impl_->node_map_.at(owner->impl_id())->parent_->id_,
              owner->parent()->impl_id());
  }
}

// Replay movableContentOf<Modifier>: remove A, insert B, update padding, flush.
// The IR and call order are captured from the Compose runtime, not synthesized
// moves.
TEST_P(ModifierElementTest, ReparentMovableContentAndChangeFramesBeforeFlush) {
  const auto initial = lepus::jsonValueTolepusValue(
      R"IR({"op":3,"propertyId":237,"value":"false","previous":{"op":3,"propertyId":55,"value":"start","previous":{"op":3,"propertyId":183,"value":"start","previous":{"op":3,"propertyId":24,"value":"-x-box","previous":{}}}}})IR");
  const auto two_frames = lepus::jsonValueTolepusValue(
      R"IR({"op":1,"left":{"op":3,"propertyId":237,"value":"false","previous":{"op":3,"propertyId":55,"value":"start","previous":{"op":3,"propertyId":183,"value":"start","previous":{"op":3,"propertyId":24,"value":"-x-box","previous":{}}}}},"right":{"op":7,"start":2,"top":2,"end":2,"bottom":2,"previous":{"op":7,"start":1,"top":1,"end":1,"bottom":1,"previous":{}}}})IR");
  const auto one_frame = lepus::jsonValueTolepusValue(
      R"IR({"op":1,"left":{"op":3,"propertyId":237,"value":"false","previous":{"op":3,"propertyId":55,"value":"start","previous":{"op":3,"propertyId":183,"value":"start","previous":{"op":3,"propertyId":24,"value":"-x-box","previous":{}}}}},"right":{"op":7,"start":1,"top":1,"end":1,"bottom":1,"previous":{}}})IR");
  for (bool shrinking : {false, true}) {
    SCOPED_TRACE(shrinking);
    auto page = CreateComposePage();
    auto source = CreateComposeHandle(manager);
    auto target = CreateComposeHandle(manager);
    auto handle = CreateComposeHandle(manager);
    for (const auto& node : {source, target, handle}) {
      node->content_element()->MarkCanBeLayoutOnly(false);
      ASSERT_TRUE(ComposeModifierApplicator::Apply(node.get(), initial, nullptr)
                      .success);
    }
    if (shrinking) {
      ASSERT_TRUE(
          ComposeModifierApplicator::Apply(handle.get(), two_frames, nullptr)
              .success);
    }
    page->InsertNode(source->mount_root());
    page->InsertNode(target->mount_root());
    source->content_element()->InsertNode(handle->mount_root());
    FlushAndLayout(page);
    platform_impl_->Flush();

    auto owner = handle->content_element();
    auto* previous_root = handle->mount_root().get();
    auto discarded_root = previous_root->WeakFromThis();
    source->content_element()->RemoveNode(handle->mount_root());
    target->content_element()->InsertNode(handle->mount_root(), 0);
    ASSERT_EQ(previous_root->parent(), target->content_element().get());
    ASSERT_EQ(previous_root->render_parent(), source->content_element().get());
    ASSERT_TRUE(ComposeModifierApplicator::Apply(
                    handle.get(), shrinking ? one_frame : two_frames, nullptr)
                    .success);
    FlushAndLayout(page);
    platform_impl_->Flush();

    EXPECT_EQ(source->content_element()->GetChildCount(), 0u);
    EXPECT_EQ(source->content_element()->first_render_child(), nullptr);
    EXPECT_EQ(target->content_element()->GetChildAt(0),
              handle->mount_root().get());
    EXPECT_EQ(target->content_element()->first_render_child(),
              handle->mount_root().get());
    const auto frames =
        CollectModifierFrames(handle->mount_root().get(), owner.get());
    ASSERT_EQ(frames.size(), shrinking ? 1u : 2u);
    for (auto* frame : frames)
      EXPECT_EQ(frame->render_parent(), frame->parent());
    EXPECT_EQ(owner->render_parent(), frames.back());
    EXPECT_EQ(handle->content_element(), owner);
    if (shrinking) EXPECT_FALSE(discarded_root);
  }
}

TEST_P(ModifierElementTest, ReinsertRetainedFramesIntoEmptyParent) {
  for (bool target_first : {false, true}) {
    for (bool pending_sibling : {false, true}) {
      SCOPED_TRACE(::testing::PrintToString(
          std::make_tuple(target_first, pending_sibling)));
      auto page = CreateComposePage();
      auto source = manager->CreateFiberView();
      auto target = manager->CreateFiberView();
      auto sibling = manager->CreateFiberView();
      auto handle = CreateComposeHandle(manager);
      auto owner = handle->content_element();
      auto editor = CreateComposeHandle(manager, ComposeElementKind::kInput);
      for (const auto& node : {source, target, sibling})
        node->MarkCanBeLayoutOnly(false);
      owner->MarkCanBeLayoutOnly(false);
      owner->InsertNode(editor->mount_root());
      ASSERT_TRUE(ComposeModifierApplicator::Apply(
                      handle.get(), MakePaddingChain(2, 4), nullptr)
                      .success);
      page->InsertNode(target_first ? target : source);
      page->InsertNode(target_first ? source : target);
      source->InsertNode(handle->mount_root());
      FlushAndLayout(page);
      platform_impl_->Flush();
      const auto root = handle->mount_root();
      const auto frames = CollectModifierFrames(root.get(), owner.get());
      platform_impl_->ResetCapturedRemoveSigns();

      // The runtime removes and reinserts the same node across parents. An
      // earlier new sibling has no queued Insert while the target is empty.
      if (pending_sibling) target->InsertNode(sibling);
      source->RemoveNode(root);
      target->InsertNode(root, 0);
      ASSERT_EQ(root->parent(), target.get());
      ASSERT_EQ(root->render_parent(), source.get());
      ASSERT_TRUE(ComposeModifierApplicator::Apply(
                      handle.get(), MakePaddingChain(2, 8), nullptr)
                      .success);
      EXPECT_EQ(handle->mount_root(), root);
      EXPECT_EQ(CollectModifierFrames(root.get(), owner.get()), frames);
      FlushAndLayout(page);
      platform_impl_->Flush();

      ExpectRenderSubtreeMatchesLogical(page.get());
      EXPECT_EQ(source->first_render_child(), nullptr);
      EXPECT_EQ(target->first_render_child(), root.get());
      EXPECT_EQ(root->next_render_sibling(),
                pending_sibling ? sibling.get() : nullptr);
      EXPECT_EQ(platform_impl_->node_map_.at(root->impl_id())->parent_->id_,
                target->impl_id());
      EXPECT_EQ(platform_impl_->node_map_.at(editor->mount_root()->impl_id())
                    ->parent_->id_,
                owner->impl_id());
      EXPECT_FALSE(platform_impl_->HasCapturedRemoveSign(owner->impl_id()));
      EXPECT_FALSE(platform_impl_->HasCapturedRemoveSign(
          editor->mount_root()->impl_id()));
    }
  }
}

TEST_P(ModifierElementTest, MoveAcrossFrameCountsBeforeFlush) {
  // Sibling phases: 0 = absent, 1 = mounted, 2 = pending in the same batch.
  for (auto [reverse_parents, sibling_phase] :
       {std::tuple{false, 0}, std::tuple{true, 0}, std::tuple{false, 1},
        std::tuple{true, 1}, std::tuple{false, 2}, std::tuple{true, 2}}) {
    for (size_t old_count = 0; old_count <= 4; ++old_count) {
      for (size_t new_count = 0; new_count <= 4; ++new_count) {
        SCOPED_TRACE(::testing::PrintToString(std::make_tuple(
            sibling_phase, reverse_parents, old_count, new_count)));
        auto page = CreateComposePage();
        auto source = manager->CreateFiberView();
        auto target = manager->CreateFiberView();
        auto before = manager->CreateFiberView();
        auto after = manager->CreateFiberView();
        auto handle = CreateComposeHandle(manager);
        auto owner = handle->content_element();
        auto editor = CreateComposeHandle(manager, ComposeElementKind::kInput);
        for (const auto& node : {source, target, before, after})
          node->MarkCanBeLayoutOnly(false);
        owner->MarkCanBeLayoutOnly(false);
        owner->InsertNode(editor->mount_root());
        ASSERT_TRUE(ComposeModifierApplicator::Apply(
                        handle.get(), MakePaddingChain(old_count, 4), nullptr)
                        .success);
        page->InsertNode(reverse_parents ? target : source);
        page->InsertNode(reverse_parents ? source : target);
        source->InsertNode(handle->mount_root());
        if (sibling_phase == 1) {
          target->InsertNode(before);
          target->InsertNode(after);
        }
        FlushAndLayout(page);
        platform_impl_->Flush();
        const auto old_frames =
            CollectModifierFrames(handle->mount_root().get(), owner.get());

        if (sibling_phase == 2) {
          target->InsertNode(before);
          target->InsertNode(after);
        }
        const int32_t insertion_index = sibling_phase == 0 ? 0 : 1;
        target->MoveNodeToIndex(handle->mount_root(), insertion_index);
        ASSERT_TRUE(ComposeModifierApplicator::Apply(
                        handle.get(), MakePaddingChain(new_count, 8), nullptr)
                        .success);
        const auto frames =
            CollectModifierFrames(handle->mount_root().get(), owner.get());
        ASSERT_EQ(frames.size(), new_count);
        for (size_t i = 0; i < std::min(old_count, new_count); ++i) {
          EXPECT_EQ(old_frames[old_count - 1 - i], frames[new_count - 1 - i]);
        }
        FlushAndLayout(page);
        platform_impl_->Flush();
        EXPECT_EQ(source->GetChildCount(), 0u);
        ASSERT_EQ(target->GetChildCount(), sibling_phase == 0 ? 1u : 3u);
        EXPECT_EQ(target->GetChildAt(insertion_index),
                  handle->mount_root().get());
        if (sibling_phase != 0) {
          EXPECT_EQ(target->GetChildAt(0), before.get());
          EXPECT_EQ(target->GetChildAt(2), after.get());
        }
        ExpectRenderSubtreeMatchesLogical(page.get());
        EXPECT_EQ(owner->GetChildAt(0), editor->mount_root().get());
        EXPECT_EQ(
            platform_impl_->node_map_.at(editor->content_element()->impl_id())
                ->parent_->id_,
            owner->impl_id());
      }
    }
  }
}

TEST_P(ModifierElementTest, AcceptsComposeModifierSingletonAsChainEnd) {
  auto page = CreateComposePage();
  auto compose_modifier = lepus::Dictionary::Create();
  auto size = lepus::Dictionary::Create();
  size->SetValue("op", lepus::Value(8));
  size->SetValue("specifiedAxes", lepus::Value(1));
  size->SetValue("width", lepus::Value(40.0));
  size->SetValue("height", lepus::Value(0.0));
  size->SetValue("previous", lepus::Value(compose_modifier));

  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  auto result = ComposeModifierApplicator::Apply(
      handle.get(), lepus::Value(size), /*registration_context=*/nullptr);

  ASSERT_TRUE(result.success) << result.error_message;
  EXPECT_EQ(handle->mount_root(), owner);
  ASSERT_TRUE(owner->GetCurrentRawInlineStyles().has_value());
  EXPECT_EQ(owner->GetCurrentRawInlineStyles()->at(kPropertyIDWidth),
            lepus::Value("40px"));
}

TEST_P(ModifierElementTest,
       BuiltinAndCustomBindingsUseNormalModifierAndChildOperations) {
  auto runtime_ = runtime::MTSRuntime::CreateContext(
      runtime::ContextType::LepusNGContextType);
  ASSERT_NE(runtime_, nullptr);
  runtime_->Initialize();
  runtime_->SetGlobalData(
      BASE_STATIC_STRING(tasm::kTemplateAssembler),
      lepus::Value(static_cast<runtime::MTSRuntime::Delegate*>(tasm.get())));
  auto Eval = [&](const std::string& script) {
    lepus::Value value;
    EXPECT_TRUE(runtime::MTSRuntime::ToQuickContext(runtime_.get())
                    ->EvalBuf(script.c_str(), script.size(), value,
                              "compose_custom_test.js"));
    return value;
  };
  auto page = manager->CreateFiberPage("page", 11);
  Renderer::RegisterBuiltin(runtime_.get(), ArchOption::FIBER_ARCH);
  runtime_->SetGlobalData("customPage", lepus::Value(page));
  runtime_->SetGlobalData("customPageId", lepus::Value(page->impl_id()));
  // Renderer validation failures return an empty lepus::Value (JS null).
  EXPECT_TRUE(Eval("__CreateCompose(customPageId, 0) === null").Bool());
  EXPECT_TRUE(Eval("__CreateCompose(customPageId, 0, '') === null").Bool());
  EXPECT_TRUE(Eval("__CreateCompose(customPageId, 0, null) === null").Bool());
  EXPECT_TRUE(Eval("__CreateCompose(customPageId, 0, 42) === null").Bool());
  EXPECT_TRUE(Eval("__CreateCompose(customPageId, 10) === null").Bool());
  EXPECT_TRUE(
      Eval("__CreateCompose(customPageId, 0.5, 'sample-widget') === null")
          .Bool());
  const struct {
    ComposeElementKind kind;
    const char* tag;
  } cases[] = {{ComposeElementKind::kSvg, "svg"},
               {ComposeElementKind::kOverlay, "overlay"},
               {ComposeElementKind::kAnimaX, "animax-view"},
               {ComposeElementKind::kInput, "input"},
               {ComposeElementKind::kTextarea, "textarea"},
               {ComposeElementKind::kCustom, "sample-widget"},
               {ComposeElementKind::kCustom, "svg"},
               {ComposeElementKind::kCustom, "overlay"}};
  for (const auto& test_case : cases) {
    runtime_->SetGlobalData("customKind",
                            lepus::Value(static_cast<int>(test_case.kind)));
    runtime_->SetGlobalData("customTag", lepus::Value(test_case.tag));
    EXPECT_TRUE(Eval(R"JS(
    globalThis.custom = customKind !== 0
      ? __CreateCompose(customPageId, customKind)
      : __CreateCompose(customPageId, customKind, customTag);
    globalThis.customChild = __CreateCompose(customPageId, 1);
    __SetComposeModifier(custom, {op:6,eventName:'ready',eventType:'bindEvent',
      callback:function(){},previous:{op:4,name:'enabled',value:true}});
    __InsertElementAt(custom, customChild, 0);
    __InsertElementAt(customPage, custom, 0);
    true;
  )JS")
                    .Bool());
    auto custom_value = Eval("custom");
    auto custom = GetComposeMountRootOrFiberElementFromValue(custom_value);
    auto child_value = Eval("customChild");
    auto child = GetComposeMountRootOrFiberElementFromValue(child_value);
    ASSERT_NE(custom, nullptr);
    ASSERT_NE(child, nullptr);
    EXPECT_TRUE(custom->GetTag().IsEqual(test_case.tag));
    EXPECT_EQ(custom->parent(), page.get());
    EXPECT_EQ(child->parent(), custom.get());
    EXPECT_TRUE(custom->HasEventListener("ready"));
    const auto& attributes = custom->data_model()->attributes();
    auto enabled = attributes.find(base::String("enabled"));
    ASSERT_NE(enabled, attributes.end());
    EXPECT_TRUE(enabled->second.Bool());
    EXPECT_TRUE(Eval(R"JS(
    __SetComposeModifier(custom, {op:4,name:'enabled',value:false});
    __RemoveElementsAt(customPage, 0, 1);
    true;
  )JS")
                    .Bool());
    EXPECT_FALSE(custom->HasEventListener("ready"));
    enabled = attributes.find(base::String("enabled"));
    ASSERT_NE(enabled, attributes.end());
    EXPECT_FALSE(enabled->second.Bool());
    EXPECT_EQ(custom->parent(), nullptr);
  }
}

TEST_P(ModifierElementTest, SynchronousListJumpBindingValidatesInputAndLayout) {
  auto runtime_ = runtime::MTSRuntime::CreateContext(
      runtime::ContextType::LepusNGContextType);
  runtime_->Initialize();
  runtime_->SetGlobalData(
      BASE_STATIC_STRING(tasm::kTemplateAssembler),
      lepus::Value(static_cast<runtime::MTSRuntime::Delegate*>(tasm.get())));
  auto Eval = [&](const std::string& script) {
    lepus::Value value;
    EXPECT_TRUE(runtime::MTSRuntime::ToQuickContext(runtime_.get())
                    ->EvalBuf(script.c_str(), script.size(), value,
                              "sync_list_test.js"));
    return value;
  };
  auto page = manager->CreateFiberPage("page", 11);
  Renderer::RegisterBuiltin(runtime_.get(), ArchOption::FIBER_ARCH);
  runtime_->SetGlobalData("scrollPageId", lepus::Value(page->impl_id()));
  EXPECT_TRUE(Eval(R"JS(
    globalThis.scrollList = __CreateCompose(scrollPageId, 4);
    globalThis.scrollView = __CreateCompose(scrollPageId, 1);
    typeof __InvokeMethod === 'function';
  )JS")
                  .Bool());
  for (const auto& args :
       {"scrollView,'scrollToPosition',{index:0,offset:0}",
        "scrollList,'unknown',{}",
        "null,'scrollToPosition',{}",
        "{},'scrollToPosition',{}",
        "[],'scrollToPosition',{}",
        "42,'scrollToPosition',{}",
        "scrollList,42,{}",
        "scrollView,'scrollBy',{delta:1}",
        "scrollList,'scrollBy',{}",
        "scrollList,'scrollBy',{delta:'1'}",
        "scrollList,'scrollBy',{delta:NaN}",
        "scrollList,'scrollBy',{delta:Infinity}",
        "scrollList,'scrollBy',{delta:1e100}",
        "scrollList,'scrollBy',{delta:1}",
        "scrollList,'scrollToPosition',null",
        "scrollList,'scrollToPosition',{}",
        "scrollList,'scrollToPosition',{index:'0',offset:0}",
        "scrollList,'scrollToPosition',{index:0,offset:'0'}",
        "scrollList,'scrollToPosition',{index:-1,offset:0}",
        "scrollList,'scrollToPosition',{index:0.5,offset:0}",
        "scrollList,'scrollToPosition',{index:Infinity,offset:0}",
        "scrollList,'scrollToPosition',{index:2147483648,offset:0}",
        "scrollList,'scrollToPosition',{index:0,offset:NaN}",
        "scrollList,'scrollToPosition',{index:0,offset:1e100}",
        "scrollList,'scrollToPosition',{index:0,offset:0}"}) {
    SCOPED_TRACE(args);
    base::ErrorStorage::GetInstance().Reset();
    EXPECT_TRUE(
        Eval(std::string("__InvokeMethod(") + args + ") == null").Bool());
    // Every rejection, including an unlaid-out list, is reported.
    EXPECT_NE(base::ErrorStorage::GetInstance().GetError(), nullptr);
  }
  base::ErrorStorage::GetInstance().Reset();
}

TEST_P(ModifierElementTest, SupportsEveryComposeOwnerElementKind) {
  auto padding = lepus::Dictionary::Create();
  padding->SetValue("op", lepus::Value(7));
  padding->SetValue("start", lepus::Value(2.0));
  padding->SetValue("top", lepus::Value(2.0));
  padding->SetValue("end", lepus::Value(2.0));
  padding->SetValue("bottom", lepus::Value(2.0));

  const ComposeElementKind kinds[] = {
      ComposeElementKind::kView,     ComposeElementKind::kText,
      ComposeElementKind::kImage,    ComposeElementKind::kList,
      ComposeElementKind::kSvg,      ComposeElementKind::kOverlay,
      ComposeElementKind::kAnimaX,   ComposeElementKind::kInput,
      ComposeElementKind::kTextarea, ComposeElementKind::kCustom};
  for (const auto kind : kinds) {
    auto handle =
        CreateComposeHandle(manager, kind, base::String("sample-widget"));
    auto owner = handle->content_element();
    ASSERT_NE(owner, nullptr);
    EXPECT_EQ(handle->mount_root(), owner);
    switch (kind) {
      case ComposeElementKind::kView:
        EXPECT_TRUE(owner->is_view());
        EXPECT_TRUE(owner->GetTag().IsEqual(kElementViewTag));
        break;
      case ComposeElementKind::kText:
        EXPECT_TRUE(owner->is_text());
        EXPECT_TRUE(owner->GetTag().IsEqual(kElementTextTag));
        break;
      case ComposeElementKind::kImage:
        EXPECT_TRUE(owner->is_image());
        EXPECT_TRUE(owner->GetTag().IsEqual(kElementImageTag));
        break;
      case ComposeElementKind::kSvg:
        EXPECT_TRUE(owner->GetTag().IsEqual("svg"));
        break;
      case ComposeElementKind::kOverlay:
        EXPECT_TRUE(owner->GetTag().IsEqual("overlay"));
        break;
      case ComposeElementKind::kAnimaX:
        EXPECT_TRUE(owner->GetTag().IsEqual("animax-view"));
        break;
      case ComposeElementKind::kInput:
        EXPECT_TRUE(owner->GetTag().IsEqual("input"));
        break;
      case ComposeElementKind::kTextarea:
        EXPECT_TRUE(owner->GetTag().IsEqual("textarea"));
        break;
      case ComposeElementKind::kCustom:
        EXPECT_TRUE(owner->GetTag().IsEqual("sample-widget"));
        break;
      case ComposeElementKind::kList:
        EXPECT_TRUE(owner->is_list());
        EXPECT_TRUE(owner->GetTag().IsEqual(kElementListTag));
        break;
    }
    auto result = ComposeModifierApplicator::Apply(
        handle.get(), lepus::Value(padding), /*registration_context=*/nullptr);
    ASSERT_TRUE(result.success) << result.error_message;
    auto root = handle->mount_root();
    EXPECT_NE(root.get(), owner.get());
    EXPECT_EQ(CollectModifierFrames(root.get(), owner.get()).size(), 1u);
  }
}

TEST_P(ModifierElementTest,
       HandleRetainsDetachedChainAndBecomesStaleOnTeardown) {
  auto padding = lepus::Dictionary::Create();
  padding->SetValue("op", lepus::Value(7));
  padding->SetValue("start", lepus::Value(3.0));
  padding->SetValue("top", lepus::Value(3.0));
  padding->SetValue("end", lepus::Value(3.0));
  padding->SetValue("bottom", lepus::Value(3.0));

  auto handle = CreateComposeHandle(manager);
  auto owner = handle->content_element();
  auto result = ComposeModifierApplicator::Apply(
      handle.get(), lepus::Value(padding), /*registration_context=*/nullptr);
  ASSERT_TRUE(result.success) << result.error_message;
  auto root = handle->mount_root();
  auto owner_weak = owner->WeakFromThis();
  auto root_weak = root->WeakFromThis();

  owner = nullptr;
  root = nullptr;
  // The handle, not ElementManager, retains the detached physical chain.
  EXPECT_TRUE(owner_weak);
  EXPECT_TRUE(root_weak);

  manager->node_manager()->WillDestroy();
  std::string error;
  EXPECT_FALSE(
      ComposeModifierApplicator::ValidateTopology(handle.get(), &error));
  EXPECT_TRUE(owner_weak);
  EXPECT_TRUE(root_weak);
  handle = nullptr;
  EXPECT_FALSE(owner_weak);
  EXPECT_FALSE(root_weak);
}

TEST_P(ModifierElementTest, GetChildrenResolvesComposeContent) {
  auto runtime = runtime::MTSRuntime::CreateContext(
      runtime::ContextType::LepusNGContextType);
  ASSERT_NE(runtime, nullptr);
  runtime->Initialize();
  runtime->SetGlobalData(
      BASE_STATIC_STRING(tasm::kTemplateAssembler),
      lepus::Value(static_cast<runtime::MTSRuntime::Delegate*>(tasm.get())));
  Renderer::RegisterBuiltin(runtime.get(), ArchOption::FIBER_ARCH);
  auto eval = [&](const std::string& script) {
    lepus::Value value;
    EXPECT_TRUE(runtime::MTSRuntime::ToQuickContext(runtime.get())
                    ->EvalBuf(script.c_str(), script.size(), value,
                              "element_handles.js"));
    return value;
  };
  for (const bool use_handles : {false, true}) {
    SCOPED_TRACE(use_handles);
    struct Node {
      lepus::Value value;
      fml::RefPtr<Element> content;
      fml::RefPtr<Element> root;
    };
    auto create_node = [&]() -> Node {
      if (!use_handles) {
        auto element = manager->CreateFiberElement("sample-widget");
        return {lepus::Value(element), element, element};
      }
      auto handle = CreateComposeHandle(manager, ComposeElementKind::kCustom,
                                        base::String("sample-widget"));
      const auto result = ComposeModifierApplicator::Apply(
          handle.get(), MakePaddingChain(2, 4.0), nullptr);
      EXPECT_TRUE(result.success) << result.error_message;
      EXPECT_NE(handle->content_element(), handle->mount_root());
      return {lepus::Value(handle), handle->content_element(),
              handle->mount_root()};
    };
    const auto parent = create_node();
    const auto first = create_node();
    const auto second = create_node();
    auto tail = manager->CreateFiberView();
    runtime->SetGlobalData("parent", parent.value);
    parent.content->InsertNode(second.root);
    parent.content->InsertNode(first.root);
    parent.content->InsertNode(tail);
    auto children = eval("__GetChildren(parent)");
    ASSERT_TRUE(children.IsArrayOrJSArray());
    ASSERT_EQ(children.GetLength(), 3u);
    EXPECT_EQ(children.GetProperty(uint32_t{0}).RefCounted(), second.root);
    EXPECT_EQ(children.GetProperty(uint32_t{1}).RefCounted(), first.root);
    EXPECT_EQ(children.GetProperty(uint32_t{2}).RefCounted(), tail);

    parent.content->RemoveNode(second.root);
    parent.content->RemoveNode(first.root);
    parent.content->RemoveNode(tail);
    children = eval("__GetChildren(parent)");
    ASSERT_TRUE(children.IsArrayOrJSArray());
    EXPECT_EQ(children.GetLength(), 0u);
  }
}

INSTANTIATE_TEST_SUITE_P(ModifierElementTestModule, ModifierElementTest,
                         ::testing::ValuesIn(fiber_element_generation_params));

}  // namespace testing
}  // namespace tasm
}  // namespace lynx
