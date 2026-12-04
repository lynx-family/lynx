// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#define protected public
#define private public

#include "core/renderer/dom/vdom/radon/radon_node.h"

#include "base/include/value/base_string.h"
#include "core/event/event_dispatcher.h"
#include "core/event/touch_event.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/page_element.h"
#include "core/renderer/dom/vdom/radon/radon_page.h"
#include "core/renderer/page_proxy.h"
#include "core/renderer/tasm/react/testing/mock_painting_context.h"
#include "core/renderer/template_assembler.h"
#include "core/shell/testing/mock_tasm_delegate.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {
namespace testing {
static constexpr int32_t kWidth = 1080;
static constexpr int32_t kHeight = 1920;
static constexpr float kDefaultLayoutsUnitPerPx = 1.f;
static constexpr double kDefaultPhysicalPixelsPerLayoutUnit = 1.f;
class RadonNodeTest : public ::testing::Test {
 public:
  RadonNodeTest() {}
  ~RadonNodeTest() override {}
  std::unique_ptr<PageProxy> page_proxy;
  std::shared_ptr<::testing::NiceMock<test::MockTasmDelegate>> tasm_mediator;
  void SetUp() override {
    LynxEnvConfig lynx_env_config(kWidth, kHeight, kDefaultLayoutsUnitPerPx,
                                  kDefaultPhysicalPixelsPerLayoutUnit);
    tasm_mediator = std::make_shared<
        ::testing::NiceMock<lynx::tasm::test::MockTasmDelegate>>();
    auto manager = std::make_unique<lynx::tasm::ElementManager>(
        std::make_unique<MockPaintingContext>(), tasm_mediator.get(),
        lynx_env_config);
    auto config = std::make_shared<PageConfig>();
    config->SetEnableZIndex(true);
    manager->SetConfig(config);
    page_proxy =
        std::make_unique<PageProxy>(nullptr, std::move(manager), nullptr);
  }
};

TEST_F(RadonNodeTest, GetOriginalNodeIndex) {
  auto radon_node1 = new RadonNode(nullptr, "view", 123);
  EXPECT_TRUE(radon_node1->GetOriginalNodeIndex() == 123);

  auto radon_node2 = new RadonNode(nullptr, "view", 124);
  auto child1 = new RadonNode(nullptr, "view", 0);
  radon_node2->AddChild(std::unique_ptr<RadonBase>(child1));
  EXPECT_TRUE(child1->GetOriginalNodeIndex() == 124);

  auto child2 = new RadonNode(nullptr, "view", 0);
  child1->AddChild(std::unique_ptr<RadonBase>(child2));
  EXPECT_TRUE(child2->GetOriginalNodeIndex() == 124);
}

TEST_F(RadonNodeTest, CreateFiberElementView) {
  auto radon_node = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node->CreateElementIfNeeded();
  auto* element = radon_node->element();

  EXPECT_TRUE(element->is_view());
  radon_node->DispatchFirstTime();
  EXPECT_TRUE(element->dirty_ & Element::kDirtyStyle);
  EXPECT_FALSE(element->element_container()->IsRootContainer());
}

TEST_F(RadonNodeTest, CreateFiberElementText) {
  auto radon_node = std::make_unique<RadonNode>(page_proxy.get(), "text", 123);
  auto element = radon_node->CreateFiberElement();

  EXPECT_TRUE(element->is_text());
}

TEST_F(RadonNodeTest, SSRHydrateRegistersUnchangedAncestorTap) {
  LynxEnvConfig env(kWidth, kHeight, kDefaultLayoutsUnitPerPx,
                    kDefaultPhysicalPixelsPerLayoutUnit);
  TemplateAssembler tasm(
      *tasm_mediator,
      std::make_unique<ElementManager>(std::make_unique<MockPaintingContext>(),
                                       tasm_mediator.get(), env),
      tasm_mediator.get(), 0);
  auto* proxy = tasm.page_proxy();
  auto* manager = proxy->element_manager().get();
  auto config = std::make_shared<PageConfig>();
  tasm.SetPageConfig(config);
  tasm.SetPageConfigClient();

  for (bool need_diff : {false, true}) {
    SCOPED_TRACE(need_diff);
    config->SetEnableEventHandleRefactor(false);
    auto page = manager->CreateFiberPage("0", 0);
    auto snapshot = std::make_unique<RadonNode>(proxy, "view", 123);
    snapshot->SetStaticEvent("catchEvent", "tap", "clickBubble");
    snapshot->CreateElementIfNeeded();
    snapshot->DispatchFirstTime();
    auto* reused = snapshot->element();
    auto target = manager->CreateFiberNode("view");
    page->InsertNode(snapshot->GetElementRef());
    reused->InsertNode(target);
    ASSERT_FALSE(reused->HasEventListener("tap"));

    config->SetEnableEventHandleRefactor(true);
    auto client = std::make_unique<RadonNode>(proxy, "view", 123);
    client->SetTasm(&tasm);
    client->SetStaticEvent("catchEvent", "tap", "clickBubble");
    if (need_diff) {
      client->SetStaticAttribute("name", lepus::Value("different"));
    }
    DispatchOption hydrate(proxy);
    hydrate.ssr_hydrating_ = true;
    hydrate.need_diff_ = need_diff;
    client->SwapElement(std::move(snapshot), hydrate);

    ASSERT_EQ(client->element(), reused);
    const auto* listeners = reused->GetEventListenerMap()->Find("tap");
    ASSERT_NE(listeners, nullptr);
    ASSERT_EQ(listeners->size(), 1u);
    EXPECT_TRUE(listeners->front()->GetOptions().IsCatch());
    const auto tap = [&target]() {
      return event::EventDispatcher::DispatchEvent(
          *target, fml::MakeRefCounted<event::TouchEvent>("tap"));
    };
    const auto before_tap = tasm_mediator->DumpDelegate().size();
    EXPECT_TRUE(tap().consumed);
    EXPECT_NE(tasm_mediator->DumpDelegate().find(" clickBubble ", before_tap),
              std::string::npos);

    DispatchOption update(proxy);
    auto updated = std::make_unique<RadonNode>(proxy, "view", 123);
    updated->SetTasm(&tasm);
    updated->SetStaticEvent("catchEvent", "tap", "updatedClick");
    updated->SwapElement(std::move(client), update);
    const auto before_update_tap = tasm_mediator->DumpDelegate().size();
    EXPECT_TRUE(tap().consumed);
    EXPECT_NE(
        tasm_mediator->DumpDelegate().find(" updatedClick ", before_update_tap),
        std::string::npos);
    EXPECT_EQ(
        tasm_mediator->DumpDelegate().find(" clickBubble ", before_update_tap),
        std::string::npos);

    auto removed = std::make_unique<RadonNode>(proxy, "view", 123);
    removed->SetTasm(&tasm);
    removed->SwapElement(std::move(updated), update);
    EXPECT_FALSE(tap().consumed);
  }
}

TEST_F(RadonNodeTest, PseudoRefreshPreservesCommittedNewStylingValues) {
  auto* manager = page_proxy->element_manager().get();
  int32_t page_id = 11;
  for (bool new_styling : {false, true}) {
    manager->enable_new_styling_pipeline_ = new_styling;
    for (bool batched : {false, true}) {
      SCOPED_TRACE(new_styling);
      SCOPED_TRACE(batched);
      auto node = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
      node->CreateElementIfNeeded();
      auto* element = node->element();
      element->enable_new_animator_ = false;
      auto page = manager->CreateFiberPage("page", page_id++);
      manager->SetFiberPageElement(page);
      page->InsertNode(fml::RefPtr<Element>(element));
      element->SetRawInlineStyles("background-color:#eeeeee;");
      page->FlushActionsAsRoot();

      element->SetRawInlineStyles("background-color:#52c41a;");
      std::unordered_set<RadonNode*> pending_nodes;
      const bool needs_resolve = node->RefreshOrCollectStyleForPseudo(
          batched ? &pending_nodes : nullptr);
      for (auto* pending : pending_nodes) {
        pending->RefreshStyle();
      }

      auto color = element->computed_css_style()->ExtractCanonicalComputedValue(
          kPropertyIDBackgroundColor);
      ASSERT_TRUE(color);
      EXPECT_EQ(*color, starlight::CanonicalComputedValue::Color(
                            new_styling ? 0xffeeeeee : 0xff52c41a));
      if (new_styling) {
        EXPECT_TRUE(needs_resolve);
        EXPECT_TRUE(pending_nodes.empty());
      }

      page->FlushActionsAsRoot();
      color = element->computed_css_style()->ExtractCanonicalComputedValue(
          kPropertyIDBackgroundColor);
      ASSERT_TRUE(color);
      EXPECT_EQ(*color, starlight::CanonicalComputedValue::Color(0xff52c41a));
    }
  }
}

TEST_F(RadonNodeTest, NewStylingPseudoInvalidationDoesNotForceLayout) {
  auto* manager = page_proxy->element_manager().get();
  manager->enable_new_styling_pipeline_ = true;
  auto node = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  node->CreateElementIfNeeded();
  for (bool batched : {false, true}) {
    SCOPED_TRACE(batched);
    manager->need_layout_ = false;
    std::unordered_set<RadonNode*> pending_nodes;
    EXPECT_TRUE(
        node->InvalidatePseudoState(kPseudoStateNone, kPseudoStateActive,
                                    batched ? &pending_nodes : nullptr));
    EXPECT_FALSE(manager->need_layout_);
    EXPECT_TRUE(pending_nodes.empty());
  }
}

TEST_F(RadonNodeTest, CreateFiberElementXText) {
  auto radon_node =
      std::make_unique<RadonNode>(page_proxy.get(), "x-text", 123);
  auto element = radon_node->CreateFiberElement();

  EXPECT_TRUE(element->is_text());
}

TEST_F(RadonNodeTest, CreateFiberElementInlineText) {
  auto radon_node =
      std::make_unique<RadonNode>(page_proxy.get(), "inline-text", 123);
  auto element = radon_node->CreateFiberElement();

  EXPECT_TRUE(element->is_text());
}

TEST_F(RadonNodeTest, CreateFiberElementXInlineText) {
  auto radon_node =
      std::make_unique<RadonNode>(page_proxy.get(), "x-inline-text", 123);
  auto element = radon_node->CreateFiberElement();

  EXPECT_TRUE(element->is_text());
}

TEST_F(RadonNodeTest, CreateFiberElementRawText) {
  auto radon_node =
      std::make_unique<RadonNode>(page_proxy.get(), "raw-text", 123);
  auto element = radon_node->CreateFiberElement();

  EXPECT_TRUE(element->is_raw_text());
}

TEST_F(RadonNodeTest, CreateFiberElementImage) {
  auto radon_node = std::make_unique<RadonNode>(page_proxy.get(), "image", 123);
  auto element = radon_node->CreateFiberElement();

  EXPECT_TRUE(element->is_image());
}

TEST_F(RadonNodeTest, CreateFiberElementScrollView) {
  auto radon_node =
      std::make_unique<RadonNode>(page_proxy.get(), "scroll-view", 123);
  auto element = radon_node->CreateFiberElement();

  EXPECT_TRUE(element->is_scroll_view());
}

TEST_F(RadonNodeTest, CreateFiberElementXScrollView) {
  auto radon_node =
      std::make_unique<RadonNode>(page_proxy.get(), "x-scroll-view", 123);
  auto element = radon_node->CreateFiberElement();

  EXPECT_TRUE(element->is_scroll_view());
}

TEST_F(RadonNodeTest, CreateFiberElementXNestedScrollView) {
  auto radon_node = std::make_unique<RadonNode>(page_proxy.get(),
                                                "x-nested-scroll-view", 123);
  auto element = radon_node->CreateFiberElement();

  EXPECT_TRUE(element->is_scroll_view());
}

TEST_F(RadonNodeTest, CreateFiberElementList) {
  auto radon_node = std::make_unique<RadonNode>(page_proxy.get(), "list", 123);
  auto element = radon_node->CreateFiberElement();

  EXPECT_TRUE(element->is_list());
}

TEST_F(RadonNodeTest, CreateFiberElementComponent) {
  auto radon_node =
      std::make_unique<RadonComponent>(page_proxy.get(), 0, nullptr, nullptr,
                                       nullptr, nullptr, 123, "component");
  radon_node->SetComponent(nullptr);
  auto element = radon_node->CreateFiberElement();

  EXPECT_TRUE(element->is_component());
  EXPECT_FALSE(element->is_wrapper());
}

TEST_F(RadonNodeTest, CreateFiberElementWrapperComponent) {
  auto radon_node =
      std::make_unique<RadonComponent>(page_proxy.get(), 0, nullptr, nullptr,
                                       nullptr, nullptr, 123, "component");
  radon_node->SetRemoveComponentElement("removeComponentElement",
                                        lepus::Value(true));
  radon_node->SetComponent(nullptr);
  auto element = radon_node->CreateFiberElement();

  EXPECT_TRUE(element->is_component());
  EXPECT_TRUE(element->is_wrapper());
}

TEST_F(RadonNodeTest, CreateFiberElementPage) {
  auto radon_node = std::make_unique<RadonPage>(page_proxy.get(), 0, nullptr,
                                                nullptr, nullptr, nullptr);
  radon_node->SetComponent(nullptr);
  auto element = radon_node->CreateFiberElement();

  EXPECT_TRUE(element->is_page());
  EXPECT_TRUE(element->element_container()->IsRootContainer());
}

TEST_F(RadonNodeTest, NotCreateFiberElementPage) {
  auto radon_node = std::make_unique<RadonPage>(page_proxy.get(), 0, nullptr,
                                                nullptr, nullptr, nullptr);
  radon_node->SetComponent(nullptr);
  auto element = radon_node->CreateFiberElement();

  EXPECT_TRUE(element->is_page());
  EXPECT_TRUE(element->element_container()->IsRootContainer());
}

TEST_F(RadonNodeTest, CreateFiberElementPageByTag) {
  auto radon_node = std::make_unique<RadonNode>(page_proxy.get(), "page", 123);
  radon_node->SetComponent(nullptr);
  auto element = radon_node->CreateFiberElement();

  EXPECT_TRUE(element->is_page());
}

TEST_F(RadonNodeTest, TestViewCanBeLayoutOnlyWithoutOptimization) {
  auto radon_node = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node->CreateElementIfNeeded();
  auto* element = radon_node->element();
  element->computed_css_style()->SetOverflowDefaultVisible(true);

  EXPECT_TRUE(element->is_view());
  EXPECT_TRUE(element->CanBeLayoutOnly());
  element->SetStyleInternal(CSSPropertyID::kPropertyIDDirection,
                            tasm::CSSValue::MakePlainString("lynx-rtl"));
  EXPECT_FALSE(element->CanBeLayoutOnly());
}

TEST_F(RadonNodeTest, TestViewCanBeLayoutOnlyWithOptimization) {
  page_proxy->element_manager()->config_->SetEnableExtendedLayoutOpt(true);
  auto radon_node = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node->CreateElementIfNeeded();
  auto* element = radon_node->element();
  element->computed_css_style()->SetOverflowDefaultVisible(true);

  EXPECT_TRUE(element->is_view());
  EXPECT_TRUE(element->CanBeLayoutOnly());
  // With enable_extended_layout_only_opt_, "text-align,direction" shall not
  // make the layout only optimization invalid
  element->SetStyleInternal(CSSPropertyID::kPropertyIDDirection,
                            tasm::CSSValue::MakePlainString("lynx-rtl"));
  element->SetStyleInternal(CSSPropertyID::kPropertyIDTextAlign,
                            tasm::CSSValue::MakePlainString("center"));
  // view can be layout only by default.
  EXPECT_TRUE(element->CanBeLayoutOnly());
  // Other style will make layout only false.
  element->SetStyleInternal(CSSPropertyID::kPropertyIDOpacity,
                            tasm::CSSValue(0.2, tasm::CSSValuePattern::NUMBER));
  EXPECT_FALSE(element->CanBeLayoutOnly());
}

TEST_F(RadonNodeTest,
       TestViewCannotBeLayoutOnlyWithEmptyAttributeOnFirstFlush) {
  auto radon_node = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node->CreateElementIfNeeded();
  auto* element = radon_node->element();
  element->computed_css_style()->SetOverflowDefaultVisible(true);

  EXPECT_TRUE(element->is_view());
  EXPECT_TRUE(element->CanBeLayoutOnly());

  radon_node->SetStaticAttribute("123", lepus::Value());
  radon_node->DispatchFirstTime();

  EXPECT_FALSE(element->CanBeLayoutOnly());
}

TEST_F(RadonNodeTest, TestComponentCanBeLayoutOnly) {
  auto radon_node =
      std::make_unique<RadonComponent>(page_proxy.get(), 0, nullptr, nullptr,
                                       nullptr, nullptr, 123, "component");
  radon_node->SetComponent(nullptr);
  auto element = radon_node->CreateFiberElement();
  element->computed_css_style()->SetOverflowDefaultVisible(true);
  EXPECT_TRUE(element->is_component());
  EXPECT_FALSE(element->is_wrapper());
  // Can not be layout only because enable_component_layout_only_ switch
  EXPECT_FALSE(
      static_cast<ComponentElement*>(element.get())->CanBeLayoutOnly());
}

TEST_F(RadonNodeTest,
       TestComponentCanBeLayoutOnlyWithEnableComponentLayoutOnly) {
  page_proxy->element_manager()->config_->SetEnableComponentLayoutOnly(true);
  auto radon_node =
      std::make_unique<RadonComponent>(page_proxy.get(), 0, nullptr, nullptr,
                                       nullptr, nullptr, 123, "component");
  radon_node->SetComponent(nullptr);
  auto element = radon_node->CreateFiberElement();
  element->computed_css_style()->SetOverflowDefaultVisible(true);
  EXPECT_TRUE(element->is_component());
  EXPECT_FALSE(element->is_wrapper());
  // Can be layout only because enable_component_layout_only_ switch
  EXPECT_TRUE(static_cast<ComponentElement*>(element.get())->CanBeLayoutOnly());
}

TEST_F(RadonNodeTest, SetInlineStyleForFiber) {
  auto radon_node = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node->SetInlineStyle(
      CSSPropertyID::kPropertyIDBackgroundColor, base::String("black"),
      page_proxy->element_manager()->GetCSSParserConfigs());
  EXPECT_FALSE(radon_node->raw_inline_styles().empty());
  EXPECT_TRUE(radon_node->raw_inline_styles().contains(
      CSSPropertyID::kPropertyIDBackgroundColor));
  auto val = radon_node->raw_inline_styles().find(
      CSSPropertyID::kPropertyIDBackgroundColor);
  EXPECT_TRUE(val->second == lepus::Value("black"));
}

TEST_F(RadonNodeTest, FlushInlineStyleForFiber) {
  auto radon_node = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node->CreateElementIfNeeded();
  const auto* fiber_element = radon_node->element();
  radon_node->SetInlineStyle(
      CSSPropertyID::kPropertyIDBackgroundColor, base::String("black"),
      page_proxy->element_manager()->GetCSSParserConfigs());
  EXPECT_FALSE(radon_node->raw_inline_styles().empty());
  EXPECT_TRUE(radon_node->raw_inline_styles().contains(
      CSSPropertyID::kPropertyIDBackgroundColor));
  auto val = radon_node->raw_inline_styles().find(
      CSSPropertyID::kPropertyIDBackgroundColor);
  EXPECT_TRUE(val->second == lepus::Value("black"));
  const auto& fiber_inline_styles = *fiber_element->current_raw_inline_styles_;
  EXPECT_TRUE(fiber_inline_styles.empty());
  radon_node->DispatchFirstTime();
  EXPECT_FALSE(fiber_inline_styles.empty());
  EXPECT_TRUE(
      fiber_inline_styles.contains(CSSPropertyID::kPropertyIDBackgroundColor));
  val = fiber_inline_styles.find(CSSPropertyID::kPropertyIDBackgroundColor);
  EXPECT_TRUE(val->second == lepus::Value("black"));
}

TEST_F(RadonNodeTest, FlushAttributeForFiber) {
  auto radon_node = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node->CreateElementIfNeeded();
  const auto* fiber_element = radon_node->element();
  radon_node->SetStaticAttribute("123", lepus::Value("black"));
  EXPECT_FALSE(radon_node->attributes().empty());
  EXPECT_TRUE(radon_node->attributes().count("123"));
  const auto& fiber_attribute = fiber_element->updated_attr_map_;
  EXPECT_TRUE(fiber_attribute.empty());
  radon_node->DispatchFirstTime();
  EXPECT_FALSE(fiber_attribute.empty());
  EXPECT_TRUE(fiber_attribute.count("123"));
  auto val = fiber_attribute.find("123");
  EXPECT_TRUE(val->second == lepus::Value("black"));
}

TEST_F(RadonNodeTest, DiffAttributeForFiber) {
  auto radon_node1 = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node1->CreateElementIfNeeded();
  auto radon_node2 = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node2->CreateElementIfNeeded();

  radon_node1->SetStaticAttribute("123", lepus::Value("black"));
  const auto* fiber_element = radon_node1->element();
  const auto& fiber_attribute = fiber_element->updated_attr_map_;
  EXPECT_TRUE(fiber_attribute.empty());
  radon_node1->ShouldFlushAttr(radon_node2.get());
  EXPECT_FALSE(fiber_attribute.empty());
  EXPECT_TRUE(fiber_attribute.count("123"));
  auto val = fiber_attribute.find("123");
  EXPECT_TRUE(val->second == lepus::Value("black"));
}

TEST_F(RadonNodeTest, DiffAttributeEmptyForFiber) {
  auto radon_node1 = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node1->CreateElementIfNeeded();
  auto radon_node2 = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node2->CreateElementIfNeeded();

  radon_node1->SetStaticAttribute("123", lepus::Value("black"));
  const auto* fiber_element = radon_node2->element();
  const auto& fiber_attribute = *fiber_element->reset_attr_vec_;
  EXPECT_TRUE(fiber_attribute.empty());
  radon_node2->ShouldFlushAttr(radon_node1.get());
  EXPECT_FALSE(fiber_attribute.empty());
  EXPECT_TRUE(fiber_attribute[0] == "123");
}

TEST_F(RadonNodeTest, DiffClassesForFiber) {
  auto radon_node1 = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node1->CreateElementIfNeeded();
  auto radon_node2 = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node2->CreateElementIfNeeded();
  radon_node1->AddClass("class1");
  radon_node2->AddClass("class1");
  DispatchOption option(page_proxy.get());
  radon_node1->class_dirty_ = radon_node1->classes() != radon_node2->classes();
  EXPECT_FALSE(radon_node1->ShouldFlushStyle(radon_node2.get(), option));
  radon_node1->AddClass("class2");
  radon_node1->class_dirty_ = radon_node1->classes() != radon_node2->classes();
  EXPECT_TRUE(radon_node1->ShouldFlushStyle(radon_node2.get(), option));
}

TEST_F(RadonNodeTest, DiffStylesForFiber) {
  auto radon_node1 = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node1->CreateElementIfNeeded();
  auto radon_node2 = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node2->CreateElementIfNeeded();
  radon_node1->SetInlineStyle(
      CSSPropertyID::kPropertyIDBackgroundColor, base::String("black"),
      page_proxy->element_manager()->GetCSSParserConfigs());
  radon_node2->SetInlineStyle(
      CSSPropertyID::kPropertyIDBackgroundColor, base::String("red"),
      page_proxy->element_manager()->GetCSSParserConfigs());
  DispatchOption option(page_proxy.get());
  const auto* fiber_element = radon_node1->element();
  const auto& fiber_inline_styles = *fiber_element->current_raw_inline_styles_;
  EXPECT_TRUE(fiber_inline_styles.empty());
  EXPECT_TRUE(radon_node1->ShouldFlushStyle(radon_node2.get(), option));

  EXPECT_FALSE(fiber_inline_styles.empty());
  EXPECT_TRUE(
      fiber_inline_styles.contains(CSSPropertyID::kPropertyIDBackgroundColor));
  auto val =
      fiber_inline_styles.find(CSSPropertyID::kPropertyIDBackgroundColor);
  EXPECT_TRUE(val->second == lepus::Value("black"));
}

TEST_F(RadonNodeTest, MarkSubNodeStyleDirtyForFiber) {
  auto parent = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  parent->CreateElementIfNeeded();
  auto child = new RadonNode(page_proxy.get(), "view", 0);
  child->CreateElementIfNeeded();
  auto* child_element = child->element();
  parent->AddChild(std::unique_ptr<RadonBase>(child));

  child_element->dirty_ = 0;
  EXPECT_FALSE(child_element->StyleDirty());

  parent->MarkChildStyleDirtyRecursively(false);
  EXPECT_TRUE(child_element->StyleDirty());
}

TEST_F(RadonNodeTest, MarkSubNodeStyleDirtyForFiberComponent) {
  auto parent = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  parent->CreateElementIfNeeded();
  auto* parent_element = parent->element();

  auto comp = new RadonComponent(page_proxy.get(), 0, nullptr, nullptr, nullptr,
                                 nullptr, 123, "component");
  parent->AddChild(std::unique_ptr<RadonBase>(comp));

  auto child = new RadonNode(page_proxy.get(), "view", 0);
  child->CreateElementIfNeeded();
  auto* child_element = child->element();
  comp->AddChild(std::unique_ptr<RadonBase>(child));

  child_element->dirty_ = 0;
  EXPECT_FALSE(child_element->StyleDirty());

  parent->MarkChildStyleDirtyRecursively(false);
  EXPECT_FALSE(child_element->StyleDirty());
  child_element->dirty_ = 0;
  parent_element->dirty_ = 0;

  parent->MarkChildStyleDirtyRecursively(true);
  EXPECT_TRUE(child_element->StyleDirty());
}

TEST_F(RadonNodeTest, DiffAttr) {
  auto radon_node = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node->CreateElementIfNeeded();
  const auto* fiber_element = radon_node->element();
  radon_node->SetStaticAttribute("123", lepus::Value("black"));
  EXPECT_FALSE(radon_node->attributes().empty());
  EXPECT_TRUE(radon_node->attributes().count("123"));
  const auto& fiber_attribute = fiber_element->updated_attr_map_;
  EXPECT_TRUE(fiber_attribute.empty());
  radon_node->DispatchFirstTime();
  EXPECT_FALSE(fiber_attribute.empty());
  EXPECT_TRUE(fiber_attribute.count("123"));
  auto val = fiber_attribute.find("123");
  EXPECT_TRUE(val->second == lepus::Value("black"));

  auto radon_node2 = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node2->CreateElementIfNeeded();
  const auto* fiber_element2 = radon_node2->element();
  radon_node2->SetStaticAttribute("123", lepus::Value("red"));
  EXPECT_FALSE(radon_node2->attributes().empty());
  EXPECT_TRUE(radon_node2->attributes().count("123"));
  const auto& fiber_attribute2 = fiber_element2->updated_attr_map_;
  EXPECT_TRUE(fiber_attribute2.empty());

  radon_node2->ShouldFlushAttr(radon_node.get());

  EXPECT_FALSE(fiber_attribute2.empty());
  EXPECT_TRUE(fiber_attribute2.count("123"));
  auto val2 = fiber_attribute2.find("123");
  EXPECT_TRUE(val2->second == lepus::Value("red"));
}

TEST_F(RadonNodeTest, DiffEmptyAttr) {
  auto radon_node = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node->CreateElementIfNeeded();
  const auto* fiber_element = radon_node->element();
  radon_node->SetStaticAttribute("123", lepus::Value("black"));
  EXPECT_FALSE(radon_node->attributes().empty());
  EXPECT_TRUE(radon_node->attributes().count("123"));
  const auto& fiber_attribute = fiber_element->updated_attr_map_;
  EXPECT_TRUE(fiber_attribute.empty());
  radon_node->DispatchFirstTime();
  EXPECT_FALSE(fiber_attribute.empty());
  EXPECT_TRUE(fiber_attribute.count("123"));
  auto val = fiber_attribute.find("123");
  EXPECT_TRUE(val->second == lepus::Value("black"));

  auto radon_node2 = std::make_unique<RadonNode>(page_proxy.get(), "view", 123);
  radon_node2->CreateElementIfNeeded();
  const auto* fiber_element2 = radon_node2->element();
  radon_node2->SetStaticAttribute("123", lepus::Value());
  EXPECT_FALSE(radon_node2->attributes().empty());
  EXPECT_TRUE(radon_node2->attributes().count("123"));
  const auto& fiber_attribute2 = fiber_element2->updated_attr_map_;
  EXPECT_TRUE(fiber_attribute2.empty());

  radon_node2->ShouldFlushAttr(radon_node.get());
  EXPECT_TRUE(fiber_attribute2.empty());
}

}  // namespace testing
}  // namespace tasm
}  // namespace lynx
