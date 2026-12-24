// Copyright 2022 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#define private public
#define protected public

#include "core/animation/css_transition_manager.h"

#include <array>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <utility>

#include "base/include/value/array.h"
#include "base/include/value/table.h"
#include "core/animation/animation.h"
#include "core/animation/keyframe_effect.h"
#include "core/animation/keyframe_model.h"
#include "core/animation/keyframed_animation_curve.h"
#include "core/animation/testing/mock_css_transition_manager.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/inspector/observer/inspector_animation_observer.h"
#include "core/renderer/css/computed_css_style.h"
#include "core/renderer/css/css_style_utils.h"
#include "core/renderer/css/measure_context.h"
#include "core/renderer/css/transforms/transform_operations_helper.h"
#include "core/renderer/css/unit_handler.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/platform_types.h"
#include "core/renderer/dom/vdom/radon/radon_component.h"
#include "core/renderer/starlight/types/nlength.h"
#include "core/renderer/tasm/react/testing/mock_painting_context.h"
#include "core/shell/tasm_operation_queue.h"
#include "core/shell/testing/mock_tasm_delegate.h"
#include "core/style/animation_data.h"
#include "core/style/filter_data.h"
#include "core/style/transform_raw_data.h"
#include "core/style/transition_data.h"
#include "gfx/animation/capabilities/android_animation_capabilities_generated.h"
#include "gfx/animation/capabilities/ios_animation_capabilities_generated.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {
namespace testing {

static constexpr int32_t kWidth = 1080;
static constexpr int32_t kHeight = 1920;
static constexpr float kDefaultLayoutsUnitPerPx = 1.f;
static constexpr double kDefaultPhysicalPixelsPerLayoutUnit = 1.f;

namespace {

using Command = gfx::PlatformAnimationCommandType;

CssMeasureContext MakeTransitionMeasureContext(
    float layouts_unit_per_px = kDefaultLayoutsUnitPerPx) {
  return CssMeasureContext(kWidth, layouts_unit_per_px,
                           kDefaultPhysicalPixelsPerLayoutUnit, 16.f, 16.f,
                           starlight::LayoutUnit(), starlight::LayoutUnit());
}

lepus::Value MakeBoxShadowLength(float value) {
  auto array = lepus::CArray::Create();
  array->emplace_back(value);
  array->emplace_back(static_cast<int>(CSSValuePattern::NUMBER));
  return lepus::Value(std::move(array));
}

tasm::CSSValue MakeBoxShadowValue(float h_offset, float v_offset, float blur,
                                  float spread, uint32_t color) {
  auto group = lepus::CArray::Create();
  auto shadow = lepus::Dictionary::Create();
  shadow->SetValue("enable", true);
  shadow->SetValue("h_offset", MakeBoxShadowLength(h_offset));
  shadow->SetValue("v_offset", MakeBoxShadowLength(v_offset));
  shadow->SetValue("blur", MakeBoxShadowLength(blur));
  shadow->SetValue("spread", MakeBoxShadowLength(spread));
  shadow->SetValue("option", static_cast<int>(starlight::ShadowOption::kNone));
  shadow->SetValue("color", color);
  group->emplace_back(lepus::Value(std::move(shadow)));
  return tasm::CSSValue(std::move(group));
}

float GetBoxShadowLength(const tasm::CSSValue& value, const char* key) {
  auto shadow = value.GetArray()->get(0).Table();
  auto length = shadow->GetValue(key).Array();
  return length->get(0).Number();
}

uint32_t GetBoxShadowColor(const tasm::CSSValue& value) {
  auto shadow = value.GetArray()->get(0).Table();
  return static_cast<uint32_t>(shadow->GetValue("color").Number());
}

void PublishTransitionMatrix(
    gfx::PlatformTransitionSnapshot& snapshot,
    const std::array<float, 16>& matrix,
    gfx::PlatformTransitionSnapshot::Rotation rotation,
    gfx::PlatformTransitionSnapshot::Timeline timeline = {fml::TimePoint::Min(),
                                                          false}) {
  gfx::TransformOperations transform;
  transform.AppendMatrix(gfx::TransformOperation::kMatrix3d, matrix);
  snapshot.PublishTransform(transform, rotation, timeline);
}

void ExpectTransformRotation(animation::CSSTransitionManager& transition,
                             fml::TimePoint& frame, double degrees,
                             double tolerance = 1e-3) {
  const auto sample = transition.CollectTransitionUpdatesForNewPipeline(frame);
  const auto transform = sample.property_overrides.find(kPropertyIDTransform);
  ASSERT_NE(transform, sample.property_overrides.end());
  const auto operations = transform->second.GetArray();
  ASSERT_GT(operations->size(), 0u);
  const auto rotation = operations->get(0).Array();
  ASSERT_NE(rotation, nullptr);
  ASSERT_GT(rotation->size(), 1u);
  EXPECT_NEAR(rotation->get(1).Number(), degrees, tolerance);
}

class RoutingMockPaintingContext : public MockPaintingContext {
 public:
  const gfx::AnimationBackendCapabilities& GetPlatformAnimationCapabilities()
      override {
    return use_android_backend ? gfx::GetAndroidAnimationBackendCapabilities()
                               : gfx::GetIOSAnimationBackendCapabilities();
  }

  bool use_android_backend = false;
};

}  // namespace

class CSSTransitionManagerTest : public ::testing::Test {
 public:
  CSSTransitionManagerTest() {}
  ~CSSTransitionManagerTest() override {}
  std::unique_ptr<lynx::tasm::ElementManager> manager;
  std::shared_ptr<::testing::NiceMock<test::MockTasmDelegate>> tasm_mediator;
  RoutingMockPaintingContext* painting_context = nullptr;

  void SetUp() override {
    LynxEnvConfig lynx_env_config(kWidth, kHeight, kDefaultLayoutsUnitPerPx,
                                  kDefaultPhysicalPixelsPerLayoutUnit);
    tasm_mediator = std::make_shared<
        ::testing::NiceMock<lynx::tasm::test::MockTasmDelegate>>();
    auto context = std::make_unique<RoutingMockPaintingContext>();
    painting_context = context.get();
    manager = std::make_unique<lynx::tasm::ElementManager>(
        std::move(context), tasm_mediator.get(), lynx_env_config);
    auto config = std::make_shared<PageConfig>();
    config->SetEnableZIndex(true);
    manager->SetConfig(config);
  }

  std::unique_ptr<animation::MockCSSTransitionManager>
  InitTestTransitionManager(tasm::Element* element) {
    auto test_manager =
        std::make_unique<animation::MockCSSTransitionManager>(element);
    return test_manager;
  }

  starlight::TransitionData InitTransitionData(
      starlight::AnimationPropertyType type, long duration, long delay,
      starlight::TimingFunctionData timing_func) {
    starlight::TransitionData data;
    data.properties.push_back(type);
    data.durations.push_back(duration);
    data.delays.push_back(delay);
    data.timing_funcs.push_back(timing_func);
    return data;
  }

  fml::RefPtr<Element> InitElement() {
    manager->SetEnableNewAnimatorRadon(true);
    auto test_element = manager->CreateFiberElement("view");
    return test_element;
  }

  fml::RefPtr<Element> InitRoutedElement() {
    manager->supports_platform_animation_routing_ = true;
    manager->GetConfig()->SetEnableFiberArch(true);
    auto element = InitElement();
    element->has_painting_node_ = true;
    return element;
  }

  void SetTransitionProperties(
      starlight::ComputedCSSStyle& style,
      std::initializer_list<starlight::AnimationPropertyType> properties) {
    auto& transition_data = style.transition_data();
    transition_data.clear();
    for (const auto property : properties) {
      transition_data.properties.push_back(property);
    }
    transition_data.durations.push_back(2000);
    transition_data.delays.push_back(0);
    transition_data.timing_funcs.emplace_back();
  }

  starlight::ComputedCSSStyle MakeTransformTransitionStyle(
      const char* transform, const char* perspective = nullptr) {
    starlight::ComputedCSSStyle style{1.f, 1.f};
    SetTransitionProperties(style,
                            {starlight::AnimationPropertyType::kTransform});
    auto parsed =
        UnitHandler::Process(kPropertyIDTransform, lepus::Value(transform), {});
    style.SetValue(kPropertyIDTransform, parsed.at(kPropertyIDTransform));
    if (perspective) {
      style.SetValue(kPropertyIDPerspective,
                     UnitHandler::Process(kPropertyIDPerspective,
                                          lepus::Value(perspective), {})
                         .at(kPropertyIDPerspective));
    }
    return style;
  }

  void UpdateTransition(animation::CSSTransitionManager& transition,
                        const starlight::ComputedCSSStyle& previous,
                        const starlight::ComputedCSSStyle& target) {
    transition.UpdateTransitionsForNewPipeline(previous, previous, target, {},
                                               {});
  }

  const tasm::CSSValue* FindTransitionKeyframeValue(
      animation::MockCSSTransitionManager* manager,
      const base::String& transition_name, float offset,
      tasm::CSSPropertyID id) {
    auto token_it = manager->keyframe_tokens().find(transition_name);
    if (token_it == manager->keyframe_tokens().end()) {
      return nullptr;
    }
    auto offset_it = token_it->second.find(offset);
    if (offset_it == token_it->second.end() || offset_it->second == nullptr) {
      return nullptr;
    }
    auto style_it = offset_it->second->find(id);
    return style_it == offset_it->second->end() ? nullptr : &style_it->second;
  }
};

TEST_F(CSSTransitionManagerTest, ConvertsCanonicalScalarValuesForTransition) {
  auto length = animation::ConvertCanonicalComputedValueForTransition(
      kPropertyIDWidth,
      starlight::CanonicalComputedValue::Length(
          starlight::NLength::MakeUnitNLength(20.f)),
      MakeTransitionMeasureContext());
  ASSERT_TRUE(length.has_value());
  EXPECT_TRUE(length->IsNumber());
  EXPECT_FLOAT_EQ(length->AsNumber(), 20.f);

  auto percent = animation::ConvertCanonicalComputedValueForTransition(
      kPropertyIDWidth,
      starlight::CanonicalComputedValue::Length(
          starlight::NLength::MakePercentageNLength(25.f)),
      MakeTransitionMeasureContext());
  ASSERT_TRUE(percent.has_value());
  EXPECT_TRUE(percent->IsPercent());
  EXPECT_FLOAT_EQ(percent->AsNumber(), 25.f);

  auto fixed_calc = animation::ConvertCanonicalComputedValueForTransition(
      kPropertyIDWidth,
      starlight::CanonicalComputedValue::Length(
          starlight::NLength::MakeCalcNLength(6.f)),
      MakeTransitionMeasureContext());
  ASSERT_TRUE(fixed_calc.has_value());
  EXPECT_TRUE(fixed_calc->IsNumber());
  EXPECT_FLOAT_EQ(fixed_calc->AsNumber(), 6.f);

  auto mixed_calc = animation::ConvertCanonicalComputedValueForTransition(
      kPropertyIDWidth,
      starlight::CanonicalComputedValue::Length(
          starlight::NLength::MakeCalcNLength(6.f, 25.f)),
      MakeTransitionMeasureContext());
  EXPECT_FALSE(mixed_calc.has_value());

  auto border_width = animation::ConvertCanonicalComputedValueForTransition(
      kPropertyIDBorderLeftWidth,
      starlight::CanonicalComputedValue::ResolvedLength(2.f),
      MakeTransitionMeasureContext());
  ASSERT_TRUE(border_width.has_value());
  EXPECT_TRUE(border_width->IsNumber());
  EXPECT_FLOAT_EQ(border_width->AsNumber(), 2.f);

  auto opacity = animation::ConvertCanonicalComputedValueForTransition(
      kPropertyIDOpacity, starlight::CanonicalComputedValue::Number(0.5f),
      MakeTransitionMeasureContext());
  ASSERT_TRUE(opacity.has_value());
  EXPECT_TRUE(opacity->IsNumber());
  EXPECT_FLOAT_EQ(opacity->AsNumber(), 0.5f);

  auto background_color = animation::ConvertCanonicalComputedValueForTransition(
      kPropertyIDBackgroundColor,
      starlight::CanonicalComputedValue::Color(0xFF0000FF),
      MakeTransitionMeasureContext());
  ASSERT_TRUE(background_color.has_value());
  EXPECT_TRUE(background_color->IsNumber());
  EXPECT_EQ(static_cast<uint32_t>(background_color->AsNumber()), 0xFF0000FFU);
}

TEST_F(CSSTransitionManagerTest,
       ConvertsCanonicalBackgroundPositionPercentForTransition) {
  starlight::CanonicalComputedValue::BackgroundPositionValue position;
  position.emplace_back(starlight::NLength::MakePercentageNLength(25.f));
  position.emplace_back(starlight::NLength::MakePercentageNLength(75.f));

  auto converted = animation::ConvertCanonicalComputedValueForTransition(
      kPropertyIDBackgroundPosition,
      starlight::CanonicalComputedValue::BackgroundPosition(position),
      MakeTransitionMeasureContext());

  ASSERT_TRUE(converted.has_value());
  ASSERT_TRUE(converted->IsArray());
  auto outer = converted->GetArray();
  ASSERT_EQ(outer->size(), 1U);
  ASSERT_TRUE(outer->get(0).IsArray());
  auto inner = outer->get(0).Array();
  ASSERT_EQ(inner->size(), 4U);
  EXPECT_EQ(inner->get(0).Number(), static_cast<int>(CSSValuePattern::PERCENT));
  EXPECT_FLOAT_EQ(inner->get(1).Number(), 25.f);
  EXPECT_EQ(inner->get(2).Number(), static_cast<int>(CSSValuePattern::PERCENT));
  EXPECT_FLOAT_EQ(inner->get(3).Number(), 75.f);
}

TEST_F(CSSTransitionManagerTest,
       ConvertsEmptyCanonicalBackgroundPositionToDefaultForTransition) {
  starlight::CanonicalComputedValue::BackgroundPositionValue position;

  auto converted = animation::ConvertCanonicalComputedValueForTransition(
      kPropertyIDBackgroundPosition,
      starlight::CanonicalComputedValue::BackgroundPosition(position),
      MakeTransitionMeasureContext());

  ASSERT_TRUE(converted.has_value());
  ASSERT_TRUE(converted->IsArray());
  auto outer = converted->GetArray();
  ASSERT_EQ(outer->size(), 1U);
  ASSERT_TRUE(outer->get(0).IsArray());
  auto inner = outer->get(0).Array();
  ASSERT_EQ(inner->size(), 4U);
  EXPECT_EQ(inner->get(0).Number(), static_cast<int>(CSSValuePattern::PERCENT));
  EXPECT_FLOAT_EQ(inner->get(1).Number(), 0.f);
  EXPECT_EQ(inner->get(2).Number(), static_cast<int>(CSSValuePattern::PERCENT));
  EXPECT_FLOAT_EQ(inner->get(3).Number(), 0.f);
}

TEST_F(CSSTransitionManagerTest,
       ConvertsCanonicalTransformOriginPercentForTransition) {
  auto converted = animation::ConvertCanonicalComputedValueForTransition(
      kPropertyIDTransformOrigin,
      starlight::CanonicalComputedValue::TransformOrigin(
          starlight::TransformOriginData()),
      MakeTransitionMeasureContext());

  ASSERT_TRUE(converted.has_value());
  ASSERT_TRUE(converted->IsArray());
  auto array = converted->GetArray();
  ASSERT_EQ(array->size(), 4U);
  EXPECT_FLOAT_EQ(array->get(0).Number(), 50.f);
  EXPECT_EQ(array->get(1).Number(), static_cast<int>(CSSValuePattern::PERCENT));
  EXPECT_FLOAT_EQ(array->get(2).Number(), 50.f);
  EXPECT_EQ(array->get(3).Number(), static_cast<int>(CSSValuePattern::PERCENT));
}

TEST_F(CSSTransitionManagerTest, ConvertsCanonicalTransformForTransition) {
  starlight::CanonicalComputedValue::TransformValue transform;
  starlight::TransformRawData translate;
  translate.type = starlight::TransformType::kTranslate;
  translate.p0 = starlight::NLength::MakeUnitNLength(12.f);
  translate.p1 = starlight::NLength::MakePercentageNLength(34.f);
  transform.emplace_back(translate);

  starlight::TransformRawData matrix;
  matrix.type = starlight::TransformType::kMatrix;
  matrix.matrix[0] = 1.0;
  matrix.matrix[1] = 2.0;
  matrix.matrix[4] = 3.0;
  matrix.matrix[5] = 4.0;
  matrix.matrix[12] = 10.0;
  matrix.matrix[13] = 20.0;
  transform.emplace_back(matrix);

  auto converted = animation::ConvertCanonicalComputedValueForTransition(
      kPropertyIDTransform,
      starlight::CanonicalComputedValue::Transform(transform),
      MakeTransitionMeasureContext(2.f));

  ASSERT_TRUE(converted.has_value());
  ASSERT_TRUE(converted->IsArray());
  auto items = converted->GetArray();
  ASSERT_EQ(items->size(), 2U);

  ASSERT_TRUE(items->get(0).IsArray());
  auto translate_item = items->get(0).Array();
  ASSERT_EQ(translate_item->size(), 5U);
  EXPECT_EQ(translate_item->get(0).Number(),
            static_cast<int>(starlight::TransformType::kTranslate));
  EXPECT_FLOAT_EQ(translate_item->get(1).Number(), 12.f);
  EXPECT_EQ(translate_item->get(2).Number(),
            static_cast<int>(CSSValuePattern::NUMBER));
  EXPECT_FLOAT_EQ(translate_item->get(3).Number(), 34.f);
  EXPECT_EQ(translate_item->get(4).Number(),
            static_cast<int>(CSSValuePattern::PERCENT));

  ASSERT_TRUE(items->get(1).IsArray());
  auto matrix_item = items->get(1).Array();
  ASSERT_EQ(matrix_item->size(), 7U);
  EXPECT_EQ(matrix_item->get(0).Number(),
            static_cast<int>(starlight::TransformType::kMatrix));
  EXPECT_FLOAT_EQ(matrix_item->get(1).Number(), 1.0);
  EXPECT_FLOAT_EQ(matrix_item->get(2).Number(), 2.0);
  EXPECT_FLOAT_EQ(matrix_item->get(3).Number(), 3.0);
  EXPECT_FLOAT_EQ(matrix_item->get(4).Number(), 4.0);
  EXPECT_FLOAT_EQ(matrix_item->get(5).Number(), 5.0);
  EXPECT_FLOAT_EQ(matrix_item->get(6).Number(), 10.0);
}

TEST_F(CSSTransitionManagerTest, ConvertsCanonicalFilterForTransition) {
  auto none = animation::ConvertCanonicalComputedValueForTransition(
      kPropertyIDFilter,
      starlight::CanonicalComputedValue::Filter(starlight::FilterData()),
      MakeTransitionMeasureContext());
  ASSERT_TRUE(none.has_value());
  EXPECT_TRUE(none->IsEmpty());

  starlight::FilterData blur;
  blur.type = starlight::FilterType::kBlur;
  blur.amount = starlight::NLength::MakeUnitNLength(20.f);
  auto converted = animation::ConvertCanonicalComputedValueForTransition(
      kPropertyIDFilter, starlight::CanonicalComputedValue::Filter(blur),
      MakeTransitionMeasureContext());

  ASSERT_TRUE(converted.has_value());
  ASSERT_TRUE(converted->IsArray());
  auto array = converted->GetArray();
  ASSERT_EQ(array->size(), 3U);
  EXPECT_EQ(array->get(starlight::FilterData::kIndexType).Number(),
            static_cast<int>(starlight::FilterType::kBlur));
  EXPECT_FLOAT_EQ(array->get(starlight::FilterData::kIndexAmount).Number(),
                  20.f);
  EXPECT_EQ(array->get(starlight::FilterData::kIndexUnit).Number(),
            static_cast<int>(CSSValuePattern::NUMBER));

  starlight::ComputedCSSStyle round_trip_style{1.f, 1.f};
  ASSERT_TRUE(round_trip_style.SetValue(kPropertyIDFilter, *converted));
  ASSERT_TRUE(round_trip_style.GetFilterData());
  EXPECT_EQ(round_trip_style.GetFilterData()->type,
            starlight::FilterType::kBlur);
  EXPECT_EQ(round_trip_style.GetFilterData()->amount.GetType(),
            starlight::NLengthType::kNLengthUnit);
  EXPECT_FLOAT_EQ(round_trip_style.GetFilterData()->amount.GetRawValue(), 20.f);
}

TEST_F(CSSTransitionManagerTest,
       NewPipelineCreatesBoxShadowTransitionKeyframes) {
  auto test_element = InitElement();
  auto test_manager = InitTestTransitionManager(test_element.get());

  starlight::ComputedCSSStyle previous_base_style{1.f, 1.f};
  starlight::ComputedCSSStyle previous_final_style{1.f, 1.f};
  starlight::ComputedCSSStyle new_base_style{1.f, 1.f};
  SetTransitionProperties(new_base_style,
                          {starlight::AnimationPropertyType::kBoxShadow});

  ASSERT_TRUE(previous_base_style.SetValue(
      tasm::kPropertyIDBoxShadow,
      MakeBoxShadowValue(0.f, 0.f, 0.f, 0.f, 0x80000000)));
  ASSERT_TRUE(previous_final_style.SetValue(
      tasm::kPropertyIDBoxShadow,
      MakeBoxShadowValue(4.f, 2.f, 6.f, 1.f, 0x80000000)));
  ASSERT_TRUE(new_base_style.SetValue(
      tasm::kPropertyIDBoxShadow,
      MakeBoxShadowValue(16.f, 12.f, 20.f, 4.f, 0x80000000)));

  tasm::StyleMap empty_layout_only_styles;
  test_manager->UpdateTransitionsForNewPipeline(
      previous_base_style, previous_final_style, new_base_style,
      empty_layout_only_styles, empty_layout_only_styles);

  const base::String transition_name("box-shadow");
  EXPECT_TRUE(test_manager->animations_map().count(transition_name));

  const auto* start = FindTransitionKeyframeValue(
      test_manager.get(), transition_name, 0.f, tasm::kPropertyIDBoxShadow);
  ASSERT_NE(nullptr, start);
  ASSERT_TRUE(start->IsArray());
  EXPECT_FLOAT_EQ(4.f, GetBoxShadowLength(*start, "h_offset"));
  EXPECT_FLOAT_EQ(2.f, GetBoxShadowLength(*start, "v_offset"));
  EXPECT_FLOAT_EQ(6.f, GetBoxShadowLength(*start, "blur"));
  EXPECT_FLOAT_EQ(1.f, GetBoxShadowLength(*start, "spread"));
  EXPECT_EQ(0x80000000u, GetBoxShadowColor(*start));

  const auto* end = FindTransitionKeyframeValue(
      test_manager.get(), transition_name, 1.f, tasm::kPropertyIDBoxShadow);
  ASSERT_NE(nullptr, end);
  ASSERT_TRUE(end->IsArray());
  EXPECT_FLOAT_EQ(16.f, GetBoxShadowLength(*end, "h_offset"));
  EXPECT_FLOAT_EQ(12.f, GetBoxShadowLength(*end, "v_offset"));
  EXPECT_FLOAT_EQ(20.f, GetBoxShadowLength(*end, "blur"));
  EXPECT_FLOAT_EQ(4.f, GetBoxShadowLength(*end, "spread"));
  EXPECT_EQ(0x80000000u, GetBoxShadowColor(*end));
}

TEST_F(CSSTransitionManagerTest, ConvertsCanonicalVisibilityEnumForTransition) {
  auto converted = animation::ConvertCanonicalComputedValueForTransition(
      kPropertyIDVisibility,
      starlight::CanonicalComputedValue::Enum(
          static_cast<int32_t>(starlight::VisibilityType::kHidden)),
      MakeTransitionMeasureContext());

  ASSERT_TRUE(converted.has_value());
  EXPECT_TRUE(converted->IsEnum());
  EXPECT_EQ(converted->AsNumber(),
            static_cast<int32_t>(starlight::VisibilityType::kHidden));
}

TEST_F(CSSTransitionManagerTest, setTransitionData) {
  auto test_element = InitElement();
  auto test_manager = InitTestTransitionManager(test_element.get());
  starlight::TransitionData transition_data =
      InitTransitionData(starlight::AnimationPropertyType::kOpacity, 2000, 100,
                         starlight::TimingFunctionData());
  test_manager->setTransitionData(transition_data);
  // animation data check
  EXPECT_TRUE(test_manager->animation_data().size() == 0);
  // transition data check
  EXPECT_TRUE(test_manager->transition_data().count(
      static_cast<unsigned int>(starlight::AnimationPropertyType::kOpacity)));

  EXPECT_TRUE(test_manager->NeedsTransition(kPropertyIDOpacity));

  // Transition ALL Check
  transition_data =
      InitTransitionData(starlight::AnimationPropertyType::kAll, 3000, 500,
                         starlight::TimingFunctionData());
  test_manager->setTransitionData(transition_data);
  // animation data check
  EXPECT_TRUE(test_manager->animation_data().size() == 0);
  // transition data check
  EXPECT_TRUE(test_manager->transition_data().count(
      static_cast<unsigned int>(starlight::AnimationPropertyType::kOpacity)));
  EXPECT_TRUE(test_manager->transition_data().size() ==
              animation::GetPropertyIDToAnimationPropertyTypeMap().size());
  const auto& transition_props_map =
      animation::GetPropertyIDToAnimationPropertyTypeMap();
  for (const auto& iterator : transition_props_map) {
    EXPECT_TRUE(test_manager->NeedsTransition(iterator.first));
    auto& ani_data =
        test_manager
            ->transition_data()[static_cast<unsigned int>(iterator.second)];
    EXPECT_TRUE(ani_data.name.IsEqual(
        animation::ConvertAnimationPropertyTypeToString(iterator.second)));
    EXPECT_TRUE(ani_data.duration == 3000);
    EXPECT_TRUE(ani_data.delay == 500);
  }
}

TEST_F(CSSTransitionManagerTest, NoNeedUpdateExistingAnimator) {
  auto test_element = InitElement();
  auto test_manager = InitTestTransitionManager(test_element.get());
  starlight::TransitionData transition_data =
      InitTransitionData(starlight::AnimationPropertyType::kOpacity, 2000, 0,
                         starlight::TimingFunctionData());
  test_manager->setTransitionData(transition_data);
  test_manager->element()->RecordElementPreviousStyle(
      tasm::kPropertyIDOpacity, tasm::CSSValue(0.5, CSSValuePattern::NUMBER));
  test_manager->ConsumeCSSProperty(tasm::kPropertyIDOpacity,
                                   tasm::CSSValue(1, CSSValuePattern::NUMBER));
  // Animation map check
  EXPECT_TRUE(test_manager->animations_map().count(base::String("opacity")));
  EXPECT_EQ(
      animation::Animation::Origin::kCSSTransition,
      test_manager->animations_map()[base::String("opacity")]->GetOrigin());
  starlight::AnimationData& opacity_animation_data =
      test_manager->animations_map()[base::String("opacity")]
          ->get_animation_data();
  EXPECT_TRUE(opacity_animation_data.name.IsEqual("opacity"));
  EXPECT_TRUE(opacity_animation_data.duration == 2000);
  EXPECT_TRUE(opacity_animation_data.delay == 0);

  // Transition ALL Check
  transition_data =
      InitTransitionData(starlight::AnimationPropertyType::kAll, 3000, 0,
                         starlight::TimingFunctionData());
  test_manager->setTransitionData(transition_data);
  // Animation map check
  EXPECT_TRUE(test_manager->animations_map().count(base::String("opacity")));
  opacity_animation_data =
      test_manager->animations_map()[base::String("opacity")]
          ->get_animation_data();
  EXPECT_TRUE(opacity_animation_data.name.IsEqual("opacity"));
  EXPECT_TRUE(opacity_animation_data.duration == 2000);
  EXPECT_TRUE(opacity_animation_data.delay == 0);
}

TEST_F(CSSTransitionManagerTest, HasActiveTransition) {
  auto test_element = InitElement();
  auto test_manager = InitTestTransitionManager(test_element.get());
  starlight::TransitionData transition_data =
      InitTransitionData(starlight::AnimationPropertyType::kOpacity, 2000, 0,
                         starlight::TimingFunctionData());
  test_manager->setTransitionData(transition_data);

  EXPECT_FALSE(test_manager->HasActiveTransition(tasm::kPropertyIDOpacity));

  test_manager->element()->RecordElementPreviousStyle(
      tasm::kPropertyIDOpacity, tasm::CSSValue(0.5, CSSValuePattern::NUMBER));
  test_manager->ConsumeCSSProperty(tasm::kPropertyIDOpacity,
                                   tasm::CSSValue(1, CSSValuePattern::NUMBER));
  EXPECT_TRUE(test_manager->HasActiveTransition(tasm::kPropertyIDOpacity));
  EXPECT_FALSE(test_manager->HasActiveTransition(tasm::kPropertyIDWidth));

  test_manager->animations_map()[base::String("opacity")]->Stop();
  EXPECT_FALSE(test_manager->HasActiveTransition(tasm::kPropertyIDOpacity));
}

TEST_F(CSSTransitionManagerTest, ConsumeCSSPropertyForActiveTransition) {
  auto test_element = InitElement();
  auto test_manager = InitTestTransitionManager(test_element.get());
  starlight::TransitionData transition_data =
      InitTransitionData(starlight::AnimationPropertyType::kOpacity, 2000, 0,
                         starlight::TimingFunctionData());
  test_manager->setTransitionData(transition_data);

  test_manager->element()->RecordElementPreviousStyle(
      tasm::kPropertyIDOpacity, tasm::CSSValue(0.5, CSSValuePattern::NUMBER));
  test_manager->ConsumeCSSProperty(tasm::kPropertyIDOpacity,
                                   tasm::CSSValue(1, CSSValuePattern::NUMBER));
  auto old_animation = test_manager->animations_map()[base::String("opacity")];
  ASSERT_NE(nullptr, old_animation);

  EXPECT_TRUE(test_manager->ConsumeCSSPropertyForActiveTransition(
      tasm::kPropertyIDOpacity, tasm::CSSValue(1, CSSValuePattern::NUMBER)));
  EXPECT_EQ(old_animation,
            test_manager->animations_map()[base::String("opacity")]);
  EXPECT_EQ(old_animation->GetState(), animation::Animation::State::kPlay);

  test_manager->element()->RecordElementPreviousStyle(
      tasm::kPropertyIDOpacity, tasm::CSSValue(0.75, CSSValuePattern::NUMBER));
  EXPECT_TRUE(test_manager->ConsumeCSSPropertyForActiveTransition(
      tasm::kPropertyIDOpacity, tasm::CSSValue(0.25, CSSValuePattern::NUMBER)));
  auto new_animation = test_manager->animations_map()[base::String("opacity")];
  ASSERT_NE(nullptr, new_animation);
  EXPECT_NE(old_animation, new_animation);
  EXPECT_EQ(old_animation->GetState(), animation::Animation::State::kStop);
  EXPECT_EQ(new_animation->GetState(), animation::Animation::State::kPlay);

  const auto* opacity_start =
      FindTransitionKeyframeValue(test_manager.get(), base::String("opacity"),
                                  0.f, tasm::kPropertyIDOpacity);
  ASSERT_NE(nullptr, opacity_start);
  EXPECT_EQ(*opacity_start, tasm::CSSValue(0.75, CSSValuePattern::NUMBER));
  const auto* opacity_end =
      FindTransitionKeyframeValue(test_manager.get(), base::String("opacity"),
                                  1.f, tasm::kPropertyIDOpacity);
  ASSERT_NE(nullptr, opacity_end);
  EXPECT_EQ(*opacity_end, tasm::CSSValue(0.25, CSSValuePattern::NUMBER));

  // Tick only the replacement, then preserve its request for the next frame.
  const auto old_start_time = old_animation->start_time_;
  auto frame_time = fml::TimePoint::Now();
  test_manager->TickAllAnimation(frame_time);
  EXPECT_EQ(old_animation->start_time_, old_start_time);
  EXPECT_EQ(new_animation->start_time_, frame_time);
  test_manager->has_been_ticked_ = false;
  frame_time = frame_time + fml::TimeDelta::FromMilliseconds(10);
  test_manager->TickAllAnimation(frame_time);
  EXPECT_TRUE(test_manager->has_been_ticked());
}

TEST_F(CSSTransitionManagerTest, HasTwoSameAnimation) {
  auto test_element = InitElement();
  auto test_manager = InitTestTransitionManager(test_element.get());
  // Create transition data with two opacity entries
  starlight::TransitionData transition_data;
  transition_data.properties.push_back(
      starlight::AnimationPropertyType::kOpacity);
  transition_data.durations.push_back(2000);
  transition_data.delays.push_back(0);
  transition_data.timing_funcs.emplace_back();

  // Second entry with same property
  transition_data.properties.push_back(
      starlight::AnimationPropertyType::kOpacity);
  transition_data.durations.push_back(3000);
  transition_data.delays.push_back(100);
  transition_data.timing_funcs.emplace_back();

  test_manager->setTransitionData(transition_data);
  test_manager->element()->RecordElementPreviousStyle(
      tasm::kPropertyIDOpacity, tasm::CSSValue(0.5, CSSValuePattern::NUMBER));
  test_manager->ConsumeCSSProperty(tasm::kPropertyIDOpacity,
                                   tasm::CSSValue(1, CSSValuePattern::NUMBER));
  // Animation map check
  EXPECT_TRUE(test_manager->animations_map().count(base::String("opacity")));
  starlight::AnimationData& opacity_animation_data =
      test_manager->animations_map()[base::String("opacity")]
          ->get_animation_data();
  EXPECT_TRUE(opacity_animation_data.name.IsEqual("opacity"));
  // Second entry wins
  EXPECT_TRUE(opacity_animation_data.duration == 3000);
  EXPECT_TRUE(opacity_animation_data.delay == 100);
  // transition data check
  EXPECT_TRUE(test_manager->transition_data().count(
      static_cast<unsigned int>(starlight::AnimationPropertyType::kOpacity)));
  auto& opacity_transition_data =
      test_manager->transition_data()[static_cast<unsigned int>(
          starlight::AnimationPropertyType::kOpacity)];
  EXPECT_TRUE(opacity_transition_data.name.IsEqual("opacity"));
  EXPECT_TRUE(opacity_transition_data.duration == 3000);
  EXPECT_TRUE(opacity_transition_data.delay == 100);
}

TEST_F(CSSTransitionManagerTest, ClearEffect) {
  {
    // #1
    auto test_element = InitElement();
    auto test_manager = InitTestTransitionManager(test_element.get());
    starlight::TransitionData transition_data =
        InitTransitionData(starlight::AnimationPropertyType::kOpacity, 2000, 0,
                           starlight::TimingFunctionData());
    test_manager->setTransitionData(transition_data);
    test_manager->element()->RecordElementPreviousStyle(
        tasm::kPropertyIDOpacity, tasm::CSSValue(0.5, CSSValuePattern::NUMBER));
    test_manager->ConsumeCSSProperty(
        tasm::kPropertyIDOpacity, tasm::CSSValue(1, CSSValuePattern::NUMBER));
    EXPECT_TRUE(test_manager->animations_map().count(base::String("opacity")));
    transition_data = starlight::TransitionData();
    test_manager->setTransitionData(transition_data);
    EXPECT_TRUE(test_manager->GetClearEffectAnimationName() == "opacity");
  }

  {
    // #2
    auto test_element = InitElement();
    auto test_manager = InitTestTransitionManager(test_element.get());
    starlight::TransitionData transition_data =
        InitTransitionData(starlight::AnimationPropertyType::kOpacity, 2000, 0,
                           starlight::TimingFunctionData());
    test_manager->setTransitionData(transition_data);
    test_manager->element()->RecordElementPreviousStyle(
        tasm::kPropertyIDOpacity, tasm::CSSValue(0.5, CSSValuePattern::NUMBER));
    test_manager->ConsumeCSSProperty(
        tasm::kPropertyIDOpacity, tasm::CSSValue(1, CSSValuePattern::NUMBER));
    EXPECT_TRUE(test_manager->animations_map().count(base::String("opacity")));
    test_manager->ConsumeCSSProperty(
        tasm::kPropertyIDOpacity, tasm::CSSValue(0.8, CSSValuePattern::NUMBER));
    EXPECT_TRUE(test_manager->animations_map().count(base::String("opacity")));
    // If a transition animation is replaced by another identical transition
    // animation (both animate the same properties), then this transition
    // animation does not require applying the end effect.
    EXPECT_TRUE(test_manager->GetClearEffectAnimationName().empty());
  }

  {
    // #3
    auto test_element = InitElement();
    auto test_manager = InitTestTransitionManager(test_element.get());
    starlight::TransitionData transition_data =
        InitTransitionData(starlight::AnimationPropertyType::kLeft, 2000, 0,
                           starlight::TimingFunctionData());
    test_manager->setTransitionData(transition_data);
    test_manager->element()->RecordElementPreviousStyle(
        tasm::kPropertyIDLeft, tasm::CSSValue(0, CSSValuePattern::NUMBER));
    test_manager->ConsumeCSSProperty(
        tasm::kPropertyIDLeft, tasm::CSSValue(1, CSSValuePattern::NUMBER));
    EXPECT_TRUE(test_manager->animations_map().count(base::String("left")));
    test_manager->ConsumeCSSProperty(tasm::kPropertyIDLeft, tasm::CSSValue());
    EXPECT_TRUE(!test_manager->animations_map().count(base::String("left")));
    // If a transition animation is replaced by another identical transition
    // animation (both animate the same properties), then this transition
    // animation does not require applying the end effect.
    EXPECT_TRUE(test_manager->GetClearEffectAnimationName() == "left");
  }
}

TEST_F(CSSTransitionManagerTest,
       LegacyStylingCommitsTargetsForRoutedTransitions) {
  manager->enable_new_styling_pipeline_ = false;
  auto element = InitRoutedElement();
  element->SetJSEventHandler("transitioncancel", "bindEvent", "onCancel");
  element->dirty_ &= ~Element::kDirtyCreated;
  element->parsed_styles_map_ =
      UnitHandler::Process(kPropertyIDAnimationName, lepus::Value("none"), {});
  element->ConsumeStyle(element->parsed_styles_map_, nullptr);
  auto make_styles = [](float opacity, const char* transform) {
    auto styles =
        UnitHandler::Process(kPropertyIDTransform, lepus::Value(transform), {});
    styles.emplace(kPropertyIDOpacity,
                   CSSValue(opacity, CSSValuePattern::NUMBER));
    return styles;
  };
  element->ConsumeStyle(make_styles(0.2f, "translateX(0px)"), nullptr);
  element->css_transition_manager_ =
      std::make_unique<animation::CSSTransitionManager>(element.get());
  auto& transition = *element->css_transition_manager_;
  auto& computed = *element->computed_css_style();
  SetTransitionProperties(computed,
                          {starlight::AnimationPropertyType::kOpacity,
                           starlight::AnimationPropertyType::kTransform});
  transition.setTransitionData(computed.transition_data());

  const auto target = make_styles(0.8f, "translateX(100px)");
  element->ConsumeStyle(target, nullptr);
  ASSERT_TRUE(element->HasPendingPlatformAnimationCommands());
  const auto& commands = *element->platform_animation_commands_;
  ASSERT_EQ(commands.size(), 2u);
  EXPECT_EQ(commands.front().type, Command::kHandoff);
  EXPECT_EQ(commands.back().type, Command::kHandoff);
  EXPECT_TRUE(transition.HasRoutedTransition(kPropertyIDOpacity));
  EXPECT_TRUE(transition.HasRoutedTransition(kPropertyIDTransform));
  EXPECT_FLOAT_EQ(computed.GetOpacity(), 0.8f);
  const auto& resolved = computed.GetResolvedValues();
  ASSERT_TRUE(resolved.contains(kPropertyIDTransform));
  EXPECT_EQ(resolved.find(kPropertyIDTransform)->second,
            target.find(kPropertyIDTransform)->second);

  element->ConsumeStyle(target, nullptr);
  EXPECT_EQ(commands.size(), 2u);

  const auto& old_opacity = commands.front().name.IsEqual("opacity")
                                ? commands.front()
                                : commands.back();
  auto old_playback = old_opacity.playback;
  ASSERT_TRUE(old_playback);
  const auto old_executor = old_opacity.executor;
  element->ConsumeStyle(
      {{kPropertyIDOpacity, CSSValue(0.7f, CSSValuePattern::NUMBER)}}, nullptr);
  ASSERT_EQ(commands.size(), 3u);
  EXPECT_EQ(commands.back().type, Command::kUpdate);
  using Event = gfx::AnimationPlaybackState::EventState;
  old_playback->ClaimEvent(old_executor, Event::kFinished);
  EXPECT_TRUE(transition.HasRoutedTransition(kPropertyIDOpacity));
  ASSERT_TRUE(commands.back().playback);
  commands.back().playback->ClaimEvent(commands.back().executor,
                                       Event::kFinished);
  EXPECT_FALSE(transition.HasRoutedTransition(kPropertyIDOpacity));

  EXPECT_TRUE(element->CanRouteLegacyTransition(kPropertyIDOpacity));
  computed.animation_data().emplace_back().name = base::String("imperative");
  EXPECT_FALSE(element->CanRouteLegacyTransition(kPropertyIDOpacity));

  element->UpdateFinalStyleMap(UnitHandler::Process(
      kPropertyIDTransformOrigin, lepus::Value("0px 0px"), {}));
  element->FlushAnimatedStyle();
  ASSERT_EQ(commands.size(), 4u);
  EXPECT_EQ(commands.back().type, Command::kDetach);
  ASSERT_TRUE(commands.back().transition_snapshot);
  EXPECT_TRUE(commands.back().transition_snapshot->keep_platform_effect());

  transition.UpdatePlatformTransitionKeyframeOverrides(UnitHandler::Process(
      kPropertyIDTransform, lepus::Value("translateX(50px)"), {}));
  ASSERT_EQ(commands.size(), 5u);
  EXPECT_EQ(commands.back().type, Command::kDetach);
  EXPECT_FALSE(commands.back().transition_snapshot);

  transition.setTransitionData({});
  ASSERT_EQ(commands.size(), 6u);
  EXPECT_EQ(commands.back().type, Command::kCancel);
}

class RoutedOpacityTest : public CSSTransitionManagerTest,
                          public ::testing::WithParamInterface<bool> {
  void SetUp() override {
    CSSTransitionManagerTest::SetUp();
    painting_context->use_android_backend = GetParam();
  }
};

INSTANTIATE_TEST_SUITE_P(Platform, RoutedOpacityTest, ::testing::Bool());

TEST_P(RoutedOpacityTest, RespectsExplicitAnimatorSelection) {
  if constexpr (GetOSType() == OSType::kHarmony) {
    GTEST_SKIP() << "Harmony always uses the new animator";
  }
  manager->GetConfig()->SetEnableNewAnimator(TernaryBool::FALSE_VALUE);
  ASSERT_TRUE(InitRoutedElement()->use_cpp_animation_builder());
  manager->SetEnableSimpleStyle(true);
  for (const auto* tag : {"image", "text"}) {
    auto target = manager->CreateFiberElement(tag);
    EXPECT_TRUE(target->supports_platform_animation_routing());
  }
  manager->SetEnableSimpleStyle(false);
  manager->GetConfig()->SetEnableNewAnimator(TernaryBool::TRUE_VALUE);
  for (const auto& value : {lepus::Value(false), lepus::Value("false")}) {
    auto element = InitRoutedElement();
    ASSERT_TRUE(element->supports_platform_animation_routing());
    element->SetAttribute(base::String("enable-new-animator"), value);
    element->ConsumeAllAttributes();
    EXPECT_FALSE(element->use_cpp_animation_builder());
    auto& style = *element->computed_css_style();
    SetTransitionProperties(style,
                            {starlight::AnimationPropertyType::kOpacity});
    style.animation_data().emplace_back().name = base::String("fade");
    element->has_transition_props_changed_ = true;
    element->has_keyframe_props_changed_ = true;
    bool update = false;
    element->FinalizeAnimationPropsChange(update);
    ASSERT_TRUE(element->prop_bundle_);
    EXPECT_TRUE(element->prop_bundle_->Contains("animation"));
    EXPECT_TRUE(element->prop_bundle_->Contains("transition"));
    EXPECT_FALSE(element->HasPendingPlatformAnimationCommands());
  }
}

TEST_F(CSSTransitionManagerTest, AndroidRoutesTransformAndMultiTrackKeyframes) {
  if constexpr (GetOSType() == OSType::kHarmony) {
    GTEST_SKIP();
  }
  painting_context->use_android_backend = true;
  manager->SetInspectorAnimationObserver(
      std::make_shared<InspectorAnimationObserver>());
  manager->GetConfig()->SetEnableNewAnimator(TernaryBool::TRUE_VALUE);
  auto element = InitRoutedElement();
  animation::CSSTransitionManager transition(element.get());
  auto shift = MakeTransformTransitionStyle("translateX(80px)", "500px");
  auto turn = MakeTransformTransitionStyle("rotateX(60deg)", "500px");
  UpdateTransition(transition, shift, turn);
  ASSERT_TRUE(transition.HasRoutedTransition(kPropertyIDTransform));
  UpdateTransition(transition, turn,
                   MakeTransformTransitionStyle("rotateY(90deg)", "500px"));
  EXPECT_EQ(element->platform_animation_commands_->back().type,
            Command::kUpdate);

  auto target = InitRoutedElement();
  target->SetJSEventHandler("animationiteration", "bindEvent", "onIteration");
  auto& keyframe =
      target->computed_css_style()->animation_data().emplace_back();
  keyframe.name = base::String("both");
  keyframe.duration = 1000;
  keyframe.iteration_count = 3;
  keyframe.timing_func.timing_func = starlight::TimingFunctionType::kSteps;
  keyframe.timing_func.x1 = 4;
  keyframe.timing_func.steps_type = starlight::StepsType::kEnd;
  auto frames = lepus::Dictionary::Create();
  for (const bool end : {false, true}) {
    auto frame = lepus::Dictionary::Create();
    frame->SetValue("opacity", lepus::Value(end ? 0.4 : 0.6));
    frame->SetValue("transform",
                    lepus::Value(end ? "rotateX(45deg)" : "rotateX(0deg)"));
    frames->SetValue(end ? "100" : "0", lepus::Value(frame));
  }
  starlight::CSSStyleUtils::UpdateCSSKeyframes(
      *target->keyframes_map_, keyframe.name, lepus::Value(frames),
      manager->GetCSSParserConfigs());
  target->has_keyframe_props_changed_ = true;
  target->HandleKeyframePropsChange();
  auto commands = target->platform_animation_commands_;
  ASSERT_TRUE(commands && !commands->empty());
  EXPECT_EQ(commands->back().kind, gfx::AnimationKind::kKeyframe);
  EXPECT_EQ(commands->back().properties.size(), 2u);
  target->CheckNewAnimatorAttr(base::String("enable-new-animator"),
                               lepus::Value(false));
  EXPECT_EQ(commands->back().type, Command::kCancel);
  EXPECT_FALSE(target->HasRoutedAnimation());
}

TEST_P(RoutedOpacityTest, OpacitySwitchesExecutor) {
  if constexpr (GetOSType() == OSType::kHarmony) {
    GTEST_SKIP();
  }
  enum class Path { kOptOut, kLegacy, kNewPipeline };
  for (auto path : {Path::kOptOut, Path::kLegacy, Path::kNewPipeline}) {
    auto element = InitRoutedElement();
    element->dirty_ &= ~Element::kDirtyCreated;
    element->css_transition_manager_ =
        std::make_unique<animation::CSSTransitionManager>(element.get());
    auto& transition = *element->css_transition_manager_;
    const long delay = path == Path::kNewPipeline ? -250 : 0;
    transition.setTransitionData(InitTransitionData(
        starlight::AnimationPropertyType::kOpacity, 1000, delay, {}));
    const CSSValue target(0.2f, CSSValuePattern::NUMBER);
    transition.ConsumeCSSProperty(kPropertyIDOpacity, target);
    ASSERT_TRUE(transition.HasRoutedTransition(kPropertyIDOpacity));
    if (path == Path::kOptOut) {
      EXPECT_TRUE(element->HasRoutedAnimation());
      EXPECT_FALSE(element->TendToFlatten());
      auto commands = element->platform_animation_commands_;
      element->CheckNewAnimatorAttr(base::String("enable-new-animator"),
                                    lepus::Value(false));
      EXPECT_EQ(commands->back().type, Command::kCancel);
      EXPECT_FALSE(element->HasPendingPlatformAnimationCommands());
    } else {
      transition.UpdatePlatformTransitionKeyframeOverrides(
          {{kPropertyIDOpacity, target}});
      auto snapshot =
          element->platform_animation_commands_->back().transition_snapshot;
      ASSERT_TRUE(snapshot);
      auto frame = fml::TimePoint::Now();
      snapshot->PublishOpacity(
          1.f, {frame - fml::TimeDelta::FromMilliseconds(500 + delay), true});
      for (int elapsed : {0, 250, 750}) {
        auto time = frame + fml::TimeDelta::FromMilliseconds(elapsed);
        if (path == Path::kLegacy) {
          transition.TickAllAnimation(time);
        } else {
          transition.CollectTransitionUpdatesForNewPipeline(time);
        }
        EXPECT_EQ(transition.HasActiveTransition(kPropertyIDOpacity),
                  elapsed < 500);
      }
    }
    EXPECT_FALSE(transition.HasRoutedTransition(kPropertyIDOpacity));
  }
}

TEST_P(RoutedOpacityTest, RoutesTransitionWithNegativeDelay) {
  auto element = InitRoutedElement();
  auto from = MakeTransformTransitionStyle("translateX(0px)");
  auto to = MakeTransformTransitionStyle("translateX(80px)");
  for (long delay : {-2001L, -2000L, -500L}) {
    animation::CSSTransitionManager manager(element.get());
    to.transition_data().delays.front() = delay;
    UpdateTransition(manager, from, to);
    ASSERT_EQ(manager.HasRoutedTransition(kPropertyIDTransform), delay > -2000);
    if (delay > -2000) {
      const auto& cmd = element->platform_animation_commands_->back();
      EXPECT_EQ(cmd.animation_data.delay, delay);
      cmd.playback->ClaimEvent(
          cmd.executor, gfx::AnimationPlaybackState::EventState::kCanceled);
      EXPECT_FALSE(manager.HasRoutedTransition(kPropertyIDTransform));
    }
  }
}

TEST_P(RoutedOpacityTest,
       LegacyStylingSamplesFallbackBeforeReleasingPlatformTransition) {
  manager->enable_new_styling_pipeline_ = false;
  auto element = InitRoutedElement();
  element->dirty_ &= ~Element::kDirtyCreated;
  animation::CSSTransitionManager transition(element.get());
  auto data = InitTransitionData(starlight::AnimationPropertyType::kOpacity,
                                 2000, 0, {});
  auto opacity = [](float value) {
    return CSSValue(value, CSSValuePattern::NUMBER);
  };
  element->RecordElementPreviousStyle(kPropertyIDOpacity, opacity(0.2f));
  transition.setTransitionData(data);
  EXPECT_FALSE(
      transition.ConsumeCSSProperty(kPropertyIDOpacity, opacity(0.8f)));
  ASSERT_TRUE(transition.HasRoutedTransition(kPropertyIDOpacity));
  element->RecordElementPreviousStyle(kPropertyIDOpacity, opacity(0.8f));

  data.timing_funcs.front().timing_func = starlight::TimingFunctionType::kSteps;
  data.timing_funcs.front().x1 = 4;
  data.delays.front() = 100;
  transition.setTransitionData(data);
  EXPECT_FALSE(
      transition.ConsumeCSSProperty(kPropertyIDOpacity, opacity(0.6f)));
  const auto& commands = *element->platform_animation_commands_;
  ASSERT_EQ(commands.size(), 2u);
  auto snapshot = commands.back().transition_snapshot;
  ASSERT_TRUE(snapshot);
  auto frame = fml::TimePoint::FromTicks(1000000000);
  transition.TickAllAnimation(frame);
  EXPECT_EQ(commands.size(), 2u);

  snapshot->PublishOpacity(0.3f);
  transition.TickAllAnimation(frame);
  ASSERT_EQ(commands.size(), 3u);
  EXPECT_EQ(commands.back().type, Command::kDetach);
  EXPECT_FALSE(commands.back().transition_snapshot);
  EXPECT_FALSE(transition.HasRoutedTransition(kPropertyIDOpacity));
  ASSERT_TRUE(element->final_animator_map_.has_value());
  ASSERT_TRUE(element->final_animator_map_->contains(kPropertyIDOpacity));
  EXPECT_FLOAT_EQ(
      element->final_animator_map_->at(kPropertyIDOpacity).GetNumber(), 0.3f);
}

TEST_F(CSSTransitionManagerTest,
       LegacyStylingResolvesKeyframeFillAfterHandoff) {
  manager->enable_new_styling_pipeline_ = false;
  manager->enable_animation_forward_update_preservation_ = false;
  for (const auto [remove_keyframe, has_capture] :
       {std::pair{false, false}, std::pair{false, true}, std::pair{true, false},
        std::pair{true, true}}) {
    SCOPED_TRACE(remove_keyframe);
    SCOPED_TRACE(has_capture);
    auto element = InitRoutedElement();
    element->dirty_ &= ~Element::kDirtyCreated;
    element->ConsumeStyle(
        {{kPropertyIDOpacity, CSSValue(0.2f, CSSValuePattern::NUMBER)}},
        nullptr);
    element->css_transition_manager_ =
        std::make_unique<animation::CSSTransitionManager>(element.get());
    auto& transition = *element->css_transition_manager_;
    transition.setTransitionData(InitTransitionData(
        starlight::AnimationPropertyType::kOpacity, 2000, 0, {}));
    auto& authored = element->parsed_styles_map_;
    authored.emplace(kPropertyIDOpacity,
                     CSSValue(0.8f, CSSValuePattern::NUMBER));
    element->ConsumeStyle(authored, nullptr);
    ASSERT_TRUE(element->HasPendingPlatformAnimationCommands());
    const auto& commands = *element->platform_animation_commands_;
    ASSERT_EQ(commands.size(), 1u);
    ASSERT_EQ(commands.front().type, Command::kHandoff);

    auto& computed = *element->computed_css_style();
    auto& animation_data = computed.animation_data();
    auto& keyframe = animation_data.emplace_back();
    keyframe.name = base::String("fade");
    keyframe.duration = 0;
    keyframe.fill_mode = starlight::AnimationFillModeType::kForwards;
    auto frames = lepus::Dictionary::Create();
    for (const bool end : {false, true}) {
      auto frame = lepus::Dictionary::Create();
      frame->SetValue("opacity", lepus::Value(end ? 0.4 : 0.6));
      frames->SetValue(end ? "100" : "0", lepus::Value(frame));
    }
    starlight::CSSStyleUtils::UpdateCSSKeyframes(
        *element->keyframes_map_, keyframe.name, lepus::Value(frames),
        manager->GetCSSParserConfigs());
    element->has_keyframe_props_changed_ = true;
    element->HandleKeyframePropsChange();
    const auto& keyframes = element->css_keyframe_manager_->animations_map_;
    auto finished = keyframes.find(keyframe.name);
    ASSERT_NE(finished, keyframes.end());
    ASSERT_EQ(finished->second->GetState(), animation::Animation::State::kStop);
    ASSERT_EQ(commands.size(), 2u);
    auto snapshot = commands.back().transition_snapshot;
    ASSERT_TRUE(snapshot && snapshot->capture_timeline());
    EXPECT_FLOAT_EQ(computed.GetOpacity(), 0.4f);

    if (remove_keyframe) {
      animation_data.clear();
      element->has_keyframe_props_changed_ = true;
      element->HandleKeyframePropsChange();
    }
    if (has_capture) {
      const auto start_time =
          fml::TimePoint::Now() - fml::TimeDelta::FromMilliseconds(200);
      snapshot->PublishOpacity(remove_keyframe ? 0.8f : 0.2f,
                               {start_time, true});
    } else {
      snapshot->Publish();
    }
    auto frame = fml::TimePoint::FromTicks(1000000000);
    transition.TickAllAnimation(frame);
    element->FlushAnimatedStyle();
    EXPECT_FALSE(transition.HasRoutedTransition(kPropertyIDOpacity));
    EXPECT_EQ(transition.HasActiveTransition(kPropertyIDOpacity),
              has_capture && !remove_keyframe);
    EXPECT_FLOAT_EQ(computed.GetOpacity(), remove_keyframe ? 0.8f : 0.4f);
    if (has_capture && !remove_keyframe) {
      transition.setTransitionData({});
      EXPECT_FALSE(transition.HasActiveTransition(kPropertyIDOpacity));
      EXPECT_FLOAT_EQ(computed.GetOpacity(), 0.4f);
    }
  }
}

TEST_F(CSSTransitionManagerTest, LegacyStylingSupersedesPendingPresentation) {
  manager->enable_new_styling_pipeline_ = false;
  auto element = InitRoutedElement();
  element->dirty_ &= ~Element::kDirtyCreated;
  animation::CSSTransitionManager transition(element.get());
  auto data = InitTransitionData(starlight::AnimationPropertyType::kOpacity,
                                 2000, 0, {});
  auto opacity = [](float value) {
    return CSSValue(value, CSSValuePattern::NUMBER);
  };
  element->RecordElementPreviousStyle(kPropertyIDOpacity, opacity(0.2f));
  transition.setTransitionData(data);
  transition.ConsumeCSSProperty(kPropertyIDOpacity, opacity(0.8f));
  ASSERT_TRUE(transition.HasRoutedTransition(kPropertyIDOpacity));
  data.timing_funcs.front().timing_func = starlight::TimingFunctionType::kSteps;
  data.timing_funcs.front().x1 = 4;
  data.timing_funcs.front().steps_type = starlight::StepsType::kEnd;
  transition.setTransitionData(data);
  transition.ConsumeCSSProperty(kPropertyIDOpacity, opacity(0.6f));
  auto snapshot =
      element->platform_animation_commands_->back().transition_snapshot;
  ASSERT_TRUE(snapshot && !snapshot->capture_timeline());
  transition.UpdatePlatformTransitionKeyframeOverrides(
      {{kPropertyIDOpacity, opacity(0.4f)}});

  StyleMap unrelated{{kPropertyIDWidth, CSSValue(50, CSSValuePattern::PX)}};
  transition.ApplyPendingPlatformFallbackStyles(unrelated, true);
  EXPECT_FALSE(unrelated.contains(kPropertyIDOpacity));
  EXPECT_TRUE(transition.ConsumeCSSProperty(kPropertyIDOpacity, opacity(0.5f)));
  snapshot->PublishOpacity(0.3f);
  auto frame = fml::TimePoint::FromTicks(1000000000);
  transition.TickAllAnimation(frame);
  element->FlushAnimatedStyle();
  EXPECT_FALSE(transition.HasRoutedTransition(kPropertyIDOpacity));
  EXPECT_FLOAT_EQ(element->computed_css_style()->GetOpacity(), 0.4f);
}

TEST_F(CSSTransitionManagerTest,
       NewPipelineUpdatesLayoutOnlyAndCanonicalTransitionsInOnePass) {
  auto test_element = InitElement();
  auto test_manager = InitTestTransitionManager(test_element.get());

  starlight::ComputedCSSStyle previous_base_style{1.f, 1.f};
  starlight::ComputedCSSStyle previous_final_style{1.f, 1.f};
  starlight::ComputedCSSStyle new_base_style{1.f, 1.f};
  SetTransitionProperties(new_base_style,
                          {starlight::AnimationPropertyType::kWidth,
                           starlight::AnimationPropertyType::kOpacity});

  previous_base_style.SetValue(tasm::kPropertyIDOpacity,
                               tasm::CSSValue(0.2, CSSValuePattern::NUMBER));
  previous_final_style.SetValue(tasm::kPropertyIDOpacity,
                                tasm::CSSValue(0.4, CSSValuePattern::NUMBER));
  new_base_style.SetValue(tasm::kPropertyIDOpacity,
                          tasm::CSSValue(0.8, CSSValuePattern::NUMBER));
  previous_final_style.SetValue(tasm::kPropertyIDWidth,
                                tasm::CSSValue(30, CSSValuePattern::PX));

  tasm::StyleMap previous_underlying_layout_only_styles;
  previous_underlying_layout_only_styles.insert_or_assign(
      tasm::kPropertyIDWidth, tasm::CSSValue(10, CSSValuePattern::PX));
  tasm::StyleMap new_underlying_layout_only_styles;
  new_underlying_layout_only_styles.insert_or_assign(
      tasm::kPropertyIDWidth, tasm::CSSValue(50, CSSValuePattern::PX));

  test_manager->UpdateTransitionsForNewPipeline(
      previous_base_style, previous_final_style, new_base_style,
      previous_underlying_layout_only_styles,
      new_underlying_layout_only_styles);

  EXPECT_TRUE(test_manager->animations_map().count(base::String("width")));
  EXPECT_TRUE(test_manager->animations_map().count(base::String("opacity")));

  const auto* width_start = FindTransitionKeyframeValue(
      test_manager.get(), base::String("width"), 0.f, tasm::kPropertyIDWidth);
  ASSERT_NE(nullptr, width_start);
  EXPECT_EQ(*width_start, tasm::CSSValue(30, CSSValuePattern::PX));
  const auto* width_end = FindTransitionKeyframeValue(
      test_manager.get(), base::String("width"), 1.f, tasm::kPropertyIDWidth);
  ASSERT_NE(nullptr, width_end);
  EXPECT_EQ(*width_end, tasm::CSSValue(50, CSSValuePattern::PX));

  const auto* opacity_start =
      FindTransitionKeyframeValue(test_manager.get(), base::String("opacity"),
                                  0.f, tasm::kPropertyIDOpacity);
  ASSERT_NE(nullptr, opacity_start);
  EXPECT_EQ(*opacity_start, tasm::CSSValue(0.4, CSSValuePattern::NUMBER));
  const auto* opacity_end =
      FindTransitionKeyframeValue(test_manager.get(), base::String("opacity"),
                                  1.f, tasm::kPropertyIDOpacity);
  ASSERT_NE(nullptr, opacity_end);
  EXPECT_EQ(*opacity_end, tasm::CSSValue(0.8, CSSValuePattern::NUMBER));
}

TEST_P(RoutedOpacityTest,
       RoutedOpacityTransitionHandsOffAndRetargetsWithPlatformUpdate) {
  manager->SetInspectorAnimationObserver(
      std::make_shared<InspectorAnimationObserver>());
  manager->supports_platform_animation_routing_ = true;
  manager->GetConfig()->SetEnableFiberArch(true);
  auto make_style = [this](float opacity, bool transition = true) {
    starlight::ComputedCSSStyle style{1.f, 1.f};
    if (transition) {
      SetTransitionProperties(style,
                              {starlight::AnimationPropertyType::kOpacity});
    }
    style.SetValue(tasm::kPropertyIDOpacity,
                   tasm::CSSValue(opacity, CSSValuePattern::NUMBER));
    return style;
  };
  for (bool raster : {false, true}) {
    SCOPED_TRACE(raster);
    manager->GetConfig()->SetEnableRasterAnimation(raster);
    auto test_element = InitElement();
    test_element->has_painting_node_ = true;
    auto test_manager =
        std::make_unique<animation::CSSTransitionManager>(test_element.get());
    tasm::StyleMap empty;
    auto sync = [&](const auto& before, const auto& displayed,
                    const auto& after) {
      test_manager->UpdateTransitionsForNewPipeline(before, displayed, after,
                                                    empty, empty);
    };
    const auto initial = make_style(0.2f, false);
    const auto first_target = make_style(0.8f);
    const auto second_target = make_style(0.4f);
    sync(initial, initial, first_target);
    EXPECT_TRUE(test_manager->animations_map_.empty());
    ASSERT_TRUE(test_element->HasPendingPlatformAnimationCommands());
    auto& commands = *test_element->platform_animation_commands_;
    ASSERT_EQ(commands.size(), 1u);
    const auto& command = commands.front();
    EXPECT_EQ(command.type, gfx::PlatformAnimationCommandType::kHandoff);
    EXPECT_EQ(command.kind, gfx::AnimationKind::kTransition);
    ASSERT_EQ(command.properties.size(), 1u);
    EXPECT_EQ(command.properties.front().property,
              gfx::AnimationPropertyType::kOpacity);
    ASSERT_EQ(command.properties.front().keyframes.size(), 2u);
    EXPECT_FLOAT_EQ(static_cast<const gfx::FloatKeyframe*>(
                        command.properties.front().keyframes.front().get())
                        ->Value(),
                    0.2f);
    EXPECT_FLOAT_EQ(static_cast<const gfx::FloatKeyframe*>(
                        command.properties.front().keyframes.back().get())
                        ->Value(),
                    0.8f);
    const auto animation_id = command.animation_id;
    sync(first_target, first_target, second_target);
    ASSERT_EQ(commands.size(), 2u);
    const auto& update = commands.back();
    EXPECT_EQ(update.type, gfx::PlatformAnimationCommandType::kUpdate);
    EXPECT_EQ(update.animation_id, animation_id);
    EXPECT_EQ(update.generation, 2u);
    ASSERT_EQ(update.properties.size(), 1u);
    ASSERT_EQ(update.properties.front().keyframes.size(), 2u);
    EXPECT_FLOAT_EQ(static_cast<const gfx::FloatKeyframe*>(
                        update.properties.front().keyframes.front().get())
                        ->Value(),
                    0.8f);
    EXPECT_FLOAT_EQ(static_cast<const gfx::FloatKeyframe*>(
                        update.properties.front().keyframes.back().get())
                        ->Value(),
                    0.4f);
    sync(second_target, second_target, initial);
    ASSERT_EQ(commands.size(), 3u);
    EXPECT_EQ(commands.back().type, gfx::PlatformAnimationCommandType::kCancel);
    EXPECT_TRUE(commands.back().properties.empty());
    // Removing a transition must clear the old target cache before re-adding
    // it.
    sync(initial, initial, second_target);
    ASSERT_EQ(commands.size(), 4u);
    EXPECT_EQ(commands.back().type,
              gfx::PlatformAnimationCommandType::kHandoff);
    EXPECT_NE(commands.back().animation_id, animation_id);
    auto make_fallback_style = [&](float opacity) {
      auto style = make_style(opacity);
      auto& timing = style.transition_data().timing_funcs.front();
      timing.timing_func = starlight::TimingFunctionType::kSteps;
      timing.x1 = 4;
      // An unspecified step position stays on Core even on Android.
      timing.steps_type = starlight::StepsType::kInvalid;
      style.transition_data().delays.front() = 100;
      return style;
    };
    const auto fallback_target = make_fallback_style(0.9f);
    sync(second_target, second_target, fallback_target);
    ASSERT_EQ(commands.size(), 5u);
    EXPECT_EQ(commands.back().type, gfx::PlatformAnimationCommandType::kDetach);
    auto snapshot = commands.back().transition_snapshot;
    ASSERT_NE(snapshot, nullptr);
    EXPECT_TRUE(test_manager->NeedsFutureTickForNewPipeline());
    auto frame_time = animation::Animation::GetAnimationDummyStartTime();
    EXPECT_TRUE(test_manager->CollectTransitionUpdatesForNewPipeline(frame_time)
                    .property_overrides.empty());
    EXPECT_EQ(commands.size(), 5u);

    // A newer target can reuse the pending snapshot. Its timing wins.
    const auto newest_target = make_fallback_style(0.6f);
    sync(fallback_target, fallback_target, newest_target);
    ASSERT_EQ(commands.size(), 5u);

    // A Core keyframe can cover the property before the retarget snapshot
    // arrives. Detach the hold immediately without discarding the snapshot.
    tasm::StyleMap keyframe_overrides;
    keyframe_overrides.emplace(tasm::kPropertyIDOpacity,
                               tasm::CSSValue(0.9f, CSSValuePattern::NUMBER));
    test_manager->UpdateTransitionsForNewPipeline(newest_target, newest_target,
                                                  newest_target, empty, empty,
                                                  keyframe_overrides);
    ASSERT_EQ(commands.size(), 6u);
    EXPECT_EQ(commands.back().type, gfx::PlatformAnimationCommandType::kDetach);
    EXPECT_EQ(commands.back().transition_snapshot, nullptr);
    EXPECT_TRUE(test_manager->NeedsFutureTickForNewPipeline());

    snapshot->PublishOpacity(0.3f);
    frame_time = fml::TimePoint::FromTicks(1000000000);
    auto expect_opacity = [&](float expected) {
      auto sample =
          test_manager->CollectTransitionUpdatesForNewPipeline(frame_time);
      ASSERT_TRUE(sample.property_overrides.contains(tasm::kPropertyIDOpacity));
      EXPECT_FLOAT_EQ(
          sample.property_overrides.at(tasm::kPropertyIDOpacity).GetNumber(),
          expected);
    };
    expect_opacity(0.3f);
    frame_time = frame_time + fml::TimeDelta::FromMilliseconds(99);
    expect_opacity(0.3f);
    frame_time = frame_time + fml::TimeDelta::FromMilliseconds(1);
    expect_opacity(0.375f);
    EXPECT_EQ(commands.size(), 6u);
    EXPECT_EQ(test_manager->previous_end_values_.at(tasm::kPropertyIDOpacity),
              tasm::CSSValue(0.6f, CSSValuePattern::NUMBER));
  }
}

TEST_F(CSSTransitionManagerTest,
       OpacityRetargetWithCoreKeyframeUsesPresentationValue) {
  using Command = gfx::PlatformAnimationCommandType;
  manager->supports_platform_animation_routing_ = true;
  manager->GetConfig()->SetEnableFiberArch(true);
  auto make_style = [this](float opacity) {
    starlight::ComputedCSSStyle style{1.f, 1.f};
    style.SetValue(kPropertyIDOpacity,
                   tasm::CSSValue(opacity, CSSValuePattern::NUMBER));
    SetTransitionProperties(style,
                            {starlight::AnimationPropertyType::kOpacity});
    return style;
  };
  const auto initial = make_style(0.f);
  const auto old_target = make_style(1.f);
  const auto new_target = make_style(0.5f);
  tasm::StyleMap keyframe_overrides;
  keyframe_overrides.emplace(kPropertyIDOpacity,
                             tasm::CSSValue(0.9f, CSSValuePattern::NUMBER));
  for (float previous_opacity : {1.f, 0.5f}) {
    SCOPED_TRACE(previous_opacity);
    auto element = InitElement();
    element->has_painting_node_ = true;
    animation::CSSTransitionManager transition(element.get());
    transition.UpdateTransitionsForNewPipeline(initial, initial, old_target, {},
                                               {});
    ASSERT_TRUE(element->HasPendingPlatformAnimationCommands());
    const auto& commands = *element->platform_animation_commands_;
    ASSERT_EQ(commands.size(), 1u);
    ASSERT_EQ(commands.front().type, Command::kHandoff);

    transition.UpdateTransitionsForNewPipeline(
        old_target, make_style(previous_opacity), new_target, {}, {},
        keyframe_overrides);
    ASSERT_EQ(commands.size(), 3u);
    ASSERT_EQ(commands[1].type, Command::kDetach);
    auto snapshot = commands[1].transition_snapshot;
    ASSERT_TRUE(snapshot && !snapshot->capture_timeline());
    EXPECT_EQ(commands.back().type, Command::kDetach);
    EXPECT_EQ(commands.back().transition_snapshot, nullptr);
    EXPECT_EQ(commands.back().animation_id, commands.front().animation_id);

    auto frame = fml::TimePoint::FromTicks(1000000000);
    animation::CSSKeyframeManager keyframes(element.get());
    auto removed = std::make_shared<animation::Animation>(base::String("fade"));
    removed->SetRawCssId(kPropertyIDOpacity);
    tasm::StyleMap base_opacity;
    base_opacity.emplace(kPropertyIDOpacity,
                         tasm::CSSValue(0.5f, CSSValuePattern::NUMBER));
    keyframes.ClearAnimationEffects(removed, &base_opacity, nullptr);
    transition.DropPendingKeyframeRestores(keyframes);
    auto cleanup = keyframes.CollectAnimationUpdatesForNewPipeline(frame);
    EXPECT_FALSE(cleanup.property_overrides.contains(kPropertyIDOpacity));
    transition.UpdateTransitionsForNewPipeline(new_target, make_style(0.9f),
                                               new_target, {}, {},
                                               cleanup.property_overrides);
    auto waiting = transition.CollectTransitionUpdatesForNewPipeline(frame);
    ASSERT_TRUE(waiting.property_overrides.contains(kPropertyIDOpacity));
    EXPECT_FLOAT_EQ(
        waiting.property_overrides.at(kPropertyIDOpacity).GetNumber(), 0.9f);
    EXPECT_EQ(commands.size(), 3u);

    snapshot->PublishOpacity(0.2f);
    auto first = transition.CollectTransitionUpdatesForNewPipeline(frame);
    ASSERT_TRUE(first.property_overrides.contains(kPropertyIDOpacity));
    EXPECT_FLOAT_EQ(first.property_overrides.at(kPropertyIDOpacity).GetNumber(),
                    0.2f);
    frame = frame + fml::TimeDelta::FromMilliseconds(100);
    transition.UpdateTransitionsForNewPipeline(new_target, make_style(0.9f),
                                               new_target, {}, {});
    auto resumed = transition.CollectTransitionUpdatesForNewPipeline(frame);
    ASSERT_TRUE(resumed.property_overrides.contains(kPropertyIDOpacity));
    EXPECT_NEAR(resumed.property_overrides.at(kPropertyIDOpacity).GetNumber(),
                0.215, 0.001);
  }
}

TEST_F(CSSTransitionManagerTest,
       TransformRetargetWithPerspectiveUsesPresentationRotation) {
  auto element = InitRoutedElement();
  animation::CSSTransitionManager transition(element.get());
  const auto initial = MakeTransformTransitionStyle("rotate(0deg)");
  const auto target = MakeTransformTransitionStyle("rotate(720deg)");
  const auto with_perspective =
      MakeTransformTransitionStyle("rotate(720deg)", "500px");
  const auto retarget =
      MakeTransformTransitionStyle("rotate(1080deg)", "500px");

  UpdateTransition(transition, initial, target);
  ASSERT_TRUE(element->HasPendingPlatformAnimationCommands());
  const auto& commands = *element->platform_animation_commands_;
  ASSERT_EQ(commands.back().type, Command::kHandoff);
  UpdateTransition(transition, target, with_perspective);
  ASSERT_TRUE(commands.back().transition_snapshot);
  EXPECT_TRUE(commands.back().transition_snapshot->keep_platform_effect());

  UpdateTransition(transition, with_perspective, retarget);
  ASSERT_EQ(commands.size(), 3u);
  ASSERT_EQ(commands.back().type, Command::kDetach);
  auto snapshot = commands.back().transition_snapshot;
  ASSERT_TRUE(snapshot && !snapshot->capture_timeline());
  auto frame = fml::TimePoint::FromTicks(1000000000);
  EXPECT_TRUE(transition.CollectTransitionUpdatesForNewPipeline(frame)
                  .property_overrides.empty());
  EXPECT_TRUE(transition.NeedsFutureTickForNewPipeline());

  PublishTransitionMatrix(*snapshot,
                          {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1},
                          {{0, 0, 450}, 4});
  ExpectTransformRotation(transition, frame, 450);
  EXPECT_EQ(commands.back().type, Command::kDetach);
  EXPECT_FALSE(commands.back().transition_snapshot);
}

TEST_F(CSSTransitionManagerTest,
       DelayedTransformKeyframeTakesOverRoutedTransitionWhenInEffect) {
  manager->enable_new_styling_pipeline_ = true;
  auto element = InitRoutedElement();
  const auto initial = MakeTransformTransitionStyle("translateX(0px)");
  auto target = MakeTransformTransitionStyle("translateX(100px)");
  auto sample = [&](const starlight::ComputedCSSStyle& old_style,
                    int elapsed_ms) {
    element->SetAnimationSampleTimeForNewPipeline(
        fml::TimePoint::FromTicks(1000000000) +
        fml::TimeDelta::FromMilliseconds(elapsed_ms));
    const auto* previous = &old_style;
    return element->SampleAnimationOverridesForNewPipeline(target, false, false,
                                                           {}, previous);
  };

  sample(initial, 0);
  ASSERT_TRUE(element->HasPendingPlatformAnimationCommands());
  const auto& commands = *element->platform_animation_commands_;
  ASSERT_EQ(commands.size(), 1u);
  ASSERT_EQ(commands.front().type, Command::kHandoff);
  ASSERT_EQ(commands.front().kind, gfx::AnimationKind::kTransition);

  auto& animation = target.animation_data().emplace_back();
  animation.name = base::String("move");
  animation.delay = 100;
  animation.duration = 1000;
  animation.fill_mode = starlight::AnimationFillModeType::kNone;
  auto frames = lepus::Dictionary::Create();
  for (const bool end : {false, true}) {
    auto frame = lepus::Dictionary::Create();
    frame->SetValue("transform", lepus::Value(end ? "translateX(80px)"
                                                  : "translateX(20px)"));
    frames->SetValue(end ? "100" : "0", lepus::Value(frame));
  }
  starlight::CSSStyleUtils::UpdateCSSKeyframes(
      *element->keyframes_map_, animation.name, lepus::Value(frames),
      manager->GetCSSParserConfigs());

  EXPECT_FALSE(
      sample(target, 0).property_overrides.contains(kPropertyIDTransform));
  ASSERT_EQ(commands.size(), 1u);
  EXPECT_TRUE(
      sample(target, 150).property_overrides.contains(kPropertyIDTransform));
  ASSERT_EQ(commands.size(), 2u);
  EXPECT_EQ(commands.back().type, Command::kDetach);
  ASSERT_TRUE(commands.back().transition_snapshot);
  EXPECT_TRUE(commands.back().transition_snapshot->capture_timeline());
}

TEST_F(CSSTransitionManagerTest,
       TransformTimelineHandoffKeepsRotationTowardTranslation) {
  auto element = InitRoutedElement();
  animation::CSSTransitionManager transition(element.get());
  const auto initial =
      MakeTransformTransitionStyle("translateZ(0px) rotate(0deg)");
  const auto spin =
      MakeTransformTransitionStyle("translateZ(0px) rotate(900deg)");
  auto translation = MakeTransformTransitionStyle("translateZ(100px)");
  const auto perspective =
      MakeTransformTransitionStyle("translateZ(100px)", "500px");
  // Leave room for the monotonic clock to advance during the handoff.
  constexpr long duration = 200000;
  translation.transition_data().durations.front() = duration;

  UpdateTransition(transition, initial, spin);
  ASSERT_TRUE(element->HasPendingPlatformAnimationCommands());
  const auto& commands = *element->platform_animation_commands_;
  ASSERT_EQ(commands.back().type, Command::kHandoff);
  UpdateTransition(transition, spin, translation);
  ASSERT_EQ(commands.back().type, Command::kUpdate);
  UpdateTransition(transition, translation, perspective);
  ASSERT_EQ(commands.back().type, Command::kDetach);
  auto snapshot = commands.back().transition_snapshot;
  ASSERT_TRUE(snapshot && snapshot->keep_platform_effect());

  auto frame = fml::TimePoint::Now();
  PublishTransitionMatrix(
      *snapshot, {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1},
      {{0, 0, 450}, 4},
      {frame - fml::TimeDelta::FromMilliseconds(duration / 2), true});
  ExpectTransformRotation(transition, frame, 225, 2);
  EXPECT_EQ(commands.back().type, Command::kDetach);
  EXPECT_FALSE(commands.back().transition_snapshot);
}

TEST_F(CSSTransitionManagerTest,
       TransformRetargetStartsAtKeyframeAfterTimelineHoldRelease) {
  auto element = InitRoutedElement();
  animation::CSSTransitionManager transition(element.get());
  const auto initial = MakeTransformTransitionStyle("rotate(0deg)");
  const auto target = MakeTransformTransitionStyle("rotate(360deg)");
  const auto context = MakeTransformTransitionStyle("rotate(360deg)", "500px");
  const auto displayed = MakeTransformTransitionStyle("rotate(90deg)", "500px");
  const auto retarget = MakeTransformTransitionStyle("rotate(540deg)");

  UpdateTransition(transition, initial, target);
  UpdateTransition(transition, target, context);
  ASSERT_TRUE(element->HasPendingPlatformAnimationCommands());
  const auto& commands = *element->platform_animation_commands_;
  auto snapshot = commands.back().transition_snapshot;
  ASSERT_TRUE(snapshot && snapshot->keep_platform_effect());

  const auto overrides = UnitHandler::Process(
      kPropertyIDTransform, lepus::Value("rotate(90deg)"), {});
  transition.UpdateTransitionsForNewPipeline(context, context, context, {}, {},
                                             overrides);
  ASSERT_EQ(commands.size(), 3u);
  EXPECT_EQ(commands.back().type, Command::kDetach);
  EXPECT_FALSE(commands.back().transition_snapshot);
  transition.UpdateTransitionsForNewPipeline(context, displayed, retarget, {},
                                             {});
  EXPECT_EQ(commands.size(), 3u);

  auto frame = fml::TimePoint::FromTicks(1000000000);
  ExpectTransformRotation(transition, frame, 90);
  gfx::TransformOperations original_start;
  original_start.AppendRotate(gfx::TransformOperation::kRotateZ, 0.f);
  snapshot->PublishTransform(original_start, {{0, 0, 0}, 4},
                             {fml::TimePoint::Min(), true});
  ExpectTransformRotation(transition, frame, 90);
}

TEST_F(CSSTransitionManagerTest, TypedHandoffAcrossRotationAxes) {
  auto element = InitRoutedElement();
  animation::CSSTransitionManager transition(element.get());
  auto start = MakeTransformTransitionStyle("rotateX(720deg)");
  auto end = MakeTransformTransitionStyle("rotateY(-720deg)");
  auto context = MakeTransformTransitionStyle("rotateY(-720deg)", "500px");
  end.transition_data().durations.front() = 200000;
  UpdateTransition(transition, start, end);
  ASSERT_TRUE(transition.HasRoutedTransition(kPropertyIDTransform));
  UpdateTransition(transition, end, context);
  auto snapshot =
      element->platform_animation_commands_->back().transition_snapshot;
  ASSERT_TRUE(snapshot && snapshot->capture_timeline());
  gfx::TransformOperations from;
  from.AppendRotate(gfx::TransformOperation::kRotateX, 720);
  auto frame = fml::TimePoint::Now();
  snapshot->PublishTransform(
      from, {}, {frame - fml::TimeDelta::FromMilliseconds(100000), true});
  auto sample = transition.CollectTransitionUpdatesForNewPipeline(frame);
  auto ops = sample.property_overrides.at(kPropertyIDTransform).GetArray();
  ASSERT_GE(ops->size(), 2u);
  EXPECT_NEAR(ops->get(0).Array()->get(1).Number(), 360, 2);
  EXPECT_NEAR(ops->get(1).Array()->get(1).Number(), -360, 2);
}

TEST_F(CSSTransitionManagerTest, TransformRetargetToRepeatedAxisKeepsTurns) {
  auto element = InitRoutedElement();
  animation::CSSTransitionManager transition(element.get());
  const auto initial = MakeTransformTransitionStyle("rotate(0deg)");
  const auto target = MakeTransformTransitionStyle(
      "rotateX(720deg) rotateY(-720deg) rotate(900deg)");
  const auto retarget = MakeTransformTransitionStyle(
      "rotateX(1080deg) rotateY(-1080deg) rotate(450deg) rotateZ(270deg)",
      "500px");
  UpdateTransition(transition, initial, target);
  UpdateTransition(transition, target, retarget);
  ASSERT_TRUE(element->HasPendingPlatformAnimationCommands());
  const auto& command = element->platform_animation_commands_->back();
  ASSERT_EQ(command.type, Command::kDetach);
  auto snapshot = command.transition_snapshot;
  ASSERT_TRUE(snapshot && !snapshot->capture_timeline());
  PublishTransitionMatrix(*snapshot,
                          gfx::TransformOperation::Matrix{}.matrix_data,
                          {{360, -360, 360}, 7});

  auto frame = fml::TimePoint::FromTicks(1000000000);
  transition.CollectTransitionUpdatesForNewPipeline(frame);
  frame = frame + fml::TimeDelta::FromMilliseconds(500);
  auto sample = transition.CollectTransitionUpdatesForNewPipeline(frame);
  auto ops = sample.property_overrides.at(kPropertyIDTransform).GetArray();
  ASSERT_GE(ops->size(), 3u);
  EXPECT_NEAR(ops->get(0).Array()->get(1).Number(), 540, 1e-3);
  EXPECT_NEAR(ops->get(1).Array()->get(1).Number(), -540, 1e-3);
  EXPECT_NEAR(ops->get(2).Array()->get(1).Number(), 450, 1e-3);
}

TEST_F(CSSTransitionManagerTest,
       TransformRetargetAcrossLiveRotationAxesUsesPresentation) {
  auto element = InitRoutedElement();
  animation::CSSTransitionManager transition(element.get());
  const auto initial =
      MakeTransformTransitionStyle("translateX(0px) rotateX(120deg)");
  const auto target = MakeTransformTransitionStyle("translateX(0px)");
  const auto retarget =
      MakeTransformTransitionStyle("translateX(0px) rotateY(90deg)", "500px");
  UpdateTransition(transition, initial, target);
  UpdateTransition(transition, target, retarget);
  ASSERT_TRUE(element->HasPendingPlatformAnimationCommands());
  const auto& command = element->platform_animation_commands_->back();
  ASSERT_EQ(command.type, Command::kDetach);
  auto snapshot = command.transition_snapshot;
  ASSERT_TRUE(snapshot && !snapshot->capture_timeline());

  gfx::TransformOperations displayed;
  displayed.AppendMatrix(
      gfx::TransformOperation::kMatrix3d,
      std::array<float, 16>{1, 0, 0, 0, 0, 0.5f, 0.8660254f, 0, 0, -0.8660254f,
                            0.5f, 0, 0, 0, 0, 1});
  snapshot->PublishTransform(displayed, {{60, 0, 0}, 1},
                             {fml::TimePoint::Min(), false});
  auto frame = fml::TimePoint::FromTicks(1000000000);
  auto sample = transition.CollectTransitionUpdatesForNewPipeline(frame);
  ASSERT_TRUE(sample.property_overrides.contains(kPropertyIDTransform));
  EXPECT_EQ(sample.property_overrides.at(kPropertyIDTransform),
            transforms::ConvertToCSSValue(displayed, 1.f));
}

TEST_F(CSSTransitionManagerTest,
       NewPipelineReplacementAndRemovalNotifyInspector) {
  if (!ENABLE_INSPECTOR) {
    GTEST_SKIP() << "Inspector is disabled";
  }

  class RecordingObserver : public InspectorAnimationObserver {
   public:
    void OnAnimationCreated(animation::Animation* animation) override {
      last_created_id = animation->id();
    }
    void OnAnimationCanceled(animation::Animation* animation) override {
      canceled.push_back(animation->id());
    }
    int64_t last_created_id{-1};
    base::Vector<int64_t> canceled;
  };
  auto observer = std::make_shared<RecordingObserver>();
  manager->SetInspectorAnimationObserver(observer);
  manager->supports_platform_animation_routing_ = false;
  manager->GetConfig()->SetEnableFiberArch(true);
  auto test_element = InitElement();
  test_element->has_painting_node_ = true;
  auto test_manager = InitTestTransitionManager(test_element.get());
  starlight::ComputedCSSStyle previous_base{1.f, 1.f};
  starlight::ComputedCSSStyle previous_final{1.f, 1.f};
  starlight::ComputedCSSStyle next_base{1.f, 1.f};
  SetTransitionProperties(next_base,
                          {starlight::AnimationPropertyType::kOpacity});
  previous_base.SetValue(kPropertyIDOpacity,
                         CSSValue(0.2, CSSValuePattern::NUMBER));
  previous_final.SetValue(kPropertyIDOpacity,
                          CSSValue(0.2, CSSValuePattern::NUMBER));
  next_base.SetValue(kPropertyIDOpacity,
                     CSSValue(0.8, CSSValuePattern::NUMBER));
  StyleMap empty_styles;
  auto sync = [&]() {
    test_manager->UpdateTransitionsForNewPipeline(
        previous_base, previous_final, next_base, empty_styles, empty_styles);
  };
  sync();
  ASSERT_FALSE(test_element->HasPendingPlatformAnimationCommands());
  ASSERT_TRUE(test_manager->HasActiveTransition(kPropertyIDOpacity));
  const auto first_id =
      test_manager->animations_map().at(base::String("opacity"))->id();
  EXPECT_EQ(first_id, observer->last_created_id);
  EXPECT_TRUE(observer->canceled.empty());
  previous_base.SetValue(kPropertyIDOpacity,
                         CSSValue(0.8, CSSValuePattern::NUMBER));
  previous_final.SetValue(kPropertyIDOpacity,
                          CSSValue(0.4, CSSValuePattern::NUMBER));
  next_base.SetValue(kPropertyIDOpacity,
                     CSSValue(1.0, CSSValuePattern::NUMBER));
  sync();
  const auto second_id =
      test_manager->animations_map().at(base::String("opacity"))->id();
  EXPECT_NE(first_id, second_id);
  ASSERT_EQ(1U, observer->canceled.size());
  EXPECT_EQ(first_id, observer->canceled[0]);
  next_base.transition_data().clear();
  sync();
  EXPECT_TRUE(test_manager->animations_map().empty());
  ASSERT_EQ(2U, observer->canceled.size());
  EXPECT_EQ(second_id, observer->canceled[1]);
  auto events = test_manager->TakePendingAnimationEventsForNewPipeline();
  ASSERT_EQ(2U, events.size());
  EXPECT_TRUE(events[0].send_cancel_event);
  EXPECT_TRUE(events[1].send_cancel_event);
  test_element->DispatchAnimationEventsForNewPipeline(events);
  EXPECT_EQ(2U, observer->canceled.size());
}

TEST_F(CSSTransitionManagerTest,
       NewPipelineStopsCanonicalTransitionWithPendingCancelEvent) {
  auto test_element = InitElement();
  auto test_manager = InitTestTransitionManager(test_element.get());

  starlight::ComputedCSSStyle previous_base_style{1.f, 1.f};
  starlight::ComputedCSSStyle previous_final_style{1.f, 1.f};
  starlight::ComputedCSSStyle new_base_style{1.f, 1.f};
  SetTransitionProperties(new_base_style,
                          {starlight::AnimationPropertyType::kOpacity});
  new_base_style.transition_data().delays[0] = 500;
  previous_base_style.SetValue(tasm::kPropertyIDOpacity,
                               tasm::CSSValue(0.2, CSSValuePattern::NUMBER));
  previous_final_style.SetValue(tasm::kPropertyIDOpacity,
                                tasm::CSSValue(0.2, CSSValuePattern::NUMBER));
  new_base_style.SetValue(tasm::kPropertyIDOpacity,
                          tasm::CSSValue(0.8, CSSValuePattern::NUMBER));

  tasm::StyleMap empty_layout_only_styles;
  test_manager->UpdateTransitionsForNewPipeline(
      previous_base_style, previous_final_style, new_base_style,
      empty_layout_only_styles, empty_layout_only_styles);
  const auto& animations = test_manager->animations_map();
  auto opacity_animation = animations.find(base::String("opacity"));
  ASSERT_NE(animations.end(), opacity_animation);
  const auto& animation = opacity_animation->second;
  const auto now = fml::TimePoint::Now();
  animation->SetPaused(true, now);
  animation->SeekTo(fml::TimeDelta::FromMilliseconds(750), now);

  starlight::ComputedCSSStyle stop_previous_base_style{1.f, 1.f};
  starlight::ComputedCSSStyle stop_previous_final_style{1.f, 1.f};
  starlight::ComputedCSSStyle stop_new_base_style{1.f, 1.f};
  SetTransitionProperties(stop_new_base_style,
                          {starlight::AnimationPropertyType::kOpacity});
  stop_previous_base_style.SetValue(
      tasm::kPropertyIDOpacity, tasm::CSSValue(0.2, CSSValuePattern::NUMBER));
  stop_previous_final_style.SetValue(
      tasm::kPropertyIDOpacity, tasm::CSSValue(0.8, CSSValuePattern::NUMBER));
  stop_new_base_style.SetValue(tasm::kPropertyIDOpacity,
                               tasm::CSSValue(0.8, CSSValuePattern::NUMBER));

  test_manager->UpdateTransitionsForNewPipeline(
      stop_previous_base_style, stop_previous_final_style, stop_new_base_style,
      empty_layout_only_styles, empty_layout_only_styles);

  EXPECT_FALSE(test_manager->animations_map().count(base::String("opacity")));
  auto cancel_events = test_manager->TakePendingAnimationEventsForNewPipeline();
  ASSERT_EQ(1U, cancel_events.size());
  EXPECT_TRUE(cancel_events[0].send_cancel_event);
  EXPECT_EQ(fml::TimeDelta::FromMilliseconds(250),
            cancel_events[0].cancel_elapsed_time);
}

}  // namespace testing
}  // namespace tasm
}  // namespace lynx
