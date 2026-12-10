// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "core/renderer/utils/base/element_template_info.h"

#include "core/renderer/utils/base/tasm_constants.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {

TEST(TemplateAttributesTest, EmptyAttributesSupportDirectDiff) {
  /*
   * The example uses the tasm.json element format with placeholder children.
   * {
   *   "kind": "element",
   *   "type": "view",
   *   "attributesArray": [],
   *   "children": [{ ... }]
   * }
   *
   * An empty attributesArray supports direct diff and leaves both fallback
   * indices empty.
   */
  const TemplateAttributes attributes(TemplateAttributes::AttributeArray{});

  EXPECT_TRUE(attributes.can_direct_diff());
  EXPECT_FALSE(attributes.has_attribute_slots());
  EXPECT_FALSE(attributes.has_main_thread_ref());
  EXPECT_TRUE(attributes.named_binding_index_map().empty());
  EXPECT_TRUE(attributes.spread_binding_index_array().empty());
}

TEST(TemplateAttributesTest, StaticFlattenDoesNotUseAttributeSlots) {
  // <view flatten="false" /> has a single static declaration. It uses the
  // general attribute path without reading a slot.
  const TemplateAttributes attributes{Attribute{ATTRIBUTE_BINDING_TYPE_STATIC,
                                                base::String(kFlatten),
                                                lepus::Value("false"), 0}};

  EXPECT_FALSE(attributes.can_direct_diff());
  EXPECT_FALSE(attributes.has_attribute_slots());
}

TEST(TemplateAttributesTest, DistinctNamedBindingsCanShareASlot) {
  /*
   * The example uses the tasm.json element format with placeholder children.
   * {
   *   "kind": "element",
   *   "type": "view",
   *   "attributesArray": [
   *     { "kind": "static", "key": "role", "value": "button" },
   *     { "kind": "slot", "key": "title", "attrSlotIndex": 7 },
   *     { "kind": "slot", "key": "id", "attrSlotIndex": 7 }
   *   ],
   *   "children": [{ ... }]
   * }
   *
   * title and id are declarations 1 and 2, both reading from slot 7.
   * All three keys are distinct, so direct diff is enabled and both fallback
   * indices stay empty.
   */
  const TemplateAttributes attributes{
      Attribute{ATTRIBUTE_BINDING_TYPE_STATIC, base::String("role"),
                lepus::Value("button"), 0},
      Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC, base::String("title"),
                lepus::Value(), 7},
      Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC, base::String("id"),
                lepus::Value(), 7}};

  EXPECT_TRUE(attributes.can_direct_diff());
  EXPECT_TRUE(attributes.has_attribute_slots());
  EXPECT_FALSE(attributes.has_main_thread_ref());
  EXPECT_TRUE(attributes.named_binding_index_map().empty());
  EXPECT_TRUE(attributes.spread_binding_index_array().empty());
}

TEST(TemplateAttributesTest, SpreadBindingUsesAttributeSlot) {
  // <view {...extra} /> has one spread declaration that reads slot 9.
  const TemplateAttributes attributes{Attribute{ATTRIBUTE_BINDING_TYPE_SPREAD,
                                                base::String("spread"),
                                                lepus::Value(), 9}};

  EXPECT_TRUE(attributes.has_attribute_slots());
  EXPECT_FALSE(attributes.has_main_thread_ref());
}

TEST(TemplateAttributesTest, DetectsMainThreadRefFromDeclaration) {
  // The native value for <view main-thread:ref={ref} /> is empty.
  // Construction detects ref from the declaration. A single named binding
  // still qualifies for direct diff.
  const TemplateAttributes attributes{Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC,
                                                base::String(kMainThreadRef),
                                                lepus::Value(), 7}};

  EXPECT_TRUE(attributes.has_main_thread_ref());
  EXPECT_TRUE(attributes.can_direct_diff());
}

TEST(TemplateAttributesTest, DuplicateKeyIndexesLastNamedDeclaration) {
  /*
   * This JSX combines a dynamic class with a static className.
   *   <view class={dynamicClass} className='static-class'>
   *     <text>Dynamic Class Test</text>
   *   </view>
   *
   * The compiler normalizes className to class. The tasm.json example shows
   * both declarations in the test.
   * {
   *   "kind": "element",
   *   "type": "view",
   *   "attributesArray": [
   *     { "kind": "slot", "key": "class", "attrSlotIndex": 0 },
   *     { "kind": "static", "key": "class", "value": "static-class" }
   *   ],
   *   "children": [{ ... }]
   * }
   *
   * The duplicate key disables direct diff. The named index points to the
   * last class declaration (index 1), and the spread indices stay empty.
   */
  const TemplateAttributes attributes{
      Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC, base::String("class"),
                lepus::Value(), 0},
      Attribute{ATTRIBUTE_BINDING_TYPE_STATIC, base::String("class"),
                lepus::Value("static-class"), 0}};
  const TemplateAttributes::NamedBindingIndexMap expected_named_indices{
      {base::String("class"), 1u}};

  EXPECT_FALSE(attributes.can_direct_diff());
  EXPECT_EQ(attributes.named_binding_index_map(), expected_named_indices);
  EXPECT_TRUE(attributes.spread_binding_index_array().empty());
}

TEST(TemplateAttributesTest, SpreadIndexesFollowDeclarationOrder) {
  /*
   * The example uses the tasm.json element format with placeholder children.
   * {
   *   "kind": "element",
   *   "type": "view",
   *   "attributesArray": [
   *     { "kind": "static", "key": "role", "value": "button" },
   *     { "kind": "spread", "attrSlotIndex": 9 },
   *     { "kind": "slot", "key": "title", "attrSlotIndex": 6 },
   *     { "kind": "spread", "attrSlotIndex": 2 }
   *   ],
   *   "children": [{ ... }]
   * }
   *
   * The runtime spread object determines the attribute names. The spread
   * declarations disable direct diff, and the named index contains only role
   * and title. The binary encoder uses "spread" as a placeholder key. This
   * test constructs Attribute entries directly and leaves their spread keys
   * empty.
   */
  const TemplateAttributes attributes{
      Attribute{ATTRIBUTE_BINDING_TYPE_STATIC, base::String("role"),
                lepus::Value("button"), 0},
      Attribute{ATTRIBUTE_BINDING_TYPE_SPREAD, base::String(), lepus::Value(),
                9},
      Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC, base::String("title"),
                lepus::Value(), 6},
      Attribute{ATTRIBUTE_BINDING_TYPE_SPREAD, base::String(), lepus::Value(),
                2}};
  const TemplateAttributes::NamedBindingIndexMap expected_named_indices{
      {base::String("role"), 0u}, {base::String("title"), 2u}};

  EXPECT_FALSE(attributes.can_direct_diff());
  EXPECT_EQ(attributes.named_binding_index_map(), expected_named_indices);

  // The spread indices record positions [1, 3] in AttributeArray order.
  // Slots 9 and 2 catch any mix-up between slot and declaration indices.
  const auto& spread_indices = attributes.spread_binding_index_array();
  ASSERT_EQ(spread_indices.size(), 2u);
  EXPECT_EQ(spread_indices[0], 1u);
  EXPECT_EQ(spread_indices[1], 3u);
}

TEST(TemplateAttributesTest, SpecialNamedBindingsDisableDirectDiff) {
  /*
   * The example uses the tasm.json element format with placeholder children.
   * {
   *   "kind": "element",
   *   "type": "view",
   *   "attributesArray": [
   *     { "kind": "slot", "key": "flatten", "attrSlotIndex": 7 }
   *   ],
   *   "children": [{ ... }]
   * }
   *
   * The second input replaces flatten with main-thread:gesture. Each input
   * has one declaration and uses the fallback path to preserve application
   * order. The named index points to declaration 0 for the corresponding key.
   */
  constexpr const char* kKeys[] = {kFlatten, kMainThreadGesture};
  for (const auto* key : kKeys) {
    SCOPED_TRACE(key);
    const TemplateAttributes attributes{Attribute{
        ATTRIBUTE_BINDING_TYPE_DYNAMIC, base::String(key), lepus::Value(), 7}};
    const TemplateAttributes::NamedBindingIndexMap expected_named_indices{
        {base::String(key), 0u}};

    EXPECT_FALSE(attributes.can_direct_diff());
    EXPECT_EQ(attributes.named_binding_index_map(), expected_named_indices);
    EXPECT_TRUE(attributes.spread_binding_index_array().empty());
  }
}

TEST(TemplateAttributesTest, CollectsSlotsAndMainThreadRefAfterStaticFlatten) {
  // <view flatten="false" main-thread:ref={ref} />
  // Declaration 0 disables direct diff. The scan must still process
  // declaration 1, the only attribute slot and ref.
  const TemplateAttributes attributes{
      Attribute{ATTRIBUTE_BINDING_TYPE_STATIC, base::String(kFlatten),
                lepus::Value("false"), 0},
      Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC, base::String(kMainThreadRef),
                lepus::Value(), 7}};

  EXPECT_FALSE(attributes.can_direct_diff());
  EXPECT_TRUE(attributes.has_attribute_slots());
  EXPECT_TRUE(attributes.has_main_thread_ref());
}

}  // namespace tasm
}  // namespace lynx
