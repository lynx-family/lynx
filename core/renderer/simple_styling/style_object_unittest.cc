// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/simple_styling/style_object.h"

#include <vector>

#include "base/include/fml/memory/ref_counted.h"
#include "base/include/value/ref_counted_class.h"
#include "core/renderer/simple_styling/simple_style_node.h"
#include "core/renderer/simple_styling/simple_style_resolver.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx::style {

TEST(StyleObjectTest, StyleObjectRefTypeTest) {
  tasm::StyleMap style_map;
  const fml::RefPtr<lepus::RefCounted> style_property_map_ref =
      fml::MakeRefCounted<StyleObject>(std::move(style_map));

  EXPECT_EQ(lepus::RefType::kStyleObject, style_property_map_ref->GetRefType());
}

namespace {

using tasm::CSSPropertyID;
using tasm::CSSValue;
using tasm::CSSValuePattern;

CSSValue StringValue(const char* value) {
  return CSSValue(value, CSSValuePattern::STRING, tasm::CSSValueType::DEFAULT);
}

// Mock implementation of SimpleStyleNode for testing
class MockSimpleStyleNode : public lynx::style::SimpleStyleNode {
 public:
  MockSimpleStyleNode() = default;
  ~MockSimpleStyleNode() override = default;

  void SetStyleObjects(std::unique_ptr<lynx::style::StyleObject*,
                                       lynx::style::StyleObjectArrayDeleter>
                           style_object) override {
    // Not needed for this test
  }

  void UpdateSimpleStyles(const tasm::StyleMap& style_map) override {
    ++update_calls_;
    static_styles_ = style_map;
    dynamic_styles_.clear();
    current_styles_ = static_styles_;
  }

  void UpdateSimpleStyles(tasm::StyleMap&& style_map) override {
    ++update_calls_;
    static_styles_ = std::move(style_map);
    dynamic_styles_.clear();
    current_styles_ = static_styles_;
  }

  void UpdateStaticAndDynamicSimpleStyles(
      tasm::StyleMap&& style_map, tasm::StyleMap&& dynamic_style_map) override {
    ++update_calls_;
    static_styles_ = std::move(style_map);
    dynamic_styles_ = std::move(dynamic_style_map);
    RebuildCurrentStyles();
  }

  void UpdateDynamicSimpleStyles(tasm::StyleMap&& style_map) override {
    ++update_calls_;
    dynamic_styles_ = std::move(style_map);
    RebuildCurrentStyles();
  }

  void ResetSimpleStyle(tasm::CSSPropertyID id,
                        const tasm::CSSValue& value) override {
    current_styles_.insert_or_assign(id, value);
  }

  void ResetSimpleStyle(tasm::CSSPropertyID id) override {
    current_styles_.erase(id);
  }

  void ResetUpdateCalls() { update_calls_ = 0; }
  int update_calls() const { return update_calls_; }

  // Helper method to get current styles for verification
  const tasm::StyleMap& GetCurrentStyles() const { return current_styles_; }

  // Helper method to check if a property exists
  bool HasProperty(tasm::CSSPropertyID id) const {
    return current_styles_.find(id) != current_styles_.end();
  }

 private:
  void RebuildCurrentStyles() {
    current_styles_ = static_styles_;
    for (const auto& [property_id, value] : dynamic_styles_) {
      if (value.IsEmpty()) {
        if (const auto it = static_styles_.find(property_id);
            it != static_styles_.end()) {
          current_styles_.insert_or_assign(property_id, it->second);
        } else {
          current_styles_.erase(property_id);
        }
        continue;
      }
      current_styles_.insert_or_assign(property_id, value);
    }
  }

  int update_calls_{0};
  tasm::StyleMap static_styles_;
  tasm::StyleMap dynamic_styles_;
  tasm::StyleMap current_styles_;
};

TEST(SimpleStyleResolverTest, EmptyOldAndNew) {
  // Test case: Both old and new style maps are empty
  tasm::StyleMap old_dcl_style;
  MockSimpleStyleNode target;
  target.UpdateSimpleStyles(old_dcl_style);

  SimpleStyleResolver::ResolveProperties({old_dcl_style, nullptr, true}, {},
                                         target);

  EXPECT_TRUE(target.GetCurrentStyles().empty());
}

TEST(SimpleStyleResolverTest, OnlyOldStyles) {
  // Test case: Only old styles exist, new styles are null
  tasm::StyleMap old_dcl_style;
  old_dcl_style[CSSPropertyID::kPropertyIDFontSize] = StringValue("16px");
  old_dcl_style[CSSPropertyID::kPropertyIDColor] = StringValue("red");

  MockSimpleStyleNode target;
  target.UpdateSimpleStyles(old_dcl_style);
  target.ResetUpdateCalls();

  SimpleStyleResolver::ResolveProperties({old_dcl_style, nullptr, true}, {},
                                         target);

  // All old styles should be reset since new styles are null
  EXPECT_TRUE(target.GetCurrentStyles().empty());
  EXPECT_EQ(target.update_calls(), 1);
}

TEST(SimpleStyleResolverTest, EmptyNewStyles_ShouldClearMap) {
  // Test case: Old styles exist, but new styles array is empty (not null)
  tasm::StyleMap old_dcl_style;
  old_dcl_style[CSSPropertyID::kPropertyIDFontSize] = StringValue("16px");
  old_dcl_style[CSSPropertyID::kPropertyIDColor] = StringValue("red");

  // Empty new styles array (nullptr terminated)
  lynx::style::StyleObject* new_ptr[] = {nullptr};

  MockSimpleStyleNode target;
  target.UpdateSimpleStyles(old_dcl_style);
  target.ResetUpdateCalls();

  SimpleStyleResolver::ResolveProperties({old_dcl_style, new_ptr, true}, {},
                                         target);

  EXPECT_TRUE(target.GetCurrentStyles().empty());
  EXPECT_EQ(target.update_calls(), 1);
}

TEST(SimpleStyleResolverTest, OnlyNewStyles) {
  // Test case: Only new styles exist, old styles are empty
  tasm::StyleMap old_dcl_style;

  // Create new style objects
  tasm::StyleMap new_style_map1;
  new_style_map1[CSSPropertyID::kPropertyIDFontSize] = StringValue("18px");

  tasm::StyleMap new_style_map2;
  new_style_map2[CSSPropertyID::kPropertyIDColor] = StringValue("blue");
  new_style_map2[CSSPropertyID::kPropertyIDWidth] = StringValue("100px");

  auto style_obj1 =
      fml::MakeRefCounted<lynx::style::StyleObject>(new_style_map1);
  auto style_obj2 =
      fml::MakeRefCounted<lynx::style::StyleObject>(new_style_map2);

  lynx::style::StyleObject* new_ptr[] = {style_obj1.get(), style_obj2.get(),
                                         nullptr};

  MockSimpleStyleNode target;
  target.UpdateSimpleStyles(old_dcl_style);

  SimpleStyleResolver::ResolveProperties({old_dcl_style, new_ptr, true}, {},
                                         target);

  // All new styles should be applied
  EXPECT_TRUE(target.HasProperty(CSSPropertyID::kPropertyIDFontSize));
  EXPECT_TRUE(target.HasProperty(CSSPropertyID::kPropertyIDColor));
  EXPECT_TRUE(target.HasProperty(CSSPropertyID::kPropertyIDWidth));
  EXPECT_EQ(target.GetCurrentStyles().size(), 3u);
}

TEST(SimpleStyleResolverTest, OverlappingStyles) {
  // Test case: Both old and new styles exist with some overlapping properties
  tasm::StyleMap old_dcl_style;
  old_dcl_style[CSSPropertyID::kPropertyIDFontSize] = StringValue("16px");
  old_dcl_style[CSSPropertyID::kPropertyIDColor] = StringValue("red");
  old_dcl_style[CSSPropertyID::kPropertyIDHeight] = StringValue("50px");

  // Create new style objects - font-size overlaps, color is new, height is not
  // in new styles
  tasm::StyleMap new_style_map1;
  new_style_map1[CSSPropertyID::kPropertyIDFontSize] =
      StringValue("18px");  // Overrides old

  tasm::StyleMap new_style_map2;
  new_style_map2[CSSPropertyID::kPropertyIDColor] =
      StringValue("blue");  // Updates existing
  new_style_map2[CSSPropertyID::kPropertyIDWidth] =
      StringValue("100px");  // New property

  auto style_obj1 =
      fml::MakeRefCounted<lynx::style::StyleObject>(new_style_map1);
  auto style_obj2 =
      fml::MakeRefCounted<lynx::style::StyleObject>(new_style_map2);

  lynx::style::StyleObject* new_ptr[] = {style_obj1.get(), style_obj2.get(),
                                         nullptr};

  MockSimpleStyleNode target;
  target.UpdateSimpleStyles(old_dcl_style);

  SimpleStyleResolver::ResolveProperties({old_dcl_style, new_ptr, true}, {},
                                         target);

  // Check that overlapping properties are updated, new properties are added,
  // and old ones are reset
  EXPECT_TRUE(target.HasProperty(CSSPropertyID::kPropertyIDFontSize));
  EXPECT_TRUE(target.HasProperty(CSSPropertyID::kPropertyIDColor));
  EXPECT_TRUE(target.HasProperty(CSSPropertyID::kPropertyIDWidth));
  EXPECT_FALSE(
      target.HasProperty(CSSPropertyID::kPropertyIDHeight));  // Should be reset
  EXPECT_EQ(target.GetCurrentStyles().size(), 3u);
}

TEST(SimpleStyleResolverTest, EmptyNewStyles) {
  // Test case: Old styles exist, but new styles array is empty (not null)
  tasm::StyleMap old_dcl_style;
  old_dcl_style[CSSPropertyID::kPropertyIDFontSize] = StringValue("16px");
  old_dcl_style[CSSPropertyID::kPropertyIDColor] = StringValue("red");

  // Empty new styles array (nullptr terminated)
  lynx::style::StyleObject* new_ptr[] = {nullptr};

  MockSimpleStyleNode target;
  target.UpdateSimpleStyles(old_dcl_style);

  SimpleStyleResolver::ResolveProperties({old_dcl_style, new_ptr, true}, {},
                                         target);

  // All old styles should be reset since new styles are empty
  EXPECT_TRUE(target.GetCurrentStyles().empty());
}

TEST(SimpleStyleResolverTest, DynamicOnlyNoOpSkipsUpdate) {
  tasm::StyleMap old_static_style;
  tasm::StyleMap old_dynamic_style;
  old_dynamic_style[CSSPropertyID::kPropertyIDOpacity] =
      CSSValue(0.5, CSSValuePattern::NUMBER);

  auto dynamic_object =
      fml::MakeRefCounted<lynx::style::DynamicStyleObject>(old_dynamic_style);

  auto untouched = fml::MakeRefCounted<StyleObject>(
      0, 0, nullptr, 0, tasm::StringListVec{},
      [](const uint8_t*, size_t,
         const tasm::StringListVec&) -> std::unique_ptr<StyleObjectDecoder> {
        ADD_FAILURE() << "Dynamic-only updates must not decode static inputs";
        return nullptr;
      });
  StyleObject* unchanged_static[] = {untouched.get(), nullptr};
  MockSimpleStyleNode target;
  tasm::StyleMap initial_dynamic_style = old_dynamic_style;
  target.UpdateStaticAndDynamicSimpleStyles({},
                                            std::move(initial_dynamic_style));
  target.ResetUpdateCalls();

  SimpleStyleResolver::ResolveProperties(
      {old_static_style, unchanged_static, false},
      {&old_dynamic_style, dynamic_object.get(), true}, target);

  EXPECT_EQ(target.update_calls(), 0);
  const auto& current_styles = target.GetCurrentStyles();
  auto it = current_styles.find(CSSPropertyID::kPropertyIDOpacity);
  ASSERT_TRUE(it != current_styles.end());
  EXPECT_DOUBLE_EQ(it->second.GetNumber(), 0.5);
}
TEST(SimpleStyleResolverTest, ObjectDiffKeepsIdentityAndAppliesBorrowedMaps) {
  class Target : public MockSimpleStyleNode {
   public:
    void UpdateSimpleStyles(const tasm::StyleMap& styles) override {
      applied.push_back(&styles);
    }
    void ResetSimpleStyle(CSSPropertyID id) override { removed.push_back(id); }
    std::vector<const tasm::StyleMap*> applied;
    std::vector<CSSPropertyID> removed;
  } target;

  auto make = [](CSSPropertyID id) {
    return fml::MakeRefCounted<StyleObject>(
        tasm::StyleMap{{id, CSSValue(1, CSSValuePattern::PX)}});
  };
  auto removed = make(tasm::kPropertyIDWidth);
  auto retained = make(tasm::kPropertyIDHeight);
  auto added = make(tasm::kPropertyIDLeft);
  StyleObject* previous[] = {removed.get(), retained.get(), nullptr};
  StyleObject* current[] = {retained.get(), added.get(), nullptr};

  SimpleStyleResolver::ResolveObjects(previous, current, target);
  SimpleStyleResolver::ResolveObjects(current, current, target);
  EXPECT_EQ(target.removed,
            (std::vector<CSSPropertyID>{tasm::kPropertyIDWidth}));
  EXPECT_EQ(target.applied,
            (std::vector<const tasm::StyleMap*>{&added->Properties()}));
  EXPECT_EQ(target.update_calls(), 0);  // No property-mode commits.
}

}  // namespace
}  // namespace lynx::style
