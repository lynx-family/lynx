// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#define private public
#define protected public

#include "core/renderer/dom/fiber/text_element.h"

#include <unordered_map>
#include <variant>
#include <vector>

#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/css/shared_css_fragment.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/element_utils.h"
#include "core/renderer/dom/fiber/image_element.h"
#include "core/renderer/dom/fiber/raw_text_element.h"
#include "core/renderer/dom/testing/fiber_element_test.h"
#include "core/renderer/dom/testing/fiber_mock_text_layout.h"
#include "core/renderer/tasm/react/testing/mock_painting_context.h"
#include "core/shell/tasm_operation_queue.h"
#include "core/shell/testing/mock_tasm_delegate.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {
namespace testing {

class TextElementTest : public FiberElementTest {};

TEST(TextPropsTest, TextDecorationExtensionPropertiesAreWanted) {
  EXPECT_EQ(IsTextMeasurerWanted(kPropertyIDTextDecorationThickness), 1);
  EXPECT_EQ(IsTextMeasurerWanted(kPropertyIDXTextDecorationWidth), 1);
  EXPECT_EQ(IsTextMeasurerWanted(kPropertyIDXTextDecorationGap), 1);
}

TEST_P(TextElementTest, TestInlineText) {
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);

  auto page = manager->CreateFiberPage("page", 11);

  auto text = manager->CreateFiberText("text");

  auto raw_text = manager->CreateFiberRawText();
  auto content = lepus::Value("text-content");
  raw_text->SetText(content);

  page->InsertNode(text);
  text->InsertNode(raw_text);

  // inline text
  auto inline_text = manager->CreateFiberText("text");

  auto inline_raw_text = manager->CreateFiberRawText();
  auto inline_content = lepus::Value("inline-text-content");
  inline_raw_text->SetText(inline_content);
  inline_text->InsertNode(inline_raw_text);
  text->InsertNode(inline_text);

  page->FlushActionsAsRoot();

  auto& attributes = raw_text->data_model_->attributes();
  EXPECT_TRUE(attributes.at(RawTextElement::kTextAttr) ==
              lepus::Value("text-content"));

  auto& inline_attributes = inline_raw_text->data_model_->attributes();
  EXPECT_TRUE(inline_attributes.at(RawTextElement::kTextAttr) ==
              lepus::Value("inline-text-content"));

  // check element tree
  EXPECT_TRUE(text->GetTag() == "text");
  EXPECT_FALSE(text->is_inline_element());

  EXPECT_TRUE(inline_text->is_inline_element());
  EXPECT_TRUE(inline_text->GetTag() == "inline-text");
}

TEST_P(TextElementTest, TestXInlineText) {
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);

  auto page = manager->CreateFiberPage("page", 11);

  auto text = manager->CreateFiberText("x-text");

  auto raw_text = manager->CreateFiberRawText();
  auto content = lepus::Value("text-content");
  raw_text->SetText(content);

  page->InsertNode(text);
  text->InsertNode(raw_text);

  // inline text
  auto inline_text = manager->CreateFiberText("x-text");

  auto inline_raw_text = manager->CreateFiberRawText();
  auto inline_content = lepus::Value("inline-text-content");
  inline_raw_text->SetText(inline_content);
  inline_text->InsertNode(inline_raw_text);
  text->InsertNode(inline_text);

  page->FlushActionsAsRoot();

  auto& attributes = raw_text->data_model_->attributes();
  EXPECT_TRUE(attributes.at(RawTextElement::kTextAttr) ==
              lepus::Value("text-content"));

  auto& inline_attributes = inline_raw_text->data_model_->attributes();
  EXPECT_TRUE(inline_attributes.at(RawTextElement::kTextAttr) ==
              lepus::Value("inline-text-content"));

  // check element tree
  EXPECT_EQ(text->GetTag(), "x-text");
  EXPECT_FALSE(text->is_inline_element());

  EXPECT_TRUE(inline_text->is_inline_element());
  EXPECT_EQ(inline_text->GetTag(), "x-inline-text");
}

TEST_P(TextElementTest, TestInlineTextAndImage) {
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);

  auto page = manager->CreateFiberPage("page", 11);

  auto text = manager->CreateFiberText("text");

  auto raw_text = manager->CreateFiberRawText();
  auto content = lepus::Value("text-content");
  raw_text->SetText(content);

  page->InsertNode(text);
  text->InsertNode(raw_text);

  // inline text
  auto inline_text = manager->CreateFiberText("text");

  auto inline_raw_text = manager->CreateFiberRawText();
  auto inline_content = lepus::Value("inline-text-content");
  inline_raw_text->SetText(inline_content);
  inline_text->InsertNode(inline_raw_text);
  text->InsertNode(inline_text);

  // inline image
  auto inline_image = manager->CreateFiberImage("image");

  auto image_src = lepus::Value("inline-image-src://");
  inline_image->SetAttribute("src", image_src);
  text->InsertNode(inline_image);

  page->FlushActionsAsRoot();

  auto& attributes = raw_text->data_model_->attributes();
  EXPECT_TRUE(attributes.at(RawTextElement::kTextAttr) ==
              lepus::Value("text-content"));

  auto& inline_attributes = inline_raw_text->data_model_->attributes();
  EXPECT_TRUE(inline_attributes.at(RawTextElement::kTextAttr) ==
              lepus::Value("inline-text-content"));

  auto& inline_image_attributes = inline_image->data_model_->attributes();
  EXPECT_TRUE(inline_image_attributes.at("src") ==
              lepus::Value("inline-image-src://"));

  // check element tree
  EXPECT_TRUE(text->GetTag() == "text");
  EXPECT_FALSE(text->is_inline_element());

  EXPECT_TRUE(inline_text->is_inline_element());
  EXPECT_TRUE(inline_text->GetTag() == "inline-text");
  EXPECT_TRUE(inline_text->parent() == text.get());

  EXPECT_TRUE(inline_image->is_inline_element());
  EXPECT_TRUE(inline_image->GetTag() == "inline-image");
  EXPECT_TRUE(inline_image->parent() == text.get());
}

TEST_P(TextElementTest, TestSetTextOverflow) {
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);

  auto page = manager->CreateFiberPage("page", 11);

  auto text = manager->CreateFiberText("text");

  auto raw_text = manager->CreateFiberRawText();
  auto content = lepus::Value("text-content");
  raw_text->SetText(content);

  page->InsertNode(text);
  text->InsertNode(raw_text);

  text->SetAttribute("text-overflow", lepus::Value("ellipsis"));

  page->FlushActionsAsRoot();
  auto painting_context = static_cast<FiberMockPaintingContext*>(
      manager->painting_context()->impl());
  painting_context->Flush();

  auto* mock_text_painting_node_ =
      static_cast<FiberMockPaintingContext*>(
          manager->painting_context()->platform_impl_.get())
          ->node_map_.at(text->impl_id())
          .get();

  EXPECT_TRUE(mock_text_painting_node_->props_.size() == 1);
  std::string key("text-overflow");
  EXPECT_TRUE(
      mock_text_painting_node_->props_.at(key) ==
      lepus::Value(static_cast<int>(starlight::TextOverflowType::kEllipsis)));

  text->SetAttribute("text-overflow", lepus::Value("clip"));
  text->SetAttribute("layout-only", lepus::Value("false"));

  text->FlushActionsAsRoot();
  painting_context->Flush();

  EXPECT_TRUE(mock_text_painting_node_->props_.size() == 2);
  EXPECT_TRUE(
      mock_text_painting_node_->props_.at(key) ==
      lepus::Value(static_cast<int>(starlight::TextOverflowType::kClip)));
}

TEST_P(TextElementTest, AttributeStyleCacheMirrorsCommittedStyleCache) {
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);

  auto text = manager->CreateFiberText("text");
  text->SetAttributeInternal("text-overflow", lepus::Value("ellipsis"));

  const auto* cached_styles = text->PeekCachedStylesFromAttributes();
  ASSERT_NE(cached_styles, nullptr);
  auto cached_it = cached_styles->find(CSSPropertyID::kPropertyIDTextOverflow);
  ASSERT_TRUE(cached_it != cached_styles->end());
  EXPECT_EQ(cached_it->second,
            CSSValue(starlight::TextOverflowType::kEllipsis));

  const auto* committed_styles = text->PeekCommittedStylesFromAttributes();
  ASSERT_NE(committed_styles, nullptr);
  auto committed_it =
      committed_styles->find(CSSPropertyID::kPropertyIDTextOverflow);
  ASSERT_TRUE(committed_it != committed_styles->end());
  EXPECT_EQ(committed_it->second,
            CSSValue(starlight::TextOverflowType::kEllipsis));

  text->ResetAttribute("text-overflow");
  EXPECT_EQ(text->PeekCachedStylesFromAttributes(), nullptr);
  EXPECT_EQ(text->PeekCommittedStylesFromAttributes(), nullptr);
}

TEST_P(TextElementTest, TestConvertContent) {
  EXPECT_EQ(ConvertTextContent(lepus::Value("test")), base::String("test"));
  EXPECT_EQ(ConvertTextContent(lepus::Value((int32_t)1)), base::String("1"));
  EXPECT_EQ(ConvertTextContent(lepus::Value(uint32_t{4294967295U})),
            base::String("4294967295"));
  EXPECT_EQ(ConvertTextContent(lepus::Value((int64_t)11231212121212)),
            base::String("11231212121212"));
  EXPECT_EQ(ConvertTextContent(lepus::Value(uint64_t{18446744073709551615ULL})),
            base::String("18446744073709551615"));
  EXPECT_EQ(ConvertTextContent(lepus::Value(1.00)), base::String("1"));
  EXPECT_EQ(ConvertTextContent(lepus::Value(1.10)), base::String("1.1"));
  EXPECT_EQ(ConvertTextContent(lepus::Value(1.1)), base::String("1.1"));
  EXPECT_EQ(ConvertTextContent(lepus::Value()), base::String("null"));
}

TEST_P(TextElementTest, TestResolveStyleValue) {
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);
  manager->page_options_.embedded_mode_ = static_cast<EmbeddedMode>(
      static_cast<int32_t>(manager->page_options_.embedded_mode_) |
      static_cast<int32_t>(EmbeddedMode::LAYOUT_IN_ELEMENT));

  auto page = manager->CreateFiberPage("page", 11);

  auto text = manager->CreateFiberText("text");

  auto raw_text = manager->CreateFiberRawText();
  auto content = lepus::Value("text-content");
  raw_text->SetText(content);

  page->InsertNode(text);
  text->InsertNode(raw_text);

  text->SetAttribute("text-maxline", lepus::Value(1));
  text->SetRawInlineStyles(base::String("color:red;"));

  page->FlushActionsAsRoot();
  auto painting_context = static_cast<FiberMockPaintingContext*>(
      manager->painting_context()->impl());
  painting_context->Flush();
  auto* mock_text_painting_node_ =
      painting_context->node_map_.at(text->impl_id()).get();

  EXPECT_EQ(mock_text_painting_node_->props_.size(), 1);
  std::string key("text-overflow");
  EXPECT_EQ(text->text_props_->text_max_line, 1);
  EXPECT_TRUE(text->property_bits_.Has(kPropertyIDColor));
  EXPECT_EQ(text->computed_css_style()->GetTextAttributes()->color, 4294901760);

  text->SetAttribute("text-maxline", lepus::Value(2));
  text->SetAttribute("layout-only", lepus::Value("false"));
  text->RemoveAllInlineStyles();
  text->SetRawInlineStyles(base::String(""));

  text->FlushActionsAsRoot();

  EXPECT_EQ(text->text_props_->text_max_line, 2);
  EXPECT_TRUE(text->property_bits_.Has(kPropertyIDColor));
  EXPECT_EQ(text->computed_css_style()->GetTextAttributes()->color, 4278190080);
}

TEST_P(TextElementTest, EmbeddedTextEffectsReachParagraphAndInlineStyles) {
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);
  manager->page_options_.SetEmbeddedMode(static_cast<EmbeddedMode>(5));
  auto page = manager->CreateFiberPage("page", 11);
  auto text = manager->CreateFiberText("text");
  auto child = manager->CreateFiberText("text");
  auto raw = manager->CreateFiberRawText();
  raw->SetText(lepus::Value("text"));
  page->InsertNode(text);
  text->InsertNode(child);
  child->InsertNode(raw);

  text->SetRawInlineStyles(base::String("text-stroke:2px red;"));
  child->SetRawInlineStyles(base::String("text-shadow:1px 2px 3px blue;"));
  page->FlushActionsAsRoot();

  ASSERT_TRUE(text->property_bits_.Has(kPropertyIDTextStrokeWidth));
  ASSERT_TRUE(text->property_bits_.Has(kPropertyIDTextStrokeColor));
  ASSERT_TRUE(child->property_bits_.Has(kPropertyIDTextShadow));
  const auto& attrs = text->computed_css_style()->GetTextAttributes();
  ASSERT_TRUE(attrs);
  EXPECT_GT(attrs->text_stroke_width, 0.f);
  EXPECT_EQ(attrs->TextStrokeColor(), 0xffff0000u);
  const auto& child_attrs = child->computed_css_style()->GetTextAttributes();
  ASSERT_TRUE(child_attrs);
  const auto shadow = child_attrs->FirstTextShadow();
  EXPECT_EQ(shadow.color, 0xff0000ffu);
  EXPECT_GT(shadow.blur, 0.f);
}

TEST_P(TextElementTest, EmbeddedTextEffectsUpdateWithNewStyling) {
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);
  manager->enable_new_styling_pipeline_ = true;
  manager->page_options_.SetEmbeddedMode(static_cast<EmbeddedMode>(29));
  auto page = manager->CreateFiberPage("page", 11);
  auto text = manager->CreateFiberText("text");
  auto raw = manager->CreateFiberRawText();
  raw->SetText(lepus::Value("text"));
  page->InsertNode(text);
  text->InsertNode(raw);

  text->SetRawInlineStyles(base::String(
      "text-stroke-width:2px;text-stroke-color:red;text-shadow:2px 1px blue;"));
  page->FlushActionsAsRoot();
  ASSERT_TRUE(text->property_bits_.Has(kPropertyIDTextStrokeWidth));
  ASSERT_TRUE(text->property_bits_.Has(kPropertyIDTextStrokeColor));
  ASSERT_TRUE(text->property_bits_.Has(kPropertyIDTextShadow));
  const auto& initial = text->computed_css_style()->GetTextAttributes();
  ASSERT_TRUE(initial);
  EXPECT_EQ(initial->TextStrokeColor(), 0xffff0000u);
  EXPECT_EQ(initial->FirstTextShadow().color, 0xff0000ffu);

  text->RemoveAllInlineStyles();
  text->SetRawInlineStyles(base::String("text-stroke:2px blue;"));
  page->FlushActionsAsRoot();
  const auto& updated = text->computed_css_style()->GetTextAttributes();
  ASSERT_TRUE(updated);
  EXPECT_GT(updated->text_stroke_width, 0.f);
  EXPECT_EQ(updated->TextStrokeColor(), 0xff0000ffu);
  EXPECT_EQ(updated->FirstTextShadow().color, 0u);

  text->RemoveAllInlineStyles();
  text->SetRawInlineStyles(base::String(""));
  page->FlushActionsAsRoot();
  const auto& cleared = text->computed_css_style()->GetTextAttributes();
  EXPECT_TRUE(!cleared || cleared->text_stroke_width == 0);
}

TEST_P(TextElementTest, WordBreakReachesTextMeasurerUnderLayoutInElement) {
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);
  manager->page_options_.embedded_mode_ = static_cast<EmbeddedMode>(
      static_cast<int32_t>(manager->page_options_.embedded_mode_) |
      static_cast<int32_t>(EmbeddedMode::LAYOUT_IN_ELEMENT));

  // word-break must be recognized as a text-measurer-wanted property. Otherwise
  // it is never recorded into property_bits_ under LayoutInElement, and the
  // platform text layout (e.g. TextLayoutDarwin::ApplyTextStyle) iterates
  // property_bits_ and therefore never consumes word-break. That is exactly why
  // word-break:break-all had no effect on iOS text when LayoutInElement was on.
  EXPECT_EQ(IsTextMeasurerWanted(kPropertyIDWordBreak), 1);

  auto page = manager->CreateFiberPage("page", 11);

  auto text = manager->CreateFiberText("text");

  auto raw_text = manager->CreateFiberRawText();
  raw_text->SetText(lepus::Value("text-content"));

  page->InsertNode(text);
  text->InsertNode(raw_text);

  text->SetRawInlineStyles(base::String("word-break:break-all;"));

  page->FlushActionsAsRoot();

  // Under LayoutInElement, word-break must be flagged in property_bits_ so the
  // platform text layout iterates over it, and the resolved value must be
  // break-all.
  EXPECT_TRUE(text->property_bits_.Has(kPropertyIDWordBreak));
  ASSERT_TRUE(text->computed_css_style()->GetTextAttributes().has_value());
  EXPECT_EQ(text->computed_css_style()->GetTextAttributes()->word_break,
            starlight::WordBreakType::kBreakAll);
}

TEST_P(TextElementTest, ResetTextMaxlineClearsLayoutInElementProp) {
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);
  manager->page_options_.embedded_mode_ = static_cast<EmbeddedMode>(
      static_cast<int32_t>(manager->page_options_.embedded_mode_) |
      static_cast<int32_t>(EmbeddedMode::LAYOUT_IN_ELEMENT));

  auto page = manager->CreateFiberPage("page", 11);

  auto text = manager->CreateFiberText("text");

  auto raw_text = manager->CreateFiberRawText();
  raw_text->SetText(lepus::Value("text-content"));

  page->InsertNode(text);
  text->InsertNode(raw_text);

  text->SetAttribute("text-maxline", lepus::Value(1));

  page->FlushActionsAsRoot();
  ASSERT_NE(text->text_props_, nullptr);
  ASSERT_TRUE(text->text_props_->text_max_line.has_value());
  EXPECT_EQ(*text->text_props_->text_max_line, 1);

  text->ResetAttribute("text-maxline");
  text->FlushActionsAsRoot();

  ASSERT_NE(text->text_props_, nullptr);
  EXPECT_FALSE(text->text_props_->text_max_line.has_value());
}

TEST_P(TextElementTest, SameTextAttributesDoNotInvalidateLayoutInElement) {
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);
  manager->page_options_.embedded_mode_ = EmbeddedMode::LAYOUT_IN_ELEMENT;
  auto page = manager->CreateFiberPage("page", 11);
  auto layout_text = manager->CreateFiberText("text");
  layout_text->SetAttribute("text", lepus::Value("text-content"));
  layout_text->SetAttribute("text-maxline", lepus::Value(1));
  page->InsertNode(layout_text);
  page->FlushActionsAsRoot();

  ASSERT_TRUE(layout_text->content_.IsEqual("text-content"));
  ASSERT_NE(layout_text->text_props_, nullptr);
  ASSERT_EQ(layout_text->text_props_->text_max_line, 1);
  layout_text->EnsureSLNode();
  layout_text->slnode()->is_dirty_ = false;

  layout_text->SetAttribute("text", lepus::Value("text-content"));
  layout_text->SetAttribute("text-maxline", lepus::Value(1));

  EXPECT_NE(layout_text->dirty() & Element::kDirtyAttr, 0);
  EXPECT_EQ(layout_text->updated_attr_map_.size(), 2u);

  page->FlushActionsAsRoot();

  EXPECT_FALSE(layout_text->slnode()->IsDirty());
  EXPECT_TRUE(layout_text->updated_attr_map_.empty());

  layout_text->SetAttribute("text-maxline", lepus::Value(2));
  page->FlushActionsAsRoot();

  EXPECT_TRUE(layout_text->slnode()->IsDirty());
  EXPECT_EQ(layout_text->text_props_->text_max_line, 2);
}

TEST_P(TextElementTest, TestMeasureCase0) {
  if (enable_parallel_element_flush_strategy > 0) {
    GTEST_SKIP();
  }
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);
  manager->page_options_.embedded_mode_ = static_cast<EmbeddedMode>(
      static_cast<int32_t>(manager->page_options_.embedded_mode_) |
      static_cast<int32_t>(EmbeddedMode::LAYOUT_IN_ELEMENT));
  manager->OnUpdateViewport(720, 1, 1080, 1, true);

  tasm->layout_scheduler_ = std::make_unique<LayoutScheduler>(manager);

  auto page = manager->CreateFiberPage("page", 11);

  auto text = manager->CreateFiberText("text");

  text->SetRawInlineStyles(base::String("color:red;"));
  text->SetAttribute("text-maxline", lepus::Value(1));

  auto raw_text = manager->CreateFiberRawText();
  auto content = lepus::Value("text-content");
  raw_text->SetText(content);

  page->InsertNode(text);
  text->InsertNode(raw_text);

  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page.get());

  auto painting_context = static_cast<FiberMockPaintingContext*>(
      manager->painting_context()->impl());
  painting_context->Flush();

  auto* mock_text_painting_node_ =
      painting_context->node_map_.at(text->impl_id()).get();

  EXPECT_EQ(mock_text_painting_node_->props_.size(), 1);
  EXPECT_EQ(text->text_props_->text_max_line, 1);
  EXPECT_TRUE(text->property_bits_.Has(kPropertyIDColor));
  EXPECT_EQ(text->computed_css_style()->GetTextAttributes()->color, 4294901760);

  auto* mock_text_layout =
      static_cast<TextLayoutMock*>((painting_context->text_layout_impl_).get());

  auto& mock_text_prop_array =
      mock_text_layout->text_layout_results_.at(text->impl_id()).get()->props_;

  // check prop array
  // color
  EXPECT_TRUE(std::get<int>(mock_text_prop_array[0]) == kTextPropColor);
  EXPECT_TRUE(std::get<int>(mock_text_prop_array[1]) == -65536);

  // text max-line
  EXPECT_TRUE(std::get<int>(mock_text_prop_array[2]) == kTextPropTextMaxLine);
  EXPECT_TRUE(std::get<int>(mock_text_prop_array[3]) == 1);

  // text string
  EXPECT_TRUE(std::get<int>(mock_text_prop_array[4]) == kPropTextString);
  EXPECT_TRUE(std::get<std::string>(mock_text_prop_array[5]) == "text-content");

  // inline-text
  auto inline_text = manager->CreateFiberText("text");
  //'测试' is 'testing', used for test the word's lenght in Chinese
  inline_text->SetAttribute("text", lepus::Value("-inline-测试"));
  inline_text->SetRawInlineStyles(base::String("color:blue;"));
  text->InsertNode(inline_text);

  manager->OnPatchFinish(options, page.get());
  painting_context->Flush();

  int para_content_utf16_length = raw_text->content_utf16_length();
  int inline_content_utf16_length = inline_text->content_utf16_length();

  EXPECT_TRUE(para_content_utf16_length == 12);
  EXPECT_TRUE(inline_content_utf16_length == 10);

  auto& inline_mock_text_prop_array =
      mock_text_layout->text_layout_results_.at(text->impl_id()).get()->props_;
  (void)inline_mock_text_prop_array;

  // kPropInlineStart
  EXPECT_TRUE(std::get<int>(inline_mock_text_prop_array[0]) ==
              kPropInlineStart);
  EXPECT_TRUE(std::get<int>(inline_mock_text_prop_array[1]) ==
              para_content_utf16_length);

  // kTextPropColor
  EXPECT_TRUE(std::get<int>(inline_mock_text_prop_array[2]) == kTextPropColor);
  EXPECT_TRUE(std::get<int>(inline_mock_text_prop_array[3]) ==
              -16776961);  // blue

  // kPropInlineEnd
  EXPECT_TRUE(std::get<int>(inline_mock_text_prop_array[4]) == kPropInlineEnd);
  EXPECT_TRUE(std::get<int>(inline_mock_text_prop_array[5]) ==
              para_content_utf16_length + inline_content_utf16_length);

  //--- para
  // color
  EXPECT_TRUE(std::get<int>(inline_mock_text_prop_array[6]) == kTextPropColor);
  EXPECT_TRUE(std::get<int>(inline_mock_text_prop_array[7]) == -65536);

  // text max-line
  EXPECT_TRUE(std::get<int>(inline_mock_text_prop_array[8]) ==
              kTextPropTextMaxLine);
  EXPECT_TRUE(std::get<int>(inline_mock_text_prop_array[9]) == 1);

  // string
  EXPECT_TRUE(std::get<int>(inline_mock_text_prop_array[10]) ==
              kPropTextString);

  //'测试' is 'testing', used for test the word's lenght in Chinese
  EXPECT_TRUE(std::get<std::string>(inline_mock_text_prop_array[11]) ==
              "text-content-inline-测试");
}

TEST_P(TextElementTest, LayoutInElementFontScale) {
  if (enable_parallel_element_flush_strategy > 0) {
    GTEST_SKIP();
  }
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);
  manager->page_options_.embedded_mode_ = static_cast<EmbeddedMode>(
      static_cast<int32_t>(manager->page_options_.embedded_mode_) |
      static_cast<int32_t>(EmbeddedMode::LAYOUT_IN_ELEMENT));
  manager->OnUpdateViewport(720, 1, 1080, 1, true);

  tasm->layout_scheduler_ = std::make_unique<LayoutScheduler>(manager);

  float mFontScale = 3.0f;
  // set font-scale:3
  manager->UpdateFontScale(mFontScale);

  auto page = manager->CreateFiberPage("page", 11);

  auto text = manager->CreateFiberText("text");

  auto raw_text = manager->CreateFiberRawText();
  auto content = lepus::Value("text-content");
  raw_text->SetText(content);

  page->InsertNode(text);
  text->InsertNode(raw_text);

  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page.get());

  auto painting_context = static_cast<FiberMockPaintingContext*>(
      manager->painting_context()->impl());
  painting_context->Flush();

  auto* mock_text_layout =
      static_cast<TextLayoutMock*>((painting_context->text_layout_impl_).get());

  auto& mock_text_prop_array =
      mock_text_layout->text_layout_results_.at(text->impl_id()).get()->props_;

  // check prop array
  // color
  EXPECT_TRUE(std::get<int>(mock_text_prop_array[0]) == kTextPropFontSize);
  EXPECT_TRUE(std::get<double>(mock_text_prop_array[1]) ==
              manager->GetLynxEnvConfig().DefaultFontSize() * mFontScale);

  // text string
  EXPECT_TRUE(std::get<int>(mock_text_prop_array[2]) == kPropTextString);
  EXPECT_TRUE(std::get<std::string>(mock_text_prop_array[3]) == "text-content");
}

INSTANTIATE_TEST_SUITE_P(TextElementTestModule, TextElementTest,
                         ::testing::ValuesIn(fiber_element_generation_params));

TEST_P(TextElementTest, TextGradient) {
  if (enable_parallel_element_flush_strategy > 0) {
    GTEST_SKIP();
  }
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);
  manager->page_options_.embedded_mode_ = static_cast<EmbeddedMode>(
      static_cast<int32_t>(manager->page_options_.embedded_mode_) |
      static_cast<int32_t>(EmbeddedMode::LAYOUT_IN_ELEMENT));
  manager->OnUpdateViewport(720, 1, 1080, 1, true);

  tasm->layout_scheduler_ = std::make_unique<LayoutScheduler>(manager);

  auto page = manager->CreateFiberPage("page", 11);

  auto text = manager->CreateFiberText("text");

  text->SetRawInlineStyles(
      base::String("color:linear-gradient(90deg, red, blue);"));

  auto raw_text = manager->CreateFiberRawText();
  auto content = lepus::Value("text-content");
  raw_text->SetText(content);

  page->InsertNode(text);
  text->InsertNode(raw_text);

  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page.get());

  auto painting_context = static_cast<FiberMockPaintingContext*>(
      manager->painting_context()->impl());
  painting_context->Flush();

  auto* mock_text_layout =
      static_cast<TextLayoutMock*>((painting_context->text_layout_impl_).get());

  auto& mock_text_prop_array =
      mock_text_layout->text_layout_results_.at(text->impl_id()).get()->props_;

  // check prop array
  // linear-gradient
  EXPECT_TRUE(std::get<int>(mock_text_prop_array[0]) ==
              kPropColorLinearGradient);
  // angle
  EXPECT_EQ(std::get<double>(mock_text_prop_array[1]), 90.0);

  // color_count
  EXPECT_EQ(std::get<int>(mock_text_prop_array[2]), 2);
  // Colors
  // color red
  EXPECT_EQ(std::get<int>(mock_text_prop_array[3]), -65536);
  // color blue
  EXPECT_EQ(std::get<int>(mock_text_prop_array[4]), -16776961);

  // position_count
  EXPECT_EQ(std::get<int>(mock_text_prop_array[5]), 0);

  // radial-gradient
  text->SetRawInlineStyles(
      base::String("color:radial-gradient(circle, red, blue);"));
  manager->OnPatchFinish(options, page.get());
  painting_context->Flush();

  auto& mock_text_prop_array_radial =
      mock_text_layout->text_layout_results_.at(text->impl_id()).get()->props_;

  EXPECT_TRUE(std::get<int>(mock_text_prop_array_radial[0]) ==
              kPropColorRadialGradient);
  // check shape array

  // shape
  EXPECT_EQ(std::get<int>(mock_text_prop_array_radial[1]), 1);
  // shape_size
  int shape_size = std::get<int>(mock_text_prop_array_radial[2]);
  EXPECT_EQ(shape_size, 0);
  // pos_x_pattern
  EXPECT_EQ(std::get<int>(mock_text_prop_array_radial[3]),
            static_cast<int>(CSSValuePattern::PERCENT));
  // pos_x_value
  EXPECT_EQ(std::get<double>(mock_text_prop_array_radial[4]), 50.0f);
  // pos_y_pattern
  EXPECT_EQ(std::get<int>(mock_text_prop_array_radial[5]),
            static_cast<int>(CSSValuePattern::PERCENT));
  // pos_y_value
  EXPECT_EQ(std::get<double>(mock_text_prop_array_radial[6]), 50.0f);
  // color_count
  EXPECT_EQ(std::get<int>(mock_text_prop_array_radial[7]), 2);
  // colors
  EXPECT_EQ(std::get<int>(mock_text_prop_array_radial[8]), -65536);
  EXPECT_EQ(std::get<int>(mock_text_prop_array_radial[9]), -16776961);
  // positions
  EXPECT_EQ(std::get<int>(mock_text_prop_array_radial[10]), 0);
}

TEST_P(TextElementTest, LayoutInElementWrapperTestCase0) {
  if (enable_parallel_element_flush_strategy > 0) {
    GTEST_SKIP();
  }
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);
  manager->page_options_.embedded_mode_ = static_cast<EmbeddedMode>(
      static_cast<int32_t>(manager->page_options_.embedded_mode_) |
      static_cast<int32_t>(EmbeddedMode::LAYOUT_IN_ELEMENT));
  manager->OnUpdateViewport(720, 1, 1080, 1, true);

  tasm->layout_scheduler_ = std::make_unique<LayoutScheduler>(manager);

  auto page = manager->CreateFiberPage("page", 11);
  auto text = manager->CreateFiberText("text");
  text->SetRawInlineStyles(base::String("color:red"));

  page->InsertNode(text);

  auto wrapper = manager->CreateFiberWrapperElement();
  auto inline_text = manager->CreateFiberText("text");
  inline_text->SetRawInlineStyles(base::String("font-weight:500"));

  wrapper->InsertNode(inline_text);
  text->InsertNode(wrapper);

  auto raw_text = manager->CreateFiberRawText();
  auto content = lepus::Value("text-content");
  raw_text->SetText(content);
  inline_text->InsertNode(raw_text);

  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page.get());

  auto painting_context = static_cast<FiberMockPaintingContext*>(
      manager->painting_context()->impl());
  painting_context->Flush();

  auto* mock_text_layout =
      static_cast<TextLayoutMock*>((painting_context->text_layout_impl_).get());

  auto& mock_text_prop_array =
      mock_text_layout->text_layout_results_.at(text->impl_id()).get()->props_;

  // check prop array
  // key0: {kPropInlineStart : 0}
  EXPECT_TRUE(std::get<int>(mock_text_prop_array[0]) == kPropInlineStart);
  EXPECT_EQ(std::get<int>(mock_text_prop_array[1]), 0);

  // key1: {kTextPropFontWeight : FontWeightType::k500}
  EXPECT_EQ(std::get<int>(mock_text_prop_array[2]), kTextPropFontWeight);
  EXPECT_EQ(std::get<int>(mock_text_prop_array[3]),
            static_cast<int>(starlight::FontWeightType::k500));

  // key2: {kPropInlineEnd : raw_text->content_utf16_length_}
  EXPECT_EQ(std::get<int>(mock_text_prop_array[4]), 1);
  EXPECT_EQ(std::get<int>(mock_text_prop_array[5]),
            raw_text->content_utf16_length_);

  // key3: {kTextPropColor:-65536}
  EXPECT_EQ(std::get<int>(mock_text_prop_array[6]), kTextPropColor);
  EXPECT_EQ(std::get<int>(mock_text_prop_array[7]), -65536);

  // key4: {kPropTextString: "text-content"}
  EXPECT_EQ(std::get<int>(mock_text_prop_array[8]), kPropTextString);
  EXPECT_EQ(std::get<std::string>(mock_text_prop_array[9]), "text-content");
}

TEST_P(TextElementTest, NewStylingLayoutInElementTextStylesReachTextMeasurer) {
  if (enable_parallel_element_flush_strategy > 0) {
    GTEST_SKIP();
  }
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);
  manager->enable_new_styling_pipeline_ = true;
  manager->page_options_.embedded_mode_ = static_cast<EmbeddedMode>(
      static_cast<int32_t>(manager->page_options_.embedded_mode_) |
      static_cast<int32_t>(EmbeddedMode::LAYOUT_IN_ELEMENT));
  manager->OnUpdateViewport(720, 1, 1080, 1, true);

  tasm->layout_scheduler_ = std::make_unique<LayoutScheduler>(manager);

  auto page = manager->CreateFiberPage("page", 11);
  auto text = manager->CreateFiberText("text");
  auto inline_text = manager->CreateFiberText("text");
  inline_text->SetRawInlineStyles(
      base::String("font-size:26px;font-weight:500"));

  auto raw_text = manager->CreateFiberRawText();
  auto content = lepus::Value("text-content");
  raw_text->SetText(content);

  page->InsertNode(text);
  text->InsertNode(inline_text);
  inline_text->InsertNode(raw_text);

  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page.get());

  auto painting_context = static_cast<FiberMockPaintingContext*>(
      manager->painting_context()->impl());
  painting_context->Flush();

  ASSERT_TRUE(inline_text->property_bits_.Has(kPropertyIDFontSize));
  ASSERT_TRUE(inline_text->property_bits_.Has(kPropertyIDFontWeight));

  auto* mock_text_layout =
      static_cast<TextLayoutMock*>((painting_context->text_layout_impl_).get());
  auto& mock_text_prop_array =
      mock_text_layout->text_layout_results_.at(text->impl_id()).get()->props_;
  ASSERT_EQ(mock_text_prop_array.size(), 10u);

  EXPECT_EQ(std::get<int>(mock_text_prop_array[0]), kPropInlineStart);
  EXPECT_EQ(std::get<int>(mock_text_prop_array[1]), 0);

  EXPECT_EQ(std::get<int>(mock_text_prop_array[2]), kTextPropFontSize);
  EXPECT_EQ(std::get<double>(mock_text_prop_array[3]), 26.0);

  EXPECT_EQ(std::get<int>(mock_text_prop_array[4]), kTextPropFontWeight);
  EXPECT_EQ(std::get<int>(mock_text_prop_array[5]),
            static_cast<int>(starlight::FontWeightType::k500));

  EXPECT_EQ(std::get<int>(mock_text_prop_array[6]), kPropInlineEnd);
  EXPECT_EQ(std::get<int>(mock_text_prop_array[7]),
            raw_text->content_utf16_length_);

  EXPECT_EQ(std::get<int>(mock_text_prop_array[8]), kPropTextString);
  EXPECT_EQ(std::get<std::string>(mock_text_prop_array[9]), "text-content");
}

TEST_P(TextElementTest, LayoutInElementWrapperTestCase1) {
  if (enable_parallel_element_flush_strategy > 0) {
    GTEST_SKIP();
  }
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);
  manager->page_options_.embedded_mode_ = static_cast<EmbeddedMode>(
      static_cast<int32_t>(manager->page_options_.embedded_mode_) |
      static_cast<int32_t>(EmbeddedMode::LAYOUT_IN_ELEMENT));
  manager->OnUpdateViewport(720, 1, 1080, 1, true);

  tasm->layout_scheduler_ = std::make_unique<LayoutScheduler>(manager);

  auto page = manager->CreateFiberPage("page", 11);
  auto text = manager->CreateFiberText("text");

  auto wrapper = manager->CreateFiberWrapperElement();
  auto ref_inline_text = manager->CreateFiberText("text");  // empty

  auto inline_text = manager->CreateFiberText("text");
  inline_text->SetRawInlineStyles(base::String("color:red"));
  auto raw_text = manager->CreateFiberRawText();
  auto content = lepus::Value("text-content");
  raw_text->SetText(content);
  inline_text->InsertNode(raw_text);

  page->InsertNode(text);
  text->InsertNode(wrapper);
  text->InsertNode(ref_inline_text);

  wrapper->InsertNode(inline_text);

  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page.get());

  auto painting_context = static_cast<FiberMockPaintingContext*>(
      manager->painting_context()->impl());
  painting_context->Flush();

  auto* mock_text_layout =
      static_cast<TextLayoutMock*>((painting_context->text_layout_impl_).get());

  auto& mock_text_prop_array =
      mock_text_layout->text_layout_results_.at(text->impl_id()).get()->props_;

  // check prop array
  // key0: {kPropInlineStart : 0}
  EXPECT_TRUE(std::get<int>(mock_text_prop_array[0]) == kPropInlineStart);
  EXPECT_EQ(std::get<int>(mock_text_prop_array[1]), 0);

  // key1: {kTextPropColor:-65536}
  EXPECT_EQ(std::get<int>(mock_text_prop_array[2]), kTextPropColor);
  EXPECT_EQ(std::get<int>(mock_text_prop_array[3]), -65536);

  // key2: {kPropInlineEnd : raw_text->content_utf16_length_}
  EXPECT_EQ(std::get<int>(mock_text_prop_array[4]), 1);
  EXPECT_EQ(std::get<int>(mock_text_prop_array[5]),
            raw_text->content_utf16_length_);

  // key3: {kPropTextString: "text-content"}
  EXPECT_EQ(std::get<int>(mock_text_prop_array[6]), kPropTextString);
  EXPECT_EQ(std::get<std::string>(mock_text_prop_array[7]), "text-content");
}

TEST_P(TextElementTest, ResolveAndFlushFontFaces_AdoptedStyleSheet) {
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);

  auto page = manager->CreateFiberPage("page", 11);
  auto text = manager->CreateFiberText("text");
  page->InsertNode(text);

  // Create an adopted stylesheet with a font-face rule.
  CSSFontFaceRuleMap adopted_fontfaces;
  auto font_rule = std::make_shared<CSSFontFaceRule>(
      "custom-font", CSSFontFaceAttrsMap{{"src", "url(custom-font.woff2)"}});
  adopted_fontfaces["custom-font"].push_back(font_rule);

  auto adopted_fragment = std::make_unique<SharedCSSFragment>(
      -1, std::vector<int32_t>{}, CSSParserTokenMap{}, CSSKeyframesTokenMap{},
      std::move(adopted_fontfaces));

  auto wrapper =
      fml::AdoptRef(new SharedCSSFragmentWrapper(std::move(adopted_fragment)));
  manager->AdoptStyleSheet(wrapper);

  // Verify the adopted sheet has font-face rules and is not yet resolved.
  ASSERT_FALSE(wrapper->fragment_->GetFontFaceRuleMap().empty());
  ASSERT_FALSE(wrapper->HasFontFacesResolved());

  // Call ResolveAndFlushFontFaces — it should also flush adopted font-faces.
  text->ResolveAndFlushFontFaces(base::String("custom-font"));

  // After flush, the wrapper should be marked as font-faces resolved.
  EXPECT_TRUE(wrapper->HasFontFacesResolved());
}

TEST_P(TextElementTest,
       ResolveAndFlushFontFaces_AdoptedStyleSheet_SkipIfAlreadyResolved) {
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  manager->SetConfig(config);

  auto page = manager->CreateFiberPage("page", 11);
  auto text = manager->CreateFiberText("text");
  page->InsertNode(text);

  // Create an adopted stylesheet with a font-face rule, already resolved.
  CSSFontFaceRuleMap adopted_fontfaces;
  auto font_rule = std::make_shared<CSSFontFaceRule>(
      "another-font", CSSFontFaceAttrsMap{{"src", "url(another.woff2)"}});
  adopted_fontfaces["another-font"].push_back(font_rule);

  auto adopted_fragment = std::make_unique<SharedCSSFragment>(
      -1, std::vector<int32_t>{}, CSSParserTokenMap{}, CSSKeyframesTokenMap{},
      std::move(adopted_fontfaces));

  auto wrapper =
      fml::AdoptRef(new SharedCSSFragmentWrapper(std::move(adopted_fragment)));
  wrapper->MarkFontFacesResolved(true);
  manager->AdoptStyleSheet(wrapper);

  // Since font-faces are already resolved, second call should be a no-op.
  text->ResolveAndFlushFontFaces(base::String("another-font"));
  EXPECT_TRUE(wrapper->HasFontFacesResolved());
}

TEST_P(TextElementTest, NewStylingReplayFontFamilyFlushesFontFaces) {
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  config->SetEnableNewStylingPipeline(true);
  manager->SetConfig(config);

  auto page = manager->CreateFiberPage("page", 11);
  auto text = manager->CreateFiberText("text");
  page->InsertNode(text);

  CSSFontFaceRuleMap adopted_fontfaces;
  auto font_rule = std::make_shared<CSSFontFaceRule>(
      "custom-font", CSSFontFaceAttrsMap{{"src", "url(custom-font.woff2)"}});
  adopted_fontfaces["custom-font"].push_back(font_rule);

  auto adopted_fragment = std::make_unique<SharedCSSFragment>(
      -1, std::vector<int32_t>{}, CSSParserTokenMap{}, CSSKeyframesTokenMap{},
      std::move(adopted_fontfaces));

  auto wrapper =
      fml::AdoptRef(new SharedCSSFragmentWrapper(std::move(adopted_fragment)));
  manager->AdoptStyleSheet(wrapper);

  ASSERT_FALSE(wrapper->HasFontFacesResolved());

  auto font_family = CSSValue::MakePlainString("custom-font");
  text->computed_css_style()->SetResolvedValue(kPropertyIDFontFamily,
                                               font_family);
  text->ReplayChangedStyleSideEffect(kPropertyIDFontFamily, font_family);

  EXPECT_TRUE(wrapper->HasFontFacesResolved());
}

TEST_P(TextElementTest, NewStylingResetFontFamilyDoesNotFlushFontFaces) {
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  config->SetEnableNewStylingPipeline(true);
  manager->SetConfig(config);

  auto page = manager->CreateFiberPage("page", 11);
  auto text = manager->CreateFiberText("text");
  page->InsertNode(text);

  CSSFontFaceRuleMap adopted_fontfaces;
  auto font_rule = std::make_shared<CSSFontFaceRule>(
      "custom-font", CSSFontFaceAttrsMap{{"src", "url(custom-font.woff2)"}});
  adopted_fontfaces["custom-font"].push_back(font_rule);

  auto adopted_fragment = std::make_unique<SharedCSSFragment>(
      -1, std::vector<int32_t>{}, CSSParserTokenMap{}, CSSKeyframesTokenMap{},
      std::move(adopted_fontfaces));

  auto wrapper =
      fml::AdoptRef(new SharedCSSFragmentWrapper(std::move(adopted_fragment)));
  manager->AdoptStyleSheet(wrapper);

  ASSERT_FALSE(wrapper->HasFontFacesResolved());

  text->ReplayResetStyleSideEffect(kPropertyIDFontFamily);

  EXPECT_FALSE(wrapper->HasFontFacesResolved());
}

}  // namespace testing
}  // namespace tasm
}  // namespace lynx
