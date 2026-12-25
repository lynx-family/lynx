// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#define private public
#define protected public

#include "core/renderer/dom/fragment/fragment.h"

#include <algorithm>
#include <array>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/fml/message_loop.h"
#include "base/include/lynx_actor.h"
#include "base/include/vector.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "core/renderer/css/parser/css_string_parser.h"
#include "core/renderer/css/unit_handler.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/element_point_converter.h"
#include "core/renderer/dom/fiber/compose_element_handle.h"
#include "core/renderer/dom/fiber/compose_modifier_applicator.h"
#include "core/renderer/dom/fiber/image_element.h"
#include "core/renderer/dom/fiber/scroll_element.h"
#include "core/renderer/dom/fiber/testing/compose_draw_recording_contract_test_helpers.h"
#include "core/renderer/dom/fiber/text_element.h"
#include "core/renderer/dom/fiber/view_element.h"
#include "core/renderer/dom/fragment/display_list_builder.h"
#include "core/renderer/dom/fragment/event/platform_pointer_event.h"
#include "core/renderer/dom/fragment/event/platform_position_change_observer.h"
#include "core/renderer/dom/fragment/fragment_behavior.h"
#include "core/renderer/dom/fragment/image_fragment_behavior.h"
#include "core/renderer/lynx_env_config.h"
#include "core/renderer/starlight/types/layout_result.h"
#include "core/renderer/tasm/react/testing/mock_painting_context.h"
#include "core/renderer/template_assembler.h"
#include "core/renderer/ui_component/list/mediator/list_item_mediator.h"
#include "core/renderer/ui_wrapper/common/testing/prop_bundle_mock.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"
#include "core/renderer/ui_wrapper/painting/public/paint_image.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/runtime/lepus/bindings/renderer_functions.h"
#include "core/runtime/lepusng/quick_context.h"
#include "core/shell/lynx_engine.h"
#include "core/shell/runtime/mts/mts_runtime.h"
#include "core/shell/testing/mock_tasm_delegate.h"
#include "gfx/geometry/matrix44.h"
#include "gfx/public/display_list_reader.h"
#include "gfx/public/path_impl_factory.h"
#include "gfx/testing/path_stream_impl.h"
#include "third_party/googletest/googlemock/include/gmock/gmock.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {

struct TestCustomDrawCallbacks {
  using Callback = std::function<void(Fragment&, DisplayListBuilder&)>;
  Callback draw_behind;
  Callback draw_foreground;
  Callback draw_layer_properties;
  bool requires_layer = false;
};

class LambdaCustomDrawHandler final : public CustomDrawHandler {
 public:
  explicit LambdaCustomDrawHandler(TestCustomDrawCallbacks callbacks)
      : CustomDrawHandler(ComputeFlags(callbacks)),
        callbacks_(std::move(callbacks)) {}

  void Draw(Fragment& fragment, DisplayListBuilder& builder,
            Phase phase) override {
    switch (phase) {
      case Phase::kBehind:
        if (callbacks_.draw_behind) callbacks_.draw_behind(fragment, builder);
        break;
      case Phase::kForeground:
        if (callbacks_.draw_foreground) {
          callbacks_.draw_foreground(fragment, builder);
        }
        break;
      case Phase::kLayerProperties:
        if (callbacks_.draw_layer_properties) {
          callbacks_.draw_layer_properties(fragment, builder);
        }
        break;
    }
  }

 private:
  static uint8_t ComputeFlags(const TestCustomDrawCallbacks& callbacks) {
    uint8_t flags = kNone;
    if (callbacks.draw_behind) flags |= kBehind;
    if (callbacks.draw_foreground) flags |= kForeground;
    if (callbacks.draw_layer_properties) flags |= kLayerProperties;
    if (callbacks.requires_layer) flags |= kRequiresLayer;
    if (flags != kNone) flags |= kMayReenter;
    return flags;
  }

  TestCustomDrawCallbacks callbacks_;
};

fml::RefPtr<CustomDrawHandler> MakeCustomDrawHandler(
    TestCustomDrawCallbacks callbacks) {
  return fml::MakeRefCounted<LambdaCustomDrawHandler>(std::move(callbacks));
}

// Forward-declared from fragment.cc: computes outset-adjusted border radius
// per W3C CSS Backgrounds and Borders Module Level 3.
float ComputeOutsetAdjustedRadius(float radius, float spread, float coverage);

static constexpr int32_t kConfigWidth = 1080;
static constexpr int32_t kConfigHeight = 1920;
static constexpr float kDefaultLayoutsUnitPerPx = 1.f;
static constexpr double kDefaultPhysicalPixelsPerLayoutUnit = 1.f;

static std::vector<DisplayListItem> CollectDisplayListItems(
    const DisplayList& list) {
  std::vector<DisplayListItem> items;
  DisplayListReader reader(list);
  while (reader.HasNext()) {
    items.push_back(reader.Next());
  }
  return items;
}

class FragmentTest : public ::testing::Test {
 public:
  FragmentTest() {}
  ~FragmentTest() override {}

  void SetUp() override {
    LynxEnvConfig lynx_env_config(kConfigWidth, kConfigHeight,
                                  kDefaultLayoutsUnitPerPx,
                                  kDefaultPhysicalPixelsPerLayoutUnit);
    tasm_mediator = std::make_shared<
        ::testing::NiceMock<lynx::tasm::test::MockTasmDelegate>>();
    manager = std::make_unique<lynx::tasm::ElementManager>(
        std::make_unique<MockPaintingContext>(), tasm_mediator.get(),
        lynx_env_config);
    auto config = std::make_shared<PageConfig>();
    manager->page_options_.embedded_mode_ = static_cast<EmbeddedMode>(
        static_cast<int32_t>(manager->page_options_.embedded_mode_) |
        static_cast<int32_t>(EmbeddedMode::FRAGMENT_LAYER_RENDER));
    manager->page_options_.embedded_mode_ = static_cast<EmbeddedMode>(
        static_cast<int32_t>(manager->page_options_.embedded_mode_) |
        static_cast<int32_t>(EmbeddedMode::LAYOUT_IN_ELEMENT));
    config->SetEnableZIndex(true);
    config->SetEnableFiberArch(true);
    manager->SetConfig(config);
  }

  std::unique_ptr<lynx::tasm::ElementManager> manager;
  std::shared_ptr<::testing::NiceMock<test::MockTasmDelegate>> tasm_mediator;
};

TEST_F(FragmentTest, DestroyedFragmentIsRemovedFromDirtyStackingContexts) {
  auto element = manager->CreateFiberView();
  auto fragment = std::make_unique<Fragment>(element.get());
  auto* pending_context = fragment.get();
  fragment->MarkDirtyState(BaseElementContainer::kNeedSortZChild);
  ASSERT_NE(manager->dirty_stacking_contexts_.find(pending_context),
            manager->dirty_stacking_contexts_.end());

  fragment.reset();
  EXPECT_EQ(manager->dirty_stacking_contexts_.find(pending_context),
            manager->dirty_stacking_contexts_.end());
}

class RecordingFragmentBehavior : public FragmentBehavior {
 public:
  explicit RecordingFragmentBehavior(Fragment* fragment)
      : FragmentBehavior(fragment) {}

  void CreatePlatformRenderer(
      const fml::RefPtr<PropBundle>& attributes,
      const PlatformRendererInitConfig& init_config) override {
    init_config_ = init_config;
    attributes_ = attributes;
  }

  PlatformRendererType GetType() const override {
    return PlatformRendererType::kText;
  }

  PlatformRendererInitConfig init_config_;
  fml::RefPtr<PropBundle> attributes_;
};

class TestPlatformRenderer : public PlatformRendererImpl {
 public:
  TestPlatformRenderer(int id, PlatformRendererType type,
                       const PlatformRendererInitConfig& config = {})
      : PlatformRendererImpl(id, type, base::String(), config) {}

  void OnRebuildSubRenderers() override { ++rebuild_count; }
  int rebuild_count = 0;
  size_t last_content_items_size = 0;
  size_t last_subtree_properties_size = 0;

 protected:
  void OnUpdateDisplayList(DisplayList display_list) override {
    last_content_items_size = display_list.GetContentItemsSize();
    last_subtree_properties_size = display_list.GetSubtreePropertiesSize();
    if (display_list.GetContentItemsSize() > 0) {
      display_list_ = std::move(display_list);
    }
  }
  void OnUpdateAttributes(const fml::RefPtr<PropBundle>&) override {}
  void OnAddChild(PlatformRenderer*, int, bool) override {}
  void OnRemoveFromParent(bool) override {}
  void OnUpdateSubtreeProperties(const DisplayList&) override {}
};

static const SubtreeProperty* LastSubtreeProperty(
    const DisplayList& list, DisplayListSubtreePropertyOpType type) {
  for (size_t i = list.GetSubtreePropertiesSize(); i > 0; --i) {
    const auto* property = list.GetSubtreePropertiesData() + i - 1;
    if (property->type == type) return property;
  }
  return nullptr;
}

class TestPlatformRendererFactory : public PlatformRendererFactory {
 public:
  fml::RefPtr<PlatformRenderer> CreateRenderer(
      int id, PlatformRendererType type, const fml::RefPtr<PropBundle>&,
      const PlatformRendererInitConfig& config) override {
    auto renderer = fml::MakeRefCounted<TestPlatformRenderer>(id, type, config);
    if (type == PlatformRendererType::kScroll) {
      renderer->UpdateScrollOffset(0, 0);
    }
    return renderer;
  }

  fml::RefPtr<PlatformRenderer> CreateExtendedRenderer(
      int id, const base::String&, const fml::RefPtr<PropBundle>&,
      const PlatformRendererInitConfig& config) override {
    return fml::MakeRefCounted<TestPlatformRenderer>(
        id, PlatformRendererType::kExtended, config);
  }
};

TEST_F(FragmentTest, FilterResetInvalidatesSubtreeAndEmitsNone) {
  auto element = manager->CreateFiberView();
  auto* fragment = element->element_container()->CastToFragment();
  ASSERT_NE(fragment, nullptr);
  auto* style = element->computed_css_style();

  auto filter_array = lepus::CArray::Create();
  filter_array->emplace_back(
      static_cast<int32_t>(starlight::FilterType::kGrayscale));
  filter_array->emplace_back(40.f);
  filter_array->emplace_back(static_cast<int32_t>(CSSValuePattern::PERCENT));
  element->SetStyleInternal(
      CSSPropertyID::kPropertyIDFilter,
      CSSValue(lepus::Value(filter_array), CSSValuePattern::ARRAY));
  ASSERT_TRUE(element->element_container()->NeedUpdateSubtreeProperty());

  DisplayListBuilder filter_builder;
  fragment->DrawFilter(filter_builder);
  DisplayList filter_list = filter_builder.Build();
  const SubtreeProperty* filter_properties =
      filter_list.GetSubtreePropertiesData();
  ASSERT_NE(filter_properties, nullptr);
  ASSERT_EQ(filter_list.GetSubtreePropertiesSize(), 1u);
  EXPECT_EQ(filter_properties[0].type,
            DisplayListSubtreePropertyOpType::kFilter);
  EXPECT_EQ(filter_properties[0].data.filter.type,
            static_cast<int32_t>(starlight::FilterType::kGrayscale));
  EXPECT_FLOAT_EQ(filter_properties[0].data.filter.amount, 0.4f);

  style->ClearChanged();
  element->element_container()->ClearPaintDirtyState();
  base::Vector<CSSPropertyID> reset_styles = {CSSPropertyID::kPropertyIDFilter};
  element->ResetStyle(reset_styles);
  ASSERT_TRUE(element->element_container()->NeedUpdateSubtreeProperty());
  EXPECT_FALSE(element->element_container()->NeedRedraw());

  DisplayListBuilder reset_builder;
  fragment->DrawFilter(reset_builder);
  DisplayList reset_list = reset_builder.Build();
  const SubtreeProperty* reset_properties =
      reset_list.GetSubtreePropertiesData();
  ASSERT_NE(reset_properties, nullptr);
  ASSERT_EQ(reset_list.GetSubtreePropertiesSize(), 1u);
  EXPECT_EQ(reset_properties[0].type,
            DisplayListSubtreePropertyOpType::kFilter);
  EXPECT_EQ(reset_properties[0].data.filter.type,
            static_cast<int32_t>(starlight::FilterType::kNone));
  EXPECT_FLOAT_EQ(reset_properties[0].data.filter.amount, 0.f);
}

TEST_F(FragmentTest, OrdinaryLayerPropertiesPublishOnlyChangedCSSProperties) {
  auto element = manager->CreateFiberView();
  auto* fragment = element->fragment_impl();
  auto* style = element->computed_css_style();
  const std::pair<CSSPropertyID, DisplayListSubtreePropertyOpType>
      properties[] = {
          {kPropertyIDTransform, DisplayListSubtreePropertyOpType::kTransform},
          {kPropertyIDOpacity, DisplayListSubtreePropertyOpType::kOpacity},
          {kPropertyIDFilter, DisplayListSubtreePropertyOpType::kFilter}};
  for (const auto& property : properties) {
    style->ClearChanged();
    style->MarkChanged(property.first);
    DisplayListBuilder builder;
    fragment->DrawLayerProperties(builder);
    auto list = builder.Build();
    ASSERT_EQ(list.GetSubtreePropertiesSize(), 1u);
    EXPECT_EQ(list.GetSubtreePropertiesData()[0].type, property.second);
  }
  style->ClearChanged();
  DisplayListBuilder unchanged;
  fragment->DrawLayerProperties(unchanged);
  EXPECT_EQ(unchanged.Build().GetSubtreePropertiesSize(), 0u);
}

class TestNativePaintingCtxPlatformRef : public NativePaintingCtxPlatformRef {
 public:
  TestNativePaintingCtxPlatformRef()
      : NativePaintingCtxPlatformRef(
            std::make_unique<TestPlatformRendererFactory>()) {}

  void ApplyListScrollState(int32_t sign, float scroll_x, float scroll_y, float,
                            float, bool) override {
    auto it = renderers_.find(sign);
    if (it != renderers_.end() && it->second) {
      it->second->UpdateScrollOffset(scroll_x, scroll_y);
    }
  }

  bool GetRootViewLocationInWindow(float location[2]) override {
    location[0] = root_view_location[0];
    location[1] = root_view_location[1];
    return root_view_in_window;
  }

  PlatformTextEventTargetRegions GetTextEventTargetRegions(
      int32_t text_id) override {
    ++get_text_event_target_regions_call_count;
    auto it = text_event_target_regions.find(text_id);
    return it != text_event_target_regions.end()
               ? it->second
               : PlatformTextEventTargetRegions{};
  }

  const DisplayList* GetDisplayListForRenderer(int32_t sign) const {
    auto it = renderers_.find(sign);
    if (it == renderers_.end() || it->second == nullptr) {
      return nullptr;
    }
    return &static_cast<PlatformRendererImpl*>(it->second.get())
                ->GetDisplayList();
  }

  void SetNeedMarkPaintEndTiming(const tasm::PipelineID& pipeline_id) override {
    paint_end_pipeline_ids.push_back(pipeline_id);
  }

  void UseCurrentThreadAsTaskRunnerForTest() {
    fml::MessageLoop::EnsureInitializedForCurrentThread();
    event_target_task_runner_ = fml::MessageLoop::GetCurrent().GetTaskRunner();
  }

  std::array<float, 2> root_view_location{0.f, 0.f};
  bool root_view_in_window{true};
  std::unordered_map<int32_t, PlatformTextEventTargetRegions>
      text_event_target_regions;
  int get_text_event_target_regions_call_count{0};
  std::vector<int32_t> destroyed_image_keys;
  std::vector<tasm::PipelineID> paint_end_pipeline_ids;
  std::vector<std::pair<int32_t, size_t>> ready_child_counts;

 protected:
  void NotifyNodeReady(const std::vector<int32_t>& signs) override {
    for (int32_t sign : signs) {
      ready_child_counts.emplace_back(
          sign, renderers_.find(sign)->second->Children().size());
    }
  }

  void DestroyImageOnPlatformThread(int32_t image_key) override {
    destroyed_image_keys.push_back(image_key);
  }
};

class TestResizablePaintImage : public PaintImage {
 public:
  TestResizablePaintImage(int32_t key, const bool* can_reuse)
      : PaintImage(key), can_reuse_(can_reuse) {}
  bool CanReuseOnResize() const override { return *can_reuse_; }

 private:
  const bool* can_reuse_;
};

struct ClipPathFactoryState {
  int constructions = 0;
  int destructions = 0;
};

class TestClipPathImpl final : public gfx::PathImpl {
 public:
  TestClipPathImpl(gfx::PathSource source,
                   std::shared_ptr<ClipPathFactoryState> state)
      : gfx::PathImpl(std::move(source)), state_(std::move(state)) {}
  ~TestClipPathImpl() override { ++state_->destructions; }

 private:
  std::shared_ptr<ClipPathFactoryState> state_;
};

class TestClipPathFactory final : public gfx::PathImplFactory {
 public:
  explicit TestClipPathFactory(std::shared_ptr<ClipPathFactoryState> state)
      : state_(std::move(state)) {}
  std::unique_ptr<gfx::PathImpl> Create(gfx::PathSource source) const override {
    ++state_->constructions;
    return std::make_unique<TestClipPathImpl>(std::move(source), state_);
  }

 private:
  std::shared_ptr<ClipPathFactoryState> state_;
};

// Adapter that exposes the NativePaintingContext interface expected by
// Fragment::Draw() and forwards to a TestNativePaintingCtxPlatformRef.
class TestNativePaintingContext : public NativePaintingContext {
 public:
  const gfx::PathImplFactory& GetPathImplFactory() const override {
    return path_factory_ ? *path_factory_ : gfx::GetTestPathImplFactory();
  }
  std::unique_ptr<gfx::PathImplFactory> path_factory_;

  struct CreatedImage {
    int id;
    base::String src;
    ImageFitMode mode;
    base::String blur_radius;
    bool auto_size;
    base::String placeholder;
    base::String tint_color;
    base::String cap_insets;
    float cap_insets_scale;
    bool skip_redirection;
    bool autoplay;
    int32_t loop_count;
    float width;
    float height;
    int32_t event_mask;
    bool disable_default_resize;
    bool is_background;
    int32_t image_key;
  };

  void SetPlatformRef(TestNativePaintingCtxPlatformRef* ref) { ref_ = ref; }

  void FinishTasmOperation(
      const std::shared_ptr<PipelineOptions>& options) override {}
  void FinishLayoutOperation(
      const std::shared_ptr<PipelineOptions>& options) override {
    operations.emplace_back("finish_layout");
  }
  void CreatePlatformRenderer(
      int id, PlatformRendererType type,
      const fml::RefPtr<PropBundle>& init_data,
      const PlatformRendererInitConfig& init_config) override {
    if (ref_) {
      ref_->CreatePlatformRenderer(id, type, init_data, init_config);
    }
  }
  void CreatePlatformExtendedRenderer(
      int id, const base::String& tag_name,
      const fml::RefPtr<PropBundle>& init_data,
      const PlatformRendererInitConfig& init_config) override {
    if (ref_) {
      ref_->CreatePlatformExtendedRenderer(id, tag_name, init_data,
                                           init_config);
    }
  }
  void EnqueueDisplayList(int id, DisplayList list) override {
    operations.emplace_back("update_display_list");
    for (size_t i = 0; i < list.GetSubtreePropertiesSize(); ++i) {
      const auto& property = list.GetSubtreePropertiesData()[i];
      if (property.type == DisplayListSubtreePropertyOpType::kOpacity) {
        enqueued_opacity_updates.push_back(property.data.opacity);
      }
    }
    if (ref_) {
      ref_->UpdateDisplayList(id, std::move(list));
    }
  }
  void EnqueueDisplayLists(DisplayListUpdateBatch batch) override {
    display_list_batch_sizes.push_back(batch.size());
    display_list_batch_capacities.push_back(batch.capacity());
    auto& ids = display_list_batch_ids.emplace_back();
    for (const auto& update : batch) {
      ids.push_back(update.id);
    }
    for (auto& update : batch) {
      EnqueueDisplayList(update.id, std::move(update.display_list));
    }
  }
  fml::RefPtr<PaintImage> CreateImage(
      int id, base::String src, const ImagePaintInfo& paint_info, float width,
      float height, int32_t event_mask = 0,
      bool disable_default_resize = false) override {
    if (fail_image_creation_) {
      return nullptr;
    }
    int32_t image_key = next_image_key_++;
    created_images_.push_back(
        {id, src, paint_info.mode, paint_info.blur_radius, paint_info.auto_size,
         paint_info.placeholder, paint_info.tint_color, paint_info.cap_insets,
         paint_info.cap_insets_scale, paint_info.skip_redirection,
         paint_info.autoplay, paint_info.loop_count, width, height, event_mask,
         disable_default_resize, paint_info.is_background, image_key});
    return fml::MakeRefCounted<TestResizablePaintImage>(
        image_key, &can_reuse_image_on_resize_);
  }
  void UpdateTextBundle(int id, intptr_t bundle) override {}
  void DestroyTextBundle(int id) override {}
  void EnqueueReconstructEventTargetTreeRecursively() override {
    operations.emplace_back("reconstruct_event_target_tree");
    if (ref_) {
      ref_->ReconstructEventTargetTreeRecursively();
    }
  }
  void UpdatePlatformEventBundle(int id, PlatformEventBundle bundle) override {
    if (ref_) {
      ref_->UpdatePlatformEventBundle(id, std::move(bundle));
    }
  }

  std::vector<std::string> operations;
  std::vector<size_t> display_list_batch_sizes;
  std::vector<size_t> display_list_batch_capacities;
  std::vector<std::vector<int>> display_list_batch_ids;
  std::vector<CreatedImage> created_images_;
  bool fail_image_creation_{false};
  bool can_reuse_image_on_resize_{false};
  std::vector<float> enqueued_opacity_updates;
  bool can_update_image_{false};
  std::vector<int32_t> updated_image_keys_;
  std::vector<uint32_t> updated_image_changes_;
  base::String updated_image_src_;
  ImagePaintInfo updated_image_info_;
  std::array<float, 2> updated_image_size_{};

 private:
  TestNativePaintingCtxPlatformRef* ref_ = nullptr;
  int32_t next_image_key_{1000};
};

// A MockPaintingContext whose platform ref is a real
// NativePaintingCtxPlatformRef so that Fragment::Draw() can exercise
// UpdateDisplayList / event-target reconstruction paths.
class NativeMockPaintingContext : public MockPaintingContext,
                                  public TestNativePaintingContext {
 public:
  NativeMockPaintingContext() {
    auto ref = std::make_shared<TestNativePaintingCtxPlatformRef>();
    platform_ref_ = ref;
    SetPlatformRef(ref.get());
  }

  NativePaintingContext* CastToNativeCtx() override { return this; }

  bool NeedsOverlayAttachmentUpdates() const override { return true; }

  void UpdateOverlayAttachment(int id, bool attached) override {
    overlay_attachments.emplace_back(id, attached);
  }

  std::vector<std::pair<int, bool>> overlay_attachments;

  void FinishTasmOperation(
      const std::shared_ptr<PipelineOptions>& options) override {
    TestNativePaintingContext::FinishTasmOperation(options);
  }

  void FinishLayoutOperation(
      const std::shared_ptr<PipelineOptions>& options) override {
    TestNativePaintingContext::FinishLayoutOperation(options);
  }

  TestNativePaintingCtxPlatformRef* GetNativePlatformRef() {
    return static_cast<TestNativePaintingCtxPlatformRef*>(platform_ref_.get());
  }
};

TEST(NativePaintingCtxPlatformRefTest,
     ScheduleDestroyImageUsesWeakRefAndNoOpsAfterDestroy) {
  auto ref = std::make_shared<TestNativePaintingCtxPlatformRef>();
  ref->UseCurrentThreadAsTaskRunnerForTest();

  ref->ScheduleDestroyImage(11);
  EXPECT_THAT(ref->destroyed_image_keys, ::testing::ElementsAre(11));

  ref->Destroy();
  ref->ScheduleDestroyImage(12);
  ref->Destroy();
  EXPECT_THAT(ref->destroyed_image_keys, ::testing::ElementsAre(11));
}

TEST(NativePaintingCtxPlatformRefTest, UpdatesTextEventTargetRangesByTextId) {
  TestNativePaintingCtxPlatformRef ref;

  ref.UpdateTextEventTargetRanges(1, {{11, 0, 2}, {12, 2, 4}});
  ref.UpdateTextEventTargetRanges(2, {{21, 4, 6}});
  ref.UpdateTextEventTargetRanges(1, {{13, 6, 8}});

  const auto* first_ranges = ref.GetTextEventTargetRanges(1);
  ASSERT_NE(first_ranges, nullptr);
  ASSERT_EQ(first_ranges->size(), 1u);
  EXPECT_EQ((*first_ranges)[0].sign, 13);
  const auto* second_ranges = ref.GetTextEventTargetRanges(2);
  ASSERT_NE(second_ranges, nullptr);
  ASSERT_EQ(second_ranges->size(), 1u);
  EXPECT_EQ((*second_ranges)[0].sign, 21);
  EXPECT_EQ(ref.GetTextEventTargetRanges(3), nullptr);

  ref.UpdateTextEventTargetRanges(2, {});
  EXPECT_EQ(ref.GetTextEventTargetRanges(2), nullptr);
  ASSERT_NE(ref.GetTextEventTargetRanges(1), nullptr);
  EXPECT_EQ(ref.GetTextEventTargetRanges(1)->size(), 1u);
}

TEST(NativePaintingCtxPlatformRefTest,
     PreservesTextRangeOrderBeyondInlineCapacity) {
  TestNativePaintingCtxPlatformRef ref;
  for (int32_t id = 8; id > 0; --id) {
    // The inner target must stay before its enclosing target, regardless of
    // sign.
    ref.UpdateTextEventTargetRanges(id,
                                    {{id * 10 + 2, 1, 2}, {id * 10 + 1, 0, 3}});
  }
  ref.UpdateTextEventTargetRanges(4, {});
  ref.UpdateTextEventTargetRanges(99, {});
  EXPECT_EQ(ref.GetTextEventTargetRanges(4), nullptr);
  EXPECT_EQ(ref.GetTextEventTargetRanges(99), nullptr);
  for (int32_t id = 1; id <= 8; ++id) {
    if (id == 4) {
      continue;
    }
    const auto* ranges = ref.GetTextEventTargetRanges(id);
    ASSERT_NE(ranges, nullptr);
    ASSERT_EQ(ranges->size(), 2u);
    EXPECT_EQ((*ranges)[0].sign, id * 10 + 2);
    EXPECT_EQ((*ranges)[1].sign, id * 10 + 1);
  }
}

class FragmentDrawTest : public ::testing::Test {
 public:
  static void SetUpTestSuite() { base::UIThread::Init(); }

  FragmentDrawTest() {}
  ~FragmentDrawTest() override {}

  void SetUp() override {
    LynxEnvConfig lynx_env_config(kConfigWidth, kConfigHeight,
                                  kDefaultLayoutsUnitPerPx,
                                  kDefaultPhysicalPixelsPerLayoutUnit);
    tasm_mediator = std::make_shared<
        ::testing::NiceMock<lynx::tasm::test::MockTasmDelegate>>();
    manager = std::make_unique<lynx::tasm::ElementManager>(
        std::make_unique<NativeMockPaintingContext>(), tasm_mediator.get(),
        lynx_env_config);
    auto config = std::make_shared<PageConfig>();
    manager->page_options_.embedded_mode_ = static_cast<EmbeddedMode>(
        static_cast<int32_t>(manager->page_options_.embedded_mode_) |
        static_cast<int32_t>(EmbeddedMode::FRAGMENT_LAYER_RENDER));
    manager->page_options_.embedded_mode_ = static_cast<EmbeddedMode>(
        static_cast<int32_t>(manager->page_options_.embedded_mode_) |
        static_cast<int32_t>(EmbeddedMode::LAYOUT_IN_ELEMENT));
    config->SetEnableZIndex(true);
    config->SetEnableFiberArch(true);
    manager->SetConfig(config);
  }

  std::unique_ptr<lynx::tasm::ElementManager> manager;
  std::shared_ptr<::testing::NiceMock<test::MockTasmDelegate>> tasm_mediator;
};

class ClipPathFragmentTest : public FragmentDrawTest {
 public:
  static void SetUpTestSuite() { base::UIThread::Init(); }
  void SetUp() override {
    FragmentDrawTest::SetUp();
    context = static_cast<NativeMockPaintingContext*>(
        manager->painting_context()->impl());
    element = manager->CreateFiberView();
    fragment = element->fragment_impl();
    layout.size_ = FloatSize(100, 100);
    fragment->UpdateLayout(layout);
  }
  void SetClip(const char* css) {
    CSSParserConfigs config;
    StyleMap styles;
    ASSERT_TRUE(UnitHandler::Process(kPropertyIDClipPath, lepus::Value(css),
                                     styles, config));
    auto* style = element->computed_css_style();
    style->ClearDirtyBits();
    element->SetStyleInternal(kPropertyIDClipPath,
                              styles.at(kPropertyIDClipPath));
    element->PushStyleToBundle();
    // Recording must rely on Fragment's flag, after CSS state is consumed.
    style->ClearDirtyBits();
  }
  DisplayList Record() {
    DisplayListBuilder builder;
    fragment->DrawFull(builder);
    return builder.Build();
  }
  NativeMockPaintingContext* context;
  fml::RefPtr<ViewElement> element;
  Fragment* fragment;
  LayoutResultForRendering layout;
};

TEST_F(ClipPathFragmentTest, DiffResetAndRetainedListLifetime) {
  SetClip("circle(10px at 20px 30px)");
  auto old = Record();
  ASSERT_EQ(old.GetPathCount(), 1u);
  EXPECT_FALSE(fragment->cached_clip_path_.dirty);
  auto old_key = old.GetPath(0)->GetKey();
  SetClip("circle(20px at 20px 30px)");
  EXPECT_TRUE(fragment->cached_clip_path_.dirty);
  EXPECT_TRUE(fragment->NeedRedraw());
  auto updated = Record();
  ASSERT_EQ(updated.GetPathCount(), 1u);
  EXPECT_NE(updated.GetPath(0)->GetKey(), old_key);
  EXPECT_EQ(old.GetPath(0)->GetKey(), old_key);
  auto* style = element->computed_css_style();
  style->ResetValue(kPropertyIDClipPath);
  element->PushStyleToBundle();
  style->ClearDirtyBits();
  auto reset = Record();
  EXPECT_EQ(reset.GetPathCount(), 0u);
  auto items = CollectDisplayListItems(reset);
  ASSERT_GE(items.size(), 2u);
  EXPECT_EQ(items.front().type, DisplayListOpType::kBegin);
  EXPECT_EQ(items.back().type, DisplayListOpType::kEnd);
  EXPECT_EQ(old.GetPath(0)->GetKey(), old_key);
  element = nullptr;
  EXPECT_EQ(old.GetPath(0)->GetKey(), old_key);
}

TEST_F(ClipPathFragmentTest, RedrawTranslationAndSameSizeReusePath) {
  SetClip("path(\"m1e2 3 A10 20 45 01-2.5 .3z\")");
  auto first = Record();
  ASSERT_EQ(first.GetPathCount(), 1u);
  auto* path = first.GetPath(0);
  auto construction_marker =
      gfx::Path::MakeRect(0, 0, gfx::GetTestPathImplFactory());
  fragment->ClearPaintDirtyState();
  element->SetStyleInternal(kPropertyIDBackgroundColor, CSSValue(0xff010203u));
  fragment->InvalidateForRedraw();
  auto repaint = Record();
  EXPECT_EQ(repaint.GetPath(0), path);
  fragment->drawing_offset_[0] = 25;
  fragment->drawing_offset_[1] = 35;
  fragment->UpdateLayout(layout);
  auto moved = Record();
  EXPECT_EQ(moved.GetPath(0), path);
  layout.size_ = FloatSize(200, 300);
  fragment->UpdateLayout(layout);
  auto resized = Record();
  EXPECT_EQ(resized.GetPath(0), path);
  // A flattened fragment is recorded repeatedly into its parent list.
  EXPECT_FALSE(fragment->has_platform_renderer_);
  auto parent_record = Record();
  EXPECT_EQ(parent_record.GetPath(0), path);
  auto after_redraws = gfx::Path::MakeRect(0, 0, gfx::GetTestPathImplFactory());
  EXPECT_EQ(after_redraws->GetKey(), construction_marker->GetKey() + 1);
  EXPECT_EQ(std::get<gfx::SvgPathView>(path->GetSourceView()).data,
            "m1e2 3 A10 20 45 01-2.5 .3z");
}

TEST_F(ClipPathFragmentTest, OnlyRelevantReferenceDimensionsInvalidate) {
  SetClip("ellipse(50% 10px at 20px 30px)");
  auto initial = Record();
  ASSERT_EQ(initial.GetPathCount(), 1u);
  auto key = initial.GetPath(0)->GetKey();
  layout.size_ = FloatSize(100, 200);
  fragment->UpdateLayout(layout);
  auto height = Record();
  EXPECT_EQ(height.GetPath(0)->GetKey(), key);
  layout.size_ = FloatSize(200, 200);
  fragment->UpdateLayout(layout);
  auto width = Record();
  ASSERT_EQ(width.GetPathCount(), 1u);
  EXPECT_NE(width.GetPath(0)->GetKey(), key);
  const auto view = std::get<gfx::PathView>(width.GetPath(0)->GetSourceView());
  ASSERT_EQ(view.header.point_count, 13u);
  EXPECT_EQ(view.points[0].x, 100);
  EXPECT_EQ(view.points[3].y, 10);
  SetClip("circle(10px at 20px 30px)");
  auto absolute = Record();
  layout.size_ = FloatSize(300, 400);
  fragment->UpdateLayout(layout);
  EXPECT_EQ(Record().GetPath(0), absolute.GetPath(0));
}

TEST_F(ClipPathFragmentTest, SvgUnitChangeAndVisibilityPreserveOldSources) {
  SetClip("path(\"M0 0 L10 10Z\")");
  auto old = Record();
  ASSERT_EQ(old.GetPathCount(), 1u);
  element->computed_css_style()->length_context_.layouts_unit_per_px_ = 2;
  fragment->InvalidateClipPathIfSourceScaleChanged();
  EXPECT_TRUE(fragment->NeedRedraw());
  EXPECT_TRUE(fragment->cached_clip_path_.dirty);
  EXPECT_EQ(fragment->cached_clip_path_.source_to_layout_scale, 1);
  auto updated = Record();
  ASSERT_EQ(updated.GetPathCount(), 1u);
  EXPECT_FALSE(fragment->cached_clip_path_.dirty);
  EXPECT_EQ(fragment->cached_clip_path_.source_to_layout_scale, 2);
  EXPECT_EQ(Record().GetPath(0), updated.GetPath(0));
  EXPECT_NE(updated.GetPath(0)->GetKey(), old.GetPath(0)->GetKey());
  EXPECT_EQ(std::get<gfx::SvgPathView>(old.GetPath(0)->GetSourceView())
                .source_to_layout_scale,
            1);
  EXPECT_EQ(std::get<gfx::SvgPathView>(updated.GetPath(0)->GetSourceView())
                .source_to_layout_scale,
            2);
  element->display_none_ = true;
  EXPECT_EQ(Record().GetPathCount(), 0u);
  element->display_none_ = false;
  EXPECT_EQ(Record().GetPath(0), updated.GetPath(0));
}

TEST_F(ClipPathFragmentTest, ClipPrecedesDecorationsAndOverflowRemains) {
  SetClip("inset(10px round 5px)");
  auto child = manager->CreateFiberView();
  fragment->children_.push_back(child->fragment_impl());
  element->SetStyleInternal(kPropertyIDBackgroundColor, CSSValue(0xff010203u));
  element->computed_css_style()->origin_overflow_ =
      starlight::ComputedCSSStyle::OVERFLOW_HIDDEN;
  auto list = Record();
  auto items = CollectDisplayListItems(list);
  ASSERT_GT(items.size(), 3u);
  EXPECT_EQ(items[0].type, DisplayListOpType::kBegin);
  EXPECT_EQ(items[1].type, DisplayListOpType::kClipPath);
  auto fill = std::find_if(items.begin(), items.end(), [](const auto& item) {
    return item.type == DisplayListOpType::kFill;
  });
  EXPECT_NE(fill, items.end());
  EXPECT_TRUE(std::any_of(items.begin(), items.end(), [](const auto& item) {
    return item.type == DisplayListOpType::kClipRect;
  }));
}

TEST_F(ClipPathFragmentTest, OwnerClipUpdatesPreserveContentAndOverflow) {
  fragment->has_platform_renderer_ = true;
  SetClip("inset(10px round 5px)");
  element->SetStyleInternal(kPropertyIDBackgroundColor, CSSValue(0xff010203u));
  element->computed_css_style()->origin_overflow_ =
      starlight::ComputedCSSStyle::OVERFLOW_HIDDEN;
  auto child = manager->CreateFiberView();
  fragment->children_.push_back(child->fragment_impl());
  DisplayListBuilder initial_builder;
  fragment->OnDraw(initial_builder);
  auto initial = initial_builder.Build();
  const auto* clip =
      LastSubtreeProperty(initial, DisplayListSubtreePropertyOpType::kClipPath);
  ASSERT_NE(clip, nullptr);
  EXPECT_EQ(clip->data.clip_path.x, 10);
  EXPECT_EQ(clip->data.clip_path.y, 10);
  auto items = CollectDisplayListItems(initial);
  EXPECT_TRUE(std::any_of(items.begin(), items.end(), [](const auto& item) {
    return item.type == DisplayListOpType::kClipRect;
  }));
  EXPECT_FALSE(std::any_of(items.begin(), items.end(), [](const auto& item) {
    return item.type == DisplayListOpType::kClipPath;
  }));
  SetClip("path(\"M0 0L20 20Z\")");
  EXPECT_FALSE(fragment->NeedRedraw());
  DisplayListBuilder update_builder;
  fragment->OnDraw(update_builder);
  auto update = update_builder.Build();
  EXPECT_EQ(update.GetContentItemsSize(), 0u);
  EXPECT_EQ(update.GetSubtreePropertiesSize(), 1u);
  auto* path = update.GetPath(0);
  ASSERT_NE(path, nullptr);

  element->computed_css_style()->length_context_.layouts_unit_per_px_ = 2;
  DisplayListBuilder scale_builder;
  fragment->OnDraw(scale_builder);
  auto scale = scale_builder.Build();
  EXPECT_EQ(scale.GetContentItemsSize(), 0u);
  EXPECT_EQ(scale.GetSubtreePropertiesSize(), 1u);
  ASSERT_NE(scale.GetPath(0), nullptr);
  EXPECT_NE(scale.GetPath(0), path);
  EXPECT_EQ(std::get<gfx::SvgPathView>(scale.GetPath(0)->GetSourceView())
                .source_to_layout_scale,
            2);

  DisplayListBuilder clean_builder;
  fragment->OnDraw(clean_builder);
  auto clean = clean_builder.Build();
  EXPECT_EQ(clean.GetContentItemsSize(), 0u);
  EXPECT_EQ(clean.GetSubtreePropertiesSize(), 0u);
}

class ClipPathPipelineTest : public ClipPathFragmentTest,
                             public ::testing::WithParamInterface<bool> {};

TEST_P(ClipPathPipelineTest, StyleFlushAndQueuedListsReuseAndResetClip) {
  manager->enable_new_styling_pipeline_ = GetParam();
  auto page = manager->CreateFiberPage("0", 0);
  page->SetStyle(kPropertyIDClipPath, lepus::Value("path(\"M0 0L10 10Z\")"));
  page->FlushActionsAsRoot();
  auto* owner = page->fragment_impl();
  ASSERT_NE(owner, nullptr);
  owner->UpdateLayout(layout);
  owner->Draw();
  auto* platform = context->GetNativePlatformRef();
  const auto* initial = platform->GetDisplayListForRenderer(owner->id());
  auto* renderer = static_cast<TestPlatformRenderer*>(
      platform->renderers_.at(owner->id()).get());
  ASSERT_NE(initial, nullptr);
  ASSERT_EQ(initial->GetPathCount(), 1u);
  auto retained_path = owner->cached_clip_path_.resolved.path;
  const auto key = retained_path->GetKey();

  page->SetStyle(kPropertyIDBackgroundColor, lepus::Value("#123456"));
  page->FlushActionsAsRoot();
  owner->Draw();
  const auto* repaint = platform->GetDisplayListForRenderer(owner->id());
  EXPECT_EQ(renderer->GetClipPath()->GetKey(), key);
  const auto* retained_content = repaint->GetContentItemsData();

  page->SetStyle(kPropertyIDClipPath, lepus::Value("path(\"M0 0L20 20Z\")"));
  page->FlushActionsAsRoot();
  owner->Draw();
  ASSERT_NE(renderer->GetClipPath(), nullptr);
  EXPECT_NE(renderer->GetClipPath()->GetKey(), key);
  EXPECT_EQ(renderer->last_content_items_size, 0u);
  EXPECT_EQ(renderer->last_subtree_properties_size, 1u);
  EXPECT_EQ(renderer->GetDisplayList().GetContentItemsData(), retained_content);
  EXPECT_EQ(std::get<gfx::SvgPathView>(retained_path->GetSourceView()).data,
            "M0 0L10 10Z");

  page->SetStyle(kPropertyIDClipPath, lepus::Value());
  page->FlushActionsAsRoot();
  owner->Draw();
  EXPECT_EQ(renderer->GetClipPath(), nullptr);
  EXPECT_EQ(renderer->last_content_items_size, 0u);
  EXPECT_EQ(renderer->last_subtree_properties_size, 1u);
  EXPECT_EQ(renderer->GetDisplayList().GetContentItemsData(), retained_content);

  page->SetStyle(kPropertyIDClipPath, lepus::Value("path(\"M0 0L30 30Z\")"));
  page->FlushActionsAsRoot();
  EXPECT_FALSE(owner->NeedRedraw());
  owner->Draw();
  ASSERT_NE(renderer->GetClipPath(), nullptr);
  EXPECT_EQ(renderer->last_content_items_size, 0u);
  const auto restored_key = renderer->GetClipPath()->GetKey();
  EXPECT_EQ(
      std::get<gfx::SvgPathView>(renderer->GetClipPath()->GetSourceView()).data,
      "M0 0L30 30Z");
  page->SetStyle(kPropertyIDOpacity, lepus::Value(0.75));
  page->FlushActionsAsRoot();
  EXPECT_FALSE(owner->NeedRedraw());
  owner->Draw();
  EXPECT_EQ(renderer->GetClipPath()->GetKey(), restored_key);
}

TEST_P(ClipPathPipelineTest,
       ClipUpdatesPreserveRetainedContentAndImplLifetime) {
  auto state = std::make_shared<ClipPathFactoryState>();
  context->path_factory_ = std::make_unique<TestClipPathFactory>(state);
  manager->enable_new_styling_pipeline_ = GetParam();
  auto page = manager->CreateFiberPage("0", 0);
  page->SetStyle(kPropertyIDClipPath, lepus::Value("path(\"M0 0L10 10Z\")"));
  page->FlushActionsAsRoot();
  auto* owner = page->fragment_impl();
  owner->UpdateLayout(layout);
  owner->Draw();
  auto* platform = context->GetNativePlatformRef();
  auto* renderer = static_cast<TestPlatformRenderer*>(
      platform->renderers_.at(owner->id()).get());
  auto old = owner->cached_clip_path_.resolved.path;
  const auto* content = renderer->GetDisplayList().GetContentItemsData();
  const auto* bytes =
      std::get<gfx::SvgPathView>(old->GetSourceView()).data.data();
  EXPECT_EQ(state->constructions, 1);
  page->SetStyle(kPropertyIDClipPath, lepus::Value("path(\"M0 0L20 20Z\")"));
  page->FlushActionsAsRoot();
  EXPECT_FALSE(owner->NeedRedraw());
  owner->Draw();
  ASSERT_NE(renderer->GetClipPath(), nullptr);
  EXPECT_NE(renderer->GetClipPath()->GetKey(), old->GetKey());
  EXPECT_EQ(
      std::get<gfx::SvgPathView>(renderer->GetClipPath()->GetSourceView()).data,
      "M0 0L20 20Z");
  EXPECT_EQ(std::get<gfx::SvgPathView>(old->GetSourceView()).data.data(),
            bytes);
  EXPECT_EQ(renderer->last_content_items_size, 0u);
  EXPECT_EQ(renderer->last_subtree_properties_size, 1u);
  EXPECT_EQ(renderer->GetDisplayList().GetContentItemsData(), content);
  EXPECT_EQ(state->constructions, 2);
  owner->Draw();
  EXPECT_EQ(state->constructions, 2);
  page->SetStyle(kPropertyIDClipPath, lepus::Value());
  page->FlushActionsAsRoot();
  owner->Draw();
  EXPECT_EQ(renderer->GetClipPath(), nullptr);
  EXPECT_EQ(state->destructions, 1);
  old = nullptr;
  // The retained content list still owns its original path table after the
  // layer clip is cleared. Retiring the renderer ends that final ownership.
  EXPECT_EQ(state->destructions, 1);
  platform->Destroy();
  EXPECT_EQ(state->destructions, 2);
}

TEST_P(ClipPathPipelineTest, ClipChangesReparentZIndexDescendants) {
  manager->enable_new_styling_pipeline_ = GetParam();
  auto page = manager->CreateFiberPage("0", 0);
  auto parent = manager->CreateFiberView();
  auto child = manager->CreateFiberView();
  page->InsertNode(parent);
  parent->InsertNode(child);
  child->SetStyle(kPropertyIDZIndex, lepus::Value(1));
  page->FlushActionsAsRoot();
  EXPECT_EQ(child->fragment_impl()->fragment_parent(), page->fragment_impl());

  parent->SetStyle(kPropertyIDClipPath, lepus::Value("circle(10px)"));
  page->FlushActionsAsRoot();
  EXPECT_TRUE(parent->IsStackingContextNode());
  EXPECT_TRUE(parent->fragment_impl()->has_platform_renderer_);
  EXPECT_TRUE(parent->fragment_impl()->NeedRestacking());
  manager->UpdateDirtyStackingContexts();
  EXPECT_FALSE(parent->fragment_impl()->NeedRestacking());
  EXPECT_EQ(child->fragment_impl()->fragment_parent(), parent->fragment_impl());

  parent->SetStyle(kPropertyIDClipPath, lepus::Value());
  page->FlushActionsAsRoot();
  EXPECT_FALSE(parent->IsStackingContextNode());
  EXPECT_TRUE(parent->fragment_impl()->NeedRestacking());
  manager->UpdateDirtyStackingContexts();
  EXPECT_FALSE(parent->fragment_impl()->NeedRestacking());
  EXPECT_EQ(child->fragment_impl()->fragment_parent(), page->fragment_impl());
}

TEST_P(ClipPathPipelineTest, ClipPathCreatesOwnerLayerWithZIndexDisabled) {
  manager->enable_new_styling_pipeline_ = GetParam();
  auto config = std::make_shared<PageConfig>();
  config->SetEnableFiberArch(true);
  config->SetEnableZIndex(false);
  manager->SetConfig(config);
  auto page = manager->CreateFiberPage("0", 0);
  auto view = manager->CreateFiberView();
  view->SetAttribute("flatten", lepus::Value(true));
  view->SetStyle(kPropertyIDClipPath, lepus::Value("none"));
  page->InsertNode(view);
  page->FlushActionsAsRoot();
  EXPECT_TRUE(page->IsStackingContextNode());
  EXPECT_FALSE(view->IsStackingContextNode());
  EXPECT_FALSE(view->fragment_impl()->has_platform_renderer_);

  view->SetStyle(kPropertyIDClipPath, lepus::Value("circle(10px)"));
  page->FlushActionsAsRoot();
  ASSERT_TRUE(view->IsStackingContextNode());
  auto* owner = view->fragment_impl();
  ASSERT_TRUE(owner->has_platform_renderer_);
  owner->UpdateLayout(layout);
  owner->Draw();
  auto* platform = context->GetNativePlatformRef();
  auto* renderer = static_cast<TestPlatformRenderer*>(
      platform->renderers_.at(owner->id()).get());
  ASSERT_NE(renderer->GetClipPath(), nullptr);
  const auto items = CollectDisplayListItems(renderer->GetDisplayList());
  EXPECT_TRUE(std::none_of(items.begin(), items.end(), [](const auto& item) {
    return item.type == DisplayListOpType::kClipPath;
  }));
  const auto* content = renderer->GetDisplayList().GetContentItemsData();

  view->SetStyle(kPropertyIDClipPath, lepus::Value());
  page->FlushActionsAsRoot();
  EXPECT_FALSE(view->IsStackingContextNode());
  EXPECT_TRUE(page->IsStackingContextNode());
  owner->Draw();
  EXPECT_EQ(renderer->GetClipPath(), nullptr);
  EXPECT_EQ(renderer->last_content_items_size, 0u);
  EXPECT_EQ(renderer->last_subtree_properties_size, 1u);
  EXPECT_EQ(renderer->GetDisplayList().GetContentItemsData(), content);
}

TEST_P(ClipPathPipelineTest, CustomClipOverridesRestoreCSSAndDefault) {
  manager->enable_new_styling_pipeline_ = GetParam();
  for (bool has_css_clip : {false, true}) {
    auto page = manager->CreateFiberPage("0", 0);
    auto view = manager->CreateFiberView();
    if (has_css_clip) {
      view->SetStyle(kPropertyIDClipPath,
                     lepus::Value("circle(10px at 20px 30px)"));
    }
    auto override_path =
        gfx::Path::MakeRect(30, 40, gfx::GetTestPathImplFactory());
    bool emit_override = true;
    TestCustomDrawCallbacks functions;
    functions.draw_layer_properties = [&](Fragment&,
                                          DisplayListBuilder& builder) {
      if (emit_override) {
        builder.ClipPathProperty(override_path, gfx::PathFillRule::kEvenOdd, 3,
                                 4);
      }
    };
    view->SetCustomDrawHandler(MakeCustomDrawHandler(std::move(functions)));
    page->InsertNode(view);
    page->FlushActionsAsRoot();
    auto* owner = view->fragment_impl();
    ASSERT_TRUE(owner->has_platform_renderer_);
    owner->UpdateLayout(layout);
    owner->Draw();
    auto* platform = context->GetNativePlatformRef();
    auto* renderer = static_cast<TestPlatformRenderer*>(
        platform->renderers_.at(owner->id()).get());
    EXPECT_EQ(renderer->GetClipPath(), override_path.get());
    auto css_path = owner->cached_clip_path_.resolved.path;
    EXPECT_EQ(static_cast<bool>(css_path), has_css_clip);
    const auto* content = renderer->GetDisplayList().GetContentItemsData();

    emit_override = false;
    owner->InvalidateForSubtreeProperty();
    owner->Draw();
    EXPECT_EQ(renderer->GetClipPath(), css_path.get());
    EXPECT_EQ(renderer->GetClipPathFillRule(), gfx::PathFillRule::kNonzero);
    EXPECT_EQ(renderer->GetClipPathOffset()[0], has_css_clip ? 20 : 0);
    EXPECT_EQ(renderer->GetClipPathOffset()[1], has_css_clip ? 30 : 0);
    EXPECT_EQ(renderer->last_content_items_size, 0u);
    EXPECT_EQ(renderer->GetDisplayList().GetContentItemsData(), content);

    emit_override = true;
    owner->InvalidateForSubtreeProperty();
    owner->Draw();
    EXPECT_EQ(renderer->GetClipPath(), override_path.get());
    view->SetCustomDrawHandler(nullptr);
    page->FlushActionsAsRoot();
    owner->Draw();
    EXPECT_EQ(renderer->GetClipPath(), css_path.get());
    EXPECT_EQ(renderer->GetClipPathFillRule(), gfx::PathFillRule::kNonzero);
    EXPECT_EQ(renderer->GetClipPathOffset()[0], has_css_clip ? 20 : 0);
    EXPECT_EQ(renderer->GetClipPathOffset()[1], has_css_clip ? 30 : 0);

    view->computed_css_style()->ClearDirtyBits();
    owner->InvalidateForSubtreeProperty();
    DisplayListBuilder unchanged;
    owner->OnDraw(unchanged);
    auto list = unchanged.Build();
    EXPECT_EQ(list.GetContentItemsSize(), 0u);
    EXPECT_EQ(list.GetSubtreePropertiesSize(), 0u);
    EXPECT_EQ(renderer->GetClipPath(), css_path.get());
  }
}

INSTANTIATE_TEST_SUITE_P(StylingPipelines, ClipPathPipelineTest,
                         ::testing::Bool());

static void RecordCustomDrawRect(DisplayListBuilder& builder, uint32_t color) {
  RoundedRectangle rect;
  rect.SetWidth(10);
  rect.SetHeight(10);
  int32_t index = -1;
  builder.RecordBoxModel(rect, index).Fill(color, index);
}

class CustomDrawFlushTest
    : public FragmentDrawTest,
      public ::testing::WithParamInterface<std::tuple<int, int>> {
 public:
  static void SetUpTestSuite() { base::UIThread::Init(); }

  void SetUp() override {
    FragmentDrawTest::SetUp();
    manager->SetThreadStrategy(
        std::get<1>(GetParam()) == 0
            ? base::ThreadStrategyForRendering::ALL_ON_UI
            : base::ThreadStrategyForRendering::MULTI_THREADS);
    const int strategy = std::get<0>(GetParam());
    manager->SetEnableParallelElement(strategy != 0);
    manager->enable_level_order_traversing_ = strategy == 2;
    LynxEnv::GetInstance()
        .external_env_map_[LynxEnv::Key::ENABLE_LEVEL_ORDER_TRAVERSING] =
        strategy == 2 ? "true" : "false";
  }

  void TearDown() override {
    LynxEnv::GetInstance()
        .external_env_map_[LynxEnv::Key::ENABLE_LEVEL_ORDER_TRAVERSING] =
        "false";
    manager->enable_level_order_traversing_ = false;
  }
};

INSTANTIATE_TEST_SUITE_P(FlushStrategies, CustomDrawFlushTest,
                         ::testing::Combine(::testing::Values(0, 1, 2),
                                            ::testing::Values(0, 3)));

TEST_P(CustomDrawFlushTest,
       CustomDrawIsInstalledUpdatedAndClearedOnlyDuringFlush) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto element = manager->CreateFiberView();
  page->InsertNode(element);
  int calls = 0;
  auto binding = [&calls](int value) {
    TestCustomDrawCallbacks functions;
    functions.draw_foreground =
        [&calls, value](Fragment&, DisplayListBuilder&) { calls += value; };
    return functions;
  };
  auto draw = [&]() {
    DisplayListBuilder builder;
    element->fragment_impl()->OnDraw(builder);
    return builder.Build();
  };
  element->SetCustomDrawHandler(MakeCustomDrawHandler(binding(1)));
  EXPECT_TRUE(element->dirty() & Element::kDirtyCustomDraw);
  EXPECT_FALSE(element->fragment_impl()->HasCustomDraw());
  EXPECT_EQ(calls, 0);
  page->FlushActionsAsRoot();
  EXPECT_FALSE(element->dirty() & Element::kDirtyCustomDraw);
  EXPECT_TRUE(element->fragment_impl()->HasCustomDraw());
  EXPECT_EQ(calls, 0);
  draw();
  EXPECT_EQ(calls, 1);
  auto replacement = binding(10);
  element->SetCustomDrawHandler(MakeCustomDrawHandler(std::move(replacement)));
  element->fragment_impl()->InvalidateForRedraw();
  draw();
  EXPECT_EQ(calls, 2);
  // Configuration-only updates use normal Flush without styles or attributes.
  EXPECT_EQ(element->dirty(), Element::kDirtyCustomDraw);
  page->FlushActionsAsRoot();
  EXPECT_FALSE(element->fragment_impl()->has_platform_renderer_);
  EXPECT_FALSE(element->dirty() & Element::kDirtyCustomDraw);
  draw();
  EXPECT_EQ(calls, 12);
  element->SetCustomDrawHandler(MakeCustomDrawHandler({}));
  EXPECT_FALSE(element->HasCustomDrawHandler());
  EXPECT_TRUE(element->fragment_impl()->HasCustomDraw());
  page->FlushActionsAsRoot();
  EXPECT_FALSE(element->fragment_impl()->HasCustomDraw());
  draw();
  EXPECT_EQ(calls, 12);
}

TEST_F(FragmentDrawTest, CustomDrawBehindRecordsCommandsBeforeDefaultContent) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto element = manager->CreateFiberView();
  element->SetStyle(kPropertyIDBackgroundColor, lepus::Value("red"));
  page->InsertNode(element);
  TestCustomDrawCallbacks functions;
  functions.draw_behind = [](Fragment&, DisplayListBuilder& builder) {
    RecordCustomDrawRect(builder, 0xff0000ff);
  };
  element->SetCustomDrawHandler(MakeCustomDrawHandler(std::move(functions)));
  page->FlushActionsAsRoot();
  DisplayListBuilder builder;
  element->fragment_impl()->OnDraw(builder);
  const auto items = CollectDisplayListItems(builder.Build());
  ASSERT_EQ(items.front().type, DisplayListOpType::kBegin);
  ASSERT_EQ(items.back().type, DisplayListOpType::kEnd);
  std::vector<uint32_t> colors;
  for (const auto& item : items) {
    if (item.type == DisplayListOpType::kFill)
      colors.push_back(item.payload.fill.color);
  }
  EXPECT_EQ(colors, (std::vector<uint32_t>{0xff0000ff, 0xffff0000}));
}

TEST_P(CustomDrawFlushTest,
       CustomLayerPropertiesReuseContentAndRestoreCSSProperties) {
  auto page = manager->CreateFiberPage("0", 0);
  auto element = manager->CreateFiberView();
  element->SetStyle(kPropertyIDTransform, lepus::Value("translate(7px, 9px)"));
  element->SetStyle(kPropertyIDOpacity, lepus::Value(0.4));
  element->SetStyle(kPropertyIDBackgroundColor, lepus::Value("red"));
  page->InsertNode(element);
  int behind = 0;
  int foreground = 0;
  int layers = 0;
  bool emit_transform = true;
  bool emit_opacity = true;
  TestCustomDrawCallbacks functions;
  functions.draw_behind = [&](Fragment&, DisplayListBuilder&) { ++behind; };
  functions.draw_foreground = [&](Fragment&, DisplayListBuilder&) {
    ++foreground;
  };
  functions.draw_layer_properties = [&](Fragment&,
                                        DisplayListBuilder& builder) {
    ++layers;
    if (emit_transform) {
      gfx::Matrix44 matrix;
      matrix.preTranslate(40, 60, 0);
      builder.Transform(matrix);
    }
    if (emit_opacity) builder.Opacity(0.8f);
  };
  element->SetCustomDrawHandler(MakeCustomDrawHandler(std::move(functions)));
  page->FlushActionsAsRoot();
  auto* fragment = element->fragment_impl();
  ASSERT_TRUE(fragment->has_platform_renderer_);
  ASSERT_TRUE(fragment->HasCustomLayerProperties());
  auto renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      element->impl_id(), PlatformRendererType::kView);
  auto draw = [&](float x, float y, float opacity, bool expect_content) {
    DisplayListBuilder builder;
    fragment->OnDraw(builder);
    auto list = builder.Build();
    EXPECT_EQ(list.GetContentItemsSize() > 0, expect_content);
    auto* property =
        LastSubtreeProperty(list, DisplayListSubtreePropertyOpType::kOpacity);
    ASSERT_NE(property, nullptr);
    EXPECT_FLOAT_EQ(property->data.opacity, opacity);
    renderer->UpdateDisplayList(std::move(list));
    ASSERT_NE(renderer->GetTransform(), nullptr);
    EXPECT_FLOAT_EQ(renderer->GetTransform()->data.transform[12], x);
    EXPECT_FLOAT_EQ(renderer->GetTransform()->data.transform[13], y);
  };
  draw(40, 60, 0.8f, true);
  EXPECT_EQ(behind, 1);
  EXPECT_EQ(foreground, 1);
  EXPECT_EQ(layers, 1);

  // A property-only update runs the layer hook without recording content.
  // Omitting a property restores CSS even though the CSS value did not change.
  // This test calls OnDraw directly; finish the style-change bookkeeping first.
  element->computed_css_style()->ClearChanged();
  emit_opacity = false;
  EXPECT_FALSE(element->computed_css_style()->OpacityChanged());
  fragment->InvalidateForSubtreeProperty();
  draw(40, 60, 0.4f, false);
  EXPECT_EQ(behind, 1);
  EXPECT_EQ(foreground, 1);
  EXPECT_EQ(layers, 2);
  emit_transform = false;
  EXPECT_FALSE(element->computed_css_style()->TransformChanged());
  fragment->InvalidateForSubtreeProperty();
  draw(7, 9, 0.4f, false);

  emit_transform = true;
  emit_opacity = true;
  fragment->InvalidateForSubtreeProperty();
  draw(40, 60, 0.8f, false);
  EXPECT_EQ(layers, 4);
  element->SetCustomDrawHandler(nullptr);
  // Re-resolving an unrelated style in the same flush must not erase the
  // explicit reset of the unchanged transform and opacity.
  element->SetStyle(kPropertyIDBackgroundColor, lepus::Value("blue"));
  page->FlushActionsAsRoot();
  EXPECT_FALSE(fragment->HasCustomDraw());
  draw(7, 9, 0.4f, true);
  EXPECT_EQ(layers, 4);
  EXPECT_EQ(behind, 1);
  EXPECT_EQ(foreground, 1);
  // The removal restores properties once. Later updates go back to ordinary
  // CSS change detection instead of continuing to publish defaults.
  element->computed_css_style()->ClearChanged();
  fragment->InvalidateForSubtreeProperty();
  DisplayListBuilder unchanged;
  fragment->OnDraw(unchanged);
  EXPECT_EQ(unchanged.Build().GetSubtreePropertiesSize(), 0u);
  EXPECT_EQ(layers, 4);
}

TEST_F(FragmentDrawTest, CustomForegroundOverflowClipIsIndependentOfChildren) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto element = manager->CreateFiberView();
  element->SetStyle(kPropertyIDWidth, lepus::Value("100px"));
  element->SetStyle(kPropertyIDHeight, lepus::Value("100px"));
  element->SetStyle(kPropertyIDOverflow, lepus::Value("hidden"));
  element->SetStyle(kPropertyIDBorderRadius, lepus::Value("20px"));
  page->InsertNode(element);
  TestCustomDrawCallbacks functions;
  functions.draw_foreground = [](Fragment& fragment,
                                 DisplayListBuilder& builder) {
    const auto& size = fragment.LayoutResult().layout_result.size_;
    RoundedRectangle rect;
    rect.SetWidth(size.width_);
    rect.SetHeight(size.height_);
    int32_t index = -1;
    builder.RecordBoxModel(rect, index).Fill(0xff00ff00, index);
  };
  element->SetCustomDrawHandler(MakeCustomDrawHandler(std::move(functions)));

  auto draw = [&](bool expect_clip) {
    page->FlushActionsAsRoot();
    page->Layout(std::make_shared<PipelineOptions>());
    DisplayListBuilder builder;
    element->fragment_impl()->OnDraw(builder);
    int clip_count = 0;
    bool found_foreground = false;
    for (const auto& item : CollectDisplayListItems(builder.Build())) {
      if (item.type == DisplayListOpType::kClipRect) {
        ++clip_count;
        EXPECT_EQ(item.payload.clip_rect.has_radii, 1u);
        EXPECT_FLOAT_EQ(item.payload.clip_rect.w, 100.f);
        EXPECT_FLOAT_EQ(item.payload.clip_rect.h, 100.f);
        for (float radius : item.payload.clip_rect.radii) {
          EXPECT_FLOAT_EQ(radius, 20.f);
        }
      } else if (item.type == DisplayListOpType::kFill &&
                 item.payload.fill.color == 0xff00ff00) {
        found_foreground = true;
        EXPECT_EQ(clip_count, expect_clip ? 1 : 0);
      }
    }
    EXPECT_TRUE(found_foreground);
    EXPECT_EQ(clip_count, expect_clip ? 1 : 0);
  };

  draw(true);
  element->InsertNode(manager->CreateFiberView());
  draw(true);
  element->SetStyle(kPropertyIDOverflow, lepus::Value("visible"));
  draw(false);
}

TEST_P(CustomDrawFlushTest,
       CustomDrawContentStaysFlattenedUntilLayerPropertiesAreBound) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto parent = manager->CreateFiberView();
  auto element = manager->CreateFiberView();
  auto child = manager->CreateFiberView();
  auto positioned = [](Element* target, int left, int top) {
    target->SetStyle(kPropertyIDPosition, lepus::Value("absolute"));
    target->SetStyle(kPropertyIDLeft,
                     lepus::Value(std::to_string(left) + "px"));
    target->SetStyle(kPropertyIDTop, lepus::Value(std::to_string(top) + "px"));
    target->SetStyle(kPropertyIDWidth, lepus::Value("50px"));
    target->SetStyle(kPropertyIDHeight, lepus::Value("50px"));
  };
  positioned(parent.get(), 12, 13);
  positioned(element.get(), 5, 7);
  positioned(child.get(), 3, 4);
  child->SetStyle(kPropertyIDOpacity, lepus::Value(0.5));
  element->SetStyle(kPropertyIDBackgroundColor, lepus::Value("red"));
  element->InsertNode(child);
  parent->InsertNode(element);
  page->InsertNode(parent);
  page->FlushActionsAsRoot();
  page->Layout(std::make_shared<PipelineOptions>());
  auto* fragment = element->fragment_impl();
  ASSERT_FALSE(fragment->has_platform_renderer_);
  ASSERT_TRUE(child->fragment_impl()->has_platform_renderer_);
  EXPECT_FLOAT_EQ(child->fragment_impl()->render_offset_[0], 17);
  EXPECT_FLOAT_EQ(child->fragment_impl()->render_offset_[1], 20);
  page->fragment_impl()->Draw();
  manager->need_layout_ = false;

  TestCustomDrawCallbacks functions;
  functions.draw_foreground = [](Fragment&, DisplayListBuilder& builder) {
    RecordCustomDrawRect(builder, 0xff00ff00);
  };
  functions.draw_behind = [](Fragment&, DisplayListBuilder& builder) {
    RecordCustomDrawRect(builder, 0xff0000ff);
  };
  element->SetCustomDrawHandler(MakeCustomDrawHandler(functions));
  page->FlushActionsAsRoot();
  EXPECT_TRUE(manager->need_layout_);
  ASSERT_FALSE(fragment->has_platform_renderer_);
  page->Layout(std::make_shared<PipelineOptions>());
  EXPECT_FLOAT_EQ(child->fragment_impl()->render_offset_[0], 17);
  EXPECT_FLOAT_EQ(child->fragment_impl()->render_offset_[1], 20);
  page->fragment_impl()->Draw();
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  const auto* list = context->GetNativePlatformRef()->GetDisplayListForRenderer(
      page->fragment_impl()->id());
  ASSERT_NE(list, nullptr);
  std::vector<uint32_t> colors;
  for (const auto& item : CollectDisplayListItems(*list)) {
    if (item.type == DisplayListOpType::kFill)
      colors.push_back(item.payload.fill.color);
  }
  EXPECT_EQ(colors,
            (std::vector<uint32_t>{0xff0000ff, 0xffff0000, 0xff00ff00}));

  manager->need_layout_ = false;
  functions.draw_layer_properties = [](Fragment&, DisplayListBuilder& builder) {
    builder.Opacity(0.75f);
  };
  element->SetCustomDrawHandler(MakeCustomDrawHandler(std::move(functions)));
  page->FlushActionsAsRoot();
  EXPECT_TRUE(manager->need_layout_);
  ASSERT_TRUE(fragment->has_platform_renderer_);
  page->Layout(std::make_shared<PipelineOptions>());
  EXPECT_FLOAT_EQ(fragment->render_offset_[0], 12);
  EXPECT_FLOAT_EQ(fragment->render_offset_[1], 13);
  EXPECT_FLOAT_EQ(child->fragment_impl()->render_offset_[0], 0);
  EXPECT_FLOAT_EQ(child->fragment_impl()->render_offset_[1], 0);
  EXPECT_TRUE(page->fragment_impl()->NeedRedraw());
  page->fragment_impl()->Draw();
  list = context->GetNativePlatformRef()->GetDisplayListForRenderer(
      fragment->id());
  ASSERT_NE(list, nullptr);
  colors.clear();
  for (const auto& item : CollectDisplayListItems(*list)) {
    if (item.type == DisplayListOpType::kFill)
      colors.push_back(item.payload.fill.color);
  }
  EXPECT_EQ(colors,
            (std::vector<uint32_t>{0xff0000ff, 0xffff0000, 0xff00ff00}));
  const auto* opacity =
      LastSubtreeProperty(*list, DisplayListSubtreePropertyOpType::kOpacity);
  ASSERT_NE(opacity, nullptr);
  EXPECT_FLOAT_EQ(opacity->data.opacity, 0.75f);

  manager->need_layout_ = false;
  element->SetCustomDrawHandler(nullptr);
  page->FlushActionsAsRoot();
  EXPECT_TRUE(manager->need_layout_);
  EXPECT_TRUE(fragment->has_platform_renderer_);
  page->Layout(std::make_shared<PipelineOptions>());
  EXPECT_FLOAT_EQ(fragment->render_offset_[0], 12);
  EXPECT_FLOAT_EQ(fragment->render_offset_[1], 13);
  EXPECT_FLOAT_EQ(child->fragment_impl()->render_offset_[0], 0);
  EXPECT_FLOAT_EQ(child->fragment_impl()->render_offset_[1], 0);
  page->fragment_impl()->Draw();
  list = context->GetNativePlatformRef()->GetDisplayListForRenderer(
      fragment->id());
  ASSERT_NE(list, nullptr);
  colors.clear();
  for (const auto& item : CollectDisplayListItems(*list)) {
    if (item.type == DisplayListOpType::kFill)
      colors.push_back(item.payload.fill.color);
  }
  EXPECT_EQ(colors, (std::vector<uint32_t>{0xffff0000}));
}

TEST_F(FragmentDrawTest, CustomDrawBehindIsRetainedOnPropertyOnlyUpdates) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto element = manager->CreateFiberView();
  element->SetStyle(kPropertyIDOpacity, lepus::Value(0.5));
  page->InsertNode(element);
  int behind = 0;
  int draws = 0;
  TestCustomDrawCallbacks functions;
  functions.draw_behind = [&behind](Fragment&, DisplayListBuilder& builder) {
    ++behind;
    RecordCustomDrawRect(builder, 0xff0000ff);
  };
  functions.draw_foreground = [&draws](Fragment&, DisplayListBuilder&) {
    ++draws;
  };
  element->SetCustomDrawHandler(MakeCustomDrawHandler(std::move(functions)));
  page->FlushActionsAsRoot();
  DisplayListBuilder first;
  element->fragment_impl()->OnDraw(first);
  EXPECT_EQ(behind, 1);
  EXPECT_EQ(draws, 1);
  element->fragment_impl()->InvalidateForSubtreeProperty();
  DisplayListBuilder properties;
  element->fragment_impl()->OnDraw(properties);
  EXPECT_EQ(behind, 1);
  EXPECT_EQ(draws, 1);
  EXPECT_EQ(properties.Build().GetContentItemsSize(), 0u);
}

TEST_F(FragmentDrawTest, EventBindingSyncsPositionChangeTarget) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto element = manager->CreateFiberView();
  page->InsertNode(element);
  page->FlushActionsAsRoot();
  page->Layout(std::make_shared<PipelineOptions>());
  manager->Repaint();
  ASSERT_FALSE(element->fragment_impl()->has_platform_renderer_);
  ASSERT_FALSE(page->fragment_impl()->NeedRedraw());
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  auto* ref = context->GetNativePlatformRef();
  auto& targets = ref->position_change_observer_.targets_;
  const int32_t id = element->impl_id();

  auto finish_patch = [&]() {
    context->operations.clear();
    context->display_list_batch_sizes.clear();
    manager->need_layout_ = false;
    auto options = std::make_shared<PipelineOptions>();
    bool completed = false;
    manager->OnPatchFinishForFiber(
        options,
        [&completed](bool has_patch) {
          completed = true;
          EXPECT_FALSE(has_patch);
        },
        page.get());
    EXPECT_TRUE(completed);
    EXPECT_FALSE(page->fragment_impl()->NeedRedraw());
    EXPECT_TRUE(context->display_list_batch_sizes.empty());
    EXPECT_EQ(std::count(context->operations.begin(), context->operations.end(),
                         "update_display_list"),
              0);
  };

  element->SetJSEventHandler("positionchange", "bindEvent", "onChange");
  finish_patch();
  EXPECT_EQ(targets.count(id), 1u);

  element->RemoveEvent("positionchange", "bindEvent");
  finish_patch();
  EXPECT_EQ(targets.count(id), 0u);

  element->SetJSEventHandler("positionchange", "bindEvent", "onChange");
  finish_patch();
  ASSERT_EQ(targets.count(id), 1u);
  element->DestroyPlatformNode();
  EXPECT_EQ(targets.count(id), 0u);
}

TEST_F(FragmentDrawTest, CustomDrawHooksPreserveNestedBeforeAfterOrder) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto outer = manager->CreateFiberView();
  auto inner = manager->CreateFiberView();
  outer->InsertNode(inner);
  page->InsertNode(outer);
  std::vector<int> order;
  auto binding = [&order](int before, int after) {
    TestCustomDrawCallbacks functions;
    functions.draw_behind = [&order, before](Fragment&, DisplayListBuilder&) {
      order.push_back(before);
    };
    functions.draw_foreground = [&order, after](Fragment&,
                                                DisplayListBuilder&) {
      order.push_back(after);
    };
    return functions;
  };
  outer->SetCustomDrawHandler(MakeCustomDrawHandler(binding(1, 4)));
  inner->SetCustomDrawHandler(MakeCustomDrawHandler(binding(2, 3)));
  page->FlushActionsAsRoot();
  EXPECT_FALSE(outer->fragment_impl()->has_platform_renderer_);
  EXPECT_FALSE(inner->fragment_impl()->has_platform_renderer_);
  page->fragment_impl()->Draw();
  EXPECT_EQ(order, (std::vector<int>{1, 2, 3, 4}));
}

TEST_F(FragmentDrawTest, CustomDrawHooksRecordBeforeAndAfterDefaultContent) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto element = manager->CreateFiberView();
  element->SetStyle(kPropertyIDBackgroundColor, lepus::Value("red"));
  page->InsertNode(element);
  TestCustomDrawCallbacks functions;
  functions.draw_behind = [](Fragment&, DisplayListBuilder& builder) {
    RecordCustomDrawRect(builder, 0xff0000ff);
  };
  functions.draw_foreground = [](Fragment&, DisplayListBuilder& builder) {
    RecordCustomDrawRect(builder, 0xff00ff00);
  };
  element->SetCustomDrawHandler(MakeCustomDrawHandler(std::move(functions)));
  page->FlushActionsAsRoot();
  DisplayListBuilder builder;
  element->fragment_impl()->OnDraw(builder);
  const auto items = CollectDisplayListItems(builder.Build());
  EXPECT_EQ(items.front().type, DisplayListOpType::kBegin);
  EXPECT_EQ(items.back().type, DisplayListOpType::kEnd);
  std::vector<uint32_t> colors;
  for (const auto& item : items) {
    if (item.type == DisplayListOpType::kFill)
      colors.push_back(item.payload.fill.color);
  }
  EXPECT_EQ(colors,
            (std::vector<uint32_t>{0xff0000ff, 0xffff0000, 0xff00ff00}));
}

TEST_F(FragmentDrawTest, CustomOnDrawPreservesDefaultContent) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto element = manager->CreateFiberView();
  element->SetStyle(kPropertyIDBackgroundColor, lepus::Value("red"));
  page->InsertNode(element);
  TestCustomDrawCallbacks functions;
  functions.draw_foreground = [](Fragment&, DisplayListBuilder& builder) {
    RecordCustomDrawRect(builder, 0xff0000ff);
  };
  element->SetCustomDrawHandler(MakeCustomDrawHandler(std::move(functions)));
  page->FlushActionsAsRoot();
  DisplayListBuilder builder;
  element->fragment_impl()->OnDraw(builder);
  std::vector<uint32_t> colors;
  for (const auto& item : CollectDisplayListItems(builder.Build())) {
    if (item.type == DisplayListOpType::kFill)
      colors.push_back(item.payload.fill.color);
  }
  EXPECT_EQ(colors, (std::vector<uint32_t>{0xffff0000, 0xff0000ff}));
}

TEST_F(FragmentDrawTest, CustomDrawCallbacksAreBoundToOneElementInstance) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto source = manager->CreateFiberView();
  page->InsertNode(source);
  int calls = 0;
  TestCustomDrawCallbacks functions;
  functions.draw_foreground = [&calls](Fragment&, DisplayListBuilder&) {
    ++calls;
  };
  source->SetCustomDrawHandler(MakeCustomDrawHandler(std::move(functions)));
  auto clone = source->CloneElement(false);
  clone->AttachToElementManager(manager.get(), nullptr, false);
  page->InsertNode(clone);
  page->FlushActionsAsRoot();
  EXPECT_FALSE(clone->fragment_impl()->HasCustomDraw());
  DisplayListBuilder builder;
  clone->fragment_impl()->OnDraw(builder);
  EXPECT_EQ(calls, 0);
  source->fragment_impl()->OnDraw(builder);
  EXPECT_EQ(calls, 1);
}

TEST_P(CustomDrawFlushTest, CustomDrawDoesNotAddPaintingUpdate) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto element = manager->CreateFiberView();
  element->SetStyle(kPropertyIDOpacity, lepus::Value(0.5));
  page->InsertNode(element);
  page->FlushActionsAsRoot();
  class CountingBehavior : public RecordingFragmentBehavior {
   public:
    explicit CountingBehavior(Fragment* fragment)
        : RecordingFragmentBehavior(fragment) {}
    void OnAttributeUpdate(const fml::RefPtr<PropBundle>&) override {
      ++updates;
    }
    int updates = 0;
  };
  auto behavior = std::make_unique<CountingBehavior>(element->fragment_impl());
  auto* counter = behavior.get();
  element->fragment_impl()->SetBehavior(std::move(behavior));
  element->SetStyle(kPropertyIDBackgroundColor, lepus::Value("red"));
  page->FlushActionsAsRoot();
  const int style_updates = counter->updates;
  ASSERT_GT(style_updates, 0);
  if (std::get<0>(GetParam()) == 0) EXPECT_EQ(style_updates, 1);
  counter->updates = 0;
  TestCustomDrawCallbacks functions;
  functions.draw_foreground = [](Fragment&, DisplayListBuilder&) {};
  element->SetCustomDrawHandler(MakeCustomDrawHandler(std::move(functions)));
  element->SetStyle(kPropertyIDBackgroundColor, lepus::Value("blue"));
  page->FlushActionsAsRoot();
  EXPECT_EQ(counter->updates, style_updates);
}

TEST_F(FragmentDrawTest, CustomForegroundPreservesRetainedContent) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto element = manager->CreateFiberView();
  auto child = manager->CreateFiberView();
  element->SetStyle(kPropertyIDBackgroundColor, lepus::Value("red"));
  element->SetStyle(kPropertyIDOpacity, lepus::Value(0.5));
  child->SetStyle(kPropertyIDOpacity, lepus::Value(0.5));
  element->InsertNode(child);
  page->InsertNode(element);
  TestCustomDrawCallbacks functions;
  functions.draw_foreground = [](Fragment&, DisplayListBuilder& builder) {
    RoundedRectangle rect;
    rect.SetWidth(10);
    rect.SetHeight(10);
    int32_t index = -1;
    builder.RecordBoxModel(rect, index).Fill(0xff00ff00, index);
  };
  element->SetCustomDrawHandler(MakeCustomDrawHandler(std::move(functions)));
  page->FlushActionsAsRoot();
  auto* fragment = element->fragment_impl();
  ASSERT_TRUE(fragment->has_platform_renderer_);
  ASSERT_TRUE(child->fragment_impl()->has_platform_renderer_);
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  auto* ref = context->GetNativePlatformRef();
  fragment->Draw();
  auto verify_content = [&]() {
    const auto* list = ref->GetDisplayListForRenderer(fragment->id());
    ASSERT_NE(list, nullptr);
    const auto items = CollectDisplayListItems(*list);
    ASSERT_FALSE(items.empty());
    EXPECT_EQ(items.front().type, DisplayListOpType::kBegin);
    EXPECT_EQ(items.back().type, DisplayListOpType::kEnd);
    std::vector<uint32_t> colors;
    for (const auto& item : items) {
      if (item.type == DisplayListOpType::kFill)
        colors.push_back(item.payload.fill.color);
    }
    EXPECT_EQ(colors, (std::vector<uint32_t>{0xffff0000, 0xff00ff00}));
    EXPECT_EQ(list->SubLayers().size(), 1u);
    EXPECT_EQ(ref->renderers_.at(fragment->id())->Children().size(), 1u);
  };
  {
    SCOPED_TRACE("initial full draw");
    verify_content();
  }
  fragment->InvalidateForSubtreeProperty();
  fragment->Draw();
  {
    SCOPED_TRACE("property-only redraw");
    verify_content();
  }
}

class ComposeGraphicsLayerDrawTest : public FragmentDrawTest {
 public:
  void SetUp() override {
    FragmentDrawTest::SetUp();
    runtime_ = runtime::MTSRuntime::CreateContext(
        runtime::ContextType::LepusNGContextType);
    runtime_->Initialize();
    Eval(
        "globalThis.layerCalls = 0; globalThis.layerOffset = 10;"
        "globalThis.layerXFactor = 0.5; globalThis.layerYFactor = 1;"
        "globalThis.layerRotation = 0; globalThis.layerScaleX = 1; "
        "globalThis.layerScaleY = 1;");
  }

  lepus::Value Eval(const std::string& script) {
    lepus::Value value;
    EXPECT_TRUE(runtime::MTSRuntime::ToQuickContext(runtime_.get())
                    ->EvalBuf(script.data(), script.size(), value, "layer.js"));
    return value;
  }

  lepus::Value Layer(const lepus::Value& previous = {}) {
    auto layer = lepus::Dictionary::Create();
    layer->SetValue("op", lepus::Value(11));
    layer->SetValue("previous", previous);
    layer->SetValue("resolve",
                    Eval("(function(index) { return " +
                         std::string(R"((function(element, width, height) {
      if (globalThis.declineLayers) return null;
      globalThis.layerElements = globalThis.layerElements || [];
      globalThis.layerElements[index] = element;
      globalThis.layerDrawOrder = globalThis.layerDrawOrder || [];
      globalThis.layerDrawOrder.push(index);
      globalThis.layerCalls++;
      return {translationX: globalThis.invalidLayer ? NaN : width * globalThis.layerXFactor + globalThis.layerOffset,
          translationY: height * globalThis.layerYFactor, rotationZ: globalThis.layerRotation,
          scaleX: globalThis.layerScaleX, scaleY: globalThis.layerScaleY,
          pivotFractionX: 0.5, pivotFractionY: 0.5, rotationX: 0, rotationY: 0, cameraDistance: 8,
          alpha: globalThis.layerAlphas ? globalThis.layerAlphas[index] : globalThis.layerAlpha};
    }))") + "; })(" + std::to_string(next_layer_index_++) +
                         ")"));
    return lepus::Value(layer);
  }

  void Install(const lepus::Value& plan,
               ComposeElementKind kind = ComposeElementKind::kView) {
    page_ = manager->CreateFiberPage("0", 0);
    page_->MarkAsComposeLayout();
    page_->SetStyle(kPropertyIDDisplay, lepus::Value("-x-box"));
    handle_ = fml::AdoptRef(new ComposeElementHandle(manager.get(), kind));
    ASSERT_TRUE(
        ComposeModifierApplicator::Apply(handle_.get(), plan, runtime_.get())
            .success);
    EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 0);
    page_->InsertNode(handle_->mount_root());
    page_->FlushActionsAsRoot();
  }

  void Size(Element* element, float width, float height) {
    element->UpdateLayout(0, 0, width, height, {}, {}, {}, nullptr, 0, false);
    // Match UpdateLayoutInfo: the layout result must also reach Fragment before
    // drawing, including its size-change invalidation.
    element->fragment_impl()->UpdateLayout(element->layout_result());
  }

  DisplayList Draw(Element* element) {
    DisplayListBuilder builder;
    element->fragment_impl()->OnDraw(builder);
    return builder.Build();
  }

  static void ExpectTranslation(const DisplayList& list, float x, float y) {
    const auto* property =
        LastSubtreeProperty(list, DisplayListSubtreePropertyOpType::kTransform);
    ASSERT_NE(property, nullptr);
    EXPECT_FLOAT_EQ(property->data.transform[12], x);
    EXPECT_FLOAT_EQ(property->data.transform[13], y);
  }

  void Invalidate(const lepus::Value& element) {
    auto argument = element;
    RendererFunctions::InvalidateElement(runtime_->GetMTSContext(), &argument,
                                         1);
  }

  size_t next_layer_index_{0};
  std::shared_ptr<runtime::MTSRuntime> runtime_;
  fml::RefPtr<PageElement> page_;
  fml::RefPtr<ComposeElementHandle> handle_;
};

class ComposeDrawBehindTest : public ComposeGraphicsLayerDrawTest {
 public:
  static std::string V1(
      const std::string& commands = "[[1,0,0]]",
      const std::string& paths = "[[1,10,20,width-10,height-20]]",
      const std::string& paints = "[[[1,0x80123456],[0.5,0,true,null],[1],[]]]",
      const std::string& features =
          "['paint.blend.SrcOver','paint.solid','paint.srgb','path.rect']") {
    return "['lynx.draw.recording',1,0," + commands + "," + paths + "," +
           paints + ",[]," + features + ",[]]";
  }
  lepus::Value Behind(const std::string& expression,
                      const lepus::Value& previous = {}, int op = 12) {
    auto node = lepus::Dictionary::Create();
    node->SetValue("op", lepus::Value(op));
    node->SetValue("previous", previous);
    node->SetValue(
        "resolve",
        Eval("(function(element, width, height) { "
             "globalThis.drawCalls = (globalThis.drawCalls || 0) + 1; "
             "return " +
             expression + "; })"));
    return lepus::Value(node);
  }

  static lepus::Value Style(CSSPropertyID id, const char* value,
                            const lepus::Value& previous) {
    auto node = lepus::Dictionary::Create();
    node->SetValue("op", lepus::Value(3));
    node->SetValue("propertyId", lepus::Value(id));
    node->SetValue("value", lepus::Value(value));
    node->SetValue("previous", previous);
    return lepus::Value(node);
  }

  static bool RecordsShadowOrFill(const DisplayList& list) {
    for (const auto& item : CollectDisplayListItems(list)) {
      if (item.type == DisplayListOpType::kBoxShadow ||
          item.type == DisplayListOpType::kFill) {
        return true;
      }
    }
    return false;
  }
};

class ComposeDrawRecordingIntegrationTest : public ComposeDrawBehindTest {
 public:
  static base::Vector<uint32_t> Fills(const DisplayList& list) {
    base::Vector<uint32_t> fills;
    DisplayListReader reader(list);
    while (reader.HasNext()) {
      const auto& item = reader.Next();
      if (item.type == DisplayListOpType::kFill)
        fills.push_back(item.payload.fill.color);
    }
    return fills;
  }
  void Rebind(const lepus::Value& node) {
    ASSERT_TRUE(
        ComposeModifierApplicator::Apply(handle_.get(), node, runtime_.get())
            .success);
    page_->FlushActionsAsRoot();
  }
};

class ComposeDrawReuseIntegrationTest
    : public ComposeDrawRecordingIntegrationTest {
 public:
  void SetUp() override {
    ComposeDrawRecordingIntegrationTest::SetUp();
    Eval("globalThis.legacyCalls=0;globalThis.resolveCalls=0;");
  }

  static std::string Wire(
      const std::string& bounds = "10,20,width-10,height-20",
      uint32_t color = 0x40123456) {
    return V1("[[1,0,0]]", "[[1," + bounds + "]]",
              "[[[1," + std::to_string(color) + "],[1,0,true,null],[1],[]]]");
  }

  static std::string EmptyWire() { return V1("[]", "[]", "[]", "[]"); }

  lepus::Value Cached(const std::string& body,
                      const lepus::Value& previous = {}, int op = 12) {
    auto node =
        Behind("(globalThis.legacyCalls++," + Wire() + ")", previous, op);
    node.SetProperty("resolveRecording",
                     Eval("(function(element,width,height) {"
                          "globalThis.resolveCalls++;"
                          "globalThis.resolveArgCount=arguments.length;" +
                          body + "})"));
    return node;
  }

  DisplayList Resolve(Element* element, int op = 12) {
    DisplayListBuilder builder;
    if (op == 17)
      element->fragment_impl()->DrawForeground(builder);
    else
      element->fragment_impl()->DrawBehind(builder);
    return builder.Build();
  }
};

TEST_F(ComposeDrawReuseIntegrationTest,
       ProducerReusesRecordingAndRebuildsAfterSizeChangesInFullSubmission) {
  Install(Cached(
      "if(globalThis.savedWidth===width&&globalThis.savedHeight==="
      "height)return [true,globalThis.savedWire];"
      "globalThis.savedWidth=width;globalThis.savedHeight=height;"
      "globalThis.wireBuilds=(globalThis.wireBuilds||0)+1;"
      "globalThis.savedWire=" +
      Wire("0,0,width,height") + ";return [false,globalThis.savedWire];"));
  auto* content = handle_->content_element().get();
  Size(content, 100, 60);
  auto* fragment = content->fragment_impl();
  ASSERT_FALSE(fragment->has_platform_renderer_);
  auto* owner = page_->fragment_impl();
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  auto* ref = context->GetNativePlatformRef();
  for (int iteration = 0; iteration < 3; ++iteration) {
    fragment->InvalidateForRedraw();
    owner->Draw();
    const auto* list = ref->GetDisplayListForRenderer(owner->id());
    ASSERT_NE(list, nullptr);
    EXPECT_THAT(Fills(*list), ::testing::ElementsAre(0x40123456));
    EXPECT_EQ(Eval("globalThis.wireBuilds").Number(), 1);
  }
  owner->InvalidateForSubtreeProperty();
  owner->Draw();
  EXPECT_EQ(Eval("globalThis.resolveCalls").Number(), 3);
  Size(content, 120, 80);
  owner->Draw();
  EXPECT_EQ(Eval("globalThis.wireBuilds").Number(), 2);
  const auto* resized = ref->GetDisplayListForRenderer(owner->id());
  ASSERT_NE(resized, nullptr);
  bool found = false;
  for (const auto& item : CollectDisplayListItems(*resized)) {
    if (item.type != DisplayListOpType::kRecordBox) continue;
    found = true;
    EXPECT_FLOAT_EQ(item.payload.record_box.w, 120);
    EXPECT_FLOAT_EQ(item.payload.record_box.h, 80);
  }
  EXPECT_TRUE(found);
  EXPECT_EQ(Eval("globalThis.resolveArgCount").Number(), 3);
  EXPECT_EQ(Eval("globalThis.legacyCalls").Number(), 0);
}

TEST_F(ComposeDrawReuseIntegrationTest,
       InvalidDevicePixelRatiosLeaveOnlyCSSBackgroundInFullSubmission) {
  Install(Style(kPropertyIDBackgroundColor, "blue",
                Cached("return [true," + Wire("10,20,40,20") + "];")));
  auto* content = handle_->content_element().get();
  Size(content, 100, 60);
  auto* fragment = content->fragment_impl();
  auto* owner = page_->fragment_impl();
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  auto* ref = context->GetNativePlatformRef();
  const auto expect_submission = [&](bool custom_draw) {
    fragment->InvalidateForRedraw();
    owner->Draw();
    const auto* list = ref->GetDisplayListForRenderer(owner->id());
    ASSERT_NE(list, nullptr);
    if (custom_draw) {
      EXPECT_THAT(Fills(*list),
                  ::testing::UnorderedElementsAre(0xff0000ff, 0x40123456));
    } else {
      EXPECT_THAT(Fills(*list), ::testing::ElementsAre(0xff0000ff));
    }
  };
  expect_submission(true);
  for (float pixels : {0.f, -1.f, std::numeric_limits<float>::quiet_NaN(),
                       std::numeric_limits<float>::infinity(),
                       -std::numeric_limits<float>::infinity()}) {
    SCOPED_TRACE(pixels);
    manager->GetLynxEnvConfig().UpdateDevicePixelRatio(pixels);
    expect_submission(false);
  }
  manager->GetLynxEnvConfig().UpdateDevicePixelRatio(1.f);
  expect_submission(true);
}

TEST_F(ComposeDrawReuseIntegrationTest,
       SuppliedRecordingCompilesForNewBindingsAndPixelScales) {
  const auto node = Cached("return [true," + Wire("10,20,40,20") + "];");
  Install(node);
  auto* content = handle_->content_element().get();
  Size(content, 100, 60);
  for (int stage = 0; stage < 4; ++stage) {
    if (stage == 2) Rebind(node);
    if (stage == 3) {
      manager->lynx_env_config_.UpdateDevicePixelRatio(2);
      Size(content, 50, 30);
    }
    const auto list = Resolve(content);
    EXPECT_THAT(Fills(list), ::testing::ElementsAre(0x40123456));
    const auto items = CollectDisplayListItems(list);
    ASSERT_EQ(items.size(), 2u);
    const float pixels = stage == 3 ? 2 : 1;
    EXPECT_FLOAT_EQ(items[0].payload.record_box.x, 10 / pixels);
    EXPECT_FLOAT_EQ(items[0].payload.record_box.y, 20 / pixels);
    EXPECT_FLOAT_EQ(items[0].payload.record_box.w, 40 / pixels);
    EXPECT_FLOAT_EQ(items[0].payload.record_box.h, 20 / pixels);
  }
}

TEST_F(ComposeDrawReuseIntegrationTest,
       ProducerReplacementAndEmptyRecordingReplaceCachedOutput) {
  Install(Cached("if(globalThis.stage===0)return [false," + Wire() +
                 "];if(globalThis.stage===1)return [true," + Wire() +
                 "];return [globalThis.stage===3," + EmptyWire() + "];"));
  auto* content = handle_->content_element().get();
  Size(content, 100, 60);
  for (int stage = 0; stage < 4; ++stage) {
    Eval("globalThis.stage=" + std::to_string(stage));
    const auto list = Resolve(content);
    if (stage < 2)
      EXPECT_THAT(Fills(list), ::testing::ElementsAre(0x40123456));
    else
      EXPECT_EQ(list.GetContentItemsSize(), 0u);
  }
}

TEST_F(ComposeDrawReuseIntegrationTest,
       LegacyAndCacheAwareCallbacksKeepThreeArgumentCompatibility) {
  Install(
      Behind("(globalThis.legacyArgCount=arguments.length," + Wire() + ")"));
  auto* content = handle_->content_element().get();
  Size(content, 100, 60);
  EXPECT_THAT(Fills(Resolve(content)), ::testing::ElementsAre(0x40123456));
  EXPECT_EQ(Eval("globalThis.legacyArgCount").Number(), 3);
  Rebind(Cached("return [true," + Wire() + "];"));
  EXPECT_THAT(Fills(Resolve(content)), ::testing::ElementsAre(0x40123456));
  EXPECT_EQ(Eval("globalThis.resolveArgCount").Number(), 3);
  EXPECT_EQ(Eval("globalThis.legacyCalls").Number(), 0);
}

TEST_F(ComposeDrawReuseIntegrationTest,
       ModifierBoundariesAndDrawPhasesOwnIndependentCaches) {
  const auto behind = Cached("return [true," + Wire() + "];");
  Install(Cached("return [true," + Wire("0,0,20,10", 0xff00ff00) + "];", behind,
                 17));
  base::Vector<Element*> boundaries;
  for (auto* target = handle_->mount_root().get(); target;
       target = target->GetChildAt(0)) {
    if (target->HasCustomDrawHandler()) boundaries.push_back(target);
    Size(target, 100, 60);
    if (target->GetChildCount() == 0) break;
  }
  ASSERT_EQ(boundaries.size(), 2u);
  for (int iteration = 0; iteration < 3; ++iteration) {
    DisplayListBuilder builder;
    for (auto* target : boundaries) {
      target->fragment_impl()->DrawBehind(builder);
      target->fragment_impl()->DrawForeground(builder);
    }
    EXPECT_THAT(Fills(builder.Build()),
                ::testing::UnorderedElementsAre(0x40123456, 0xff00ff00));
  }
}

TEST_F(ComposeDrawReuseIntegrationTest,
       CachedBorderAndShadowRelocateForEachDestinationPrefix) {
  const auto wire = V1(
      "[[1,2,0],[9,0,0,-2,3,4,1,0,1]]",
      "[[2,0,0,40,20,4,4,4,4,4,4,4,4],[2,2,2,36,16,2,2,2,2,2,2,2,2],[3,0,1]]",
      "[[[1,0x80123456],[0.5,0,true,null],[1],[]]]",
      "['drawing.shadow','paint.blend.SrcOver','paint.solid','paint.srgb',"
      "'path.border-clip','path.roundrect']");
  Install(Cached("return [true," + wire + "];"));
  auto* content = handle_->content_element().get();
  Size(content, 100, 60);
  for (int prefix : {1, 3, 1}) {
    DisplayListBuilder builder;
    for (int i = 0; i < prefix; ++i)
      testing::contract_fixture::Prefix(&builder);
    content->fragment_impl()->custom_outset_shadow_drawn_ = false;
    content->fragment_impl()->DrawBehind(builder);
    EXPECT_TRUE(content->fragment_impl()->custom_outset_shadow_drawn_);
    EXPECT_EQ(builder.BoxModelCount(), static_cast<size_t>(prefix + 4));
    int borders = 0;
    int shadows = 0;
    for (const auto& item : CollectDisplayListItems(builder.Build())) {
      if (item.type == DisplayListOpType::kBorder) {
        ++borders;
        EXPECT_EQ(item.payload.border.out_index, prefix);
        EXPECT_EQ(item.payload.border.inner_index, prefix + 1);
        for (uint32_t color : item.payload.border.colors)
          EXPECT_EQ(color, 0x40123456);
      } else if (item.type == DisplayListOpType::kBoxShadow) {
        ++shadows;
        EXPECT_EQ(item.payload.box_shadow.clip_box_index, prefix + 2);
        EXPECT_EQ(item.payload.box_shadow.shadow_box_index, prefix + 3);
        EXPECT_EQ(item.payload.box_shadow.color, 0x40123456);
        EXPECT_FLOAT_EQ(item.payload.box_shadow.blur_radius, 4);
      }
    }
    EXPECT_EQ(borders, 1);
    EXPECT_EQ(shadows, 1);
  }
}

TEST_F(ComposeDrawReuseIntegrationTest,
       UnsupportedReplacementCannotReusePreviouslyCompiledContent) {
  const auto unsupported =
      V1("[[2],[4,1,0,0,1,1,0],[1,0,0],[3]]", "[[1,0,0,40,20]]");
  Install(Cached("return globalThis.stage===0?[false," + Wire() +
                 "]:[globalThis.stage===2," + unsupported + "];"));
  auto* content = handle_->content_element().get();
  Size(content, 100, 60);
  for (int stage = 0; stage < 3; ++stage) {
    Eval("globalThis.stage=" + std::to_string(stage));
    const auto list = Resolve(content);
    if (stage == 0)
      EXPECT_THAT(Fills(list), ::testing::ElementsAre(0x40123456));
    else
      EXPECT_EQ(list.GetContentItemsSize(), 0u);
  }
}

class ComposeDrawRecordingExactRejectionIntegrationTest
    : public ComposeDrawRecordingIntegrationTest,
      public ::testing::WithParamInterface<
          testing::contract_fixture::UnsupportedScene> {};

TEST_P(ComposeDrawRecordingExactRejectionIntegrationTest,
       AttachedAuthoredWireRejectsWithoutPartialDrawing) {
  const auto& scene = GetParam();
  manager->lynx_env_config_.UpdateDevicePixelRatio(3.5);
  Eval("globalThis.rejectScene = false; globalThis.drawCalls = 0");
  Install(Style(kPropertyIDBackgroundColor, "blue",
                Behind("(globalThis.rejectionSize = [width,height],"
                       "globalThis.rejectScene ? " +
                       std::string(scene.wire) + " : " + V1() + ")")));
  auto* content = handle_->content_element().get();
  Size(page_.get(), 64, 40);
  Size(handle_->mount_root().get(), 64, 40);
  Size(content, 64, 40);
  auto* owner = page_->fragment_impl();
  auto* ref = static_cast<NativeMockPaintingContext*>(
                  manager->painting_context()->impl())
                  ->GetNativePlatformRef();
  owner->Draw();
  const auto* list = ref->GetDisplayListForRenderer(owner->id());
  ASSERT_NE(list, nullptr);
  EXPECT_THAT(Fills(*list), ::testing::ElementsAre(0x40123456, 0xff0000ff));
  Eval("globalThis.rejectScene = true");
  Invalidate(lepus::Value(handle_));
  owner->Draw();
  list = ref->GetDisplayListForRenderer(owner->id());
  ASSERT_NE(list, nullptr);
  EXPECT_THAT(Fills(*list), ::testing::ElementsAre(0xff0000ff));
  EXPECT_FALSE(content->fragment_impl()->custom_outset_shadow_drawn_);
  EXPECT_EQ(Eval("globalThis.drawCalls").Number(), 2);
  const auto size = Eval("globalThis.rejectionSize");
  ASSERT_EQ(size.GetLength(), 2);
  EXPECT_DOUBLE_EQ(size.GetProperty(0u).Number(), 224);
  EXPECT_DOUBLE_EQ(size.GetProperty(1u).Number(), 140);
}

INSTANTIATE_TEST_SUITE_P(
    AuthoredScenes, ComposeDrawRecordingExactRejectionIntegrationTest,
    ::testing::ValuesIn(testing::contract_fixture::kUnsupportedScenes),
    [](const ::testing::TestParamInfo<
        testing::contract_fixture::UnsupportedScene>& info) {
      return info.param.name;
    });

TEST_F(ComposeDrawRecordingIntegrationTest,
       V1PhysicalArgsAlphaAndPhaseOrderingReachCompiledReader) {
  manager->lynx_env_config_.UpdateDevicePixelRatio(2);
  for (int op : {12, 17}) {
    SCOPED_TRACE(op);
    handle_ = nullptr;
    page_ = nullptr;
    Install(
        Style(kPropertyIDBackgroundColor, "blue",
              Behind("(globalThis.recordingSize=[width,height]," + V1() + ")",
                     {}, op)));
    auto* content = handle_->content_element().get();
    Size(content, 100, 60);
    ASSERT_TRUE(content->IsAttached());
    auto list = Draw(content);
    EXPECT_THAT(Fills(list),
                op == 12 ? ::testing::ElementsAre(0x40123456u, 0xff0000ffu)
                         : ::testing::ElementsAre(0xff0000ffu, 0x40123456u));
    const auto size = Eval("globalThis.recordingSize");
    ASSERT_EQ(size.GetLength(), 2);
    EXPECT_DOUBLE_EQ(size.GetProperty(0u).Number(), 200);
    EXPECT_DOUBLE_EQ(size.GetProperty(1u).Number(), 120);
    int boxes = 0;
    for (const auto& item : CollectDisplayListItems(list)) {
      if (item.type != DisplayListOpType::kRecordBox ||
          item.payload.record_box.x != 5)
        continue;
      ++boxes;
      EXPECT_FLOAT_EQ(item.payload.record_box.y, 10);
      EXPECT_FLOAT_EQ(item.payload.record_box.w, 95);
      EXPECT_FLOAT_EQ(item.payload.record_box.h, 50);
    }
    EXPECT_EQ(boxes, 1);
  }
}

TEST_F(ComposeDrawRecordingIntegrationTest,
       V1UniformHoleAndShadowPreserveAuthoredOrderWithoutErasingContent) {
  const auto wire = V1(
      "[[1,2,0],[9,0,0,-2,3,4,1,0,1]]",
      "[[2,0,0,40,20,4,4,4,4,4,4,4,4],[2,2,2,36,16,2,2,2,2,2,2,2,2],[3,0,1]]",
      "[[[1,0x80123456],[0.5,0,true,null],[1],[]]]",
      "['drawing.shadow','paint.blend.SrcOver','paint.solid','paint.srgb','"
      "path.border-clip','path.roundrect']");
  Install(Style(kPropertyIDBackgroundColor, "blue", Behind(wire)));
  auto* content = handle_->content_element().get();
  Size(content, 100, 60);
  auto list = Draw(content);
  DisplayListReader reader(list);
  base::Vector<DisplayListOpType> draws;
  base::Vector<DisplayListItem> boxes;
  while (reader.HasNext()) {
    const auto& item = reader.Next();
    if (item.type == DisplayListOpType::kRecordBox) boxes.push_back(item);
    if (item.type == DisplayListOpType::kBorder) {
      draws.push_back(item.type);
      EXPECT_EQ(item.payload.border.out_index, 0);
      EXPECT_EQ(item.payload.border.inner_index, 1);
      for (unsigned i = 0; i < 4; ++i)
        EXPECT_EQ(item.payload.border.colors[i], 0x40123456u);
    } else if (item.type == DisplayListOpType::kBoxShadow) {
      draws.push_back(item.type);
      EXPECT_EQ(item.payload.box_shadow.color, 0x40123456u);
      EXPECT_FLOAT_EQ(item.payload.box_shadow.blur_radius, 4);
      EXPECT_EQ(item.payload.box_shadow.clip_mode, 0);
      ASSERT_LT(static_cast<size_t>(item.payload.box_shadow.shadow_box_index),
                boxes.size());
      const auto& shadow =
          boxes[item.payload.box_shadow.shadow_box_index].payload.record_box;
      EXPECT_FLOAT_EQ(shadow.x, -3);
      EXPECT_FLOAT_EQ(shadow.y, 2);
      EXPECT_FLOAT_EQ(shadow.w, 42);
      EXPECT_FLOAT_EQ(shadow.h, 22);
    } else if (item.type == DisplayListOpType::kFill) {
      draws.push_back(item.type);
      EXPECT_EQ(item.payload.fill.color, 0xff0000ffu);
    }
  }
  EXPECT_THAT(draws, ::testing::ElementsAre(DisplayListOpType::kBorder,
                                            DisplayListOpType::kBoxShadow,
                                            DisplayListOpType::kFill));
  EXPECT_TRUE(content->fragment_impl()->custom_outset_shadow_drawn_);
}

TEST_F(ComposeDrawRecordingIntegrationTest,
       WholeEnvelopeIsDecodedBeforeOp18AndLocalClipNeverBecomesModifierClip) {
  const auto clip = V1("[[5,0,0,true]]", "[[1,0,0,0,0]]", "[]",
                       "['drawing.clip','path.rect']");
  const auto local = V1("[[2],[5,0,0,true],[1,0,0],[3]]", "[[1,0,0,40,20]]",
                        "[[[1,0x80123456],[0.5,0,true,null],[1],[]]]",
                        "['drawing.clip','drawing.state','paint.blend.SrcOver',"
                        "'paint.solid','paint.srgb','path.rect']");
  for (const auto& scenario : base::Vector<std::pair<int, std::string>>{
           {18, clip},
           {12, clip},
           {17, clip},
           {18, V1()},
           {12, local},
           {17, local},
           {18, "(function(){const a=" + clip +
                    ";a[8]=[['duplicate',0],['duplicate',1]];return a;})()"},
           {18, "(function(){const a=" + clip +
                    ";a[6]=[['unknown.resource',1,[]]];return a;})()"},
           {18, V1("[[5,0,1,true]]", "[[1,0,0,10,10]]", "[]",
                   "['drawing.clip','path.rect']")}}) {
    SCOPED_TRACE(scenario.first);
    SCOPED_TRACE(scenario.second);
    handle_ = nullptr;
    page_ = nullptr;
    Install(Behind(scenario.second, {}, scenario.first));
    auto* content = handle_->content_element().get();
    Size(content, 100, 60);
    // Inspect this callback phase itself. The op17 carrier's ordinary DrawClip
    // can independently add a content-bounds CSS clip during a full OnDraw.
    DisplayListBuilder builder;
    if (scenario.first == 17)
      content->fragment_impl()->DrawForeground(builder);
    else
      content->fragment_impl()->DrawBehind(builder);
    int clips = 0;
    for (const auto& item : CollectDisplayListItems(builder.Build())) {
      if (item.type == DisplayListOpType::kClipRect) {
        ++clips;
        EXPECT_FLOAT_EQ(item.payload.clip_rect.w, 0);
        EXPECT_FLOAT_EQ(item.payload.clip_rect.h, 0);
      }
      EXPECT_NE(item.type, DisplayListOpType::kFill);
    }
    EXPECT_EQ(clips, scenario.first == 18 && scenario.second == clip ? 1 : 0);
  }
}

TEST_F(ComposeDrawRecordingIntegrationTest,
       UnversionedMalformedUnsupportedAndOverflowKeepActualPrefixAndFlags) {
  const auto paths = "[[1,0,0,40,20]]";
  const auto paint = "[[[1,0x80123456],[0.5,0,true,null],[1],[]]]";
  for (const auto& expression : base::Vector<std::string>{
           "[[1,0,0,0,10]]", "[[1,0,0,10,10,0xffffffff],[99]]",
           "[[1,0,0,10,10,0xffffffff],[],[],[],[],[],[],[],[]]",
           V1("[[1,0,0],[99]]", paths, paint),
           V1("[[1,0,0],[1,0,999]]", paths, paint),
           V1("[[1,0,0],[4,1,0,0,1,1,0]]", paths, paint,
              "['drawing.state','paint.blend.SrcOver','paint.solid','paint."
              "srgb','path.rect']"),
           V1("[[1,0,0],[9,0,0,3e38,0,2,3e38,0,1]]", paths, paint,
              "['drawing.shadow','paint.blend.SrcOver','paint.solid','paint."
              "srgb','path.rect']"),
           "['lynx.draw.recording',2,0,[],[],[],[],[],[]]",
           "['unknown.envelope',1,0,[],[],[],[],[],[]]"}) {
    SCOPED_TRACE(expression);
    handle_ = nullptr;
    page_ = nullptr;
    Install(Behind(expression));
    auto* content = handle_->content_element().get();
    Size(content, 100, 60);
    auto* fragment = content->fragment_impl();
    for (bool shadow_flag : {false, true}) {
      fragment->custom_outset_shadow_drawn_ = shadow_flag;
      DisplayListBuilder builder;
      RoundedRectangle box;
      box.SetX(7);
      box.SetY(11);
      box.SetWidth(13);
      box.SetHeight(17);
      int32_t index;
      builder.RecordBoxModel(box, index);
      builder.LinearGradient(180, {0xff010203, 0xff040506}, {0, 1}, index,
                             index, 1, 1);
      builder.MarkRootNeedClipBounds();
      const auto& prefix = builder.CurrentDisplayList();
      const base::ByteArray bytes(
          prefix.GetContentItemsData(),
          prefix.GetContentItemsData() + prefix.GetContentItemsByteSize());
      const base::ByteArray data(
          prefix.GetContentData(),
          prefix.GetContentData() + prefix.GetContentDataSize());
      fragment->DrawBehind(
          builder);  // real closure, attached Fragment, coordinator and decoder
      const auto& after = builder.CurrentDisplayList();
      EXPECT_EQ(base::ByteArray(after.GetContentItemsData(),
                                after.GetContentItemsData() +
                                    after.GetContentItemsByteSize()),
                bytes);
      EXPECT_EQ(
          base::ByteArray(after.GetContentData(),
                          after.GetContentData() + after.GetContentDataSize()),
          data);
      EXPECT_EQ(builder.BoxModelCount(), 1u);
      EXPECT_TRUE(after.RootNeedClipBounds());
      EXPECT_EQ(fragment->custom_outset_shadow_drawn_, shadow_flag);
      int32_t next;
      builder.RecordBoxModel(box, next);
      EXPECT_EQ(next, 1);
    }
  }
}

TEST_F(ComposeDrawRecordingIntegrationTest,
       RemovalExceptionAndCloneDoNotLeakShadowOrRuntimeBinding) {
  const auto shadow = V1("[[9,0,0,0,0,4,0,0,1]]", "[[1,0,0,40,20]]",
                         "[[[1,0x80123456],[0.5,0,true,null],[1],[]]]",
                         "['drawing.shadow','paint.blend.SrcOver','paint.solid'"
                         ",'paint.srgb','path.rect']");
  Install(Behind(shadow));
  auto content = handle_->content_element();
  Size(content.get(), 100, 60);
  Draw(content.get());
  ASSERT_TRUE(content->fragment_impl()->custom_outset_shadow_drawn_);
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(handle_.get(), {}, runtime_.get())
          .success);
  page_->FlushActionsAsRoot();
  content->fragment_impl()->InvalidateForRedraw();
  EXPECT_TRUE(Fills(Draw(content.get())).empty());
  EXPECT_EQ(Eval("globalThis.drawCalls").Number(), 1);
  EXPECT_FALSE(content->HasCustomDrawHandler());
  EXPECT_FALSE(content->fragment_impl()->custom_outset_shadow_drawn_);
  Rebind(Behind("(function(){throw new Error('recording failure');})()"));
  EXPECT_TRUE(Fills(Draw(content.get())).empty());
  EXPECT_EQ(Eval("globalThis.drawCalls").Number(), 2);
  EXPECT_FALSE(content->fragment_impl()->custom_outset_shadow_drawn_);
  Rebind(Behind(V1()));
  content->fragment_impl()->InvalidateForRedraw();
  EXPECT_THAT(Fills(Draw(content.get())), ::testing::ElementsAre(0x40123456u));
  auto clone = content->CloneElement(false);
  EXPECT_FALSE(clone->HasCustomDrawHandler());
  clone->AttachToElementManager(manager.get(), nullptr, false);
  page_->InsertNode(clone);
  page_->FlushActionsAsRoot();
  Size(clone.get(), 100, 60);
  EXPECT_TRUE(Fills(Draw(clone.get())).empty());
  EXPECT_EQ(Eval("globalThis.drawCalls").Number(), 3);
}

TEST_F(ComposeDrawBehindTest,
       PaintProjectionMatchesAuthoredEndpointsAtSamplePoints) {
  manager->lynx_env_config_.UpdateDevicePixelRatio(2.f);
  Install(Behind(V1(
      "[[1,2,0]]",
      "[[2,10,12,160,120,8,8,16,16,24,24,32,32],"
      "[2,14,16,152,112,4,4,12,12,20,20,28,28],[3,0,1]]",
      "[[[2,16,8,144,72,[0x80ff0000,0x800000ff],[0,1],0,[1,0,0,1,0,0]],"
      "[1,0,true,null],[1],[]]]",
      "['paint.blend.SrcOver','paint.linear','paint.srgb','paint.tile.Clamp',"
      "'path.border-clip','path.roundrect']")));
  auto* content = handle_->content_element().get();
  Size(content, 100, 80);
  auto list = Draw(content);
  DisplayListReader reader(list);
  base::Vector<DisplayListItem> boxes;
  int gradients = 0;
  while (reader.HasNext()) {
    const auto& item = reader.Next();
    if (item.type == DisplayListOpType::kRecordBox) boxes.push_back(item);
    if (item.type != DisplayListOpType::kLinearGradient) continue;
    ++gradients;
    const auto& gradient = item.payload.linear_gradient;
    ASSERT_EQ(gradient.inner_clip_index_plus_one, 3);
    ASSERT_EQ(boxes.size(), 3u);
    const auto& inner = boxes[2].payload.record_box;
    EXPECT_FLOAT_EQ(inner.x, 7);
    EXPECT_FLOAT_EQ(inner.y, 8);
    EXPECT_FLOAT_EQ(inner.w, 76);
    EXPECT_FLOAT_EQ(inner.h, 56);
    EXPECT_FLOAT_EQ(inner.radii[0], 2);
    EXPECT_FLOAT_EQ(inner.radii[6], 14);
    const auto& tile = boxes[gradient.tiling_index].payload.record_box;
    const auto* stops = reader.Stops(item);
    ASSERT_NE(stops, nullptr);
    ASSERT_EQ(gradient.stop_count, 4u);
    const double angle = gradient.angle * std::acos(-1.0) / 180;
    const double dx = std::sin(angle), dy = -std::cos(angle);
    const double span = std::abs(tile.w * dx) + std::abs(tile.h * dy);
    for (const auto& point :
         {std::pair<double, double>{5, 6}, {85, 66}, {40, 25}}) {
      const double projected = ((point.first - tile.x - tile.w / 2) * dx +
                                (point.second - tile.y - tile.h / 2) * dy) /
                                   span +
                               .5;
      const double actual = (projected - stops[1]) / (stops[2] - stops[1]);
      // Original endpoints in layout units: (8,4) -> (72,36).
      const double expected =
          ((point.first - 8) * 64 + (point.second - 4) * 32) /
          (64 * 64 + 32 * 32);
      EXPECT_NEAR(actual, expected, 0.00001);
    }
    EXPECT_EQ(reader.Colors(item)[0], 0x80ff0000);
    EXPECT_EQ(reader.Colors(item)[3], 0x800000ff);
  }
  EXPECT_EQ(gradients, 1);
}

TEST_F(ComposeDrawBehindTest,
       PhysicalHairlineInsetSurvivesScaleThreeConversion) {
  manager->lynx_env_config_.UpdateDevicePixelRatio(3.f);
  Install(Behind(V1("[[1,2,0]]",
                    "[[2,0,0,288,192,36,36,24,24,12,12,6,6],"
                    "[2,1,1,286,190,35,35,23,23,11,11,5,5],[3,0,1]]",
                    "[[[1,0xff000000],[1,0,true,null],[1],[]]]",
                    "['paint.blend.SrcOver','paint.solid','paint.srgb',"
                    "'path.border-clip','path.roundrect']")));
  auto* content = handle_->content_element().get();
  Size(content, 96, 64);
  int borders = 0;
  for (const auto& item : CollectDisplayListItems(Draw(content))) {
    if (item.type == DisplayListOpType::kBorder) {
      ++borders;
      EXPECT_EQ(item.payload.border.out_index, 0);
      EXPECT_EQ(item.payload.border.inner_index, 1);
    }
  }
  EXPECT_EQ(borders, 1);
}

TEST_F(ComposeDrawBehindTest, InnerCornersAcceptNormalizedStartAndEndPairs) {
  Install(Behind(V1("[[1,2,0]]",
                    "[[2,0,0,100,60,60,60,0,0,20,20,0,0],"
                    "[2,10,10,80,40,40,40,0,0,10,10,0,0],[3,0,1]]",
                    "[[[1,0xff000000],[1,0,true,null],[1],[]]]",
                    "['paint.blend.SrcOver','paint.solid','paint.srgb',"
                    "'path.border-clip','path.roundrect']")));
  auto* content = handle_->content_element().get();
  Size(content, 100, 60);
  int borders = 0;
  for (const auto& item : CollectDisplayListItems(Draw(content))) {
    if (item.type == DisplayListOpType::kBorder) ++borders;
  }
  EXPECT_EQ(borders, 1);
}

TEST_F(ComposeDrawBehindTest, MixedPaintAndShadowBatchPreservesOrder) {
  Install(Behind(
      V1("[[1,0,0],[1,0,1],[1,0,2],[1,2,3],[9,0,4,0,0,0,0,0,1]]",
         "[[1,0,0,10,10],[1,2,2,6,6],[3,0,1]]",
         "[[[1,0xffff0000],[1,0,true,null],[1],[]],"
         "[[1,0xff00ff00],[1,0,true,null],[1],[]],"
         "[[2,0,0,0,10,[0xffff0000,0xff0000ff],[0,1],0,[1,0,0,1,0,0]],"
         "[1,0,true,null],[1],[]],"
         "[[1,0x800000ff],[1,0,true,null],[1],[]],"
         "[[1,0xff000000],[1,0,true,null],[1],[]]]",
         "['drawing.shadow','paint.blend.SrcOver','paint.linear','paint.solid',"
         "'paint.srgb','paint.tile.Clamp','path.border-clip','path.rect']")));
  auto* content = handle_->content_element().get();
  Size(content, 100, 60);
  auto list = Draw(content);
  DisplayListReader reader(list);
  base::Vector<DisplayListOpType> draws;
  while (reader.HasNext()) {
    const auto& item = reader.Next();
    if (item.type == DisplayListOpType::kBorder) {
      for (unsigned i = 0; i < 4; ++i)
        EXPECT_EQ(item.payload.border.colors[i], 0x800000ff);
    } else if (item.type != DisplayListOpType::kFill &&
               item.type != DisplayListOpType::kLinearGradient &&
               item.type != DisplayListOpType::kBoxShadow) {
      continue;
    }
    draws.push_back(item.type);
  }
  EXPECT_THAT(draws, ::testing::ElementsAre(DisplayListOpType::kFill,
                                            DisplayListOpType::kFill,
                                            DisplayListOpType::kLinearGradient,
                                            DisplayListOpType::kBorder,
                                            DisplayListOpType::kBoxShadow));
}

TEST_F(ComposeDrawBehindTest, InvalidPaintTailRejectsWholeBatchInBothPhases) {
  const auto batch = [](const std::string& paths, const std::string& paint,
                        const std::string& commands = "[[1,0,0],[1,1,1]]",
                        bool repeated = false) {
    return V1(
        commands, paths,
        "[[[1,0xffffffff],[1,0,true,null],[1],[]]," + paint + "]",
        "['paint.blend.SrcOver','paint.linear','paint.solid','paint.srgb',"
        "'paint.tile.Clamp'," +
            std::string(repeated ? "'paint.tile.Repeated'," : "") +
            "'path.border-clip','path.rect','path.roundrect']");
  };
  const std::string solid = "[[1,0xff000000],[1,0,true,null],[1],[]]";
  const std::string rects = "[[1,0,0,10,10],[1,0,0,10,10]]";
  for (int op : {12, 17}) {
    for (const auto& wire :
         {batch(rects, "[[1,0.5],[1,0,true,null],[1],[]]"),
          batch("[[1,0,0,10,10],[1,0,0,1e40,10]]", solid),
          batch("[[1,0,0,10,10],[2,0,0,10,10,0,0,-1,-1,0,0,0,0]]", solid),
          batch("[[1,0,0,10,10],null]", solid),
          batch("[[1,0,0,10,10],[1,1,2,8,6],[3,0,1]]", solid,
                "[[1,0,0],[1,2,1]]"),
          batch("[[2,0,0,10,10,4,4,4,4,4,4,4,4],"
                "[2,1,1,8,8,0,0,0,0,0,0,0,0],[3,0,1]]",
                solid, "[[1,0,0],[1,2,1]]"),
          batch("[[1,0,0,10,10],[1,5,5,0,0],[3,0,1]]", solid,
                "[[1,0,0],[1,2,1]]"),
          batch(rects,
                "[[2,0,0,0,0,[0,1],[0,1],0,[1,0,0,1,0,0]],"
                "[1,0,true,null],[1],[]]"),
          batch(rects,
                "[[2,1e20,0,1e20+1,0,[0,1],[0,1],0,[1,0,0,1,0,0]],"
                "[1,0,true,null],[1],[]]"),
          batch(rects,
                "[[2,0,0,10,0,[0,1],[0,1],1,[1,0,0,1,0,0]],"
                "[1,0,true,null],[1],[]]",
                "[[1,0,0],[1,1,1]]", true),
          batch(rects,
                "[[2,0,0,10,0,[0,1],[1,0],0,[1,0,0,1,0,0]],"
                "[1,0,true,null],[1],[]]"),
          batch(rects,
                "[[2,0,0,Infinity,0,[0,1],[0,1],0,[1,0,0,1,0,0]],"
                "[1,0,true,null],[1],[]]"),
          batch(rects, solid, "[[1,0,0],[99]]")}) {
      SCOPED_TRACE(wire);
      handle_ = nullptr;
      page_ = nullptr;
      Install(Behind(wire, {}, op));
      auto* content = handle_->content_element().get();
      Size(content, 100, 60);
      for (const auto& item : CollectDisplayListItems(Draw(content))) {
        EXPECT_NE(item.type, DisplayListOpType::kRecordBox);
        EXPECT_NE(item.type, DisplayListOpType::kFill);
        EXPECT_NE(item.type, DisplayListOpType::kLinearGradient);
      }
    }
  }
}

TEST_F(ComposeDrawBehindTest, ForegroundFollowsContentAndClearsOnReplacement) {
  Install(Style(kPropertyIDBackgroundColor, "blue",
                Behind(V1("[[1,0,0]]", "[[1,0,0,width,height]]",
                          "[[[1,0x80ff0000],[1,0,true,null],[1],[]]]"),
                       {}, 17)));
  auto* content = handle_->content_element().get();
  Size(content, 100, 60);
  base::Vector<uint32_t> colors;
  for (const auto& item : CollectDisplayListItems(Draw(content))) {
    if (item.type == DisplayListOpType::kFill)
      colors.push_back(item.payload.fill.color);
  }
  EXPECT_THAT(colors, ::testing::ElementsAre(0xff0000ff, 0x80ff0000));
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(
          handle_.get(), Behind(V1("[]", "[]", "[]", "[]")), runtime_.get())
          .success);
  page_->FlushActionsAsRoot();
  ASSERT_TRUE(content->fragment_impl()->custom_draw_handler_->HasDrawBehind());
  EXPECT_FALSE(
      content->fragment_impl()->custom_draw_handler_->HasDrawForeground());
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(handle_.get(), {}, runtime_.get())
          .success);
  page_->FlushActionsAsRoot();
  EXPECT_FALSE(content->HasCustomDrawHandler());
}

TEST_F(ComposeDrawBehindTest, ScopedClipKeepsShadowOrderWithFlattenedContent) {
  const auto shadow =
      V1("[[9,0,0,0,4,8,0,0,1]]", "[[2,0,0,width,height,8,8,8,8,8,8,8,8]]",
         "[[[1,0xff000000],[1,0,true,null],[1],[]]]",
         "['drawing.shadow','paint.blend.SrcOver','paint.solid','paint.srgb',"
         "'path.roundrect']");
  const auto clip =
      V1("[[5,0,0,true]]", "[[2,0,0,width,height,4,4,8,8,12,12,16,16]]", "[]",
         "['drawing.clip','path.roundrect']");
  for (auto kind : {ComposeElementKind::kView, ComposeElementKind::kText,
                    ComposeElementKind::kImage}) {
    for (bool clip_first : {false, true}) {
      SCOPED_TRACE(::testing::Message()
                   << static_cast<int>(kind) << clip_first);
      handle_ = nullptr;
      page_ = nullptr;
      Install(Style(kPropertyIDOverflow, "visible", Behind(shadow)), kind);
      auto* content = handle_->content_element().get();
      ASSERT_FALSE(
          handle_->mount_root()->fragment_impl()->has_platform_renderer_);
      ASSERT_FALSE(content->fragment_impl()->has_platform_renderer_);
      base::Vector<fml::RefPtr<Element>> native_children;
      if (kind == ComposeElementKind::kView) {
        native_children.push_back(
            manager->CreateFiberText(base::String("text")));
        native_children.push_back(
            manager->CreateFiberImage(base::String("image")));
        for (const auto& child : native_children) {
          child->SetAttribute(base::String("flatten"), lepus::Value(false));
          content->InsertNode(child);
        }
      }
      page_->FlushActionsAsRoot();
      Size(page_.get(), 100, 60);
      Size(handle_->mount_root().get(), 100, 60);
      Size(content, 100, 60);
      for (const auto& child : native_children) Size(child.get(), 130, 90);
      page_->fragment_impl()->Draw();
      auto* ref = static_cast<NativeMockPaintingContext*>(
                      manager->painting_context()->impl())
                      ->GetNativePlatformRef();
      EXPECT_EQ(ref->renderers_.at(page_->impl_id())->Children().size(),
                native_children.size());
      ASSERT_TRUE(ComposeModifierApplicator::Apply(
                      handle_.get(),
                      clip_first ? Behind(shadow, Behind(clip, {}, 18))
                                 : Behind(clip, Behind(shadow), 18),
                      runtime_.get())
                      .success);
      auto* first = handle_->mount_root()->GetChildAt(0);
      auto* clip_target = clip_first ? first : content;
      auto* shadow_target = clip_first ? content : first;
      shadow_target->SetStyle(kPropertyIDOverflow, lepus::Value("visible"));
      page_->FlushActionsAsRoot();
      EXPECT_FALSE(
          handle_->mount_root()->fragment_impl()->has_platform_renderer_);
      ASSERT_TRUE(clip_target->fragment_impl()->has_platform_renderer_);
      EXPECT_FALSE(clip_target->fragment_impl()->HasCustomLayerProperties());
      EXPECT_FALSE(shadow_target->fragment_impl()->has_platform_renderer_);
      EXPECT_FALSE(content->is_direct_child_of_compatible_component());
      Size(page_.get(), 100, 60);
      Size(handle_->mount_root().get(), 100, 60);
      Size(first, 100, 60);
      Size(content, 100, 60);
      for (const auto& child : native_children) Size(child.get(), 130, 90);
      page_->fragment_impl()->Draw();
      const auto* clip_list =
          ref->GetDisplayListForRenderer(clip_target->impl_id());
      const auto* parent_list =
          ref->GetDisplayListForRenderer(page_->impl_id());
      ASSERT_NE(clip_list, nullptr);
      ASSERT_NE(parent_list, nullptr);
      const auto items = CollectDisplayListItems(*clip_list);
      ASSERT_GE(items.size(), 3u);
      EXPECT_EQ(items.front().type, DisplayListOpType::kBegin);
      ASSERT_EQ(items[1].type, DisplayListOpType::kClipRect);
      EXPECT_FLOAT_EQ(items[1].payload.clip_rect.radii[0], 4);
      EXPECT_FLOAT_EQ(items[1].payload.clip_rect.radii[6], 16);
      EXPECT_EQ(items.back().type, DisplayListOpType::kEnd);
      int shadows = 0;
      for (const auto& item :
           CollectDisplayListItems(clip_first ? *clip_list : *parent_list)) {
        if (item.type == DisplayListOpType::kBoxShadow) ++shadows;
        if (!clip_first && item.type == DisplayListOpType::kDrawView &&
            item.payload.draw_view.view_id == clip_target->impl_id()) {
          EXPECT_EQ(shadows, 1);
        }
      }
      EXPECT_EQ(shadows, 1);
      EXPECT_EQ(clip_list->SubLayers().size(), native_children.size());
      EXPECT_EQ(ref->renderers_.at(clip_target->impl_id())->Children().size(),
                native_children.size());
      const int clip_id = clip_target->impl_id();
      ASSERT_TRUE(ComposeModifierApplicator::Apply(
                      handle_.get(),
                      Style(kPropertyIDOverflow, "visible", Behind(shadow)),
                      runtime_.get())
                      .success);
      page_->FlushActionsAsRoot();
      Size(handle_->mount_root().get(), 100, 60);
      Size(content, 100, 60);
      page_->fragment_impl()->Draw();
      const auto* cleared = ref->GetDisplayListForRenderer(clip_id);
      ASSERT_NE(cleared, nullptr);
      EXPECT_GT(cleared->GetContentItemsSize(), 0u);
      for (const auto& item : CollectDisplayListItems(*cleared))
        EXPECT_NE(item.type, DisplayListOpType::kClipRect);
      EXPECT_EQ(ref->renderers_.at(clip_id)->Children().size(),
                native_children.size());
    }
  }
}

TEST_F(ComposeDrawBehindTest,
       ScopedClipEmptyGeometryStillClipsAndInvalidBatchDoesNot) {
  const auto empty_clip = V1("[[5,0,0,true]]", "[[1,0,0,0,0]]", "[]",
                             "['drawing.clip','path.rect']");
  for (const auto& expression :
       {empty_clip, V1("[]", "[]", "[]", "[]"),
        V1("[[5,0,0,true],[5,1,0,true]]", "[[1,0,0,10,10],[1,0,0,2,2]]", "[]",
           "['drawing.clip','path.rect']"),
        V1()}) {
    handle_ = nullptr;
    page_ = nullptr;
    Install(Behind(expression, {}, 18));
    auto* content = handle_->content_element().get();
    Size(content, 100, 60);
    int clips = 0;
    for (const auto& item : CollectDisplayListItems(Draw(content))) {
      if (item.type == DisplayListOpType::kClipRect) {
        ++clips;
        EXPECT_FLOAT_EQ(item.payload.clip_rect.w, 0);
        EXPECT_FLOAT_EQ(item.payload.clip_rect.h, 0);
      }
    }
    EXPECT_EQ(clips, expression == empty_clip ? 1 : 0);
  }
}

TEST_F(ComposeDrawBehindTest, OutsetShadowsKeepCommandOrderAndShape) {
  manager->lynx_env_config_.UpdateDevicePixelRatio(2.f);
  Install(Style(
      kPropertyIDBackgroundColor, "red",
      Behind(V1(
          "[[9,0,0,0,6,16,2,0,1],[1,1,1],[9,0,2,0,0,8,0,0,1]]",
          "[[2,0,0,width,height,24,24,24,24,8,8,8,8],[1,0,0,width,height]]",
          "[[[1,0x40000000],[1,0,true,null],[1],[]],"
          "[[1,0xffffffff],[1,0,true,null],[1],[]],"
          "[[1,0x20000000],[1,0,true,null],[1],[]]]",
          "['drawing.shadow','paint.blend.SrcOver','paint.solid','paint.srgb',"
          "'path.rect','path.roundrect']"))));
  auto* content = handle_->content_element().get();
  Size(content, 100, 60);
  std::vector<DisplayListItem> boxes;
  std::vector<DisplayListItem> painted;
  for (const auto& item : CollectDisplayListItems(Draw(content))) {
    if (item.type == DisplayListOpType::kRecordBox) {
      boxes.push_back(item);
    } else if (item.type == DisplayListOpType::kBoxShadow ||
               item.type == DisplayListOpType::kFill) {
      painted.push_back(item);
    }
  }
  // Commands paint in list order, all below the ordinary background.
  ASSERT_EQ(painted.size(), 4u);
  EXPECT_EQ(painted[0].type, DisplayListOpType::kBoxShadow);
  EXPECT_EQ(painted[1].type, DisplayListOpType::kFill);
  EXPECT_EQ(painted[1].payload.fill.color, 0xffffffff);
  EXPECT_EQ(painted[2].type, DisplayListOpType::kBoxShadow);
  EXPECT_EQ(painted[3].type, DisplayListOpType::kFill);
  EXPECT_EQ(painted[3].payload.fill.color, 0xffff0000u);

  const auto& first = painted[0].payload.box_shadow;
  EXPECT_EQ(first.clip_mode, 0);
  EXPECT_EQ(first.color, 0x40000000u);
  EXPECT_FLOAT_EQ(first.blur_radius, 8.f);
  EXPECT_EQ(painted[2].payload.box_shadow.color, 0x20000000u);
  EXPECT_FLOAT_EQ(painted[2].payload.box_shadow.blur_radius, 4.f);
  // Each shadow records its caster shape, then the offset/spread shadow box.
  ASSERT_GE(boxes.size(), 2u);
  const auto& caster = boxes[first.clip_box_index].payload.record_box;
  EXPECT_FLOAT_EQ(caster.w, 100.f);
  EXPECT_FLOAT_EQ(caster.h, 60.f);
  EXPECT_FLOAT_EQ(caster.radii[0], 12.f);
  EXPECT_FLOAT_EQ(caster.radii[2], 12.f);
  EXPECT_FLOAT_EQ(caster.radii[4], 4.f);
  EXPECT_FLOAT_EQ(caster.radii[6], 4.f);
  const auto& shadow = boxes[first.shadow_box_index].payload.record_box;
  EXPECT_FLOAT_EQ(shadow.x, -1.f);
  EXPECT_FLOAT_EQ(shadow.y, 2.f);
  EXPECT_FLOAT_EQ(shadow.w, 102.f);
  EXPECT_FLOAT_EQ(shadow.h, 62.f);
}

TEST_F(ComposeDrawBehindTest, InvalidOutsetShadowRecordsNothing) {
  const auto batch = [](const std::string& shadow,
                        const std::string& path = "[1,0,0,width,height]",
                        const std::string& color = "0xff000000") {
    return V1("[[1,0,0]," + shadow + "]", "[[1,0,0,width,height]," + path + "]",
              "[[[1,0xffffffff],[1,0,true,null],[1],[]],[[1," + color +
                  "],[1,0,true,null],[1],[]]]",
              "['drawing.shadow','paint.blend.SrcOver','paint.solid',"
              "'paint.srgb','path.rect','path.roundrect']");
  };
  for (const auto& wire :
       {batch("[9,1,1,0,0,-1,0,0,1]"),
        batch("[9,1,1,0,0,4,0,0,1]", "[2,0,0,width,height,0,0,-1,-1,0,0,0,0]"),
        batch("[9,1,1,NaN,0,4,0,0,1]"),
        batch("[9,1,1,0,0,4,0,0,1]", "[1,0,0,width,height]", "0.5"),
        batch("[9,1,1,0,0,4,0,0]")}) {
    SCOPED_TRACE(wire);
    handle_ = nullptr;
    page_ = nullptr;
    Install(Behind(wire));
    auto* content = handle_->content_element().get();
    Size(content, 100, 60);
    EXPECT_FALSE(RecordsShadowOrFill(Draw(content)));
  }
}

TEST_F(ComposeDrawBehindTest,
       OutsetShadowKeepsPlatformLayerUnclippedUnderOverflowHidden) {
  Eval("globalThis.castShadow = true;");
  Install(
      Style(kPropertyIDOverflow, "hidden",
            Behind("globalThis.castShadow ? " +
                   V1("[[9,0,0,0,4,8,0,0,1]]",
                      "[[2,0,0,width,height,8,8,8,8,8,8,8,8]]",
                      "[[[1,0xff000000],[1,0,true,null],[1],[]]]",
                      "['drawing.shadow','paint.blend.SrcOver','paint.solid',"
                      "'paint.srgb','path.roundrect']") +
                   " : " + V1("[]", "[]", "[]", "[]"))));
  auto* content = handle_->content_element().get();
  content->SetStyle(kPropertyIDOpacity, lepus::Value(0.5));
  page_->FlushActionsAsRoot();
  ASSERT_TRUE(content->computed_css_style()->IsOverflowHidden());
  Size(content, 100, 60);
  auto* fragment = content->fragment_impl();
  ASSERT_TRUE(fragment->has_platform_renderer_);
  auto* ref = static_cast<NativeMockPaintingContext*>(
                  manager->painting_context()->impl())
                  ->GetNativePlatformRef();
  fragment->Draw();
  const auto* list = ref->GetDisplayListForRenderer(fragment->id());
  ASSERT_NE(list, nullptr);
  EXPECT_FALSE(list->RootNeedClipBounds());

  // A property-only update keeps the exemption of the last content draw.
  fragment->InvalidateForSubtreeProperty();
  fragment->Draw();
  list = ref->GetDisplayListForRenderer(fragment->id());
  ASSERT_NE(list, nullptr);
  EXPECT_FALSE(list->RootNeedClipBounds());

  // Without shadows the same layer clips its platform bounds again.
  Eval("globalThis.castShadow = false;");
  fragment->InvalidateForRedraw();
  fragment->Draw();
  list = ref->GetDisplayListForRenderer(fragment->id());
  ASSERT_NE(list, nullptr);
  EXPECT_TRUE(list->RootNeedClipBounds());
}

TEST_F(ComposeDrawBehindTest, ShadowFollowingLayerDrawsInsideItsTransform) {
  Install(Behind(V1("[[9,0,0,0,4,8,0,0,1]]", "[[1,0,0,width,height]]",
                    "[[[1,0xff000000],[1,0,true,null],[1],[]]]",
                    "['drawing.shadow','paint.blend.SrcOver','paint.solid',"
                    "'paint.srgb','path.rect']"),
                 Layer()));
  auto* layer = handle_->mount_root()->GetChildAt(0);
  auto* content = layer->GetChildAt(0);
  ASSERT_EQ(content, handle_->content_element().get());
  ASSERT_TRUE(
      layer->fragment_impl()->custom_draw_handler_->HasDrawLayerProperties());
  EXPECT_FALSE(layer->fragment_impl()->custom_draw_handler_->HasDrawBehind());
  ASSERT_TRUE(content->fragment_impl()->custom_draw_handler_->HasDrawBehind());
  Size(layer, 100, 60);
  Size(content, 100, 60);
  ASSERT_FALSE(content->fragment_impl()->has_platform_renderer_);
  auto list = Draw(layer);
  bool shadowed = false;
  for (const auto& item : CollectDisplayListItems(list)) {
    shadowed |= item.type == DisplayListOpType::kBoxShadow;
  }
  EXPECT_TRUE(shadowed);
  ExpectTranslation(list, 60, 60);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 1);
  EXPECT_EQ(Eval("globalThis.drawCalls").Number(), 1);
}

TEST_F(ComposeDrawBehindTest, ShadowFollowingLayerDrawsOnImageAndTextContent) {
  for (auto kind : {ComposeElementKind::kImage, ComposeElementKind::kText}) {
    SCOPED_TRACE(static_cast<int>(kind));
    handle_ = nullptr;
    page_ = nullptr;
    Install(Behind(V1("[[9,0,0,0,4,8,0,0,1]]", "[[1,0,0,width,height]]",
                      "[[[1,0xff000000],[1,0,true,null],[1],[]]]",
                      "['drawing.shadow','paint.blend.SrcOver','paint.solid',"
                      "'paint.srgb','path.rect']"),
                   Layer()),
            kind);
    auto* content = handle_->content_element().get();
    ASSERT_EQ(handle_->mount_root()->GetChildAt(0)->GetChildAt(0), content);
    Size(content, 100, 60);
    bool shadowed = false;
    for (const auto& item : CollectDisplayListItems(Draw(content))) {
      shadowed |= item.type == DisplayListOpType::kBoxShadow;
    }
    EXPECT_TRUE(shadowed);
  }
}

TEST_F(ComposeDrawBehindTest, ClippedShadowStaysOutsideTheContentClip) {
  // Modifier.shadow(clip = true): layer, shadow, then the ordinary clip.
  Install(Style(kPropertyIDOverflow, "hidden",
                Style(kPropertyIDBorderRadius, "8px",
                      Behind(V1("[[9,0,0,0,4,8,0,0,1]]",
                                "[[2,0,0,width,height,8,8,8,8,8,8,8,8]]",
                                "[[[1,0xff000000],[1,0,true,null],[1],[]]]",
                                "['drawing.shadow','paint.blend.SrcOver',"
                                "'paint.solid','paint.srgb','path.roundrect']"),
                             Layer()))),
          ComposeElementKind::kText);
  auto* content = handle_->content_element().get();
  content->SetStyle(kPropertyIDOpacity, lepus::Value(0.5));
  page_->FlushActionsAsRoot();
  ASSERT_TRUE(content->computed_css_style()->IsOverflowHidden());
  Size(content, 100, 60);
  int shadows = 0;
  int clips = 0;
  for (const auto& item : CollectDisplayListItems(Draw(content))) {
    if (item.type == DisplayListOpType::kBoxShadow) {
      EXPECT_EQ(clips, 0);
      ++shadows;
    } else if (item.type == DisplayListOpType::kClipRect) {
      EXPECT_EQ(item.payload.clip_rect.has_radii, 1u);
      ++clips;
    }
  }
  EXPECT_EQ(shadows, 1);
  EXPECT_EQ(clips, 1);
  auto* fragment = content->fragment_impl();
  ASSERT_TRUE(fragment->has_platform_renderer_);
  auto* ref = static_cast<NativeMockPaintingContext*>(
                  manager->painting_context()->impl())
                  ->GetNativePlatformRef();
  fragment->InvalidateForRedraw();
  fragment->Draw();
  const auto* list = ref->GetDisplayListForRenderer(fragment->id());
  ASSERT_NE(list, nullptr);
  EXPECT_FALSE(list->RootNeedClipBounds());
}

TEST_F(ComposeDrawBehindTest, MultipleHooksAndLayersKeepSeparateTargets) {
  Install(
      Behind(V1("[[1,0,0]]", "[[1,0,0,width,height]]",
                "[[[1,0xff0000ff],[1,0,true,null],[1],[]]]"),
             Layer(Behind(V1("[[1,0,0]]", "[[1,0,0,width,height]]",
                             "[[[1,0xffff0000],[1,0,true,null],[1],[]]]")))));
  auto* first = handle_->mount_root()->GetChildAt(0);
  auto* layer = first->GetChildAt(0);
  auto* last = layer->GetChildAt(0);
  EXPECT_EQ(last, handle_->content_element().get());
  ASSERT_TRUE(first->fragment_impl()->custom_draw_handler_->HasDrawBehind());
  ASSERT_TRUE(
      layer->fragment_impl()->custom_draw_handler_->HasDrawLayerProperties());
  ASSERT_TRUE(last->fragment_impl()->custom_draw_handler_->HasDrawBehind());
  Size(first, 100, 60);
  Size(layer, 100, 60);
  Size(last, 80, 40);
  EXPECT_FALSE(first->fragment_impl()->has_platform_renderer_);
  EXPECT_FALSE(last->fragment_impl()->has_platform_renderer_);
  EXPECT_TRUE(layer->fragment_impl()->has_platform_renderer_);
  auto outer = Draw(first);
  auto* ref = static_cast<NativeMockPaintingContext*>(
                  manager->painting_context()->impl())
                  ->GetNativePlatformRef();
  const auto* inner = ref->GetDisplayListForRenderer(layer->impl_id());
  ASSERT_NE(inner, nullptr);
  ExpectTranslation(*inner, 60, 60);
  EXPECT_TRUE(RecordsShadowOrFill(outer));
  EXPECT_TRUE(RecordsShadowOrFill(*inner));
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 1);
  EXPECT_EQ(Eval("globalThis.drawCalls").Number(), 2);
}

TEST_F(ComposeDrawBehindTest, ConvertsPhysicalRectCoordinatesOnce) {
  manager->lynx_env_config_.UpdateDevicePixelRatio(2.f);
  Install(Behind(V1("[[1,0,0]]", "[[1,10,20,width-10,height-20]]",
                    "[[[1,0x80ffffff],[1,0,true,null],[1],[]]]")));
  auto* content = handle_->content_element().get();
  Size(content, 100, 60);
  bool found = false;
  for (const auto& item : CollectDisplayListItems(Draw(content))) {
    if (item.type != DisplayListOpType::kRecordBox) continue;
    found = true;
    EXPECT_FLOAT_EQ(item.payload.record_box.x, 5);
    EXPECT_FLOAT_EQ(item.payload.record_box.y, 10);
    EXPECT_FLOAT_EQ(item.payload.record_box.w, 95);
    EXPECT_FLOAT_EQ(item.payload.record_box.h, 50);
  }
  EXPECT_TRUE(found);
}

TEST_F(ComposeDrawBehindTest, LayoutProvidesEachPaddingBoundarySize) {
  for (bool padding_before : {false, true}) {
    handle_ = nullptr;
    page_ = nullptr;
    auto size = lepus::Dictionary::Create();
    size->SetValue("op", lepus::Value(8));
    size->SetValue("specifiedAxes", lepus::Value(3));
    size->SetValue("width", lepus::Value(100.0));
    size->SetValue("height", lepus::Value(60.0));
    auto padding = lepus::Dictionary::Create();
    padding->SetValue("op", lepus::Value(7));
    for (const auto* side : {"start", "top", "end", "bottom"}) {
      padding->SetValue(side, lepus::Value(8.0));
    }
    const auto commands = V1("[[1,0,0]]", "[[1,0,0,width,height]]",
                             "[[[1,0xffffffff],[1,0,true,null],[1],[]]]");
    padding->SetValue("previous", padding_before
                                      ? lepus::Value(size)
                                      : Behind(commands, lepus::Value(size)));
    Install(padding_before ? Behind(commands, lepus::Value(padding))
                           : lepus::Value(padding));
    page_->Layout(std::make_shared<PipelineOptions>());
    auto* target = handle_->mount_root().get();
    while (!target->HasCustomDrawHandler()) target = target->GetChildAt(0);
    EXPECT_FLOAT_EQ(target->width(), padding_before ? 84 : 100);
    EXPECT_FLOAT_EQ(target->height(), padding_before ? 44 : 60);
    auto list = Draw(target);
    bool found = false;
    for (const auto& item : CollectDisplayListItems(list)) {
      if (item.type != DisplayListOpType::kFill) continue;
      found = true;
      EXPECT_EQ(item.payload.fill.color, 0xffffffff);
    }
    EXPECT_TRUE(found);
  }
}

TEST_F(ComposeDrawBehindTest, GradientKeepsEndpointsAndClampsOutsideTile) {
  Install(
      Behind(V1("[[1,0,0]]", "[[1,5,-10,40,50]]",
                "[[[2,0,0,0,16,[0x80ffffff,0x80000000],[0,1],0,[1,0,0,1,0,0]],"
                "[1,0,true,null],[1],[]]]",
                "['paint.blend.SrcOver','paint.linear','paint.srgb',"
                "'paint.tile.Clamp','path.rect']")));
  auto* content = handle_->content_element().get();
  Size(content, 100, 60);
  auto list = Draw(content);
  DisplayListReader reader(list);
  bool found = false;
  while (reader.HasNext()) {
    const auto item = reader.Next();
    if (item.type != DisplayListOpType::kLinearGradient) continue;
    found = true;
    EXPECT_FLOAT_EQ(item.payload.linear_gradient.angle, 180);
    EXPECT_EQ(item.payload.linear_gradient.repeat_y, 1);
    EXPECT_EQ(item.payload.linear_gradient.stop_count, 4u);
    const auto* stops = reader.Stops(item);
    ASSERT_NE(stops, nullptr);
    EXPECT_FLOAT_EQ(stops[0], 0);
    EXPECT_FLOAT_EQ(stops[1], 10.f / 50);
    EXPECT_FLOAT_EQ(stops[2], 26.f / 50);
    EXPECT_FLOAT_EQ(stops[3], 1);
  }
  EXPECT_TRUE(found);
}

TEST_F(ComposeDrawBehindTest, MalformedTailDoesNotRecordPartialBackground) {
  Install(Behind(V1("[[1,0,0],[1,1,1]]", "[[1,0,0,10,10],[1,0,0,NaN,10]]",
                    "[[[1,0xffff0000],[1,0,true,null],[1],[]],"
                    "[[1,0xff000000],[1,0,true,null],[1],[]]]")));
  auto* content = handle_->content_element().get();
  Size(content, 100, 60);
  for (const auto& item : CollectDisplayListItems(Draw(content))) {
    EXPECT_NE(item.type, DisplayListOpType::kFill);
    EXPECT_NE(item.type, DisplayListOpType::kLinearGradient);
  }
}

TEST_F(ComposeGraphicsLayerDrawTest,
       CallbackRunsInFragmentDrawAndRecordsDisplayList) {
  Install(Layer());
  auto* layer = handle_->mount_root()->GetChildAt(0);
  auto* fragment = layer->fragment_impl();
  ASSERT_TRUE(fragment->HasCustomDraw());
  ASSERT_TRUE(fragment->HasCustomLayerProperties());
  EXPECT_FALSE(fragment->custom_draw_handler_->HasDrawForeground());
  EXPECT_TRUE(fragment->has_platform_renderer_);
  EXPECT_EQ(layer, handle_->content_element().get());
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 0);
  Size(layer, 200, 80);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 0);
  auto list = Draw(layer);
  ExpectTranslation(list, 110, 80);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 1);
  EXPECT_FALSE(layer->computed_css_style()->HasTransform());
  EXPECT_FALSE(layer->ShouldResolveStyle());
  const auto items = CollectDisplayListItems(list);
  ASSERT_GE(items.size(), 2u);
  EXPECT_EQ(items.front().type, DisplayListOpType::kBegin);
  EXPECT_EQ(items.front().payload.begin.id, layer->impl_id());
  EXPECT_EQ(items.back().type, DisplayListOpType::kEnd);
  for (const auto& item : items) EXPECT_NE(item.type, DisplayListOpType::kFill);
}

TEST_F(ComposeGraphicsLayerDrawTest,
       PropertyInvalidationReusesContentAndEvaluatesLayer) {
  Install(Layer());
  auto* content = handle_->content_element().get();
  Size(content, 200, 80);
  ExpectTranslation(Draw(content), 110, 80);
  Eval("globalThis.layerOffset = 25");
  content->fragment_impl()->InvalidateForSubtreeProperty();
  EXPECT_FALSE(content->fragment_impl()->NeedRedraw());
  auto updated = Draw(content);
  EXPECT_EQ(updated.GetContentItemsSize(), 0u);
  ExpectTranslation(updated, 125, 80);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 2);
  auto clean = Draw(content);
  EXPECT_EQ(clean.GetSubtreePropertiesSize(), 0u);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 2);
}

TEST_F(ComposeGraphicsLayerDrawTest,
       InvalidationRecordsCompleteContentWithNewProperties) {
  Install(Layer());
  auto* layer = handle_->mount_root()->GetChildAt(0);
  Size(layer, 200, 80);
  auto initial = Draw(layer);
  ExpectTranslation(initial, 110, 80);
  auto cached = Draw(layer);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 1);
  EXPECT_EQ(cached.GetContentItemsSize(), 0u);
  Eval("globalThis.layerOffset = 25");
  Invalidate(lepus::Value(handle_));
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 1);
  EXPECT_TRUE(layer->fragment_impl()->NeedRedraw());
  auto updated = Draw(layer);
  ExpectTranslation(updated, 125, 80);
  const auto items = CollectDisplayListItems(updated);
  ASSERT_GE(items.size(), 2u);
  EXPECT_EQ(items.front().type, DisplayListOpType::kBegin);
  EXPECT_EQ(items.back().type, DisplayListOpType::kEnd);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 2);
  EXPECT_FALSE(layer->computed_css_style()->HasTransform());
}

TEST_F(ComposeGraphicsLayerDrawTest, FollowingContentKeepsItsOwnDrawing) {
  auto background = [](const char* color, const lepus::Value& previous = {}) {
    auto node = lepus::Dictionary::Create();
    node->SetValue("op", lepus::Value(3));
    node->SetValue("propertyId", lepus::Value(kPropertyIDBackgroundColor));
    node->SetValue("value", lepus::Value(color));
    node->SetValue("previous", previous);
    return lepus::Value(node);
  };
  Install(background("blue", Layer(background("red"))));
  auto* carrier = handle_->mount_root().get();
  auto* content = handle_->content_element().get();
  ASSERT_EQ(carrier->GetChildAt(0), content);
  EXPECT_FALSE(carrier->HasCustomDrawHandler());
  ASSERT_TRUE(content->HasCustomDrawHandler());
  Size(carrier, 100, 60);
  Size(content, 100, 60);
  auto list = Draw(content);
  ExpectTranslation(list, 60, 60);
  bool has_fill = false;
  for (const auto& item : CollectDisplayListItems(list))
    has_fill |= item.type == DisplayListOpType::kFill;
  EXPECT_TRUE(has_fill);
  EXPECT_EQ(Draw(carrier).GetSubtreePropertiesSize(), 0u);
}

TEST_F(ComposeGraphicsLayerDrawTest,
       AdjacentLayersUseDifferentFollowingElements) {
  Install(Layer(Layer()));
  auto* outer = handle_->mount_root()->GetChildAt(0);
  auto* inner = outer->GetChildAt(0);
  ASSERT_EQ(inner, handle_->content_element().get());
  ASSERT_TRUE(outer->HasCustomDrawHandler());
  ASSERT_TRUE(inner->HasCustomDrawHandler());
  Size(outer, 100, 60);
  Size(inner, 100, 60);
  ExpectTranslation(Draw(outer), 60, 60);
  EXPECT_EQ(Eval("globalThis.layerDrawOrder.join(',')").StdString(), "1,0");
  auto outer_argument = Eval("globalThis.layerElements[0]").ToLepusValue();
  auto inner_argument = Eval("globalThis.layerElements[1]").ToLepusValue();
  ASSERT_TRUE(outer_argument.IsRefCounted());
  ASSERT_TRUE(inner_argument.IsRefCounted());
  EXPECT_EQ(outer_argument.RefCounted().get(), outer);
  EXPECT_EQ(inner_argument.RefCounted().get(), inner);

  // A State notification can use the received Element directly. It must not
  // invalidate another layer owned by the same Compose content handle.
  Invalidate(outer_argument);
  EXPECT_TRUE(outer->fragment_impl()->NeedUpdateSubtreeProperty());
  EXPECT_FALSE(inner->fragment_impl()->NeedUpdateSubtreeProperty());
  ExpectTranslation(Draw(outer), 60, 60);
  EXPECT_EQ(Eval("globalThis.layerDrawOrder.join(',')").StdString(), "1,0,0");
}

TEST_F(ComposeGraphicsLayerDrawTest, ImageContentOwnsItsLayerCallback) {
  Install(Layer(), ComposeElementKind::kImage);
  auto* content = handle_->content_element().get();
  ASSERT_EQ(handle_->mount_root()->GetChildAt(0), content);
  ASSERT_TRUE(content->is_image());
  ASSERT_TRUE(content->HasCustomDrawHandler());
  Size(content, 100, 60);
  ExpectTranslation(Draw(content), 60, 60);
}

TEST_F(ComposeGraphicsLayerDrawTest, TextContentOwnsItsLayerCallback) {
  Install(Layer(), ComposeElementKind::kText);
  auto* content = handle_->content_element().get();
  ASSERT_EQ(handle_->mount_root()->GetChildAt(0), content);
  ASSERT_TRUE(content->is_text());
  ASSERT_TRUE(content->HasCustomDrawHandler());
  Size(content, 100, 60);
  ExpectTranslation(Draw(content), 60, 60);
}

TEST_F(ComposeGraphicsLayerDrawTest,
       RemovingAndReaddingLayerRestoresRetainedContentTransform) {
  auto padding = lepus::Dictionary::Create();
  padding->SetValue("op", lepus::Value(7));
  for (const auto* side : {"start", "top", "end", "bottom"})
    padding->SetValue(side, lepus::Value(8.0));
  auto with_layer = Layer(lepus::Value(padding));
  Install(with_layer);
  auto content = handle_->content_element();
  Size(content.get(), 100, 60);
  auto renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      content->impl_id(), PlatformRendererType::kView);
  auto draw = [&](float x, float y) {
    renderer->UpdateDisplayList(Draw(content.get()));
    ASSERT_NE(renderer->GetTransform(), nullptr);
    EXPECT_FLOAT_EQ(renderer->GetTransform()->data.transform[12], x);
    EXPECT_FLOAT_EQ(renderer->GetTransform()->data.transform[13], y);
  };
  draw(60, 60);

  auto replace = [&](const lepus::Value& modifier) {
    ASSERT_TRUE(ComposeModifierApplicator::Apply(handle_.get(), modifier,
                                                 runtime_.get())
                    .success);
    EXPECT_EQ(handle_->content_element(), content);
  };
  replace(lepus::Value(padding));
  page_->FlushActionsAsRoot();
  EXPECT_FALSE(content->HasCustomDrawHandler());
  EXPECT_FALSE(content->fragment_impl()->HasCustomLayerProperties());
  draw(0, 0);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 1);

  // Further Modifier updates retain the restored matrix without keeping a
  // default callback or reviving the removed runtime closure.
  replace(lepus::Value(padding));
  page_->FlushActionsAsRoot();
  draw(0, 0);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 1);

  replace(with_layer);
  page_->FlushActionsAsRoot();
  draw(60, 60);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 2);

  // Coalesced removal and installation must use the final layer hook.
  replace(lepus::Value(padding));
  replace(with_layer);
  content->fragment_impl()->InvalidateForRedraw();
  Draw(content.get());
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 2);
  page_->FlushActionsAsRoot();
  draw(60, 60);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 3);
}

TEST_F(ComposeGraphicsLayerDrawTest, InvalidateElementRedrawsOrdinaryContent) {
  Install({});
  auto content = handle_->content_element();
  Size(content.get(), 100, 50);
  Draw(content.get());
  EXPECT_FALSE(content->fragment_impl()->NeedRedraw());
  Invalidate(lepus::Value(content));
  EXPECT_TRUE(content->fragment_impl()->NeedRedraw());
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 0);
  EXPECT_GT(Draw(content.get()).GetContentItemsSize(), 0u);
  EXPECT_FALSE(content->fragment_impl()->NeedRedraw());
}

TEST_F(ComposeGraphicsLayerDrawTest, InvalidateHandleIncludesContentElement) {
  Install(Layer(Layer()));
  auto content = handle_->content_element();
  Draw(content.get());
  EXPECT_FALSE(content->fragment_impl()->NeedRedraw());
  const double calls = Eval("globalThis.layerCalls").Number();
  Invalidate(lepus::Value(handle_));
  for (auto* target = handle_->mount_root().get(); target;
       target = target->GetChildAt(0)) {
    EXPECT_TRUE(target->fragment_impl()->NeedRedraw());
    EXPECT_TRUE(target->fragment_impl()->NeedUpdateSubtreeProperty());
    if (target == content.get()) break;
  }
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), calls);
}

TEST_F(ComposeGraphicsLayerDrawTest,
       ContentRedrawDoesNotInvalidateLayerProperties) {
  Install(Layer());
  auto* layer = handle_->mount_root()->GetChildAt(0);
  Size(layer, 200, 80);
  auto renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      layer->impl_id(), PlatformRendererType::kView);
  renderer->UpdateDisplayList(Draw(layer));
  Eval("globalThis.layerOffset = 25");
  // Content-only redraw keeps the retained layer matrix and does not invoke
  // the property hook. Runtime invalidation explicitly requests both phases.
  layer->fragment_impl()->InvalidateForRedraw();
  EXPECT_FALSE(layer->fragment_impl()->NeedUpdateSubtreeProperty());
  auto content = Draw(layer);
  EXPECT_GT(content.GetContentItemsSize(), 0u);
  EXPECT_EQ(content.GetSubtreePropertiesSize(), 0u);
  renderer->UpdateDisplayList(std::move(content));
  ASSERT_NE(renderer->GetTransform(), nullptr);
  EXPECT_FLOAT_EQ(renderer->GetTransform()->data.transform[12], 110.f);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 1);
  Invalidate(lepus::Value(handle_));
  EXPECT_TRUE(layer->fragment_impl()->NeedRedraw());
  EXPECT_TRUE(layer->fragment_impl()->NeedUpdateSubtreeProperty());
  ExpectTranslation(Draw(layer), 125, 80);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 2);
  Draw(layer);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 2);
}

TEST_F(ComposeGraphicsLayerDrawTest,
       ResizeChangesScopeSizeAndDisplayListMatrix) {
  Install(Layer());
  auto* layer = handle_->mount_root()->GetChildAt(0);
  Size(layer, 200, 80);
  ExpectTranslation(Draw(layer), 110, 80);
  Size(layer, 300, 90);
  ExpectTranslation(Draw(layer), 160, 90);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 2);
  // Repeating layout with the same size only redraws content.
  Size(layer, 300, 90);
  EXPECT_EQ(Draw(layer).GetSubtreePropertiesSize(), 0u);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 2);
}

TEST_F(ComposeGraphicsLayerDrawTest,
       ReplacingModifierRecordsTransformWithoutCSSOverrides) {
  auto make_plan = [this](double width) {
    auto size = lepus::Dictionary::Create();
    size->SetValue("op", lepus::Value(8));
    size->SetValue("specifiedAxes", lepus::Value(3));
    size->SetValue("width", lepus::Value(width));
    size->SetValue("height", lepus::Value(60.0));
    return Layer(lepus::Value(size));
  };
  Install(make_plan(100));
  for (double width : {100.0, 200.0}) {
    if (width != 100.0) {
      ASSERT_TRUE(ComposeModifierApplicator::Apply(
                      handle_.get(), make_plan(width), runtime_.get())
                      .success);
      page_->FlushActionsAsRoot();
    }
    auto* layer = handle_->mount_root()->GetChildAt(0);
    EXPECT_FALSE(layer->IsStackingContextNode());
    EXPECT_FALSE(layer->computed_css_style()->HasTransform());
    EXPECT_FALSE(layer->computed_css_style()->TransformChanged());
    page_->Layout(std::make_shared<PipelineOptions>());
    manager->Repaint();
    auto* context = static_cast<NativeMockPaintingContext*>(
        manager->painting_context()->impl());
    const auto* list =
        context->GetNativePlatformRef()->GetDisplayListForRenderer(
            layer->impl_id());
    ASSERT_NE(list, nullptr);
    ExpectTranslation(*list, width * 0.5f + 10, 60);

    Eval("globalThis.layerOffset = 25");
    // Reuse the target supplied to the current resolver, as Compose does
    // when an observed State changes after the property pass.
    Invalidate(Eval("globalThis.layerElements[" +
                    std::to_string(next_layer_index_ - 1) + "]")
                   .ToLepusValue());
    page_->FlushActionsAsRoot();
    manager->Repaint();
    list = context->GetNativePlatformRef()->GetDisplayListForRenderer(
        layer->impl_id());
    ASSERT_NE(list, nullptr);
    ExpectTranslation(*list, width * 0.5f + 25, 60);
    Eval("globalThis.layerOffset = 10");
  }
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 4);
}

TEST_F(ComposeGraphicsLayerDrawTest, LayoutResizeReevaluatesLayerOnRepaint) {
  Install(Layer());
  auto* layer = handle_->mount_root()->GetChildAt(0);
  auto content = handle_->content_element();
  content->SetStyle(kPropertyIDWidth, lepus::Value("100px"));
  content->SetStyle(kPropertyIDHeight, lepus::Value("60px"));
  page_->FlushActionsAsRoot();
  page_->Layout(std::make_shared<PipelineOptions>());
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 0);
  manager->Repaint();
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 1);
  const float old_width = layer->width();
  const float old_height = layer->height();
  ASSERT_GT(old_width, 0);
  ASSERT_GT(old_height, 0);

  content->SetStyle(kPropertyIDWidth, lepus::Value("200px"));
  content->SetStyle(kPropertyIDHeight, lepus::Value("90px"));
  page_->FlushActionsAsRoot();
  page_->Layout(std::make_shared<PipelineOptions>());
  ASSERT_TRUE(layer->width() != old_width || layer->height() != old_height);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 1);
  manager->Repaint();
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 2);
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  const auto* list = context->GetNativePlatformRef()->GetDisplayListForRenderer(
      layer->impl_id());
  ASSERT_NE(list, nullptr);
  ExpectTranslation(*list, layer->width() * 0.5f + 10, layer->height());
}

TEST_F(ComposeGraphicsLayerDrawTest,
       NestedLayersKeepTheirOwnPaddingBoundarySizes) {
  auto padding = lepus::Dictionary::Create();
  padding->SetValue("op", lepus::Value(7));
  for (const auto* side : {"start", "top", "end", "bottom"})
    padding->SetValue(side, lepus::Value(8.0));
  padding->SetValue("previous", Layer());
  Install(Layer(lepus::Value(padding)));
  auto* outer = handle_->mount_root()->GetChildAt(0);
  auto* inner = outer->GetChildAt(0)->GetChildAt(0);
  ASSERT_TRUE(outer->fragment_impl()->HasCustomDraw());
  ASSERT_TRUE(inner->fragment_impl()->HasCustomDraw());
  EXPECT_NE(outer->fragment_impl(), inner->fragment_impl());
  Size(outer, 100, 80);
  Size(inner, 60, 40);
  ExpectTranslation(Draw(outer), 60, 80);
  // Each layer hook resolves its own properties after visiting nested content.
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 2);
  EXPECT_EQ(Eval("globalThis.layerDrawOrder.join(',')").StdString(), "1,0");
  EXPECT_FALSE(inner->computed_css_style()->HasTransform());

  // Only the outer size changes. Its draw must not execute the clean inner
  // layer's callback or replace its retained matrix.
  EXPECT_FALSE(inner->fragment_impl()->NeedRedraw());
  Eval("globalThis.layerOffset = 25");
  Size(outer, 200, 80);
  ExpectTranslation(Draw(outer), 125, 80);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 3);
  EXPECT_EQ(Eval("globalThis.layerDrawOrder.join(',')").StdString(), "1,0,0");
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  const auto* inner_list =
      context->GetNativePlatformRef()->GetDisplayListForRenderer(
          inner->impl_id());
  ASSERT_NE(inner_list, nullptr);
  ExpectTranslation(*inner_list, 40, 40);
  EXPECT_FALSE(inner->fragment_impl()->NeedRedraw());

  // State invalidation marks both layers; each then publishes its own result.
  Invalidate(lepus::Value(handle_));
  ExpectTranslation(Draw(outer), 125, 80);
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 5);
  EXPECT_EQ(Eval("globalThis.layerDrawOrder.join(',')").StdString(),
            "1,0,0,1,0");
  inner_list = context->GetNativePlatformRef()->GetDisplayListForRenderer(
      inner->impl_id());
  ASSERT_NE(inner_list, nullptr);
  ExpectTranslation(*inner_list, 55, 40);
  EXPECT_FALSE(inner->fragment_impl()->NeedRedraw());
}

TEST_F(ComposeGraphicsLayerDrawTest, ResultWithoutAlphaKeepsTransform) {
  // Opacity is tested independently of the transform fields.
  auto layer = lepus::Dictionary::Create();
  layer->SetValue("op", lepus::Value(11));
  layer->SetValue("resolve", Eval(R"((function(element, width, height) {
      return {translationX: 15, translationY: 5, rotationZ: 0, scaleX: 1,
          scaleY: 1, pivotFractionX: 0.5, pivotFractionY: 0.5,
          rotationX: 0, rotationY: 0, cameraDistance: 8};
    }))"));
  auto image_alpha = lepus::Dictionary::Create();
  image_alpha->SetValue("op", lepus::Value(2));
  image_alpha->SetValue("propertyId", lepus::Value(kPropertyIDOpacity));
  image_alpha->SetValue("value", lepus::Value(0.4));
  image_alpha->SetValue("previous", lepus::Value(layer));
  Install(lepus::Value(image_alpha), ComposeElementKind::kImage);
  auto* content = handle_->content_element().get();
  Size(content, 100, 80);
  auto list = Draw(content);
  ExpectTranslation(list, 15, 5);
  const auto* property =
      LastSubtreeProperty(list, DisplayListSubtreePropertyOpType::kOpacity);
  ASSERT_NE(property, nullptr);
  EXPECT_FLOAT_EQ(property->data.opacity, 0.4f);
}

TEST_F(ComposeGraphicsLayerDrawTest, OptionalAlphaUpdatesClampsAndResets) {
  Install(Layer());
  auto* layer = handle_->content_element().get();
  Size(layer, 100, 80);
  const auto expect_alpha = [&](float alpha) {
    auto list = Draw(layer);
    const auto* property =
        LastSubtreeProperty(list, DisplayListSubtreePropertyOpType::kOpacity);
    ASSERT_NE(property, nullptr);
    EXPECT_FLOAT_EQ(property->data.opacity, alpha);
  };
  expect_alpha(1.f);
  for (const auto& entry :
       std::vector<std::pair<std::string, float>>{{"0.25", 0.25f},
                                                  {"0", 0.f},
                                                  {"-2", 0.f},
                                                  {"3", 1.f},
                                                  {"undefined", 1.f}}) {
    Eval("globalThis.layerAlpha = " + entry.first);
    Invalidate(lepus::Value(handle_));
    expect_alpha(entry.second);
  }
  Eval("globalThis.layerAlpha = 0.4");
  Invalidate(lepus::Value(handle_));
  expect_alpha(0.4f);
  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(handle_.get(), {}, runtime_.get())
          .success);
  page_->FlushActionsAsRoot();
  expect_alpha(1.f);
}

TEST_F(ComposeGraphicsLayerDrawTest, LayerAlphaPreservesContentOpacity) {
  auto image_alpha = lepus::Dictionary::Create();
  image_alpha->SetValue("op", lepus::Value(2));
  image_alpha->SetValue("propertyId", lepus::Value(kPropertyIDOpacity));
  image_alpha->SetValue("value", lepus::Value(0.4));
  image_alpha->SetValue("previous", Layer());
  Install(lepus::Value(image_alpha), ComposeElementKind::kImage);
  auto* content = handle_->content_element().get();
  Size(content, 100, 80);
  const auto expect_alpha = [&](float alpha) {
    auto list = Draw(content);
    const auto* property =
        LastSubtreeProperty(list, DisplayListSubtreePropertyOpType::kOpacity);
    ASSERT_NE(property, nullptr);
    EXPECT_FLOAT_EQ(property->data.opacity, alpha);
  };
  // An older template has no alpha field; its image alpha remains effective.
  expect_alpha(0.4f);
  Eval("globalThis.layerAlpha = 0.5");
  Invalidate(lepus::Value(handle_));
  expect_alpha(0.2f);
  // Image(alpha) remains after removing only the caller's graphicsLayer.
  image_alpha->SetValue("previous", lepus::Value());
  ASSERT_TRUE(ComposeModifierApplicator::Apply(
                  handle_.get(), lepus::Value(image_alpha), runtime_.get())
                  .success);
  page_->FlushActionsAsRoot();
  expect_alpha(0.4f);
}

TEST_F(ComposeGraphicsLayerDrawTest,
       InvalidAlphaDoesNotPublishPartialTransform) {
  Install(Layer());
  auto* layer = handle_->content_element().get();
  Size(layer, 100, 80);
  for (const auto* invalid : {"NaN", "Infinity", "null", "'0.4'"}) {
    Eval(std::string("globalThis.layerAlpha = ") + invalid);
    Invalidate(lepus::Value(handle_));
    auto list = Draw(layer);
    ExpectTranslation(list, 0, 0);
    const auto* property =
        LastSubtreeProperty(list, DisplayListSubtreePropertyOpType::kOpacity);
    ASSERT_NE(property, nullptr);
    EXPECT_FLOAT_EQ(property->data.opacity, 1.f);
  }
}

TEST_F(ComposeGraphicsLayerDrawTest, NestedAlphaRemainsOnEachLayerBoundary) {
  Install(Layer(Layer()));
  auto* outer = handle_->mount_root()->GetChildAt(0);
  auto* inner = handle_->content_element().get();
  ASSERT_NE(outer, inner);
  Size(outer, 100, 80);
  Size(inner, 60, 40);
  Eval("globalThis.layerAlphas = [0.5, 0.25]");
  auto outer_list = Draw(outer);
  const auto* opacity = LastSubtreeProperty(
      outer_list, DisplayListSubtreePropertyOpType::kOpacity);
  ASSERT_NE(opacity, nullptr);
  EXPECT_FLOAT_EQ(opacity->data.opacity, 0.5f);
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  const auto* inner_list =
      context->GetNativePlatformRef()->GetDisplayListForRenderer(
          inner->impl_id());
  ASSERT_NE(inner_list, nullptr);
  opacity = LastSubtreeProperty(*inner_list,
                                DisplayListSubtreePropertyOpType::kOpacity);
  ASSERT_NE(opacity, nullptr);
  EXPECT_FLOAT_EQ(opacity->data.opacity, 0.25f);
}

TEST_F(ComposeGraphicsLayerDrawTest, InvalidTranslationOnlyResetsThatAxis) {
  Install(Layer());
  auto* layer = handle_->mount_root()->GetChildAt(0);
  Size(layer, 200, 80);
  ExpectTranslation(Draw(layer), 110, 80);
  Eval("globalThis.invalidLayer = true");
  Invalidate(lepus::Value(handle_));
  ExpectTranslation(Draw(layer), 0, 80);
  EXPECT_FALSE(layer->computed_css_style()->HasTransform());
}

TEST_F(ComposeGraphicsLayerDrawTest, OverflowResetsTransformButAppliesOpacity) {
  Install(Layer());
  auto* layer = handle_->mount_root()->GetChildAt(0);
  Size(layer, 200, 80);
  ExpectTranslation(Draw(layer), 110, 80);

  // Both 1e38 and the 100-unit pivot fit in float; their product does not.
  Eval("globalThis.layerScaleX = 1e38; globalThis.layerAlpha = 0.25");
  Invalidate(lepus::Value(handle_));
  const auto list = Draw(layer);
  const auto* transform =
      LastSubtreeProperty(list, DisplayListSubtreePropertyOpType::kTransform);
  const auto* opacity =
      LastSubtreeProperty(list, DisplayListSubtreePropertyOpType::kOpacity);
  ASSERT_NE(transform, nullptr);
  ASSERT_NE(opacity, nullptr);
  for (int i = 0; i < 16; ++i) {
    EXPECT_FLOAT_EQ(transform->data.transform[i], i % 5 == 0 ? 1.f : 0.f);
  }
  EXPECT_FLOAT_EQ(opacity->data.opacity, 0.25f);
}

TEST_F(ComposeGraphicsLayerDrawTest, DeclinedResolverRestoresDefaultTransform) {
  Install(Layer());
  auto* layer = handle_->mount_root()->GetChildAt(0);
  Size(layer, 200, 80);
  ExpectTranslation(Draw(layer), 110, 80);
  Eval("globalThis.declineLayers = true");
  Invalidate(lepus::Value(handle_));
  ExpectTranslation(Draw(layer), 0, 0);
}

TEST_F(ComposeGraphicsLayerDrawTest,
       RemovingLastLayerRestoresDefaultRendererTransform) {
  Install(Layer());
  auto content = handle_->content_element();
  Size(content.get(), 200, 80);
  Eval(
      "globalThis.layerRotation = 30; globalThis.layerScaleX = 2; "
      "globalThis.layerScaleY = 3;");
  auto renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      content->impl_id(), PlatformRendererType::kView);
  renderer->UpdateDisplayList(Draw(content.get()));
  ASSERT_NE(renderer->GetTransform(), nullptr);
  EXPECT_NE(renderer->GetTransform()->data.transform[0], 1.f);
  EXPECT_NE(renderer->GetTransform()->data.transform[1], 0.f);
  EXPECT_NE(renderer->GetTransform()->data.transform[12], 0.f);

  ASSERT_TRUE(
      ComposeModifierApplicator::Apply(handle_.get(), {}, runtime_.get())
          .success);
  EXPECT_EQ(handle_->mount_root(), content);
  // The retained content still has the old Fragment binding before Flush.
  // Removing it must stop that runtime closure immediately.
  content->fragment_impl()->InvalidateForRedraw();
  Draw(content.get());
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 1);
  page_->FlushActionsAsRoot();
  EXPECT_FALSE(content->HasCustomDrawHandler());
  EXPECT_FALSE(content->fragment_impl()->HasCustomDraw());

  // Verify the renderer itself loses translation, scale and rotation, including
  // on later redraws. No runtime closure is needed to record the defaults.
  for (int draw = 0; draw < 2; ++draw) {
    content->fragment_impl()->InvalidateForRedraw();
    renderer->UpdateDisplayList(Draw(content.get()));
    ASSERT_NE(renderer->GetTransform(), nullptr);
    for (size_t i = 0; i < 16; ++i) {
      EXPECT_FLOAT_EQ(renderer->GetTransform()->data.transform[i],
                      i % 5 == 0 ? 1.f : 0.f);
    }
    EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 1);
  }
}

TEST_F(ComposeGraphicsLayerDrawTest, CloneDoesNotShareRuntimeBinding) {
  Install(Layer());
  auto* source = handle_->mount_root()->GetChildAt(0);
  Size(source, 200, 80);
  ExpectTranslation(Draw(source), 110, 80);
  auto clone = source->CloneElement(false);
  EXPECT_FALSE(clone->HasCustomDrawHandler());
  clone->AttachToElementManager(manager.get(), nullptr, false);
  EXPECT_FALSE(clone->fragment_impl()->HasCustomDraw());
  page_->InsertNode(clone);
  page_->FlushActionsAsRoot();
  Draw(clone.get());
  EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 1);
  EXPECT_TRUE(source->fragment_impl()->HasCustomDraw());
}

TEST_F(ComposeGraphicsLayerDrawTest,
       ConvertsPhysicalPixelsOnceInDisplayListMatrix) {
  manager->lynx_env_config_.UpdateDevicePixelRatio(2.f);
  Install(Layer());
  auto* layer = handle_->mount_root()->GetChildAt(0);
  Size(layer, 200, 80);
  // Scope width=400px, x=210px; the display list uses layout units: x=105.
  ExpectTranslation(Draw(layer), 105, 80);
}

TEST_F(ComposeGraphicsLayerDrawTest, PivotAndCameraProjectTheLayerPlane) {
  // A left-edge hinge, at half height. At density 2 the camera depth of 72
  // physical pixels is 36 layout units. The pivot stays fixed on a resize.
  manager->lynx_env_config_.UpdateDevicePixelRatio(2.f);
  auto layer = lepus::Dictionary::Create();
  layer->SetValue("op", lepus::Value(11));
  layer->SetValue("resolve", Eval(R"((function() {
    return {translationX: 10, translationY: 0, rotationZ: 0, scaleX: 1,
            scaleY: 1, pivotFractionX: 0, pivotFractionY: 0.5,
            rotationX: 0, rotationY: 60, cameraDistance: globalThis.camera};
  }))"));
  Eval("globalThis.camera = 1");
  Install(lepus::Value(layer));
  auto* content = handle_->content_element().get();
  const auto check = [&](float height, float distance) {
    Size(content, 80, height);
    const auto list = Draw(content);
    const auto* property =
        LastSubtreeProperty(list, DisplayListSubtreePropertyOpType::kTransform);
    ASSERT_NE(property, nullptr);
    const auto* m = property->data.transform;
    auto check_point = [&](float x, float y) {
      const float w = m[3] * x + m[7] * y + m[15];
      const float weight = 1.f + x * 0.8660254f / (36.f * distance);
      EXPECT_NEAR((m[0] * x + m[4] * y + m[12]) / w, 5.f + 0.5f * x / weight,
                  0.0001f);
      EXPECT_NEAR((m[1] * x + m[5] * y + m[13]) / w,
                  height / 2.f + (y - height / 2.f) / weight, 0.0001f);
    };
    check_point(0, height / 2.f);
    check_point(40, 10);
    EXPECT_FLOAT_EQ(m[2], 0.f);
    EXPECT_FLOAT_EQ(m[7], 0.f);
  };
  check(100, 1);
  Eval("globalThis.camera = 2");
  check(120, 2);
}

TEST_F(ComposeGraphicsLayerDrawTest,
       BadProjectionFieldKeepsOtherLayerProperties) {
  auto layer = lepus::Dictionary::Create();
  layer->SetValue("op", lepus::Value(11));
  layer->SetValue("resolve", Eval(R"((function() {
    return {translationX: 7, translationY: 0, scaleX: 1, scaleY: 1,
            rotationZ: 0, rotationX: "bad", rotationY: 60, pivotFractionY: 0,
            cameraDistance: globalThis.distance, alpha: 0.4};
  }))"));
  Install(lepus::Value(layer));
  auto* content = handle_->content_element().get();
  Size(content, 100, 80);
  for (const char* distance :
       {"undefined", "null", "0", "-1", "NaN", "Infinity", "1e100"}) {
    Eval(std::string("globalThis.distance = ") + distance);
    Invalidate(lepus::Value(handle_));
    const auto list = Draw(content);
    const auto* transform =
        LastSubtreeProperty(list, DisplayListSubtreePropertyOpType::kTransform);
    const auto* opacity =
        LastSubtreeProperty(list, DisplayListSubtreePropertyOpType::kOpacity);
    ASSERT_NE(transform, nullptr);
    ASSERT_NE(opacity, nullptr);
    const auto* m = transform->data.transform;
    // Missing pivot X defaults to half width. The hinge (50, 0) still moves by
    // 7, and the right edge tilts at 60 degrees with the default camera.
    const float w = 50.f * m[3] + m[15];
    EXPECT_NEAR((50.f * m[0] + m[12]) / w, 57.f, 0.0001f);
    EXPECT_NEAR(m[3], 0.8660254f / (8.f * 72.f), 0.0000001f);
    EXPECT_FLOAT_EQ(m[7], 0.f);
    EXPECT_FLOAT_EQ(m[13], 0.f);
    EXPECT_FLOAT_EQ(opacity->data.opacity, 0.4f);
  }
}

TEST_F(ComposeGraphicsLayerDrawTest, MixedRotationsProjectBothBasisVectors) {
  auto layer = lepus::Dictionary::Create();
  layer->SetValue("op", lepus::Value(11));
  layer->SetValue("resolve", Eval(R"((function() {
    return {translationX: 0, translationY: 0, scaleX: 2, scaleY: 3,
            rotationZ: 90, rotationY: 60, rotationX: 30, cameraDistance: 1,
            pivotFractionX: 0, pivotFractionY: 0};
  }))"));
  Install(lepus::Value(layer));
  auto* content = handle_->content_element().get();
  Size(content, 100, 80);
  const auto list = Draw(content);
  const auto* property =
      LastSubtreeProperty(list, DisplayListSubtreePropertyOpType::kTransform);
  ASSERT_NE(property, nullptr);
  const auto* m = property->data.transform;
  // (10, 0) rotates to (0, 10*sqrt(3), 10); (0, 10) rotates to
  // (-15, -7.5*sqrt(3), 22.5). Compare the rendered points after projection.
  const float wx = 10.f * m[3] + m[15];
  const float wy = 10.f * m[7] + m[15];
  EXPECT_NEAR(10.f * m[0] / wx, 0.f, 0.0001f);
  EXPECT_NEAR(10.f * m[1] / wx, 17.320508f / (1.f - 10.f / 72.f), 0.0001f);
  EXPECT_NEAR(10.f * m[4] / wy, -15.f / (1.f - 22.5f / 72.f), 0.0001f);
  EXPECT_NEAR(10.f * m[5] / wy, -12.990381f / (1.f - 22.5f / 72.f), 0.0001f);
}

TEST_F(ComposeGraphicsLayerDrawTest, RotationAndScaleUseTheLayerCenter) {
  Install(Layer());
  auto* layer = handle_->mount_root()->GetChildAt(0);
  Size(layer, 200, 80);
  Eval(
      "globalThis.layerXFactor = 0; globalThis.layerYFactor = 0;"
      "globalThis.layerRotation = 90; globalThis.layerScaleX = 2; "
      "globalThis.layerScaleY = 3;");
  auto list = Draw(layer);
  const auto* transform =
      LastSubtreeProperty(list, DisplayListSubtreePropertyOpType::kTransform);
  ASSERT_NE(transform, nullptr);
  const auto* matrix = transform->data.transform;
  EXPECT_NEAR(matrix[0], 0, 0.0001f);
  EXPECT_NEAR(matrix[1], 2, 0.0001f);
  EXPECT_NEAR(matrix[4], -3, 0.0001f);
  EXPECT_NEAR(matrix[5], 0, 0.0001f);
  EXPECT_NEAR(matrix[12], 230, 0.0001f);
  EXPECT_NEAR(matrix[13], -160, 0.0001f);
}

TEST_F(ComposeGraphicsLayerDrawTest,
       LayoutThenRepaintUsesActualPaddingBoundarySizes) {
  for (bool padding_before : {false, true}) {
    handle_ = nullptr;
    page_ = nullptr;
    auto size = lepus::Dictionary::Create();
    size->SetValue("op", lepus::Value(8));
    size->SetValue("specifiedAxes", lepus::Value(3));
    size->SetValue("width", lepus::Value(100.0));
    size->SetValue("height", lepus::Value(60.0));
    auto padding = lepus::Dictionary::Create();
    padding->SetValue("op", lepus::Value(7));
    for (const auto* side : {"start", "top", "end", "bottom"})
      padding->SetValue(side, lepus::Value(8.0));
    padding->SetValue("previous", padding_before ? lepus::Value(size)
                                                 : Layer(lepus::Value(size)));
    Install(padding_before ? Layer(lepus::Value(padding))
                           : lepus::Value(padding));
    page_->Layout(std::make_shared<PipelineOptions>());
    EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 0);
    Element* layer = handle_->mount_root().get();
    while (!layer->fragment_impl()->HasCustomDraw())
      layer = layer->GetChildAt(0);
    EXPECT_FLOAT_EQ(layer->width(), padding_before ? 84 : 100);
    EXPECT_FLOAT_EQ(layer->height(), padding_before ? 44 : 60);
    manager->Repaint();
    EXPECT_EQ(Eval("globalThis.layerCalls").Number(), 1);
    auto* context = static_cast<NativeMockPaintingContext*>(
        manager->painting_context()->impl());
    const auto* list =
        context->GetNativePlatformRef()->GetDisplayListForRenderer(
            layer->impl_id());
    ASSERT_NE(list, nullptr);
    ExpectTranslation(*list, padding_before ? 52 : 60,
                      padding_before ? 44 : 60);
    Eval("globalThis.layerCalls = 0");
  }
}

TEST_F(FragmentDrawTest, DrawViewRecordsFinalOffsetWithRenderOffset) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());
  fragment.has_platform_renderer_ = true;

  starlight::LayoutResultForRendering layout;
  layout.offset_ = starlight::FloatPoint(5.f, 6.f);
  layout.size_ = FloatSize(30.f, 40.f);
  fragment.UpdateLayout(layout);
  fragment.UpdateLayout(5.f, 6.f);
  fragment.render_offset_[0] = 10.f;
  fragment.render_offset_[1] = 20.f;

  DisplayListBuilder builder;
  fragment.Draw(builder);

  DisplayList display_list = builder.Build();
  DisplayListReader reader(display_list);
  ASSERT_TRUE(reader.HasNext());
  const auto& view_item = reader.Next();
  EXPECT_EQ(view_item.type, DisplayListOpType::kDrawView);
  EXPECT_EQ(view_item.payload.draw_view.view_id, fragment.id());
  EXPECT_FLOAT_EQ(view_item.payload.draw_view.offset_x, 15.f);
  EXPECT_FLOAT_EQ(view_item.payload.draw_view.offset_y, 26.f);
  EXPECT_FALSE(reader.HasNext());
}

TEST_F(FragmentDrawTest, DrawSubmitsPlatformLayersInOneBatch) {
  auto page = manager->CreateFiberPage("0", 0);
  auto child = manager->CreateFiberView();
  child->MarkAsDirectChildOfCompatibleComponent(true);
  page->InsertNode(child);
  page->FlushActionsAsRoot();

  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options);

  auto* page_fragment = page->fragment_impl();
  auto* child_fragment = child->fragment_impl();
  ASSERT_NE(page_fragment, nullptr);
  ASSERT_NE(child_fragment, nullptr);
  ASSERT_TRUE(page_fragment->has_platform_renderer_);

  auto* native_context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  native_context->GetNativePlatformRef()->CreatePlatformRenderer(
      child_fragment->id(), PlatformRendererType::kView, nullptr);
  child_fragment->has_platform_renderer_ = true;
  page_fragment->UpdateLayout(0, 0);
  ASSERT_EQ(page_fragment->PlatformLayerCount(), 2u);
  native_context->display_list_batch_sizes.clear();
  native_context->display_list_batch_capacities.clear();
  native_context->display_list_batch_ids.clear();
  native_context->operations.clear();
  manager->MarkNeedReconstructEventTargetTreeForExposure();

  manager->Repaint();

  ASSERT_THAT(native_context->display_list_batch_sizes,
              ::testing::ElementsAre(2u));
  EXPECT_THAT(native_context->display_list_batch_capacities,
              ::testing::ElementsAre(2u));
  ASSERT_EQ(native_context->display_list_batch_ids.size(), 1u);
  EXPECT_THAT(
      native_context->display_list_batch_ids[0],
      ::testing::ElementsAre(child_fragment->id(), page_fragment->id()));
  EXPECT_THAT(
      native_context->operations,
      ::testing::ElementsAre("update_display_list", "update_display_list",
                             "reconstruct_event_target_tree"));
}

TEST_F(FragmentDrawTest, NoPatchRepaintRequiresInvalidation) {
  auto page = manager->CreateFiberPage("0", 0);
  auto child = manager->CreateFiberNode("native-child");
  page->InsertNode(child);
  page->FlushActionsAsRoot();
  auto finish_patch = [this]() {
    manager->need_layout_ = false;
    auto options = std::make_shared<PipelineOptions>();
    manager->OnPatchFinish(options);
  };
  page->Layout(std::make_shared<PipelineOptions>());
  manager->Repaint();

  auto* native_context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  native_context->display_list_batch_sizes.clear();
  native_context->display_list_batch_ids.clear();
  native_context->operations.clear();

  finish_patch();

  EXPECT_TRUE(native_context->display_list_batch_sizes.empty());
  EXPECT_THAT(native_context->operations,
              ::testing::Not(::testing::Contains("update_display_list")));

  auto* child_fragment = child->fragment_impl();
  ASSERT_TRUE(child_fragment->has_platform_renderer_);
  child_fragment->InvalidateForRedraw();
  finish_patch();

  ASSERT_THAT(native_context->display_list_batch_sizes,
              ::testing::ElementsAre(1u));
  ASSERT_EQ(native_context->display_list_batch_ids.size(), 1u);
  EXPECT_THAT(native_context->display_list_batch_ids[0],
              ::testing::ElementsAre(child_fragment->id()));
}

TEST_F(FragmentDrawTest, NoPatchRepaintSyncsEventBundle) {
  auto page = manager->CreateFiberPage("0", 0);
  auto child = manager->CreateFiberNode("native-child");
  page->InsertNode(child);
  page->FlushActionsAsRoot();
  auto finish_patch = [this]() {
    manager->need_layout_ = false;
    auto options = std::make_shared<PipelineOptions>();
    manager->OnPatchFinish(options);
  };
  page->Layout(std::make_shared<PipelineOptions>());
  manager->Repaint();

  auto* child_fragment = child->fragment_impl();
  child_fragment->SetEventProp(PlatformEventPropName::kIDSelector,
                               lepus::Value("target"));
  finish_patch();

  auto* native_context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  const auto* bundle =
      native_context->GetNativePlatformRef()->GetPlatformEventBundle(
          child_fragment->id());
  ASSERT_NE(bundle, nullptr);
  auto it = bundle->EventProps().find(PlatformEventPropName::kIDSelector);
  ASSERT_NE(it, bundle->EventProps().end());
  EXPECT_EQ(it->second.StdString(), "target");
}

TEST_F(FragmentDrawTest, FlattenedTouchTargetsUpdateWithoutContentRedraw) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  page->SetStyle(kPropertyIDWidth, lepus::Value("200px"));
  page->SetStyle(kPropertyIDHeight, lepus::Value("200px"));
  auto element = manager->CreateFiberView();
  element->SetStyle(kPropertyIDPosition, lepus::Value("absolute"));
  element->SetStyle(kPropertyIDLeft, lepus::Value("50px"));
  element->SetStyle(kPropertyIDTop, lepus::Value("50px"));
  element->SetStyle(kPropertyIDWidth, lepus::Value("10px"));
  element->SetStyle(kPropertyIDHeight, lepus::Value("10px"));
  element->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  page->InsertNode(element);
  page->FlushActionsAsRoot();
  page->Layout(std::make_shared<PipelineOptions>());
  manager->Repaint();

  auto* fragment = element->fragment_impl();
  auto* painting = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  auto* platform = painting->GetNativePlatformRef();
  auto hit = [&](float x, float y) {
    auto root = platform->ReconstructEventTargetTreeRecursively();
    if (!root) return -1;
    float point[2] = {x, y};
    auto target = root->HitTest(
        point, PlatformEventTarget::HitTestMode::kRegisteredTargets);
    return target ? target->Sign() : -1;
  };
  auto finish_patch = [&]() {
    manager->need_layout_ = false;
    bool completed = false;
    auto options = std::make_shared<PipelineOptions>();
    manager->OnPatchFinishForFiber(
        options,
        [&completed](bool has_patch) {
          completed = true;
          EXPECT_FALSE(has_patch);
        },
        page.get());
    EXPECT_TRUE(completed);
    EXPECT_FALSE(manager->need_repaint_.load());
    EXPECT_FALSE(page->fragment_impl()->NeedRedraw());
    EXPECT_TRUE(painting->display_list_batch_sizes.empty());
    EXPECT_THAT(painting->operations,
                ::testing::Not(::testing::Contains("update_display_list")));
  };
  ASSERT_FALSE(fragment->has_platform_renderer_);
  ASSERT_FALSE(page->fragment_impl()->NeedRedraw());
  EXPECT_EQ(hit(55.f, 55.f), element->impl_id());
  EXPECT_NE(hit(20.f, 55.f), element->impl_id());
  painting->display_list_batch_sizes.clear();
  painting->operations.clear();

  // Expand the scalar target without invalidating drawing content.
  fragment->SetEventProp(PlatformEventPropName::kMinimumTouchTargetSize,
                         lepus::Value(80.f));
  ASSERT_TRUE(manager->need_repaint_.load());
  ASSERT_FALSE(page->fragment_impl()->NeedRedraw());
  finish_patch();
  EXPECT_FALSE(fragment->event_bundle_dirty_);
  EXPECT_EQ(hit(20.f, 55.f), element->impl_id());
  EXPECT_EQ(hit(55.f, 20.f), element->impl_id());

  // Zero removes the expansion while retaining the registered content target.
  fragment->SetEventProp(PlatformEventPropName::kMinimumTouchTargetSize,
                         lepus::Value(0.f));
  finish_patch();
  EXPECT_NE(hit(20.f, 55.f), element->impl_id());
  EXPECT_EQ(hit(55.f, 55.f), element->impl_id());

  fragment->SetEventProp(PlatformEventPropName::kMinimumTouchTargetSize,
                         lepus::Value());
  finish_patch();
  EXPECT_FALSE(fragment->event_bundle_dirty_);
  EXPECT_NE(hit(20.f, 55.f), element->impl_id());
  EXPECT_NE(hit(55.f, 55.f), element->impl_id());
}

class FragmentPositionTest : public FragmentDrawTest {
 protected:
  void SetUp() override {
    FragmentDrawTest::SetUp();
    manager->GetConfig()->SetQuirksModeByVersion(base::Version(4, 3));
    SetWebPositioning(true);
    page = manager->CreateFiberPage("0", 0);
  }

  void SetWebPositioning(bool enabled) {
    auto config = manager->GetConfig();
    config->SetEnableWebPositioning(enabled);
    CompileOptions options;
    config->ApplyCSSOptions(options);
    config->SetCSSParserConfigs(
        CSSParserConfigs::GetCSSParserConfigsByComplierOptions(options));
    manager->SetConfig(config);
  }

  void Flush(bool layout = true) {
    page->FlushActionsAsRoot();
    manager->UpdateDirtyStackingContexts();
    if (layout) {
      page->Layout(std::make_shared<PipelineOptions>());
    }
  }

  fml::RefPtr<Element> Box(Element* parent, const char* position) {
    auto box = manager->CreateFiberView();
    box->SetStyle(kPropertyIDPosition, lepus::Value(position));
    box->SetStyle(kPropertyIDWidth, lepus::Value("100px"));
    box->SetStyle(kPropertyIDHeight, lepus::Value("80px"));
    parent->InsertNode(box);
    return box;
  }

  int32_t Hit(float x, float y) {
    auto* painting = static_cast<NativeMockPaintingContext*>(
        manager->painting_context()->impl());
    auto root = painting->GetNativePlatformRef()
                    ->ReconstructEventTargetTreeRecursively();
    float point[2] = {x, y};
    auto target =
        root ? root->HitTest(
                   point, PlatformEventTarget::HitTestMode::kRegisteredTargets)
             : nullptr;
    return target ? target->Sign() : -1;
  }

  fml::RefPtr<PageElement> page;
};

TEST_F(FragmentDrawTest, ImplicitRelativeKeepsParentLocalLayoutAndPaintOrder) {
  auto page = manager->CreateFiberPage("0", 0);
  auto parent = manager->CreateFiberView();
  parent->SetRawInlineStyles(
      "margin-left:17px;margin-top:23px;width:120px;"
      "height:80px;left:3px;top:2px;");
  auto first = manager->CreateFiberView();
  first->SetRawInlineStyles("left:2px;top:1px;width:10px;height:10px;");
  auto last = manager->CreateFiberView();
  page->InsertNode(parent);
  parent->InsertNode(first);
  parent->InsertNode(last);
  page->FlushActionsAsRoot();
  auto* box = parent->fragment_impl();
  ASSERT_NE(box, nullptr);
  auto check_order = [&]() {
    EXPECT_THAT(box->children_, ::testing::ElementsAre(first->fragment_impl(),
                                                       last->fragment_impl()));
    EXPECT_EQ(first->fragment_impl()->fragment_from_element_parent(), nullptr);
    EXPECT_FALSE(box->NeedSortZChild());
    EXPECT_FALSE(box->NeedRefreshDrawingOffsets());
    EXPECT_FALSE(box->NeedRestacking());
  };
  check_order();
  page->Layout(std::make_shared<PipelineOptions>());
  EXPECT_EQ(first->computed_css_style()->GetPosition(),
            starlight::PositionType::kRelative);
  EXPECT_FLOAT_EQ(first->fragment_impl()->drawing_offset_[0], 2.f);
  EXPECT_FLOAT_EQ(first->fragment_impl()->drawing_offset_[1], 1.f);

  first->SetStyle(kPropertyIDBackgroundColor, lepus::Value("green"));
  page->FlushActionsAsRoot();
  EXPECT_FALSE(first->fragment_impl()->NeedRestacking());
  check_order();
}

TEST_F(FragmentPositionTest, LegacyFixedPaintsAtPageAcrossStackingContexts) {
  manager->GetConfig()->SetEnableFixedNew(true);
  SetWebPositioning(false);
  page = manager->CreateFiberPage("1", 1);
  auto wrapper = Box(page.get(), "static");
  wrapper->SetStyle(kPropertyIDOpacity, lepus::Value(0.5));
  auto fixed = Box(wrapper.get(), "fixed");
  auto ordinary = Box(page.get(), "relative");
  auto positive = Box(page.get(), "absolute");
  positive->SetStyle(kPropertyIDZIndex, lepus::Value(1));
  Flush();
  auto* root = page->fragment_impl();
  auto* layer = fixed->fragment_impl();
  // Lynx keeps zero-level fixed boxes above the other zero-level boxes.
  EXPECT_EQ(layer->fragment_parent(), root);
  EXPECT_THAT(root->children_,
              ::testing::ElementsAre(wrapper->fragment_impl(),
                                     ordinary->fragment_impl(), layer,
                                     positive->fragment_impl()));

  wrapper->SetStyle(kPropertyIDTransform, lepus::Value("translateX(8px)"));
  fixed->SetStyle(kPropertyIDZIndex, lepus::Value(-1));
  Flush();
  EXPECT_EQ(layer->fragment_parent(), root);
  EXPECT_EQ(root->children_.front(), layer);
  wrapper->SetStyle(kPropertyIDOpacity, lepus::Value());
  fixed->SetStyle(kPropertyIDZIndex, lepus::Value(2));
  Flush(false);
  EXPECT_EQ(layer->fragment_parent(), root);
  EXPECT_EQ(root->children_.back(), layer);
}

TEST_F(FragmentPositionTest, LegacyOverflowVisibilityIsIndependentPerAxis) {
  SetWebPositioning(false);
  auto wrapper = Box(page.get(), "relative");
  wrapper->SetRawInlineStyles(
      "width:80px;height:40px;overflow-x:hidden;overflow-y:visible;");
  Flush();
  const auto* style = wrapper->computed_css_style();
  EXPECT_FALSE(style->IsOverflowX());
  EXPECT_TRUE(style->IsOverflowY());
  EXPECT_FALSE(style->IsOverflowHidden());
}

TEST_F(FragmentPositionTest, LargeGroupsKeepTreeOrderAtEqualLevels) {
  page->SetStyle(kPropertyIDDisplay, lepus::Value("flex"));
  // Exercise both the small runs and the merge of two uneven halves.
  constexpr size_t kSize = 49;
  std::array<fml::RefPtr<Element>, kSize> items;
  for (size_t i = 0; i < kSize; ++i) {
    items[i] = Box(page.get(), "relative");
    const int level = static_cast<int>(i % 3) - 1;
    items[i]->SetStyle(
        kSupportsWebPositioning ? kPropertyIDOrder : kPropertyIDZIndex,
        lepus::Value(level));
  }
  Flush();
  const auto& children = page->fragment_impl()->children_;
  ASSERT_EQ(children.size(), kSize);
  size_t index = 0;
  for (size_t group = 0; group < 3; ++group) {
    for (size_t i = group; i < kSize; i += 3) {
      EXPECT_EQ(children[index++], items[i]->fragment_impl());
    }
  }
}

TEST_F(FragmentPositionTest, LegacyContentsRestoresInFlowPaintOrder) {
  SetWebPositioning(false);
  auto before = Box(page.get(), "relative");
  auto wrapper = Box(page.get(), "relative");
  auto child = Box(wrapper.get(), "relative");
  auto after = Box(page.get(), "relative");
  Flush();
  auto* paint_parent = page->fragment_impl();
  auto check_order = [&]() {
    auto& list = paint_parent->children_;
    auto index = [&](Element* node) {
      return std::find(list.begin(), list.end(), node->fragment_impl());
    };
    ASSERT_EQ(child->fragment_impl()->fragment_parent(), paint_parent);
    ASSERT_NE(index(after.get()), list.end());
    EXPECT_LT(index(before.get()), index(child.get()));
    EXPECT_LT(index(child.get()), index(after.get()));
  };

  wrapper->SetStyle(kPropertyIDDisplay, lepus::Value("contents"));
  Flush();
  check_order();
  child->SetStyle(kPropertyIDZIndex, lepus::Value(1));
  Flush(false);
  EXPECT_EQ(paint_parent->children_.back(), child->fragment_impl());
  child->SetStyle(kPropertyIDZIndex, lepus::Value(0));
  Flush(false);
  check_order();
}

TEST_F(FragmentPositionTest, TemplateOptInRequiresRuntimeSupport) {
  ASSERT_TRUE(manager->GetConfig()->GetEnableWebPositioning());
  EXPECT_EQ(manager->GetLayoutConfigs().UsesWebPositioning(),
            kSupportsWebPositioning);
  auto child = manager->CreateFiberView();
  child->SetRawInlineStyles("left:7px;top:9px;width:10px;height:10px;");
  page->InsertNode(child);
  Flush();
  EXPECT_EQ(child->computed_css_style()->GetPosition(),
            kSupportsWebPositioning ? starlight::PositionType::kStatic
                                    : starlight::PositionType::kRelative);
  EXPECT_FLOAT_EQ(child->fragment_impl()->drawing_offset_[0],
                  kSupportsWebPositioning ? 0.f : 7.f);
  EXPECT_FLOAT_EQ(child->fragment_impl()->drawing_offset_[1],
                  kSupportsWebPositioning ? 0.f : 9.f);
}

#if LYNX_ENABLE_WEB_POSITIONING
TEST_F(FragmentPositionTest, ReparentIntoEmptyEarlierContextKeepsFixedSubtree) {
  page->SetRawInlineStyles(
      "width:320px;height:300px;display:flex;flex-direction:column;");
  auto destination = Box(page.get(), "static");
  destination->SetStyle(kPropertyIDTransform, lepus::Value("translateX(0px)"));
  auto source = Box(page.get(), "relative");
  auto fixed = Box(source.get(), "fixed");
  fixed->SetRawInlineStyles(
      "position:fixed;left:10%;top:5px;width:50%;height:20px;");
  auto foreground = Box(fixed.get(), "absolute");
  foreground->SetStyle(kPropertyIDZIndex, lepus::Value(1));
  Flush();
  auto* layer = fixed->fragment_impl();
  ASSERT_EQ(layer->fragment_parent(), page->fragment_impl());
  EXPECT_FLOAT_EQ(layer->drawing_offset_[0], 32);

  // The destination flushes before the queued removal at the old parent.
  // Its first insertion must remount the box even with a live render parent.
  source->RemoveNode(fixed, false);
  destination->InsertNode(fixed);
  Flush();
  EXPECT_EQ(fixed->render_parent(), destination.get());
  EXPECT_EQ(layer->fragment_parent(), destination->fragment_impl());
  EXPECT_EQ(fixed->slnode()->ContainingBlockEstablisher(),
            destination->slnode());
  EXPECT_FLOAT_EQ(layer->drawing_offset_[0], 10);
  EXPECT_FLOAT_EQ(fixed->slnode()->GetBorderBoundWidth(), 50);
  EXPECT_EQ(foreground->fragment_impl()->fragment_parent(), layer);

  // A simultaneous position change must also rebind the containing block.
  destination->RemoveNode(fixed, false);
  fixed->SetStyle(kPropertyIDPosition, lepus::Value("absolute"));
  source->InsertNode(fixed);
  Flush();
  EXPECT_EQ(fixed->render_parent(), source.get());
  EXPECT_EQ(layer->fragment_parent(), page->fragment_impl());
  EXPECT_EQ(fixed->slnode()->ContainingBlockEstablisher(), source->slnode());
  EXPECT_FLOAT_EQ(layer->drawing_offset_[1], 85);
  // Absolute with auto z-index releases the positive level to the page.
  EXPECT_EQ(foreground->fragment_impl()->fragment_parent(),
            page->fragment_impl());
}

TEST_F(FragmentPositionTest, SameSizeMoveRebuildsCrossingContainingBlocks) {
  page->SetRawInlineStyles("width:320px;height:300px;");
  auto destination = Box(page.get(), "relative");
  auto moved = Box(page.get(), "absolute");
  auto inner = Box(moved.get(), "absolute");
  auto wrapper = Box(inner.get(), "static");
  auto child = Box(wrapper.get(), "absolute");
  auto pinned = Box(inner.get(), "fixed");
  for (auto* node : {moved.get(), inner.get(), child.get(), pinned.get()}) {
    node->SetStyle(kPropertyIDLeft, lepus::Value("2px"));
    node->SetStyle(kPropertyIDTop, lepus::Value("1px"));
  }
  auto check = [&] {
    Flush();
    EXPECT_EQ(inner->slnode()->ContainingBlockEstablisher(), moved->slnode());
    EXPECT_EQ(wrapper->slnode()->ContainingBlockEstablisher(), inner->slnode());
    EXPECT_EQ(child->slnode()->ContainingBlockEstablisher(), inner->slnode());
    EXPECT_EQ(pinned->slnode()->ContainingBlockEstablisher(), page->slnode());
    EXPECT_FLOAT_EQ(child->fragment_impl()->drawing_offset_[0], 6);
  };
  check();
  // The fixed link exits the whole subtree and the absolute link crosses
  // the wrapper. Rebuild both even though every local frame stays the same.
  page->RemoveNode(moved, false);
  destination->InsertNode(moved);
  check();
  destination->RemoveNode(moved, false);
  page->InsertNode(moved);
  check();
}

TEST_F(FragmentPositionTest, ParentDisplayChangeResortsProjectedDescendants) {
  auto parent = Box(page.get(), "static");
  parent->SetStyle(kPropertyIDDisplay, lepus::Value("linear"));
  auto item = Box(parent.get(), "static");
  item->SetStyle(kPropertyIDOrder, lepus::Value(1));
  auto projected = Box(item.get(), "absolute");
  auto fixed = Box(parent.get(), "fixed");
  auto* root = page->fragment_impl();
  Flush();
  EXPECT_EQ(root->children_.back(), fixed->fragment_impl());
  parent->SetStyle(kPropertyIDDisplay, lepus::Value("flex"));
  Flush();
  EXPECT_EQ(root->children_.back(), projected->fragment_impl());
  parent->SetStyle(kPropertyIDDisplay, lepus::Value("linear"));
  Flush();
  EXPECT_EQ(root->children_.back(), fixed->fragment_impl());
}

TEST_F(FragmentPositionTest, FixedSeparatesPaintContextFromContainingBlock) {
  page->SetRawInlineStyles("width:300px;height:200px;");
  auto outer = Box(page.get(), "static");
  outer->SetStyle(kPropertyIDMarginLeft, lepus::Value("17px"));
  outer->SetStyle(kPropertyIDMarginTop, lepus::Value("19px"));
  auto middle = Box(outer.get(), "relative");
  middle->SetStyle(kPropertyIDMarginLeft, lepus::Value("3px"));
  auto fixed = Box(middle.get(), "fixed");
  fixed->SetRawInlineStyles(
      "position:fixed;left:5px;top:7px;"
      "width:50%;height:50%;z-index:90;");
  auto sibling = Box(page.get(), "absolute");
  sibling->SetStyle(kPropertyIDZIndex, lepus::Value(1));
  auto check = [&](Element* context, Element* containing_block, float x,
                   float y, float width, float height) {
    Flush();
    auto* fragment = fixed->fragment_impl();
    EXPECT_TRUE(fragment->was_position_fixed());
    EXPECT_EQ(fragment->fragment_parent(), context->fragment_impl());
    EXPECT_EQ(fixed->slnode()->ContainingBlockEstablisher(),
              containing_block->slnode());
    EXPECT_FLOAT_EQ(fragment->drawing_offset_[0], x);
    EXPECT_FLOAT_EQ(fragment->drawing_offset_[1], y);
    EXPECT_FLOAT_EQ(fixed->slnode()->GetLayoutResult().size_.width_, width);
    EXPECT_FLOAT_EQ(fixed->slnode()->GetLayoutResult().size_.height_, height);
    EXPECT_EQ(page->fragment_impl()->children_.back(),
              context == page.get() ? fragment : sibling->fragment_impl());
  };

  check(page.get(), page.get(), 5.f, 7.f, 150.f, 100.f);
  outer->SetStyle(kPropertyIDOpacity, lepus::Value(0.5));
  check(outer.get(), page.get(), -12.f, -12.f, 150.f, 100.f);
  outer->SetStyle(kPropertyIDTransform, lepus::Value("translateX(0px)"));
  check(outer.get(), outer.get(), 5.f, 7.f, 50.f, 40.f);
  middle->SetStyle(kPropertyIDZIndex, lepus::Value(0));
  check(middle.get(), outer.get(), 2.f, 7.f, 50.f, 40.f);
  outer->SetStyle(kPropertyIDTransform, lepus::Value("none"));
  check(middle.get(), page.get(), -15.f, -12.f, 150.f, 100.f);
  middle->SetStyle(kPropertyIDZIndex, lepus::Value());
  outer->SetStyle(kPropertyIDOpacity, lepus::Value());
  check(page.get(), page.get(), 5.f, 7.f, 150.f, 100.f);

  outer->SetStyle(kPropertyIDPerspective, lepus::Value("100px"));
  check(outer.get(), outer.get(), 5.f, 7.f, 50.f, 40.f);
  outer->SetStyle(kPropertyIDPerspective, lepus::Value());
  outer->SetStyle(kPropertyIDFilter, lepus::Value("blur(1px)"));
  check(outer.get(), outer.get(), 5.f, 7.f, 50.f, 40.f);
  outer->SetStyle(kPropertyIDFilter, lepus::Value());
  outer->SetStyle(kPropertyIDMaskImage,
                  lepus::Value("linear-gradient(red, blue)"));
  check(outer.get(), page.get(), -12.f, -12.f, 150.f, 100.f);
  outer->SetStyle(kPropertyIDMaskImage, lepus::Value("none"));
  check(page.get(), page.get(), 5.f, 7.f, 150.f, 100.f);
}

TEST_F(FragmentPositionTest, AutoZIndexReleasesDescendantsButZeroIsolates) {
  auto group = Box(page.get(), "relative");
  auto child = Box(group.get(), "absolute");
  child->SetStyle(kPropertyIDZIndex, lepus::Value(3));
  auto sibling = Box(page.get(), "relative");
  sibling->SetStyle(kPropertyIDZIndex, lepus::Value(1));
  auto check = [&](bool isolated) {
    Flush();
    EXPECT_EQ(group->fragment_impl()->was_stacking_context(), isolated);
    EXPECT_EQ(child->fragment_impl()->fragment_parent(),
              isolated ? group->fragment_impl() : page->fragment_impl());
    EXPECT_EQ(page->fragment_impl()->children_.back(),
              isolated ? sibling->fragment_impl() : child->fragment_impl());
  };
  group->SetStyle(kPropertyIDZIndex, lepus::Value(0));
  check(true);
  group->SetStyle(kPropertyIDZIndex, lepus::Value("auto"));
  check(false);
  group->SetStyle(kPropertyIDZIndex, lepus::Value(-1));
  check(true);
  group->SetStyle(kPropertyIDZIndex, lepus::Value("auto"));
  check(false);
  group->SetRawInlineStyles("position:relative;z-index:0;z-index:auto;");
  check(false);
}

TEST_F(FragmentPositionTest,
       RedisplayedFixedUsesNearestVisibleContainingBlock) {
  page->SetRawInlineStyles("width:300px;height:200px;");
  auto outer = Box(page.get(), "static");
  outer->SetStyle(kPropertyIDTransform, lepus::Value("translateX(0px)"));
  auto inner = Box(outer.get(), "static");
  inner->SetStyle(kPropertyIDWidth, lepus::Value("60px"));
  inner->SetStyle(kPropertyIDTransform, lepus::Value("scale(1)"));
  auto child = Box(inner.get(), "fixed");
  child->SetRawInlineStyles("position:fixed;left:10%;width:50%;height:10px;");
  auto check = [&](Element* owner, float left, float width) {
    Flush();
    EXPECT_EQ(child->slnode()->ContainingBlockEstablisher(), owner->slnode());
    EXPECT_EQ(child->fragment_impl()->fragment_parent(),
              owner->fragment_impl());
    EXPECT_FLOAT_EQ(child->fragment_impl()->drawing_offset_[0], left);
    EXPECT_FLOAT_EQ(child->slnode()->GetLayoutResult().size_.width_, width);
  };
  check(inner.get(), 6.f, 30.f);
  outer->SetStyle(kPropertyIDDisplay, lepus::Value("none"));
  Flush();
  EXPECT_FLOAT_EQ(child->slnode()->GetLayoutResult().size_.width_, 0.f);
  EXPECT_FLOAT_EQ(child->slnode()->GetLayoutResult().size_.height_, 0.f);
  inner->SetStyle(kPropertyIDTransform, lepus::Value("none"));
  outer->SetStyle(kPropertyIDDisplay, lepus::Value("flex"));
  check(outer.get(), 10.f, 50.f);
  inner->SetStyle(kPropertyIDTransform, lepus::Value("scale(1)"));
  check(inner.get(), 6.f, 30.f);
}

TEST_F(FragmentPositionTest, PositionedEffectChangesFixedAutoWidthAndBottom) {
  page->SetRawInlineStyles("width:320px;height:240px;");
  auto owner = Box(page.get(), "relative");
  owner->SetRawInlineStyles(
      "position:relative;z-index:0;width:180px;height:120px;"
      "margin-left:28px;margin-top:17px;display:flex;flex-direction:column;");
  auto wrapper = Box(owner.get(), "static");
  wrapper->SetRawInlineStyles(
      "display:flex;flex-direction:column;width:100px;height:80px;"
      "margin-left:20px;align-items:flex-start;");
  auto fixed = manager->CreateFiberView();
  fixed->SetRawInlineStyles(
      "position:fixed;bottom:10px;display:flex;flex-direction:row;flex-wrap:"
      "wrap;");
  wrapper->InsertNode(fixed);
  for (int i = 0; i < 2; ++i) {
    auto child = manager->CreateFiberView();
    child->SetRawInlineStyles("width:100px;height:20px;flex-shrink:0;");
    fixed->InsertNode(child);
  }
  auto check = [&](Element* containing_block, float height, float top) {
    Flush();
    EXPECT_EQ(fixed->slnode()->ContainingBlockEstablisher(),
              containing_block->slnode());
    EXPECT_EQ(fixed->fragment_impl()->fragment_parent(),
              owner->fragment_impl());
    EXPECT_FLOAT_EQ(fixed->slnode()->GetLayoutResult().size_.height_, height);
    EXPECT_FLOAT_EQ(fixed->fragment_impl()->drawing_offset_[0], 20.f);
    EXPECT_FLOAT_EQ(fixed->fragment_impl()->drawing_offset_[1], top);
  };
  // The static position comes from the wrapper, the available width and
  // bottom inset from the fixed containing block. The paint parent is stable.
  check(page.get(), 20.f, 193.f);
  owner->SetStyle(kPropertyIDTransform, lepus::Value("translateX(0px)"));
  check(owner.get(), 40.f, 70.f);
  owner->SetStyle(kPropertyIDTransform, lepus::Value("none"));
  check(page.get(), 20.f, 193.f);
}

TEST_F(FragmentPositionTest, FixedAutoInsetsFollowStaticFlexAlignment) {
  page->SetRawInlineStyles("width:300px;height:200px;");
  auto outer = Box(page.get(), "static");
  outer->SetStyle(kPropertyIDMarginLeft, lepus::Value("17px"));
  outer->SetStyle(kPropertyIDMarginTop, lepus::Value("19px"));
  auto flex = Box(outer.get(), "relative");
  flex->SetRawInlineStyles(
      "position:relative;display:flex;width:100px;"
      "height:80px;justify-content:center;align-items:center;");
  auto child = Box(flex.get(), "fixed");
  child->SetStyle(kPropertyIDWidth, lepus::Value("20px"));
  child->SetStyle(kPropertyIDHeight, lepus::Value("10px"));
  auto check = [&](float x, float y) {
    Flush();
    EXPECT_FLOAT_EQ(child->fragment_impl()->drawing_offset_[0], x);
    EXPECT_FLOAT_EQ(child->fragment_impl()->drawing_offset_[1], y);
  };
  check(57.f, 54.f);
  outer->SetStyle(kPropertyIDTransform, lepus::Value("translateX(0px)"));
  check(40.f, 35.f);
  flex->SetStyle(kPropertyIDJustifyContent, lepus::Value("flex-end"));
  flex->SetStyle(kPropertyIDAlignItems, lepus::Value("flex-end"));
  check(80.f, 70.f);
  outer->SetStyle(kPropertyIDTransform, lepus::Value("none"));
  check(97.f, 89.f);
}

TEST_F(FragmentPositionTest,
       ZeroLevelsInterleaveAcrossPositionedAutoAncestors) {
  auto wrapper = Box(page.get(), "relative");
  auto fixed = Box(wrapper.get(), "fixed");
  auto sibling = Box(wrapper.get(), "relative");
  auto last = Box(page.get(), "absolute");
  auto* root = page->fragment_impl();
  auto check = [&]() {
    Flush();
    EXPECT_THAT(root->children_,
                ::testing::ElementsAre(
                    wrapper->fragment_impl(), fixed->fragment_impl(),
                    sibling->fragment_impl(), last->fragment_impl()));
  };
  check();
  wrapper->SetStyle(kPropertyIDZIndex, lepus::Value(0));
  Flush(false);
  EXPECT_THAT(
      wrapper->fragment_impl()->children_,
      ::testing::ElementsAre(fixed->fragment_impl(), sibling->fragment_impl()));
  EXPECT_EQ(fixed->slnode()->ContainingBlockEstablisher(), page->slnode());
  wrapper->SetStyle(kPropertyIDZIndex, lepus::Value("auto"));
  check();
}

TEST_F(FragmentPositionTest, DefaultAndResetUseStaticAndFixedUsesTreeOrder) {
  auto fixed = Box(page.get(), "fixed");
  auto ordinary = manager->CreateFiberView();
  page->InsertNode(ordinary);
  auto relative = Box(page.get(), "relative");
  auto absolute = Box(ordinary.get(), "absolute");
  Flush();
  auto* root = page->fragment_impl();
  auto check = [&]() {
    EXPECT_EQ(ordinary->computed_css_style()->GetPosition(),
              starlight::PositionType::kStatic);
    EXPECT_EQ(absolute->slnode()->ContainingBlockEstablisher(), page->slnode());
    EXPECT_THAT(root->children_,
                ::testing::ElementsAre(
                    ordinary->fragment_impl(), fixed->fragment_impl(),
                    absolute->fragment_impl(), relative->fragment_impl()));
  };
  check();
  ordinary->SetStyle(kPropertyIDPosition, lepus::Value("relative"));
  Flush();
  EXPECT_EQ(absolute->slnode()->ContainingBlockEstablisher(),
            ordinary->slnode());
  EXPECT_EQ(root->children_.front(), fixed->fragment_impl());
  ordinary->SetStyle(kPropertyIDPosition, lepus::Value());
  Flush();
  check();
}

TEST_F(FragmentPositionTest, StaticTransformChangesAbsoluteContainingBlock) {
  page->SetRawInlineStyles("width:300px;height:200px;");
  auto outer = Box(page.get(), "static");
  outer->SetStyle(kPropertyIDMarginLeft, lepus::Value("17px"));
  outer->SetStyle(kPropertyIDMarginTop, lepus::Value("19px"));
  auto inner = Box(outer.get(), "static");
  auto child = Box(inner.get(), "absolute");
  child->SetRawInlineStyles(
      "position:absolute;left:5px;top:7px;"
      "width:50%;height:50%;");
  auto check = [&](Element* owner, float width, float height) {
    Flush();
    EXPECT_EQ(child->slnode()->ContainingBlockEstablisher(), owner->slnode());
    auto* fragment = child->fragment_impl();
    EXPECT_EQ(fragment->fragment_parent(), owner->fragment_impl());
    EXPECT_FLOAT_EQ(fragment->drawing_offset_[0], 5.f);
    EXPECT_FLOAT_EQ(fragment->drawing_offset_[1], 7.f);
    EXPECT_FLOAT_EQ(child->slnode()->GetLayoutResult().size_.width_, width);
    EXPECT_FLOAT_EQ(child->slnode()->GetLayoutResult().size_.height_, height);
  };
  check(page.get(), 150.f, 100.f);
  // Even an identity transform establishes a containing block. Changing
  // transforms is otherwise a paint-only update.
  outer->SetStyle(kPropertyIDTransform, lepus::Value("translateX(0px)"));
  check(outer.get(), 50.f, 40.f);
  outer->SetStyle(kPropertyIDTransform, lepus::Value("none"));
  check(page.get(), 150.f, 100.f);
}

TEST_F(FragmentPositionTest, AbsoluteSkipsStaticAncestorsAndKeepsLayoutOffset) {
  auto container = Box(page.get(), "absolute");
  container->SetStyle(kPropertyIDLeft, lepus::Value("31px"));
  container->SetStyle(kPropertyIDTop, lepus::Value("17px"));
  auto outer = Box(container.get(), "static");
  outer->SetStyle(kPropertyIDMarginLeft, lepus::Value("11px"));
  auto inner = Box(outer.get(), "static");
  inner->SetStyle(kPropertyIDMarginTop, lepus::Value("13px"));
  auto absolute = Box(inner.get(), "absolute");
  absolute->SetStyle(kPropertyIDLeft, lepus::Value("7px"));
  absolute->SetStyle(kPropertyIDTop, lepus::Value("5px"));
  absolute->SetStyle(kPropertyIDOpacity, lepus::Value(0.7));
  Flush();

  auto* fragment = absolute->fragment_impl();
  ASSERT_EQ(absolute->slnode()->ContainingBlockEstablisher(),
            container->slnode());
  ASSERT_TRUE(fragment->has_platform_renderer_);
  auto check = [&](Fragment* parent, float x, float y) {
    EXPECT_EQ(fragment->fragment_parent(), parent);
    EXPECT_FLOAT_EQ(fragment->LayoutResult().layout_result.offset_.X(), 7.f);
    EXPECT_FLOAT_EQ(fragment->LayoutResult().layout_result.offset_.Y(), 5.f);
    EXPECT_FLOAT_EQ(fragment->drawing_offset_[0], x);
    EXPECT_FLOAT_EQ(fragment->drawing_offset_[1], y);
    DisplayListBuilder builder;
    // An explicit z-index can give the containing block its own platform
    // layer. DrawView then records an offset local to that layer.
    ASSERT_TRUE(parent->has_platform_renderer_);
    parent->DrawChildren(builder);
    auto items = CollectDisplayListItems(builder.Build());
    auto view = std::find_if(items.begin(), items.end(), [&](const auto& item) {
      return item.type == DisplayListOpType::kDrawView &&
             item.payload.draw_view.view_id == fragment->id();
    });
    ASSERT_NE(view, items.end());
    EXPECT_FLOAT_EQ(view->payload.draw_view.offset_x, x);
    EXPECT_FLOAT_EQ(view->payload.draw_view.offset_y, y);
  };
  // Auto leaves the positioned ancestor transparent to paint ordering.
  check(page->fragment_impl(), 38.f, 22.f);
  container->SetStyle(kPropertyIDZIndex, lepus::Value(0));
  Flush(false);
  check(container->fragment_impl(), 7.f, 5.f);

  // Changing only the containing block's stacking level moves its descendant.
  container->SetStyle(kPropertyIDZIndex, lepus::Value("auto"));
  Flush(false);
  check(page->fragment_impl(), 38.f, 22.f);
  outer->SetStyle(kPropertyIDMarginLeft, lepus::Value("23px"));
  Flush();
  check(page->fragment_impl(), 38.f, 22.f);
  container->SetStyle(kPropertyIDZIndex, lepus::Value(0));
  Flush(false);
  check(container->fragment_impl(), 7.f, 5.f);
}

TEST_F(FragmentPositionTest,
       StaticStackingContextDoesNotBecomeContainingBlock) {
  auto outer = Box(page.get(), "static");
  outer->SetStyle(kPropertyIDMarginLeft, lepus::Value("23px"));
  outer->SetStyle(kPropertyIDMarginTop, lepus::Value("19px"));
  outer->SetStyle(kPropertyIDOpacity, lepus::Value(0.5));
  auto absolute = Box(outer.get(), "absolute");
  absolute->SetStyle(kPropertyIDLeft, lepus::Value("6px"));
  absolute->SetStyle(kPropertyIDTop, lepus::Value("9px"));
  absolute->SetStyle(kPropertyIDZIndex, lepus::Value(1));
  Flush();
  auto* fragment = absolute->fragment_impl();
  ASSERT_EQ(absolute->slnode()->ContainingBlockEstablisher(), page->slnode());
  ASSERT_EQ(fragment->fragment_parent(), outer->fragment_impl());
  EXPECT_FLOAT_EQ(fragment->drawing_offset_[0], -17.f);
  EXPECT_FLOAT_EQ(fragment->drawing_offset_[1], -10.f);

  // The child's layout result stays the same as its paint parent moves.
  outer->SetStyle(kPropertyIDMarginTop, lepus::Value("12px"));
  Flush();
  EXPECT_FLOAT_EQ(fragment->drawing_offset_[1], -3.f);
  outer->SetStyle(kPropertyIDOpacity, lepus::Value());
  Flush(false);
  EXPECT_EQ(fragment->fragment_parent(), page->fragment_impl());
  EXPECT_FLOAT_EQ(fragment->drawing_offset_[0], 6.f);
  EXPECT_FLOAT_EQ(fragment->drawing_offset_[1], 9.f);
}

TEST_F(FragmentPositionTest, StaticAndPositionedPaintPhasesFollowTreeOrder) {
  auto before = Box(page.get(), "relative");
  auto wrapper = Box(page.get(), "static");
  auto positioned = Box(wrapper.get(), "relative");
  auto absolute = Box(wrapper.get(), "absolute");
  auto after = Box(page.get(), "absolute");
  auto flow = Box(page.get(), "static");
  auto negative = Box(wrapper.get(), "absolute");
  auto positive = Box(wrapper.get(), "absolute");
  negative->SetStyle(kPropertyIDZIndex, lepus::Value(-2));
  positive->SetStyle(kPropertyIDZIndex, lepus::Value(3));
  Flush();
  auto* root = page->fragment_impl();
  auto* parent = wrapper->fragment_impl();
  auto check = [&]() {
    EXPECT_THAT(root->children_,
                ::testing::ElementsAre(
                    negative->fragment_impl(), parent, flow->fragment_impl(),
                    before->fragment_impl(), positioned->fragment_impl(),
                    absolute->fragment_impl(), after->fragment_impl(),
                    positive->fragment_impl()));
  };
  check();
  wrapper->SetStyle(kPropertyIDPosition, lepus::Value("relative"));
  Flush();
  EXPECT_TRUE(parent->children_.empty());
  EXPECT_THAT(root->children_,
              ::testing::ElementsAre(
                  negative->fragment_impl(), flow->fragment_impl(),
                  before->fragment_impl(), parent, positioned->fragment_impl(),
                  absolute->fragment_impl(), after->fragment_impl(),
                  positive->fragment_impl()));

  wrapper->SetStyle(kPropertyIDPosition, lepus::Value("static"));
  Flush();
  check();
  page->RemoveNode(wrapper);
  Flush();
  EXPECT_EQ(absolute->fragment_impl()->fragment_parent(), nullptr);
  EXPECT_EQ(positive->fragment_impl()->fragment_parent(), nullptr);
  page->InsertNodeBefore(wrapper, after);
  Flush();
  check();
}

TEST_F(FragmentPositionTest, StaticZIndexDependsOnBoxParentDisplay) {
  auto parent = Box(page.get(), "relative");
  parent->SetStyle(kPropertyIDDisplay, lepus::Value("linear"));
  auto item = Box(parent.get(), "static");
  item->SetStyle(kPropertyIDZIndex, lepus::Value(1));
  auto child = Box(item.get(), "absolute");
  child->SetStyle(kPropertyIDZIndex, lepus::Value(4));
  Flush();
  auto* root = page->fragment_impl();
  auto* box = item->fragment_impl();
  EXPECT_FALSE(box->was_stacking_context());
  EXPECT_EQ(box->fragment_parent(), parent->fragment_impl());
  EXPECT_EQ(child->fragment_impl()->fragment_parent(), root);

  parent->SetStyle(kPropertyIDDisplay, lepus::Value("flex"));
  Flush();
  EXPECT_TRUE(box->was_stacking_context());
  EXPECT_EQ(box->fragment_parent(), root);
  EXPECT_EQ(child->fragment_impl()->fragment_parent(), box);
  EXPECT_EQ(child->slnode()->ContainingBlockEstablisher(), parent->slnode());

  item->SetStyle(kPropertyIDZIndex, lepus::Value(0));
  Flush(false);
  EXPECT_TRUE(box->was_stacking_context());
  EXPECT_EQ(child->fragment_impl()->fragment_parent(), box);
  item->SetStyle(kPropertyIDZIndex, lepus::Value());
  Flush(false);
  EXPECT_FALSE(box->was_stacking_context());
  EXPECT_EQ(child->fragment_impl()->fragment_parent(), root);
}

// WPT css/css-position/position-absolute-dynamic-containing-block.html.
// css/css-position/sticky/position-sticky-top.html
TEST_F(FragmentPositionTest, StickyInsetUsesScrollViewportAndStopsAtBlockEnd) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles("position:relative;width:100px;height:80px;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto content = Box(scroll.get(), "static");
  content->SetStyle(kPropertyIDHeight, lepus::Value("200px"));
  content->SetStyle(kPropertyIDDisplay, lepus::Value("flex"));
  content->SetStyle(kPropertyIDFlexDirection, lepus::Value("column"));
  content->SetStyle(kPropertyIDOverflow, lepus::Value("visible"));
  auto spacer = Box(content.get(), "static");
  spacer->SetStyle(kPropertyIDHeight, lepus::Value("40px"));
  auto sticky = Box(content.get(), "sticky");
  sticky->SetStyle(kPropertyIDHeight, lepus::Value("30px"));
  sticky->SetStyle(kPropertyIDTop, lepus::Value("12.5%"));
  sticky->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  auto tail = Box(scroll.get(), "static");
  tail->SetStyle(kPropertyIDHeight, lepus::Value("100px"));
  Flush();
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  EXPECT_FLOAT_EQ(sticky->slnode()->GetLayoutResult().offset_.Y(), 40);
  ASSERT_EQ(sticky->fragment_impl()->fragment_parent(), page->fragment_impl());
  auto* source = platform->renderers_.at(scroll->impl_id()).get();
  auto layer = platform->renderers_.at(sticky->impl_id());
  ASSERT_TRUE(layer->GetScrollProjection());
  source->UpdateScrollOffset(0, 10);
  EXPECT_FLOAT_EQ(layer->GetScrollProjection()->offset[1], -10);
  source->UpdateScrollOffset(0, 62);
  EXPECT_FLOAT_EQ(layer->GetScrollProjection()->offset[1], -30);
  ASSERT_TRUE(layer->GetScrollProjection()->clip);
  EXPECT_FLOAT_EQ((*layer->GetScrollProjection()->clip)[1], -10);
  EXPECT_EQ(Hit(12, 20), sticky->impl_id());
  EXPECT_NE(Hit(12, 4), sticky->impl_id());
  source->UpdateScrollOffset(0, 180);
  EXPECT_FLOAT_EQ(layer->GetScrollProjection()->offset[1], -50);
  EXPECT_FLOAT_EQ((*layer->GetScrollProjection()->clip)[1], 10);

  // The scroller itself can become the paint parent without a layout.
  scroll->SetStyle(kPropertyIDZIndex, lepus::Value(0));
  Flush(false);
  manager->Repaint();
  ASSERT_EQ(sticky->fragment_impl()->fragment_parent(),
            scroll->fragment_impl());
  source->UpdateScrollOffset(0, 62);
  ASSERT_TRUE(layer->GetScrollProjection());
  EXPECT_FLOAT_EQ(layer->GetScrollProjection()->offset[1], 32);
  EXPECT_FALSE(layer->GetScrollProjection()->clip);
  sticky->SetStyle(kPropertyIDTop, lepus::Value("auto"));
  Flush();
  manager->Repaint();
  EXPECT_FALSE(layer->GetScrollProjection());
}

TEST_F(FragmentPositionTest, CoordinateConversionFollowsTheContainingBlock) {
  page->SetRawInlineStyles("width:360px;height:400px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles(
      "width:160px;height:130px;margin:41px 0 0 23px;border:5px solid red;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto wrapper = Box(scroll.get(), "static");
  wrapper->SetRawInlineStyles(
      "width:100px;height:300px;margin:13px 0 0 7px;overflow:hidden;");
  auto absolute = Box(wrapper.get(), "absolute");
  absolute->SetStyle(kPropertyIDLeft, lepus::Value("9px"));
  absolute->SetStyle(kPropertyIDTop, lepus::Value("19px"));
  auto fixed = Box(wrapper.get(), "fixed");
  fixed->SetStyle(kPropertyIDLeft, lepus::Value("11px"));
  fixed->SetStyle(kPropertyIDTop, lepus::Value("17px"));
  Flush();
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  auto* source = platform->renderers_.at(scroll->impl_id()).get();
  auto check = [&](Element* node, float x, float y, float visible_top) {
    SCOPED_TRACE(node->impl_id());
    auto p = ConvertPointBetweenElements({3, 8}, node, page.get());
    ASSERT_TRUE(p);
    EXPECT_FLOAT_EQ(p->X(), x + 3);
    EXPECT_FLOAT_EQ(p->Y(), y + 8);
    auto local = ConvertPointBetweenElements({x + 3, y + 8}, page.get(), node);
    ASSERT_TRUE(local);
    EXPECT_FLOAT_EQ(local->X(), 3);
    EXPECT_FLOAT_EQ(local->Y(), 8);
    auto clip =
        ConvertRectBetweenElements({{0, 0}, {100, 80}}, node, page.get(), true);
    ASSERT_TRUE(clip);
    EXPECT_FLOAT_EQ(clip->X(), x);
    EXPECT_FLOAT_EQ(clip->Y(), visible_top);
    EXPECT_FLOAT_EQ(clip->Height(), y + 80 - visible_top);
  };
  source->UpdateScrollOffset(0, 38);
  // Both boxes bypass the static ancestors and their clips.
  check(absolute.get(), 9, 19, 19);
  check(fixed.get(), 11, 17, 17);

  scroll->SetStyle(kPropertyIDPosition, lepus::Value("relative"));
  Flush();
  manager->Repaint();
  // Absolute starts at the padding edge (23 + 5, 41 + 5).
  check(absolute.get(), 37, 27, 46);
  check(fixed.get(), 11, 17, 17);

  scroll->SetStyle(kPropertyIDTransform, lepus::Value("translate(7px, 4px)"));
  Flush();
  manager->Repaint();
  // Transform captures fixed. Both now follow scroll, bypassing the wrapper.
  ASSERT_FALSE(fixed->slnode()->IsViewportFixed());
  check(absolute.get(), 44, 31, 50);
  check(fixed.get(), 46, 29, 50);
  source->UpdateScrollOffset(0, 3);
  check(fixed.get(), 46, 64, 64);

  scroll->SetStyle(kPropertyIDTransform, lepus::Value("none"));
  Flush();
  manager->Repaint();
  check(fixed.get(), 11, 17, 17);
}

TEST_F(FragmentPositionTest, ResettingMinimumRestoresContentBasedHeight) {
  page->SetRawInlineStyles("width:320px;height:300px;");
  auto item = manager->CreateFiberView();
  item->SetRawInlineStyles(
      "position:absolute;width:160px;aspect-ratio:2;overflow:visible;");
  page->InsertNode(item);
  auto child = Box(item.get(), "static");
  child->SetRawInlineStyles("height:130px;flex-shrink:0;");
  auto check = [&](float height) {
    Flush();
    const auto& size = item->slnode()->GetLayoutResult().size_;
    EXPECT_FLOAT_EQ(size.width_, 160);
    EXPECT_FLOAT_EQ(size.height_, height);
  };
  check(130);
  item->SetStyle(kPropertyIDMinHeight, lepus::Value("0px"));
  check(80);
  item->SetStyle(kPropertyIDMinHeight, lepus::Value());
  check(130);
  item->SetStyle(kPropertyIDOverflow, lepus::Value("hidden"));
  check(80);
  item->SetStyle(kPropertyIDOverflow, lepus::Value("visible"));
  check(130);
}

TEST_F(FragmentPositionTest,
       MixedOverflowClipsBothAxesAndRestoresVisibleOverflow) {
  page->SetRawInlineStyles("width:320px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles("width:120px;height:100px;position:relative;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto wrapper = Box(scroll.get(), "relative");
  wrapper->SetRawInlineStyles(
      "position:relative;width:80px;height:40px;overflow-x:hidden;"
      "overflow-y:visible;");
  auto target = Box(wrapper.get(), "absolute");
  target->SetRawInlineStyles(
      "position:absolute;left:40px;top:20px;width:60px;height:110px;"
      "z-index:3;");
  target->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  auto check = [&](bool clipped) {
    Flush();
    manager->Repaint();
    const auto* range = scroll->fragment_impl()->scroll_info_.get();
    ASSERT_TRUE(range);
    EXPECT_EQ(wrapper->slnode()->IsScrollClip(), clipped);
    EXPECT_FLOAT_EQ(range->width, clipped ? 80 : 100);
    EXPECT_FLOAT_EQ(range->height, clipped ? 40 : 130);
    auto rect = ConvertRectBetweenElements({{0, 0}, {60, 110}}, target.get(),
                                           page.get(), true);
    ASSERT_TRUE(rect);
    EXPECT_FLOAT_EQ(rect->Width(), clipped ? 40 : 60);
    EXPECT_FLOAT_EQ(rect->Height(), clipped ? 20 : 80);
    EXPECT_EQ(Hit(55, 30), target->impl_id());
    EXPECT_EQ(Hit(90, 30) == target->impl_id(), !clipped);
    EXPECT_EQ(Hit(55, 70) == target->impl_id(), !clipped);
  };
  check(true);
  wrapper->SetStyle(kPropertyIDOverflowX, lepus::Value("visible"));
  check(false);
  wrapper->SetStyle(kPropertyIDOverflowY, lepus::Value("hidden"));
  check(true);
  wrapper->SetStyle(kPropertyIDOverflowY, lepus::Value("visible"));
  check(false);
}

TEST_F(FragmentPositionTest, StickyUsesPaddedViewportAndContentEnd) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles(
      "position:relative;width:120px;height:110px;box-sizing:border-box;"
      "border-style:solid;border-width:4px 0 6px;padding:12px 0 18px;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto gap = Box(scroll.get(), "static");
  gap->SetRawInlineStyles("height:40px;flex-shrink:0;");
  auto sticky = Box(scroll.get(), "sticky");
  sticky->SetRawInlineStyles(
      "position:sticky;top:25%;width:90px;height:30px;margin:5px 0 9px;"
      "flex-shrink:0;z-index:-1;");
  auto tail = Box(scroll.get(), "static");
  tail->SetRawInlineStyles(
      "height:316px;flex-shrink:0;transform:translateY(0px);");
  Flush();
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  auto* source = platform->renderers_.at(scroll->impl_id()).get();
  ASSERT_FLOAT_EQ(sticky->slnode()->GetLayoutResult().offset_.Y(), 61);
  auto check = [&](float y, float expected) {
    SCOPED_TRACE(y);
    source->UpdateScrollOffset(0, y);
    auto point = ConvertPointBetweenElements({0, 0}, sticky.get(), page.get());
    ASSERT_TRUE(point);
    EXPECT_FLOAT_EQ(point->Y(), expected);
    auto projection =
        platform->renderers_.at(sticky->impl_id())->GetScrollProjection();
    ASSERT_TRUE(projection);
    EXPECT_FLOAT_EQ(61 + projection->offset[1], expected);
  };
  // The content viewport starts at 4 + 12 and is 110 - 10 - 30 high.
  check(0, 61);
  check(100, 16 + 70 * .25f);
  sticky->SetStyle(kPropertyIDTop, lepus::Value("90px"));
  Flush();
  manager->Repaint();
  check(100, 106);
  // Content ends at 16 + 400. Reserve the sticky box's end margin.
  check(280, 416 - 9 - 30 - 280);
  check(330, 416 - 9 - 30 - 330);
  tail->SetStyle(kPropertyIDHeight, lepus::Value("366px"));
  Flush();
  manager->Repaint();
  check(330, 466 - 9 - 30 - 330);
  // A transform can extend the scroll range without updating layout.
  tail->SetStyle(kPropertyIDTransform, lepus::Value("translateY(100px)"));
  Flush(false);
  manager->Repaint();
  check(330, 106);
  check(462, 566 - 18 - 9 - 30 - 462);
  tail->SetStyle(kPropertyIDTransform, lepus::Value("translateY(0px)"));
  Flush(false);
  manager->Repaint();
  check(330, 466 - 9 - 30 - 330);
  sticky->SetStyle(kPropertyIDTop, lepus::Value("auto"));
  sticky->SetStyle(kPropertyIDBottom, lepus::Value("25%"));
  Flush();
  manager->Repaint();
  check(0, 16 + 70 * .75f - 30);

  // With only bottom specified, the top edge may leave the scrollport.
  // The containing block still limits travel to the 40px gap.
  sticky->SetStyle(kPropertyIDBottom, lepus::Value("60px"));
  Flush();
  manager->Repaint();
  check(0, 21);
  check(30, 16 + 70 - 60 - 30);
  check(75, 61 - 75);
}

TEST_F(FragmentPositionTest, NestedStickyAccountsForInheritedMovement) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles("position:relative;width:120px;height:100px;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto content = Box(scroll.get(), "static");
  content->SetRawInlineStyles(
      "height:400px;display:flex;flex-direction:column;overflow:visible;");
  Box(content.get(), "static")
      ->SetStyle(kPropertyIDHeight, lepus::Value("40px"));
  auto outer = Box(content.get(), "sticky");
  outer->SetRawInlineStyles(
      "position:sticky;top:10px;height:80px;display:flex;flex-direction:column;"
      "overflow:visible;");
  Box(outer.get(), "static")->SetStyle(kPropertyIDHeight, lepus::Value("10px"));
  auto inner = Box(outer.get(), "sticky");
  inner->SetRawInlineStyles(
      "position:sticky;top:25px;height:20px;overflow:visible;");
  inner->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  auto fixed = Box(inner.get(), "fixed");
  fixed->SetStyle(kPropertyIDLeft, lepus::Value("150px"));
  fixed->SetStyle(kPropertyIDTop, lepus::Value("2px"));
  fixed->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  Box(scroll.get(), "static")
      ->SetStyle(kPropertyIDHeight, lepus::Value("200px"));
  Flush();
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  auto* source = platform->renderers_.at(scroll->impl_id()).get();
  auto projection = [&](const Element& node) {
    return platform->renderers_.at(node.impl_id())->GetScrollProjection();
  };
  ASSERT_FLOAT_EQ(outer->slnode()->GetLayoutResult().offset_.Y(), 40);
  ASSERT_FLOAT_EQ(inner->slnode()->GetLayoutResult().offset_.Y(), 10);
  ASSERT_TRUE(projection(*outer) && projection(*inner) && projection(*fixed));
  // Outer sticks at 10 until its block ends at 400. Inner starts at 50
  // and can move by at most 80 - 10 - 20 = 50 inside the outer box.
  auto check = [&](float y, float outer_top, float inner_top) {
    SCOPED_TRACE(y);
    source->UpdateScrollOffset(0, y);
    const float outer_y = 40 + projection(*outer)->offset[1];
    const float inner_y = outer_y + 10 + projection(*inner)->offset[1];
    EXPECT_FLOAT_EQ(outer_y, outer_top);
    EXPECT_FLOAT_EQ(inner_y, inner_top);
    auto point = ConvertPointBetweenElements({0, 0}, inner.get(), page.get());
    ASSERT_TRUE(point);
    EXPECT_FLOAT_EQ(point->Y(), inner_top);
    EXPECT_FLOAT_EQ(inner_y - 50 + projection(*fixed)->offset[1], 0);
    EXPECT_EQ(Hit(155, 5), fixed->impl_id());
    if (inner_top >= 0) EXPECT_EQ(Hit(20, inner_top + 5), inner->impl_id());
  };
  check(0, 40, 50);
  check(30, 10, 25);
  check(130, 10, 25);
  check(360, -40, 20);
  check(380, -60, 0);
  check(400, -80, -20);
  check(20, 20, 30);

  outer->SetStyle(kPropertyIDTop, lepus::Value("auto"));
  Flush();
  manager->Repaint();
  check(50, -10, 25);
}

TEST_F(FragmentPositionTest, StickyRespectsStationaryClipAndViewport) {
  page->SetRawInlineStyles("width:300px;height:300px;overflow:visible;");
  auto content = Box(page.get(), "static");
  content->SetRawInlineStyles("width:100px;height:120px;overflow:hidden;");
  auto sticky = Box(content.get(), "sticky");
  sticky->SetRawInlineStyles(
      "position:sticky;top:25%;height:30px;width:50px;overflow:visible;");
  auto fixed = Box(sticky.get(), "fixed");
  fixed->SetStyle(kPropertyIDLeft, lepus::Value("150px"));
  fixed->SetStyle(kPropertyIDTop, lepus::Value("2px"));
  fixed->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  sticky->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  Flush();
  manager->Repaint();
  EXPECT_EQ(Hit(155, 5), fixed->impl_id());
  EXPECT_EQ(Hit(15, 35), sticky->impl_id());
  EXPECT_NE(Hit(15, 5), sticky->impl_id());

  content->SetStyle(kPropertyIDOverflow, lepus::Value("visible"));
  Flush();
  manager->Repaint();
  // The viewport now supplies 25% of 300. The block caps the shift at 90.
  EXPECT_EQ(Hit(15, 80), sticky->impl_id());
  EXPECT_EQ(Hit(155, 5), fixed->impl_id());
  sticky->SetStyle(kPropertyIDTop, lepus::Value("50%"));
  Flush();
  manager->Repaint();
  EXPECT_EQ(Hit(15, 115), sticky->impl_id());
  EXPECT_NE(Hit(15, 85), sticky->impl_id());
  EXPECT_EQ(Hit(155, 5), fixed->impl_id());
}

TEST_F(FragmentPositionTest, HorizontalStickyDoesNotDragViewportFixedContent) {
  manager->GetConfig()->SetEnableCSSInheritance(true);
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles("width:100px;height:80px;");
  scroll->SetAttribute("scroll-x", lepus::Value(true));
  page->InsertNode(scroll);
  auto content = Box(scroll.get(), "static");
  content->SetRawInlineStyles(
      "width:240px;height:80px;display:flex;flex-direction:row;overflow:"
      "visible;");
  auto spacer = Box(content.get(), "static");
  spacer->SetStyle(kPropertyIDWidth, lepus::Value("60px"));
  auto sticky = Box(content.get(), "sticky");
  sticky->SetStyle(kPropertyIDWidth, lepus::Value("40px"));
  sticky->SetStyle(kPropertyIDLeft, lepus::Value("10px"));
  sticky->SetStyle(kPropertyIDOverflow, lepus::Value("visible"));
  auto fixed = Box(sticky.get(), "fixed");
  fixed->SetStyle(kPropertyIDLeft, lepus::Value("120px"));
  fixed->SetStyle(kPropertyIDTop, lepus::Value("10px"));
  fixed->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  Flush();
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  ASSERT_EQ(fixed->fragment_impl()->fragment_parent(), sticky->fragment_impl());
  ASSERT_TRUE(fixed->slnode()->IsViewportFixed());
  auto* source = platform->renderers_.at(scroll->impl_id()).get();
  const auto* stuck = platform->renderers_.at(sticky->impl_id()).get();
  const auto* pinned = platform->renderers_.at(fixed->impl_id()).get();
  ASSERT_TRUE(stuck->GetScrollProjection());
  ASSERT_TRUE(pinned->GetScrollProjection());
  for (int x : {0, 20, 90, 140, 10}) {
    source->UpdateScrollOffset(x, 0);
    EXPECT_FLOAT_EQ(stuck->GetScrollProjection()->offset[0], -std::min(x, 50));
    EXPECT_FLOAT_EQ(pinned->GetScrollProjection()->offset[0], std::min(x, 50));
    EXPECT_EQ(Hit(125, 15), fixed->impl_id());
  }
  // Keep the right inset when there is no opposing inset. The sticky
  // box starts at 60 and its right edge must land at 100 - 80.
  sticky->SetStyle(kPropertyIDLeft, lepus::Value("auto"));
  sticky->SetStyle(kPropertyIDRight, lepus::Value("80px"));
  Flush();
  manager->Repaint();
  source->UpdateScrollOffset(30, 0);
  EXPECT_FLOAT_EQ(stuck->GetScrollProjection()->offset[0], -80);
  EXPECT_FLOAT_EQ(pinned->GetScrollProjection()->offset[0], 80);
  EXPECT_EQ(Hit(125, 15), fixed->impl_id());

  // Reverse flex flow along with direction to keep the normal x at 60.
  // When the insets conflict, the containing block's logical start wins.
  auto check = [&](float left) {
    Flush();
    manager->Repaint();
    source->UpdateScrollOffset(60, 0);
    ASSERT_FLOAT_EQ(sticky->slnode()->GetLayoutResult().offset_.X(), 60);
    EXPECT_FLOAT_EQ(60 + stuck->GetScrollProjection()->offset[0], left);
    EXPECT_FLOAT_EQ(pinned->GetScrollProjection()->offset[0], 60 - left);
    EXPECT_EQ(Hit(125, 15), fixed->impl_id());
  };
  sticky->SetStyle(kPropertyIDLeft, lepus::Value("80px"));
  sticky->SetStyle(kPropertyIDRight, lepus::Value("20px"));
  check(80);
  content->SetStyle(kPropertyIDDirection, lepus::Value("rtl"));
  content->SetStyle(kPropertyIDFlexDirection, lepus::Value("row-reverse"));
  check(100 - 20 - 40);
  sticky->SetStyle(kPropertyIDRight, lepus::Value("auto"));
  check(80);
}

// Check the actual painted and hittable extent as the same node moves.
TEST_F(FragmentPositionTest, ProjectedScrollClipTracksRadiusAndHitArea) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles("position:relative;width:100px;height:80px;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto child = Box(scroll.get(), "absolute");
  child->SetStyle(kPropertyIDHeight, lepus::Value("160px"));
  child->SetStyle(kPropertyIDTop, lepus::Value("0px"));
  child->SetStyle(kPropertyIDLeft, lepus::Value("0px"));
  child->SetStyle(kPropertyIDZIndex, lepus::Value(2));
  child->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  Flush();
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  auto layer = platform->renderers_.at(child->impl_id());
  ASSERT_TRUE(layer->GetScrollProjection());
  EXPECT_FALSE(layer->GetScrollProjection()->rounded);
  EXPECT_EQ(Hit(2, 2), child->impl_id());

  scroll->SetStyle(kPropertyIDBorderRadius, lepus::Value("20px"));
  Flush(false);
  manager->Repaint();
  ASSERT_TRUE(layer->GetScrollProjection());
  ASSERT_TRUE(layer->GetScrollProjection()->rounded);
  EXPECT_NE(Hit(2, 2), child->impl_id());
  EXPECT_EQ(Hit(10, 10), child->impl_id());
  platform->renderers_.at(scroll->impl_id())->UpdateScrollOffset(0, 40);
  EXPECT_NE(Hit(98, 78), child->impl_id());
  EXPECT_EQ(Hit(50, 78), child->impl_id());

  scroll->SetStyle(kPropertyIDBorderRadius, lepus::Value("0px"));
  Flush(false);
  manager->Repaint();
  ASSERT_TRUE(layer->GetScrollProjection());
  EXPECT_FALSE(layer->GetScrollProjection()->rounded);
  EXPECT_EQ(Hit(2, 2), child->impl_id());
}

TEST_F(FragmentPositionTest,
       ScrollParentFollowsContainingBlockAfterRestacking) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles("position:relative;width:100px;height:80px;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto content = Box(scroll.get(), "static");
  content->SetStyle(kPropertyIDHeight, lepus::Value("200px"));
  auto overlay = Box(page.get(), "absolute");
  overlay->SetStyle(kPropertyIDZIndex, lepus::Value(1));
  auto target = Box(content.get(), "absolute");
  target->SetStyle(kPropertyIDTop, lepus::Value("80px"));
  target->SetStyle(kPropertyIDLeft, lepus::Value("0px"));
  target->SetStyle(kPropertyIDZIndex, lepus::Value(2));
  target->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  Flush();
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  ASSERT_EQ(target->fragment_impl()->fragment_parent(), page->fragment_impl());
  ASSERT_EQ(target->slnode()->ScrollClipParentId(), scroll->impl_id());
  auto* list = platform->GetDisplayListForRenderer(target->impl_id());
  ASSERT_NE(list, nullptr);
  size_t count = 0;
  auto* parents = list->GetScrollParents(count);
  ASSERT_EQ(count, 1u);
  ASSERT_NE(parents, nullptr);
  EXPECT_EQ(parents[0].id, scroll->impl_id());
  EXPECT_EQ(parents[0].mode, ScrollParent::Mode::kFollow);
  EXPECT_FLOAT_EQ(parents[0].viewport.y, -80);
  EXPECT_FLOAT_EQ(parents[0].viewport.height, 80);
  auto* scroller = platform->renderers_.at(scroll->impl_id()).get();
  auto layer = platform->renderers_.at(target->impl_id());
  ASSERT_NE(layer->GetScrollProjection(), nullptr);
  EXPECT_NE(Hit(12, 100), target->impl_id());
  scroller->UpdateScrollOffset(0, 40);
  EXPECT_FLOAT_EQ(layer->GetScrollProjection()->offset[1], -40);
  EXPECT_NE(Hit(12, 20), target->impl_id());
  EXPECT_EQ(Hit(12, 60), target->impl_id());
  EXPECT_NE(Hit(12, 100), target->impl_id());

  // The same coordinates are now relative to a containing block outside
  // the scroller. A live offset must be removed even if the frame is equal.
  scroll->SetStyle(kPropertyIDPosition, lepus::Value("static"));
  Flush();
  manager->Repaint();
  EXPECT_EQ(target->slnode()->ScrollClipParentId(), -1);
  EXPECT_EQ(layer->GetScrollProjection(), nullptr);
  scroller->UpdateScrollOffset(0, 80);
  EXPECT_EQ(Hit(12, 100), target->impl_id());
  EXPECT_NE(Hit(12, 20), target->impl_id());

  scroll->SetStyle(kPropertyIDPosition, lepus::Value("relative"));
  Flush();
  manager->Repaint();
  ASSERT_NE(layer->GetScrollProjection(), nullptr);
  EXPECT_FLOAT_EQ(layer->GetScrollProjection()->offset[1], -80);
  EXPECT_EQ(Hit(12, 20), target->impl_id());
  scroll->SetStyle(kPropertyIDZIndex, lepus::Value(0));
  Flush(false);
  manager->Repaint();
  EXPECT_EQ(target->fragment_impl()->fragment_parent(),
            scroll->fragment_impl());
  EXPECT_EQ(layer->GetScrollProjection(), nullptr);
}

TEST_F(FragmentPositionTest, ProjectedScrollClipStaysInViewportSpace) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles("position:relative;width:100px;height:64px;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto wrapper = Box(scroll.get(), "static");
  wrapper->SetStyle(kPropertyIDHeight, lepus::Value("160px"));
  auto target = Box(wrapper.get(), "absolute");
  target->SetRawInlineStyles(
      "position:absolute;top:64px;left:0;width:100px;height:80px;"
      "transform:translateY(16px);background-color:green;");
  target->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  Flush();
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  auto* source = platform->renderers_.at(scroll->impl_id()).get();
  source->UpdateScrollOffset(0, 80);
  ASSERT_EQ(target->fragment_impl()->fragment_parent(), page->fragment_impl());
  EXPECT_EQ(Hit(25, 8), target->impl_id());
  EXPECT_EQ(Hit(25, 60), target->impl_id());
  EXPECT_NE(Hit(25, 70), target->impl_id());

  // A property-only change must use the existing scroll offset and viewport.
  target->SetStyle(kPropertyIDTransform, lepus::Value("scaleY(2)"));
  Flush(false);
  manager->Repaint();
  EXPECT_EQ(Hit(25, 8), target->impl_id());
  EXPECT_EQ(Hit(25, 60), target->impl_id());
  EXPECT_NE(Hit(25, 70), target->impl_id());
}

TEST_F(FragmentPositionTest, ProjectedClipFollowsTheContainingBlockChain) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles("position:relative;width:100px;height:80px;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto content = Box(scroll.get(), "static");
  content->SetStyle(kPropertyIDHeight, lepus::Value("160px"));
  content->SetStyle(kPropertyIDOverflow, lepus::Value("visible"));
  auto clip = Box(content.get(), "relative");
  clip->SetRawInlineStyles(
      "position:relative;top:80px;width:100px;height:40px;overflow:hidden;");
  auto target = Box(clip.get(), "absolute");
  target->SetRawInlineStyles(
      "position:absolute;top:0;left:0;z-index:2;"
      "width:100px;height:80px;background-color:green;");
  target->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  Flush();
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  auto* scroller = platform->renderers_.at(scroll->impl_id()).get();
  scroller->UpdateScrollOffset(0, 80);
  ASSERT_EQ(target->fragment_impl()->fragment_parent(), page->fragment_impl());
  EXPECT_EQ(Hit(10, 10), target->impl_id());
  EXPECT_NE(Hit(10, 60), target->impl_id());
  scroller->UpdateScrollOffset(0, 60);
  EXPECT_EQ(Hit(10, 55), target->impl_id());
  EXPECT_NE(Hit(10, 65), target->impl_id());

  // An intervening static clip no longer contains this absolute box.
  clip->SetStyle(kPropertyIDPosition, lepus::Value("static"));
  target->SetStyle(kPropertyIDTop, lepus::Value("80px"));
  Flush();
  manager->Repaint();
  EXPECT_EQ(Hit(10, 65), target->impl_id());
  EXPECT_NE(Hit(10, 85), target->impl_id());
  clip->SetStyle(kPropertyIDPosition, lepus::Value("relative"));
  target->SetStyle(kPropertyIDTop, lepus::Value("0px"));
  Flush();
  manager->Repaint();
  EXPECT_NE(Hit(10, 65), target->impl_id());
  clip->SetStyle(kPropertyIDOverflow, lepus::Value("visible"));
  Flush();
  manager->Repaint();
  EXPECT_EQ(Hit(10, 65), target->impl_id());
}

TEST_F(FragmentPositionTest, ScrollTransformTracksBorderBoxResize) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles("position:relative;width:100px;height:80px;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto target = Box(scroll.get(), "absolute");
  target->SetRawInlineStyles(
      "position:absolute;left:0;top:0;"
      "width:100px;height:80px;transform:translateY(100%);");
  target->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  Flush();
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  auto* scroller = platform->renderers_.at(scroll->impl_id()).get();
  scroller->UpdateScrollOffset(0, 40);
  EXPECT_NE(Hit(20, 30), target->impl_id());
  EXPECT_EQ(Hit(20, 65), target->impl_id());
  EXPECT_FLOAT_EQ(scroll->fragment_impl()->scroll_info_->height, 160);

  target->SetStyle(kPropertyIDHeight, lepus::Value("60px"));
  Flush();
  manager->Repaint();
  EXPECT_FLOAT_EQ(scroll->fragment_impl()->scroll_info_->height, 120);
  EXPECT_EQ(Hit(20, 30), target->impl_id());
  EXPECT_EQ(Hit(20, 65), target->impl_id());
}

TEST_F(FragmentPositionTest, TransformedOverflowIncludesBothBounds) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles("position:relative;width:100px;height:80px;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto wrapper = Box(scroll.get(), "static");
  auto target = Box(wrapper.get(), "absolute");
  target->SetRawInlineStyles(
      "position:absolute;top:0;left:0;width:100px;height:80px;"
      "transform:translateY(80px);background-color:green;");
  Flush();
  auto* range = scroll->fragment_impl()->scroll_info_.get();
  ASSERT_NE(range, nullptr);
  EXPECT_FLOAT_EQ(range->height, 160);
  EXPECT_FLOAT_EQ(range->width, 100);

  // No layout pass is needed to extend or contract the visual overflow.
  target->SetStyle(kPropertyIDTransform, lepus::Value("translateY(120px)"));
  Flush(false);
  manager->Repaint();
  EXPECT_FLOAT_EQ(range->height, 200);
  target->SetStyle(kPropertyIDTransform, lepus::Value("translateY(-60px)"));
  Flush(false);
  manager->Repaint();
  EXPECT_FLOAT_EQ(range->height, 80);

  // Combine transforms in the scrollport's coordinates, including the origin.
  wrapper->SetRawInlineStyles(
      "width:100px;height:80px;overflow:visible;"
      "transform:scale(2);transform-origin:0px 0px;");
  target->SetStyle(kPropertyIDTop, lepus::Value("20px"));
  target->SetStyle(kPropertyIDTransform, lepus::Value("translateY(10px)"));
  Flush();
  EXPECT_FLOAT_EQ(range->width, 200);
  EXPECT_FLOAT_EQ(range->height, 220);
  wrapper->SetStyle(kPropertyIDOverflow, lepus::Value("hidden"));
  Flush();
  EXPECT_FLOAT_EQ(range->height, 160);
}

TEST_F(FragmentPositionTest, CapturedFixedPaintsInNativeScrollContent) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles(
      "transform:translateX(0px);width:100px;height:80px;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto wrapper = Box(scroll.get(), "static");
  auto fixed = Box(wrapper.get(), "fixed");
  fixed->SetStyle(kPropertyIDTop, lepus::Value("80px"));
  fixed->SetStyle(kPropertyIDLeft, lepus::Value("0px"));
  fixed->SetStyle(kPropertyIDBackgroundColor, lepus::Value("green"));
  fixed->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  Flush();

  // The stacking context and containing block agree. A flattened box would
  // paint in the scroll host's background, outside its moving content node.
  ASSERT_EQ(fixed->fragment_impl()->fragment_parent(), scroll->fragment_impl());
  EXPECT_EQ(fixed->slnode()->ScrollClipParentId(), scroll->impl_id());
  EXPECT_EQ(fixed->fragment_impl()->scroll_info_, nullptr);
  ASSERT_TRUE(fixed->fragment_impl()->has_platform_renderer_);
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  auto* list = platform->GetDisplayListForRenderer(fixed->impl_id());
  ASSERT_NE(list, nullptr);
  size_t count = 0;
  EXPECT_EQ(list->GetScrollParents(count), nullptr);
  EXPECT_EQ(count, 0u);
  auto* source = platform->renderers_.at(scroll->impl_id()).get();
  source->UpdateScrollOffset(0, 80);
  EXPECT_EQ(Hit(20, 20), fixed->impl_id());
}

// A positive stacking level escapes both scroll hosts for painting, but the
// two scrollports still clip it. Compare with a sibling above normal content.
TEST_F(FragmentPositionTest, NestedScrollHitsFollowBothViewportsAndPaintOrder) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto wrapper = Box(page.get(), "static");
  wrapper->SetRawInlineStyles(
      "width:300px;height:300px;transform:translate(10px,10px);"
      "display:flex;flex-direction:column;");
  auto outer = manager->CreateFiberScrollView(base::String("scroll-view"));
  outer->SetRawInlineStyles(
      "position:relative;width:300px;height:200px;border:1px solid blue;");
  outer->SetAttribute("scroll-y", lepus::Value(true));
  wrapper->InsertNode(outer);
  auto inner = manager->CreateFiberScrollView(base::String("scroll-view"));
  inner->SetRawInlineStyles(
      "position:relative;top:400px;width:100px;height:300px;"
      "border:1px solid red;");
  inner->SetAttribute("scroll-y", lepus::Value(true));
  outer->InsertNode(inner);
  auto yellow = Box(inner.get(), "relative");
  yellow->SetRawInlineStyles(
      "position:relative;top:20px;left:20px;width:50px;height:50px;z-index:1;");
  auto red = Box(inner.get(), "static");
  red->SetRawInlineStyles("position:static;width:50px;height:50px;");
  auto tail = Box(inner.get(), "static");
  tail->SetStyle(kPropertyIDHeight, lepus::Value("1000px"));
  auto black = Box(wrapper.get(), "relative");
  black->SetRawInlineStyles(
      "position:relative;top:-180px;width:100px;height:100px;");
  yellow->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  black->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  Flush();
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  auto* outer_host = platform->renderers_.at(outer->impl_id()).get();
  auto* inner_host = platform->renderers_.at(inner->impl_id()).get();
  EXPECT_EQ(Hit(45, 50), black->impl_id());
  outer_host->UpdateScrollOffset(0, 240);
  EXPECT_EQ(Hit(45, 205), yellow->impl_id());
  EXPECT_NE(Hit(45, 210), yellow->impl_id());
  outer_host->UpdateScrollOffset(0, 400);
  EXPECT_EQ(Hit(45, 50), yellow->impl_id());
  EXPECT_NE(Hit(45, 16), yellow->impl_id());
  inner_host->UpdateScrollOffset(0, 40);
  EXPECT_EQ(Hit(45, 50), black->impl_id());
  EXPECT_EQ(Hit(45, 16), yellow->impl_id());
  EXPECT_NE(Hit(45, 11), yellow->impl_id());
  outer_host->UpdateScrollOffset(0, 420);
  inner_host->UpdateScrollOffset(0, 0);
  EXPECT_EQ(Hit(45, 50), yellow->impl_id());
  EXPECT_EQ(Hit(45, 16), yellow->impl_id());
  outer_host->UpdateScrollOffset(0, 502);
  EXPECT_EQ(Hit(45, 50), black->impl_id());
  outer_host->UpdateScrollOffset(0, 400);
  EXPECT_EQ(Hit(45, 50), yellow->impl_id());
  outer_host->UpdateScrollOffset(0, 0);
  EXPECT_EQ(Hit(45, 50), black->impl_id());
}

TEST_F(FragmentPositionTest, BorderedScrollKeepsProjectedSiblingOnOuterOffset) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto outer = manager->CreateFiberScrollView(base::String("scroll-view"));
  outer->SetRawInlineStyles(
      "position:relative;width:120px;height:80px;border:4px solid blue;");
  outer->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(outer);
  auto inner = manager->CreateFiberScrollView(base::String("scroll-view"));
  inner->SetRawInlineStyles("width:100px;height:160px;border:2px solid red;");
  inner->SetAttribute("scroll-y", lepus::Value(true));
  outer->InsertNode(inner);
  auto child = Box(inner.get(), "absolute");
  child->SetRawInlineStyles(
      "position:absolute;top:20px;left:20px;width:40px;height:40px;z-index:1;");
  child->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  Flush();
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  auto* list = platform->GetDisplayListForRenderer(inner->impl_id());
  ASSERT_NE(list, nullptr);
  size_t count = 0;
  list->GetScrollParents(count);
  EXPECT_EQ(count, GetOSType() == OSType::kAndroid ? 0u : 1u);
  list = platform->GetDisplayListForRenderer(child->impl_id());
  ASSERT_NE(list, nullptr);
  auto* parents = list->GetScrollParents(count);
  ASSERT_EQ(count, 1u);
  EXPECT_EQ(parents[0].id, outer->impl_id());
  EXPECT_EQ(parents[0].mode, ScrollParent::Mode::kFollow);
  platform->renderers_.at(outer->impl_id())->UpdateScrollOffset(0, 30);
  platform->renderers_.at(inner->impl_id())->UpdateScrollOffset(0, 40);
  EXPECT_EQ(Hit(28, 12), child->impl_id());
  EXPECT_NE(Hit(28, 2), child->impl_id());
}

TEST_F(FragmentPositionTest, RotatedScrollViewKeepsOuterClipOnHost) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto outer = manager->CreateFiberScrollView(base::String("scroll-view"));
  outer->SetRawInlineStyles("width:80px;height:80px;");
  outer->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(outer);
  auto inner = manager->CreateFiberScrollView(base::String("scroll-view"));
  inner->SetRawInlineStyles(
      "width:80px;height:80px;border-radius:20px;"
      "transform:rotate(26deg);");
  inner->SetAttribute("scroll-y", lepus::Value(true));
  outer->InsertNode(inner);
  auto child = Box(inner.get(), "fixed");
  child->SetStyle(kPropertyIDZIndex, lepus::Value(2));
  Flush();
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  // The rounded content follows the inner viewport. The outer viewport
  // belongs in the parent's coordinate system, before the CSS rotation.
  auto* list = platform->GetDisplayListForRenderer(inner->impl_id());
  ASSERT_TRUE(list);
  bool self_only = true;
  size_t count = 0;
  const auto* clips = list->GetScrollParents(count, &self_only);
  ASSERT_EQ(count, 1u);
  EXPECT_FALSE(self_only);
  EXPECT_EQ(clips[0].id, outer->impl_id());
  list = platform->GetDisplayListForRenderer(child->impl_id());
  ASSERT_TRUE(list);
  clips = list->GetScrollParents(count);
  ASSERT_EQ(count, 3u);
  EXPECT_EQ(clips[0].mode, ScrollParent::Mode::kClipOnly);
  EXPECT_EQ(clips[0].id, inner->impl_id());
  EXPECT_EQ(clips[1].mode, ScrollParent::Mode::kRadiiX);
  EXPECT_EQ(clips[2].mode, ScrollParent::Mode::kRadiiY);
}

TEST_F(FragmentPositionTest, NestedScrollRebindsAcrossAnAutoStackingLevel) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto outer = manager->CreateFiberScrollView(base::String("scroll-view"));
  outer->SetRawInlineStyles(
      "position:relative;width:100px;height:100px;overflow:hidden;");
  outer->SetAttribute("scroll-x", lepus::Value(true));
  page->InsertNode(outer);
  auto inner = manager->CreateFiberScrollView(base::String("scroll-view"));
  inner->SetRawInlineStyles(
      "position:absolute;left:80px;top:10px;width:100px;height:60px;"
      "overflow:hidden;");
  inner->SetAttribute("scroll-y", lepus::Value(true));
  outer->InsertNode(inner);
  auto moving = Box(inner.get(), "absolute");
  moving->SetStyle(kPropertyIDTop, lepus::Value("80px"));
  moving->SetStyle(kPropertyIDLeft, lepus::Value("0px"));
  moving->SetStyle(kPropertyIDZIndex, lepus::Value(2));
  moving->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  auto fixed = Box(inner.get(), "fixed");
  fixed->SetStyle(kPropertyIDLeft, lepus::Value("115px"));
  fixed->SetStyle(kPropertyIDTop, lepus::Value("101px"));
  fixed->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  Flush();

  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  auto* x = platform->renderers_.at(outer->impl_id()).get();
  auto* y = platform->renderers_.at(inner->impl_id()).get();
  x->UpdateScrollOffset(40, 0);
  y->UpdateScrollOffset(0, 50);
  const auto check = [&] {
    EXPECT_EQ(Hit(60, 50), moving->impl_id());
    EXPECT_NE(Hit(110, 50), moving->impl_id());
    EXPECT_NE(Hit(60, 75), moving->impl_id());
    EXPECT_EQ(Hit(130, 110), fixed->impl_id());
  };
  auto* list = platform->GetDisplayListForRenderer(moving->impl_id());
  ASSERT_NE(list, nullptr);
  size_t count = 0;
  const auto* parents = list->GetScrollParents(count);
  ASSERT_EQ(count, 2u);
  EXPECT_EQ(parents[0].id, inner->impl_id());
  EXPECT_EQ(parents[1].id, outer->impl_id());
  EXPECT_EQ(parents[0].mode, ScrollParent::Mode::kFollow);
  EXPECT_EQ(parents[1].mode, ScrollParent::Mode::kFollow);
  check();

  // The inner scroll now paints both boxes. The fixed box cancels both
  // offsets, while its sibling inherits them and needs just the two clips.
  inner->SetStyle(kPropertyIDZIndex, lepus::Value(0));
  Flush(false);
  manager->Repaint();
  ASSERT_EQ(fixed->fragment_impl()->fragment_parent(), inner->fragment_impl());
  ASSERT_EQ(moving->fragment_impl()->fragment_parent(), inner->fragment_impl());
  parents = list->GetScrollParents(count);
  ASSERT_EQ(count, 2u);
  EXPECT_EQ(parents[0].mode, ScrollParent::Mode::kClipOnly);
  EXPECT_EQ(parents[1].mode, ScrollParent::Mode::kClipOnly);
  check();
  x->UpdateScrollOffset(70, 0);
  y->UpdateScrollOffset(0, 70);
  EXPECT_EQ(Hit(20, 30), moving->impl_id());
  EXPECT_EQ(Hit(130, 110), fixed->impl_id());

  inner->SetStyle(kPropertyIDZIndex, lepus::Value("auto"));
  Flush(false);
  manager->Repaint();
  EXPECT_EQ(moving->fragment_impl()->fragment_parent(), page->fragment_impl());
  EXPECT_EQ(fixed->fragment_impl()->fragment_parent(), page->fragment_impl());
  EXPECT_EQ(Hit(20, 30), moving->impl_id());
  EXPECT_EQ(Hit(130, 110), fixed->impl_id());
}

TEST_F(FragmentPositionTest, AbsoluteOverflowSkipsAnInterveningClip) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles("width:100px;height:80px;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto anchor = Box(scroll.get(), "relative");
  anchor->SetStyle(kPropertyIDOverflow, lepus::Value("visible"));
  auto clip = Box(anchor.get(), "static");
  clip->SetStyle(kPropertyIDOverflow, lepus::Value("hidden"));
  auto positioned = Box(clip.get(), "absolute");
  positioned->SetStyle(kPropertyIDTop, lepus::Value("80px"));
  Flush();
  auto* range = scroll->fragment_impl()->scroll_info_.get();
  ASSERT_NE(range, nullptr);
  ASSERT_EQ(positioned->slnode()->ScrollClipParentId(), scroll->impl_id());
  EXPECT_FLOAT_EQ(range->height, 160);
  clip->SetStyle(kPropertyIDPosition, lepus::Value("relative"));
  Flush();
  ASSERT_EQ(positioned->slnode()->ScrollClipParentId(), clip->impl_id());
  EXPECT_FLOAT_EQ(range->height, 80);
}

TEST_F(FragmentPositionTest, ScrollRangeSeparatesFlowSpaceAndVisualOverflow) {
  page->SetRawInlineStyles("width:420px;height:380px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles(
      "position:relative;width:270px;height:180px;border-style:solid;"
      "border-width:3px 6px 7px 4px;padding:10px 20px 30px 40px;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto child = Box(scroll.get(), "static");
  child->SetRawInlineStyles(
      "width:310px;height:250px;margin:7px 5px 11px 13px;flex-shrink:0;");
  auto check = [&](float width, float height) {
    Flush();
    manager->Repaint();
    const auto* range = scroll->fragment_impl()->scroll_info_.get();
    ASSERT_TRUE(range);
    // Native hosts add trailing padding and subtract the full border-box
    // size when scrolling. CSS scrollWidth/Height exclude both borders.
    EXPECT_FLOAT_EQ(range->width + 20 - 4 - 6, width);
    EXPECT_FLOAT_EQ(range->height + 30 - 3 - 7, height);
  };
  // Leading padding + start margin + size + end margin + trailing padding.
  check(40 + 13 + 310 + 5 + 20, 10 + 7 + 250 + 11 + 30);
  child->SetStyle(kPropertyIDPosition, lepus::Value("relative"));
  child->SetStyle(kPropertyIDLeft, lepus::Value("-70px"));
  child->SetStyle(kPropertyIDTop, lepus::Value("-100px"));
  check(388, 308);
  child->SetStyle(kPropertyIDLeft, lepus::Value("25%"));
  child->SetStyle(kPropertyIDTop, lepus::Value("70px"));
  // 25% of the 200px content width. Only the displaced border box overflows.
  check(40 + 13 + 50 + 310, 10 + 7 + 70 + 250);
  child->SetStyle(kPropertyIDPosition, lepus::Value("absolute"));
  child->SetStyle(kPropertyIDLeft, lepus::Value("20px"));
  child->SetStyle(kPropertyIDTop, lepus::Value("30px"));
  check(20 + 13 + 310, 30 + 7 + 250);
  child->SetStyle(kPropertyIDTransform, lepus::Value("translate(80px,50px)"));
  check(343 + 80, 287 + 50);
  child->SetStyle(kPropertyIDTransform, lepus::Value("translate(-80px,-50px)"));
  check(343, 287);
  child->SetStyle(kPropertyIDPosition, lepus::Value("static"));
  child->SetStyle(kPropertyIDTransform, lepus::Value("none"));
  child->SetStyle(kPropertyIDMarginRight, lepus::Value("-40px"));
  child->SetStyle(kPropertyIDMarginBottom, lepus::Value("-50px"));
  check(40 + 13 + 310, 10 + 7 + 250);
}

TEST_F(FragmentPositionTest, ScrollRangeTracksContainingBlockAndShrink) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles(
      "position:relative;z-index:0;width:100px;height:80px;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto wrapper = Box(scroll.get(), "static");
  auto target = Box(wrapper.get(), "absolute");
  target->SetStyle(kPropertyIDTop, lepus::Value("100px"));
  target->SetStyle(kPropertyIDLeft, lepus::Value("20px"));
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  auto check = [&](float width, float height) {
    Flush();
    manager->Repaint();
    auto* list = platform->GetDisplayListForRenderer(scroll->impl_id());
    ASSERT_NE(list, nullptr);
    const auto items = CollectDisplayListItems(*list);
    ASSERT_FALSE(items.empty());
    ASSERT_EQ(items.front().type, DisplayListOpType::kBegin);
    const auto& begin = items.front().payload.begin;
    EXPECT_TRUE(begin.is_scroll_container);
    EXPECT_FLOAT_EQ(begin.scroll_content_width, width);
    EXPECT_FLOAT_EQ(begin.scroll_content_height, height);
  };
  check(120, 180);
  target->SetStyle(kPropertyIDPosition, lepus::Value("fixed"));
  check(100, 80);
  scroll->SetStyle(kPropertyIDTransform, lepus::Value("translateX(0px)"));
  check(120, 180);
  target->SetStyle(kPropertyIDDisplay, lepus::Value("none"));
  check(100, 80);
  wrapper->SetStyle(kPropertyIDDisplay, lepus::Value("none"));
  check(0, 0);
}

TEST_F(FragmentDrawTest,
       ImplicitRelativeScrollViewKeepsNativeRangeAndFixedPage) {
  auto page = manager->CreateFiberPage("0", 0);
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles("width:100px;height:80px;z-index:1;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto child = manager->CreateFiberView();
  child->SetRawInlineStyles("width:100px;height:160px;");
  scroll->InsertNode(child);
  auto fixed = manager->CreateFiberView();
  fixed->SetRawInlineStyles("position:fixed;top:20px;width:50px;height:10px;");
  child->InsertNode(fixed);
  page->FlushActionsAsRoot();
  manager->UpdateDirtyStackingContexts();
  page->Layout(std::make_shared<PipelineOptions>());
  manager->Repaint();
  EXPECT_EQ(child->computed_css_style()->GetPosition(),
            starlight::PositionType::kRelative);
  EXPECT_EQ(child->fragment_impl()->fragment_parent(), scroll->fragment_impl());
  EXPECT_EQ(fixed->fragment_impl()->fragment_parent(), page->fragment_impl());
  EXPECT_EQ(scroll->fragment_impl()->scroll_info_, nullptr);
  EXPECT_EQ(child->fragment_impl()->scroll_info_, nullptr);
  EXPECT_EQ(fixed->fragment_impl()->scroll_info_, nullptr);
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  auto* list = platform->GetDisplayListForRenderer(scroll->impl_id());
  ASSERT_NE(list, nullptr);
  const auto items = CollectDisplayListItems(*list);
  ASSERT_FALSE(items.empty());
  EXPECT_FALSE(items.front().payload.begin.is_scroll_container);
}

TEST_F(FragmentPositionTest,
       ViewportFixedCancelsNativeScrollOnlyInsideContext) {
  page->SetRawInlineStyles("width:300px;height:300px;");
  auto scroll = manager->CreateFiberScrollView(base::String("scroll-view"));
  scroll->SetRawInlineStyles(
      "position:relative;z-index:0;width:100px;height:40px;overflow:hidden;");
  scroll->SetAttribute("scroll-y", lepus::Value(true));
  page->InsertNode(scroll);
  auto content = Box(scroll.get(), "static");
  content->SetStyle(kPropertyIDHeight, lepus::Value("200px"));
  content->SetStyle(kPropertyIDBackgroundColor, lepus::Value("green"));
  content->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  auto fixed = Box(content.get(), "fixed");
  fixed->SetStyle(kPropertyIDWidth, lepus::Value("60px"));
  fixed->SetStyle(kPropertyIDTop, lepus::Value("0px"));
  fixed->SetStyle(kPropertyIDLeft, lepus::Value("0px"));
  fixed->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  Flush();
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  manager->Repaint();
  ASSERT_EQ(fixed->fragment_impl()->fragment_parent(), scroll->fragment_impl());
  auto* list = platform->GetDisplayListForRenderer(fixed->impl_id());
  ASSERT_NE(list, nullptr);
  size_t count = 0;
  auto* parents = list->GetScrollParents(count);
  ASSERT_EQ(count, 1u);
  EXPECT_EQ(parents[0].id, scroll->impl_id());
  EXPECT_EQ(parents[0].mode, ScrollParent::Mode::kCompensate);
  auto* source = platform->renderers_.at(scroll->impl_id()).get();
  auto* sibling_list = platform->GetDisplayListForRenderer(content->impl_id());
  ASSERT_NE(sibling_list, nullptr);
  auto* clips = sibling_list->GetScrollParents(count);
  ASSERT_NE(clips, nullptr);
  ASSERT_EQ(count, 1u);
  EXPECT_EQ(clips[0].mode, ScrollParent::Mode::kClipOnly);
  source->UpdateScrollOffset(0, 90);
  EXPECT_EQ(Hit(20, 65), fixed->impl_id());
  EXPECT_EQ(Hit(75, 20), content->impl_id());
  EXPECT_NE(Hit(75, 65), content->impl_id());
  EXPECT_EQ(Hit(20, 40), fixed->impl_id());

  scroll->SetStyle(kPropertyIDTransform, lepus::Value("translateX(0px)"));
  Flush();
  manager->Repaint();
  EXPECT_EQ(fixed->slnode()->ScrollClipParentId(), scroll->impl_id());
  EXPECT_EQ(list->GetScrollParents(count), nullptr);
  EXPECT_EQ(count, 0u);
  EXPECT_EQ(sibling_list->GetScrollParents(count), nullptr);
  EXPECT_NE(Hit(20, 40), fixed->impl_id());
  source->UpdateScrollOffset(0, 0);
  EXPECT_EQ(Hit(20, 40), fixed->impl_id());
}

TEST_F(FragmentPositionTest, DynamicContainingBlockUpdatesPaintAndHitTest) {
  page->SetRawInlineStyles("width:300px;height:200px;");
  auto outer = Box(page.get(), "absolute");
  outer->SetStyle(kPropertyIDLeft, lepus::Value("15px"));
  outer->SetStyle(kPropertyIDTop, lepus::Value("20px"));
  auto inner = Box(outer.get(), "static");
  inner->SetStyle(kPropertyIDMarginLeft, lepus::Value("30px"));
  inner->SetStyle(kPropertyIDMarginTop, lepus::Value("20px"));
  inner->SetStyle(kPropertyIDWidth, lepus::Value("50px"));
  inner->SetStyle(kPropertyIDHeight, lepus::Value("40px"));
  auto target = manager->CreateFiberView();
  target->SetRawInlineStyles(
      "position:absolute;left:0;top:0;width:100%;height:100%;"
      "background-color:green;");
  target->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  inner->InsertNode(target);

  auto check = [&](Element* container, float width, bool covers_corner) {
    Flush();
    manager->Repaint();
    EXPECT_EQ(target->slnode()->ContainingBlockEstablisher(),
              container->slnode());
    EXPECT_FLOAT_EQ(
        target->fragment_impl()->LayoutResult().layout_result.size_.width_,
        width);
    EXPECT_EQ(Hit(55, 50), target->impl_id());
    EXPECT_EQ(Hit(20, 25) == target->impl_id(), covers_corner);
    EXPECT_NE(Hit(120, 105), target->impl_id());
  };
  check(outer.get(), 100, true);
  inner->SetStyle(kPropertyIDPosition, lepus::Value("relative"));
  check(inner.get(), 50, false);
  inner->SetStyle(kPropertyIDPosition, lepus::Value("static"));
  check(outer.get(), 100, true);
}

// WPT css/css-flexbox/flexbox-paint-ordering-003.html.
TEST_F(FragmentPositionTest, FlexOrderOnlyAffectsInFlowItemsAndTheirSubtrees) {
  auto flex = Box(page.get(), "relative");
  flex->SetStyle(kPropertyIDDisplay, lepus::Value("flex"));
  auto first = Box(flex.get(), "absolute");
  auto second = Box(flex.get(), "absolute");
  first->SetStyle(kPropertyIDOrder, lepus::Value(10));
  second->SetStyle(kPropertyIDOrder, lepus::Value(5));
  auto a = Box(first.get(), "absolute");
  auto b = Box(second.get(), "absolute");
  a->SetStyle(kPropertyIDZIndex, lepus::Value(2));
  b->SetStyle(kPropertyIDZIndex, lepus::Value(2));
  auto check = [&](Element* earlier, Element* later, Element* earlier_child,
                   Element* later_child) {
    Flush();
    EXPECT_TRUE(flex->fragment_impl()->children_.empty());
    EXPECT_THAT(page->fragment_impl()->children_,
                ::testing::ElementsAre(
                    flex->fragment_impl(), earlier->fragment_impl(),
                    later->fragment_impl(), earlier_child->fragment_impl(),
                    later_child->fragment_impl()));
  };
  check(first.get(), second.get(), a.get(), b.get());
  first->SetStyle(kPropertyIDPosition, lepus::Value("relative"));
  second->SetStyle(kPropertyIDPosition, lepus::Value("relative"));
  check(second.get(), first.get(), b.get(), a.get());
  first->SetStyle(kPropertyIDOrder, lepus::Value(-1));
  check(first.get(), second.get(), a.get(), b.get());
}

TEST_F(FragmentPositionTest, ContentsHasNoPaintBoxOrStackingBoundary) {
  auto container = Box(page.get(), "absolute");
  container->SetStyle(kPropertyIDLeft, lepus::Value("15px"));
  auto wrapper = Box(container.get(), "relative");
  wrapper->SetStyle(kPropertyIDDisplay, lepus::Value("contents"));
  wrapper->SetStyle(kPropertyIDZIndex, lepus::Value(5));
  wrapper->SetStyle(kPropertyIDMarginTop, lepus::Value("12px"));
  auto flow = Box(wrapper.get(), "static");
  auto target = Box(wrapper.get(), "absolute");
  target->SetStyle(kPropertyIDLeft, lepus::Value("7px"));
  target->SetStyle(kPropertyIDZIndex, lepus::Value(1));

  auto check = [&]() {
    Flush();
    EXPECT_EQ(flow->fragment_impl()->fragment_parent(),
              container->fragment_impl());
    EXPECT_EQ(target->fragment_impl()->fragment_parent(),
              page->fragment_impl());
    EXPECT_EQ(target->slnode()->ContainingBlockEstablisher(),
              container->slnode());
    EXPECT_FLOAT_EQ(target->fragment_impl()->drawing_offset_[0], 22.f);
    EXPECT_FALSE(wrapper->fragment_impl()->was_stacking_context());
  };
  check();
  wrapper->SetStyle(kPropertyIDDisplay, lepus::Value("flex"));
  Flush();
  EXPECT_EQ(flow->fragment_impl()->fragment_parent(), wrapper->fragment_impl());
  EXPECT_EQ(target->fragment_impl()->fragment_parent(),
            wrapper->fragment_impl());
  EXPECT_EQ(target->slnode()->ContainingBlockEstablisher(), wrapper->slnode());
  EXPECT_FLOAT_EQ(target->fragment_impl()->drawing_offset_[0], 7.f);
  wrapper->SetStyle(kPropertyIDDisplay, lepus::Value("contents"));
  check();
}

TEST_F(FragmentPositionTest, NegativeLevelMovesOnOpacityWithoutLayout) {
  page->SetRawInlineStyles("width:200px;height:200px;");
  auto wrapper = Box(page.get(), "static");
  wrapper->SetStyle(kPropertyIDBackgroundColor, lepus::Value("green"));
  wrapper->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  auto target = Box(wrapper.get(), "absolute");
  target->SetStyle(kPropertyIDZIndex, lepus::Value(-1));
  target->SetStyle(kPropertyIDBackgroundColor, lepus::Value("red"));
  target->SetAttribute("minimum-touch-target-size", lepus::Value(0.f));
  Flush();
  manager->Repaint();
  EXPECT_EQ(Hit(10, 10), wrapper->impl_id());

  wrapper->SetStyle(kPropertyIDOpacity, lepus::Value(0.2));
  Flush(false);
  manager->Repaint();
  EXPECT_EQ(Hit(10, 10), target->impl_id());
  wrapper->SetStyle(kPropertyIDOpacity, lepus::Value(1.0));
  Flush(false);
  manager->Repaint();
  EXPECT_EQ(Hit(10, 10), wrapper->impl_id());
}

TEST_F(FragmentPositionTest, PlatformChildMovesInsideCachedStaticContext) {
  auto context = Box(page.get(), "static");
  context->SetStyle(kPropertyIDMarginLeft, lepus::Value("30px"));
  context->SetStyle(kPropertyIDOpacity, lepus::Value(0.8));
  auto child = Box(context.get(), "absolute");
  child->SetStyle(kPropertyIDOpacity, lepus::Value(0.7));
  child->SetStyle(kPropertyIDLeft, lepus::Value("10px"));
  child->SetStyle(kPropertyIDTop, lepus::Value("3px"));
  auto* platform = static_cast<NativeMockPaintingContext*>(
                       manager->painting_context()->impl())
                       ->GetNativePlatformRef();
  auto check = [&](float x) {
    Flush();
    manager->Repaint();
    const auto* list = platform->GetDisplayListForRenderer(context->impl_id());
    ASSERT_NE(list, nullptr);
    const auto items = CollectDisplayListItems(*list);
    auto view = std::find_if(items.begin(), items.end(), [&](const auto& item) {
      return item.type == DisplayListOpType::kDrawView &&
             item.payload.draw_view.view_id == child->impl_id();
    });
    ASSERT_NE(view, items.end());
    EXPECT_FLOAT_EQ(view->payload.draw_view.offset_x, x);
  };
  check(-20.f);
  child->SetStyle(kPropertyIDLeft, lepus::Value("42px"));
  check(12.f);
  context->SetStyle(kPropertyIDMarginLeft, lepus::Value("50px"));
  check(-8.f);
}

TEST_F(FragmentPositionTest, FlexItemsAcrossContentsShareOrder) {
  auto flex = Box(page.get(), "relative");
  flex->SetStyle(kPropertyIDDisplay, lepus::Value("flex"));
  auto contents = Box(flex.get(), "static");
  contents->SetStyle(kPropertyIDDisplay, lepus::Value("contents"));
  auto first = Box(contents.get(), "relative");
  auto last = Box(contents.get(), "relative");
  auto middle = Box(flex.get(), "relative");
  first->SetStyle(kPropertyIDOrder, lepus::Value(-2));
  middle->SetStyle(kPropertyIDOrder, lepus::Value(1));
  last->SetStyle(kPropertyIDOrder, lepus::Value(3));
  Flush();
  const auto& children = page->fragment_impl()->children_;
  auto index = [&](const auto& child) {
    return std::find(children.begin(), children.end(), child->fragment_impl());
  };
  EXPECT_LT(index(first), index(middle));
  EXPECT_LT(index(middle), index(last));
}

#endif  // LYNX_ENABLE_WEB_POSITIONING

TEST_F(FragmentDrawTest, ZIndexChangeKeepsLayerOffsetWithoutRelayout) {
  auto page = manager->CreateFiberPage("0", 0);
  auto outer = manager->CreateFiberView();
  auto inner = manager->CreateFiberView();
  auto layer = manager->CreateFiberView();
  layer->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  page->InsertNode(outer);
  outer->InsertNode(inner);
  inner->InsertNode(layer);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* outer_fragment = outer->fragment_impl();
  auto* inner_fragment = inner->fragment_impl();
  auto* layer_fragment = layer->fragment_impl();
  ASSERT_NE(page_fragment, nullptr);
  ASSERT_NE(outer_fragment, nullptr);
  ASSERT_NE(inner_fragment, nullptr);
  ASSERT_NE(layer_fragment, nullptr);
  ASSERT_EQ(layer_fragment->fragment_parent(), page_fragment);
  ASSERT_EQ(layer_fragment->fragment_from_element_parent(), inner_fragment);

  auto set_layout = [](Element* element, Fragment* fragment, float left,
                       float top) {
    element->left_ = left;
    element->top_ = top;
    starlight::LayoutResultForRendering layout;
    layout.offset_ = starlight::FloatPoint(left, top);
    layout.size_ = FloatSize(100.f, 40.f);
    fragment->UpdateLayout(layout);
  };
  set_layout(page.get(), page_fragment, 0.f, 0.f);
  set_layout(outer.get(), outer_fragment, 32.f, 7.f);
  set_layout(inner.get(), inner_fragment, 31.f, 11.f);
  set_layout(layer.get(), layer_fragment, 3.f, 5.f);
  page_fragment->UpdateLayout(0.f, 0.f);

  auto expect_layer_offset = [&](bool folded_into_layout_offset) {
    DisplayListBuilder builder;
    page_fragment->DrawChildren(builder);
    auto items = CollectDisplayListItems(builder.Build());
    auto it = std::find_if(items.begin(), items.end(), [&](const auto& item) {
      return item.type == DisplayListOpType::kDrawView &&
             item.payload.draw_view.view_id == layer_fragment->id();
    });
    ASSERT_NE(it, items.end());
    EXPECT_FLOAT_EQ(it->payload.draw_view.offset_x, 66.f);
    EXPECT_FLOAT_EQ(it->payload.draw_view.offset_y, 23.f);

    auto* platform_ref = static_cast<NativeMockPaintingContext*>(
                             manager->painting_context()->impl())
                             ->GetNativePlatformRef();
    const DisplayList* layer_display_list =
        platform_ref->GetDisplayListForRenderer(layer_fragment->id());
    ASSERT_NE(layer_display_list, nullptr);
    const float* render_offset = layer_display_list->GetRenderOffset();
    EXPECT_FLOAT_EQ(render_offset[0], folded_into_layout_offset ? 0.f : 63.f);
    EXPECT_FLOAT_EQ(render_offset[1], folded_into_layout_offset ? 0.f : 18.f);

    DisplayListReader layer_reader(*layer_display_list);
    ASSERT_TRUE(layer_reader.HasNext());
    const auto& begin_item = layer_reader.Next();
    ASSERT_EQ(begin_item.type, DisplayListOpType::kBegin);
    EXPECT_FLOAT_EQ(begin_item.payload.begin.x,
                    folded_into_layout_offset ? 66.f : 3.f);
    EXPECT_FLOAT_EQ(begin_item.payload.begin.y,
                    folded_into_layout_offset ? 23.f : 5.f);
  };

  expect_layer_offset(true);

  auto flush_style_update = [&]() {
    page->FlushActionsAsRoot();
    auto options = std::make_shared<PipelineOptions>();
    manager->OnPatchFinish(options);
    page_fragment->Draw();
  };

  layer->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(2));
  flush_style_update();
  ASSERT_EQ(layer_fragment->fragment_parent(), page_fragment);
  ASSERT_EQ(layer_fragment->fragment_from_element_parent(), inner_fragment);
  expect_layer_offset(true);

  layer->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(0));
  flush_style_update();
  ASSERT_EQ(layer_fragment->fragment_parent(), inner_fragment);
  ASSERT_EQ(layer_fragment->fragment_from_element_parent(), nullptr);
  expect_layer_offset(false);

  layer->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  flush_style_update();
  ASSERT_EQ(layer_fragment->fragment_parent(), page_fragment);
  ASSERT_EQ(layer_fragment->fragment_from_element_parent(), inner_fragment);
  expect_layer_offset(true);
}

TEST_F(FragmentDrawTest, ZIndexCreatesLayerWithOffsetWithoutRelayout) {
  auto page = manager->CreateFiberPage("0", 0);
  auto outer = manager->CreateFiberView();
  auto inner = manager->CreateFiberView();
  auto layer = manager->CreateFiberView();
  page->InsertNode(outer);
  outer->InsertNode(inner);
  inner->InsertNode(layer);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* outer_fragment = outer->fragment_impl();
  auto* inner_fragment = inner->fragment_impl();
  auto* layer_fragment = layer->fragment_impl();
  ASSERT_FALSE(layer_fragment->has_platform_renderer_);

  auto set_layout = [](Element* element, Fragment* fragment, float left,
                       float top) {
    element->left_ = left;
    element->top_ = top;
    starlight::LayoutResultForRendering layout;
    layout.offset_ = starlight::FloatPoint(left, top);
    layout.size_ = FloatSize(100.f, 40.f);
    fragment->UpdateLayout(layout);
  };
  set_layout(page.get(), page_fragment, 0.f, 0.f);
  set_layout(outer.get(), outer_fragment, 32.f, 7.f);
  set_layout(inner.get(), inner_fragment, 31.f, 11.f);
  set_layout(layer.get(), layer_fragment, 3.f, 5.f);
  page_fragment->UpdateLayout(0.f, 0.f);

  auto* native_context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  native_context->display_list_batch_sizes.clear();
  native_context->display_list_batch_capacities.clear();
  layer->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  page->FlushActionsAsRoot();
  auto update_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(update_options);
  manager->Repaint();
  EXPECT_THAT(native_context->display_list_batch_sizes,
              ::testing::ElementsAre(2u));
  EXPECT_THAT(native_context->display_list_batch_capacities,
              ::testing::ElementsAre(2u));
  ASSERT_TRUE(layer_fragment->has_platform_renderer_);
  ASSERT_EQ(layer_fragment->fragment_parent(), page_fragment);
  ASSERT_EQ(layer_fragment->fragment_from_element_parent(), inner_fragment);

  DisplayListBuilder builder;
  page_fragment->DrawChildren(builder);
  auto items = CollectDisplayListItems(builder.Build());
  auto view_it =
      std::find_if(items.begin(), items.end(), [&](const auto& item) {
        return item.type == DisplayListOpType::kDrawView &&
               item.payload.draw_view.view_id == layer_fragment->id();
      });
  ASSERT_NE(view_it, items.end());
  EXPECT_FLOAT_EQ(view_it->payload.draw_view.offset_x, 66.f);
  EXPECT_FLOAT_EQ(view_it->payload.draw_view.offset_y, 23.f);

  auto* platform_ref = static_cast<NativeMockPaintingContext*>(
                           manager->painting_context()->impl())
                           ->GetNativePlatformRef();
  const DisplayList* layer_display_list =
      platform_ref->GetDisplayListForRenderer(layer_fragment->id());
  ASSERT_NE(layer_display_list, nullptr);
  EXPECT_FLOAT_EQ(layer_display_list->GetRenderOffset()[0], 0.f);
  EXPECT_FLOAT_EQ(layer_display_list->GetRenderOffset()[1], 0.f);
  DisplayListReader layer_reader(*layer_display_list);
  ASSERT_TRUE(layer_reader.HasNext());
  const auto& begin_item = layer_reader.Next();
  ASSERT_EQ(begin_item.type, DisplayListOpType::kBegin);
  EXPECT_FLOAT_EQ(begin_item.payload.begin.x, 66.f);
  EXPECT_FLOAT_EQ(begin_item.payload.begin.y, 23.f);
}

TEST_F(FragmentDrawTest, ZIndexFlattenImageAndTextIncludeAncestorOffset) {
  auto page = manager->CreateFiberPage("0", 0);
  auto outer = manager->CreateFiberView();
  auto image = manager->CreateFiberImage("image");
  auto text = manager->CreateFiberText("text");
  image->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  text->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(2));
  page->InsertNode(outer);
  outer->InsertNode(image);
  outer->InsertNode(text);
  page->FlushActionsAsRoot();

  auto* page_fragment = page->fragment_impl();
  auto* outer_fragment = outer->fragment_impl();
  auto* image_fragment = image->fragment_impl();
  auto* text_fragment = text->fragment_impl();
  ASSERT_TRUE(image->TendToFlatten());
  ASSERT_TRUE(text->TendToFlatten());
  ASSERT_FALSE(image_fragment->has_platform_renderer_);
  ASSERT_FALSE(text_fragment->has_platform_renderer_);
  ASSERT_EQ(image_fragment->fragment_parent(), page_fragment);
  ASSERT_EQ(text_fragment->fragment_parent(), page_fragment);

  auto set_layout = [](Element* element, Fragment* fragment, float left,
                       float top) {
    element->left_ = left;
    element->top_ = top;
    starlight::LayoutResultForRendering layout;
    layout.offset_ = starlight::FloatPoint(left, top);
    layout.size_ = FloatSize(100.f, 40.f);
    fragment->UpdateLayout(layout);
  };
  set_layout(page.get(), page_fragment, 0.f, 0.f);
  set_layout(outer.get(), outer_fragment, 32.f, 7.f);
  set_layout(image.get(), image_fragment, 3.f, 5.f);
  set_layout(text.get(), text_fragment, 4.f, 6.f);
  page_fragment->UpdateLayout(0.f, 0.f);

  DisplayListBuilder builder;
  page_fragment->DrawChildren(builder);
  auto items = CollectDisplayListItems(builder.Build());
  auto find_begin = [&](int32_t id) {
    return std::find_if(items.begin(), items.end(), [&](const auto& item) {
      return item.type == DisplayListOpType::kBegin &&
             item.payload.begin.id == id;
    });
  };
  auto image_begin = find_begin(image_fragment->id());
  auto text_begin = find_begin(text_fragment->id());
  ASSERT_NE(image_begin, items.end());
  ASSERT_NE(text_begin, items.end());
  EXPECT_FLOAT_EQ(image_begin->payload.begin.x, 35.f);
  EXPECT_FLOAT_EQ(image_begin->payload.begin.y, 12.f);
  EXPECT_FLOAT_EQ(text_begin->payload.begin.x, 36.f);
  EXPECT_FLOAT_EQ(text_begin->payload.begin.y, 13.f);
}

TEST_F(FragmentDrawTest, NonZeroZIndexChangeResortsSiblings) {
  auto page = manager->CreateFiberPage("0", 0);
  auto lower = manager->CreateFiberView();
  auto higher = manager->CreateFiberView();
  lower->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  higher->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(2));
  page->InsertNode(lower);
  page->InsertNode(higher);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* lower_fragment = lower->fragment_impl();
  auto* higher_fragment = higher->fragment_impl();
  ASSERT_EQ(page_fragment->children_.size(), 2u);
  EXPECT_EQ(page_fragment->children_[0], lower_fragment);
  EXPECT_EQ(page_fragment->children_[1], higher_fragment);

  lower->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(3));
  page->FlushActionsAsRoot();
  EXPECT_TRUE(lower_fragment->NeedRestacking());
  auto update_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(update_options);
  EXPECT_FALSE(lower_fragment->NeedRestacking());
  EXPECT_EQ(lower_fragment->old_z_index(), 3);
  ASSERT_EQ(page_fragment->children_.size(), 2u);
  EXPECT_EQ(page_fragment->children_[0], higher_fragment);
  EXPECT_EQ(page_fragment->children_[1], lower_fragment);
}

TEST_F(FragmentDrawTest, ZIndexResetAndPlacementDeferredOnDetach) {
  auto page = manager->CreateFiberPage("0", 0);
  auto owner = manager->CreateFiberView();
  auto first = manager->CreateFiberView();
  auto projected = manager->CreateFiberView();
  auto descendant = manager->CreateFiberView();
  auto last = manager->CreateFiberView();
  first->SetStyle(kPropertyIDClipPath, lepus::Value("inset(1px)"));
  descendant->SetStyle(kPropertyIDZIndex, lepus::Value(2));
  page->InsertNode(owner);
  owner->InsertNode(first);
  owner->InsertNode(projected);
  owner->InsertNode(last);
  projected->InsertNode(descendant);
  page->FlushActionsAsRoot();

  auto* page_fragment = page->fragment_impl();
  auto* owner_fragment = owner->fragment_impl();
  auto* first_fragment = first->fragment_impl();
  auto* projected_fragment = projected->fragment_impl();
  auto* descendant_fragment = descendant->fragment_impl();
  first_fragment->UpdateCachedClipPath();
  StyleMap raw_clip;
  CSSParserConfigs parser_configs;
  UnitHandler::Process(kPropertyIDClipPath, lepus::Value("inset(4px)"),
                       raw_clip, parser_configs);
  first->computed_css_style()->SetValue(kPropertyIDClipPath,
                                        raw_clip.at(kPropertyIDClipPath));
  first->computed_css_style()->SetValue(
      kPropertyIDZIndex, CSSValue(lepus::Value(1), CSSValuePattern::NUMBER),
      false);
  first_fragment->UpdatePlacementZIndex();
  EXPECT_FALSE(first_fragment->cached_clip_path_.dirty);
  first->computed_css_style()->SetValue(kPropertyIDZIndex, CSSValue(), true);
  first_fragment->UpdatePlacementZIndex();

  projected->computed_css_style()->SetValue(
      kPropertyIDZIndex, CSSValue(lepus::Value(1), CSSValuePattern::NUMBER),
      false);
  projected_fragment->UpdatePlacementZIndex();
  ASSERT_EQ(projected_fragment->fragment_parent(), page_fragment);
  ASSERT_EQ(descendant_fragment->fragment_parent(), projected_fragment);

  owner->RemoveNode(projected, false);
  projected->computed_css_style()->SetValue(kPropertyIDZIndex, CSSValue(),
                                            true);
  projected_fragment->UpdatePlacementZIndex();
  page->FlushActionsAsRoot();
  EXPECT_EQ(projected_fragment->fragment_parent(), nullptr);
  EXPECT_EQ(projected_fragment->fragment_from_element_parent(), nullptr);
  EXPECT_EQ(projected_fragment->old_z_index(), 1);
  EXPECT_EQ(descendant_fragment->fragment_parent(), projected_fragment);

  owner->InsertNodeBefore(projected, last);
  page->FlushActionsAsRoot();
  EXPECT_EQ(projected_fragment->old_z_index(), 0);
  EXPECT_FALSE(projected_fragment->was_stacking_context());
  EXPECT_EQ(descendant_fragment->fragment_parent(), page_fragment);
  ASSERT_EQ(owner_fragment->children_.size(), 3u);
  EXPECT_EQ(owner_fragment->children_[0], first->fragment_impl());
  EXPECT_EQ(owner_fragment->children_[1], projected_fragment);
  EXPECT_EQ(owner_fragment->children_[2], last->fragment_impl());
}

TEST_F(FragmentDrawTest, ReinsertZIndexSubtreeKeepsFixedDescendant) {
  manager->GetConfig()->SetEnableFixedNew(true);
  manager->SetConfig(manager->GetConfig());
  auto page = manager->CreateFiberPage("0", 0);
  auto owner = manager->CreateFiberView();
  auto child = manager->CreateFiberView();
  auto fixed = manager->CreateFiberView();
  child->SetStyle(kPropertyIDZIndex, lepus::Value(9));
  fixed->SetStyle(kPropertyIDPosition, lepus::Value("fixed"));
  page->InsertNode(owner);
  owner->InsertNode(child);
  child->InsertNode(fixed);
  page->FlushActionsAsRoot();

  child->computed_css_style()->SetValue(
      kPropertyIDZIndex, CSSValue(lepus::Value(1), CSSValuePattern::NUMBER),
      false);
  child->fragment_impl()->UpdatePlacementZIndex();
  owner->RemoveNode(child, false);
  child->computed_css_style()->SetValue(
      kPropertyIDZIndex, CSSValue(lepus::Value(9), CSSValuePattern::NUMBER),
      false);
  child->fragment_impl()->UpdatePlacementZIndex();
  page->FlushActionsAsRoot();
  ASSERT_EQ(fixed->fragment_impl()->fragment_parent(), nullptr);

  owner->InsertNode(child);
  page->FlushActionsAsRoot();
  EXPECT_EQ(child->fragment_impl()->old_z_index(), 9);
  EXPECT_EQ(fixed->fragment_impl()->fragment_parent(), page->fragment_impl());
}

TEST_F(FragmentDrawTest,
       ZIndexAcrossPlatformAncestorAndStackingContextKeepsOffset) {
  auto page = manager->CreateFiberPage("0", 0);
  auto outer = manager->CreateFiberView();
  auto inner = manager->CreateFiberView();
  auto layer = manager->CreateFiberView();
  page->InsertNode(outer);
  outer->MarkAsDirectChildOfCompatibleComponent(true);
  outer->InsertNode(inner);
  inner->InsertNode(layer);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* outer_fragment = outer->fragment_impl();
  auto* inner_fragment = inner->fragment_impl();
  auto* layer_fragment = layer->fragment_impl();
  ASSERT_TRUE(outer_fragment->has_platform_renderer_);
  ASSERT_FALSE(outer->IsStackingContextNode());

  auto set_layout = [](Element* element, Fragment* fragment, float left,
                       float top) {
    element->left_ = left;
    element->top_ = top;
    starlight::LayoutResultForRendering layout;
    layout.offset_ = starlight::FloatPoint(left, top);
    layout.size_ = FloatSize(100.f, 40.f);
    fragment->UpdateLayout(layout);
  };
  set_layout(page.get(), page_fragment, 0.f, 0.f);
  set_layout(outer.get(), outer_fragment, 32.f, 7.f);
  set_layout(inner.get(), inner_fragment, 31.f, 11.f);
  set_layout(layer.get(), layer_fragment, 3.f, 5.f);
  page_fragment->UpdateLayout(0.f, 0.f);

  auto flush_without_layout = [&]() {
    page->FlushActionsAsRoot();
    auto options = std::make_shared<PipelineOptions>();
    manager->OnPatchFinish(options);
    page_fragment->Draw();
  };
  auto expect_layer_display_list = [&](float begin_x, float begin_y,
                                       float render_x, float render_y) {
    EXPECT_FLOAT_EQ(layer_fragment->LayoutResult().layout_result.offset_.X(),
                    3.f);
    EXPECT_FLOAT_EQ(layer_fragment->LayoutResult().layout_result.offset_.Y(),
                    5.f);
    auto* platform_ref = static_cast<NativeMockPaintingContext*>(
                             manager->painting_context()->impl())
                             ->GetNativePlatformRef();
    const DisplayList* layer_display_list =
        platform_ref->GetDisplayListForRenderer(layer_fragment->id());
    ASSERT_NE(layer_display_list, nullptr);
    EXPECT_FLOAT_EQ(layer_display_list->GetRenderOffset()[0], render_x);
    EXPECT_FLOAT_EQ(layer_display_list->GetRenderOffset()[1], render_y);
    DisplayListReader reader(*layer_display_list);
    ASSERT_TRUE(reader.HasNext());
    const auto& begin = reader.Next();
    ASSERT_EQ(begin.type, DisplayListOpType::kBegin);
    EXPECT_FLOAT_EQ(begin.payload.begin.x, begin_x);
    EXPECT_FLOAT_EQ(begin.payload.begin.y, begin_y);
  };

  layer->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  flush_without_layout();
  ASSERT_EQ(layer_fragment->fragment_parent(), page_fragment);
  expect_layer_display_list(66.f, 23.f, 0.f, 0.f);

  outer->SetStyle(CSSPropertyID::kPropertyIDOpacity, lepus::Value(0.5));
  flush_without_layout();
  ASSERT_TRUE(outer->IsStackingContextNode());
  ASSERT_EQ(layer_fragment->fragment_parent(), outer_fragment);
  expect_layer_display_list(34.f, 16.f, 0.f, 0.f);

  layer->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(0));
  flush_without_layout();
  ASSERT_EQ(layer_fragment->fragment_parent(), inner_fragment);
  expect_layer_display_list(3.f, 5.f, 31.f, 11.f);
}

TEST_F(FragmentDrawTest, ReinsertZIndexDescendantUsesAncestorStackingContext) {
  auto page = manager->CreateFiberPage("0", 0);
  auto outer = manager->CreateFiberView();
  auto layer = manager->CreateFiberView();
  layer->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  page->InsertNode(outer);
  outer->InsertNode(layer);
  page->FlushActionsAsRoot();

  auto* page_fragment = page->fragment_impl();
  auto* layer_fragment = layer->fragment_impl();
  ASSERT_EQ(layer_fragment->fragment_parent(), page_fragment);

  page->RemoveNode(outer);
  page->FlushActionsAsRoot();
  ASSERT_EQ(layer_fragment->fragment_parent(), nullptr);

  page->InsertNode(outer);
  page->FlushActionsAsRoot();
  EXPECT_EQ(layer_fragment->fragment_parent(), page_fragment);
  EXPECT_NE(layer_fragment->fragment_parent(), layer_fragment);
}

TEST_F(FragmentDrawTest, SameParentReturnToNormalFlowRestoresSiblingOrder) {
  manager->GetConfig()->SetEnableFixedNew(true);
  manager->SetConfig(manager->GetConfig());
  auto page = manager->CreateFiberPage("0", 0);
  auto container = manager->CreateFiberView();
  container->SetStyle(CSSPropertyID::kPropertyIDOpacity, lepus::Value(0.5));
  auto first = manager->CreateFiberView();
  auto middle = manager->CreateFiberView();
  auto last = manager->CreateFiberView();
  auto tail = manager->CreateFiberView();
  middle->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  tail->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(2));
  page->InsertNode(container);
  container->InsertNode(first);
  container->InsertNode(middle);
  container->InsertNode(last);
  container->InsertNode(tail);

  auto fixed_node = manager->CreateFiberView();
  auto page_last = manager->CreateFiberView();
  auto page_top = manager->CreateFiberView();
  fixed_node->SetStyle(CSSPropertyID::kPropertyIDPosition,
                       lepus::Value("fixed"));
  page_top->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  page->InsertNode(fixed_node);
  page->InsertNode(page_last);
  page->InsertNode(page_top);

  auto flush = [&]() {
    page->FlushActionsAsRoot();
    auto options = std::make_shared<PipelineOptions>();
    manager->OnPatchFinish(options);
  };
  flush();

  auto* page_fragment = page->fragment_impl();
  auto* container_fragment = container->fragment_impl();
  auto* first_fragment = first->fragment_impl();
  auto* middle_fragment = middle->fragment_impl();
  auto* last_fragment = last->fragment_impl();
  auto* tail_fragment = tail->fragment_impl();
  auto* fixed_fragment = fixed_node->fragment_impl();
  auto* page_last_fragment = page_last->fragment_impl();
  auto* page_top_fragment = page_top->fragment_impl();

  ASSERT_THAT(container_fragment->children_,
              ::testing::ElementsAre(first_fragment, last_fragment,
                                     middle_fragment, tail_fragment));
  ASSERT_THAT(page_fragment->children_,
              ::testing::ElementsAre(container_fragment, page_last_fragment,
                                     fixed_fragment, page_top_fragment));

  middle->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(0));
  fixed_node->SetStyle(CSSPropertyID::kPropertyIDPosition,
                       lepus::Value("relative"));
  flush();
  EXPECT_THAT(container_fragment->children_,
              ::testing::ElementsAre(first_fragment, middle_fragment,
                                     last_fragment, tail_fragment));
  EXPECT_THAT(page_fragment->children_,
              ::testing::ElementsAre(container_fragment, fixed_fragment,
                                     page_last_fragment, page_top_fragment));

  middle->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(-1));
  flush();
  EXPECT_THAT(container_fragment->children_,
              ::testing::ElementsAre(middle_fragment, first_fragment,
                                     last_fragment, tail_fragment));

  middle->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(0));
  flush();
  EXPECT_THAT(container_fragment->children_,
              ::testing::ElementsAre(first_fragment, middle_fragment,
                                     last_fragment, tail_fragment));
}

TEST_F(FragmentDrawTest, EqualZIndexDynamicUpdatesUseElementOrder) {
  auto page = manager->CreateFiberPage("0", 0);
  auto first = manager->CreateFiberView();
  auto second = manager->CreateFiberView();
  auto third = manager->CreateFiberView();
  page->InsertNode(first);
  page->InsertNode(second);
  page->InsertNode(third);

  auto flush = [&]() {
    page->FlushActionsAsRoot();
    auto options = std::make_shared<PipelineOptions>();
    manager->OnPatchFinish(options);
  };
  flush();

  auto* page_fragment = page->fragment_impl();
  auto* first_fragment = first->fragment_impl();
  auto* second_fragment = second->fragment_impl();
  auto* third_fragment = third->fragment_impl();

  // Mutate the later sibling before the earlier sibling across separate patches
  // so vector insertion order differs from DOM order.
  third->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(2));
  flush();
  first->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(2));
  flush();
  EXPECT_THAT(
      page_fragment->children_,
      ::testing::ElementsAre(second_fragment, first_fragment, third_fragment));

  third->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(-1));
  flush();
  first->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(-1));
  flush();
  EXPECT_THAT(
      page_fragment->children_,
      ::testing::ElementsAre(first_fragment, third_fragment, second_fragment));
}

TEST_F(FragmentDrawTest, DeferredDrawingOffsetRefreshCoalescesAcrossSiblings) {
  auto page = manager->CreateFiberPage("0", 0);
  auto outer = manager->CreateFiberView();
  auto inner = manager->CreateFiberView();
  auto first = manager->CreateFiberView();
  auto second = manager->CreateFiberView();
  first->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  second->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(2));
  page->InsertNode(outer);
  outer->MarkAsDirectChildOfCompatibleComponent(true);
  outer->InsertNode(inner);
  inner->InsertNode(first);
  inner->InsertNode(second);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* outer_fragment = outer->fragment_impl();
  auto* inner_fragment = inner->fragment_impl();
  auto* first_fragment = first->fragment_impl();
  auto* second_fragment = second->fragment_impl();
  ASSERT_TRUE(outer_fragment->has_platform_renderer_);

  auto set_layout = [](Element* element, Fragment* fragment, float left,
                       float top) {
    element->left_ = left;
    element->top_ = top;
    starlight::LayoutResultForRendering layout;
    layout.offset_ = starlight::FloatPoint(left, top);
    layout.size_ = FloatSize(100.f, 40.f);
    fragment->UpdateLayout(layout);
  };
  set_layout(page.get(), page_fragment, 0.f, 0.f);
  set_layout(outer.get(), outer_fragment, 32.f, 7.f);
  set_layout(inner.get(), inner_fragment, 31.f, 11.f);
  set_layout(first.get(), first_fragment, 3.f, 5.f);
  set_layout(second.get(), second_fragment, 9.f, 13.f);
  page_fragment->UpdateLayout(0.f, 0.f);

  EXPECT_FLOAT_EQ(first_fragment->drawing_offset_[0], 66.f);
  EXPECT_FLOAT_EQ(first_fragment->drawing_offset_[1], 23.f);
  EXPECT_FLOAT_EQ(second_fragment->drawing_offset_[0], 72.f);
  EXPECT_FLOAT_EQ(second_fragment->drawing_offset_[1], 31.f);

  // Returning both siblings to normal flow under inner_fragment queues a
  // single deferred restack and offset refresh without needing a z-sort.
  first->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(0));
  second->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(0));
  page->FlushActionsAsRoot();

  EXPECT_TRUE(first_fragment->NeedRestacking());
  EXPECT_TRUE(second_fragment->NeedRestacking());
  EXPECT_FLOAT_EQ(first_fragment->drawing_offset_[0], 66.f);
  EXPECT_FLOAT_EQ(second_fragment->drawing_offset_[0], 72.f);

  // Also verify NoPatch triggers the flush before Repaint().
  auto no_patch_options = std::make_shared<PipelineOptions>();
  no_patch_options->trigger_layout_ = false;
  manager->OnPatchFinish(no_patch_options);

  EXPECT_FALSE(first_fragment->NeedRestacking());
  EXPECT_FALSE(second_fragment->NeedRestacking());
  EXPECT_FALSE(inner_fragment->NeedRefreshDrawingOffsets());
  EXPECT_FALSE(inner_fragment->NeedSortZChild());
  EXPECT_EQ(first_fragment->fragment_parent(), inner_fragment);
  EXPECT_EQ(second_fragment->fragment_parent(), inner_fragment);
  EXPECT_FLOAT_EQ(first_fragment->drawing_offset_[0], 3.f);
  EXPECT_FLOAT_EQ(first_fragment->drawing_offset_[1], 5.f);
  EXPECT_FLOAT_EQ(first_fragment->render_offset_[0], 31.f);
  EXPECT_FLOAT_EQ(first_fragment->render_offset_[1], 11.f);
  EXPECT_FLOAT_EQ(second_fragment->drawing_offset_[0], 9.f);
  EXPECT_FLOAT_EQ(second_fragment->drawing_offset_[1], 13.f);
  EXPECT_FLOAT_EQ(second_fragment->render_offset_[0], 31.f);
  EXPECT_FLOAT_EQ(second_fragment->render_offset_[1], 11.f);
}

TEST_F(FragmentDrawTest,
       RemovingStackingContextRefreshesHoistedDescendantOffsets) {
  auto page = manager->CreateFiberPage("0", 0);
  auto grand = manager->CreateFiberView();
  auto outer = manager->CreateFiberView();
  auto inner = manager->CreateFiberView();
  auto layer = manager->CreateFiberView();
  outer->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  layer->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(2));
  page->InsertNode(grand);
  grand->InsertNode(outer);
  outer->InsertNode(inner);
  inner->InsertNode(layer);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* grand_fragment = grand->fragment_impl();
  auto* outer_fragment = outer->fragment_impl();
  auto* inner_fragment = inner->fragment_impl();
  auto* layer_fragment = layer->fragment_impl();

  auto set_layout = [](Element* element, Fragment* fragment, float left,
                       float top) {
    element->left_ = left;
    element->top_ = top;
    starlight::LayoutResultForRendering layout;
    layout.offset_ = starlight::FloatPoint(left, top);
    layout.size_ = FloatSize(100.f, 40.f);
    fragment->UpdateLayout(layout);
  };
  set_layout(page.get(), page_fragment, 0.f, 0.f);
  set_layout(grand.get(), grand_fragment, 10.f, 20.f);
  set_layout(outer.get(), outer_fragment, 32.f, 7.f);
  set_layout(inner.get(), inner_fragment, 31.f, 11.f);
  set_layout(layer.get(), layer_fragment, 3.f, 5.f);
  page_fragment->UpdateLayout(0.f, 0.f);

  ASSERT_EQ(outer_fragment->fragment_parent(), page_fragment);
  ASSERT_EQ(layer_fragment->fragment_parent(), outer_fragment);
  EXPECT_FLOAT_EQ(layer_fragment->drawing_offset_[0], 34.f);
  EXPECT_FLOAT_EQ(layer_fragment->drawing_offset_[1], 16.f);

  // Removing z-index on outer defers restacking until patch finish.
  outer->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value());
  page->FlushActionsAsRoot();

  ASSERT_FALSE(outer->IsStackingContextNode());
  EXPECT_TRUE(outer_fragment->NeedRestacking());

  auto update_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(update_options);

  EXPECT_FALSE(outer_fragment->NeedRestacking());
  EXPECT_EQ(outer_fragment->fragment_parent(), grand_fragment);
  EXPECT_EQ(layer_fragment->fragment_parent(), page_fragment);
  EXPECT_FALSE(grand_fragment->NeedRefreshDrawingOffsets());
  EXPECT_FALSE(page_fragment->NeedRefreshDrawingOffsets());
  EXPECT_FLOAT_EQ(layer_fragment->drawing_offset_[0], 76.f);
  EXPECT_FLOAT_EQ(layer_fragment->drawing_offset_[1], 43.f);
}

TEST_F(FragmentDrawTest, DeferredRestackingCoalescesRoundTripZIndexChange) {
  auto page = manager->CreateFiberPage("0", 0);
  auto container = manager->CreateFiberView();
  auto first = manager->CreateFiberView();
  auto middle = manager->CreateFiberView();
  auto last = manager->CreateFiberView();
  page->InsertNode(container);
  container->InsertNode(first);
  container->InsertNode(middle);
  container->InsertNode(last);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* container_fragment = container->fragment_impl();
  auto* first_fragment = first->fragment_impl();
  auto* middle_fragment = middle->fragment_impl();
  auto* last_fragment = last->fragment_impl();

  middle->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  page->FlushActionsAsRoot();
  EXPECT_TRUE(middle_fragment->NeedRestacking());
  EXPECT_EQ(middle_fragment->fragment_parent(), container_fragment);

  // Reverting z-index before OnPatchFinish() clears NeedRestacking() with no
  // reparenting and preserves normal-flow order.
  middle->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value());
  page->FlushActionsAsRoot();
  EXPECT_FALSE(middle_fragment->NeedRestacking());
  EXPECT_TRUE(manager->dirty_restacking_fragments_.empty());

  auto update_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(update_options);
  EXPECT_EQ(middle_fragment->fragment_parent(), container_fragment);
  EXPECT_TRUE(page_fragment->children_.size() == 1u);
  EXPECT_THAT(
      container_fragment->children_,
      ::testing::ElementsAre(first_fragment, middle_fragment, last_fragment));
}

TEST_F(FragmentDrawTest,
       DeferredRestackingHandlesCombinedOpacityZIndexAndFixedInOnePatch) {
  manager->GetConfig()->SetEnableFixedNew(true);
  manager->SetConfig(manager->GetConfig());
  auto page = manager->CreateFiberPage("0", 0);
  auto container = manager->CreateFiberView();
  auto child = manager->CreateFiberView();
  auto nested = manager->CreateFiberView();
  nested->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(2));
  page->InsertNode(container);
  container->InsertNode(child);
  child->InsertNode(nested);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* container_fragment = container->fragment_impl();
  auto* child_fragment = child->fragment_impl();
  auto* nested_fragment = nested->fragment_impl();
  ASSERT_EQ(child_fragment->fragment_parent(), container_fragment);
  ASSERT_EQ(nested_fragment->fragment_parent(), page_fragment);

  child->SetStyle(CSSPropertyID::kPropertyIDOpacity, lepus::Value(0.5));
  child->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  child->SetStyle(CSSPropertyID::kPropertyIDPosition, lepus::Value("fixed"));
  page->FlushActionsAsRoot();
  EXPECT_TRUE(child_fragment->NeedRestacking());

  auto update_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(update_options);
  EXPECT_FALSE(child_fragment->NeedRestacking());
  EXPECT_EQ(child_fragment->fragment_parent(), page_fragment);
  EXPECT_TRUE(child_fragment->was_position_fixed());
  EXPECT_EQ(child_fragment->old_z_index(), 1);
  EXPECT_TRUE(child_fragment->was_stacking_context());
  EXPECT_EQ(nested_fragment->fragment_parent(), child_fragment);
}

TEST_F(FragmentTest, DestroyedFragmentIsRemovedFromDirtyRestackingFragments) {
  auto page = manager->CreateFiberPage("0", 0);
  auto view = manager->CreateFiberView();
  page->InsertNode(view);
  page->FlushActionsAsRoot();

  auto* pending_fragment = view->fragment_impl();
  view->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  page->FlushActionsAsRoot();
  ASSERT_TRUE(pending_fragment->NeedRestacking());
  ASSERT_NE(manager->dirty_restacking_fragments_.find(pending_fragment),
            manager->dirty_restacking_fragments_.end());

  page->RemoveNode(view);
  page->FlushActionsAsRoot();
  view = nullptr;

  EXPECT_EQ(manager->dirty_restacking_fragments_.find(pending_fragment),
            manager->dirty_restacking_fragments_.end());
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options);
}

TEST_F(FragmentTest, SkipsOverlayTrackingWithoutPlatformSupport) {
  auto page = manager->CreateFiberPage("0", 0);
  auto overlay = manager->CreateFiberElement("overlay");
  page->InsertNode(overlay);
  page->FlushActionsAsRoot();
  page->RemoveNode(overlay, false);
  page->FlushActionsAsRoot();
  EXPECT_TRUE(manager->dirty_overlay_attachments_.empty());
}

TEST_F(FragmentDrawTest,
       RemovingAndReinsertingParentUpdatesDescendantOverlays) {
  manager->GetConfig()->SetEnableFixedNew(true);
  manager->SetConfig(manager->GetConfig());
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  auto page = manager->CreateFiberPage("0", 0);
  auto parent = manager->CreateFiberView();
  auto overlay = manager->CreateFiberElement("overlay");
  auto fixed = manager->CreateFiberElement("x-overlay-ng");
  auto raised = manager->CreateFiberElement("overlay");
  fixed->SetStyle(kPropertyIDPosition, lepus::Value("fixed"));
  raised->SetStyle(kPropertyIDZIndex, lepus::Value(1));
  page->InsertNode(parent);
  parent->InsertNode(overlay);
  parent->InsertNode(fixed);
  parent->InsertNode(raised);
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options);
  ASSERT_EQ(overlay->fragment_impl()->fragment_parent(),
            parent->fragment_impl());
  ASSERT_EQ(fixed->fragment_impl()->fragment_parent(), page->fragment_impl());
  ASSERT_EQ(raised->fragment_impl()->fragment_parent(), page->fragment_impl());

  EXPECT_TRUE(context->overlay_attachments.empty());
  page->RemoveNode(parent, false);
  manager->ResolveSubtree(page.get());
  EXPECT_THAT(context->overlay_attachments,
              ::testing::UnorderedElementsAre(
                  ::testing::Pair(overlay->impl_id(), false),
                  ::testing::Pair(fixed->impl_id(), false),
                  ::testing::Pair(raised->impl_id(), false)));

  context->overlay_attachments.clear();
  page->InsertNode(parent);
  manager->ResolveSubtree(page.get());
  EXPECT_THAT(context->overlay_attachments,
              ::testing::UnorderedElementsAre(
                  ::testing::Pair(overlay->impl_id(), true),
                  ::testing::Pair(fixed->impl_id(), true),
                  ::testing::Pair(raised->impl_id(), true)));
}

TEST_F(FragmentDrawTest, MovingOverlaySkipsRedundantAttachmentUpdates) {
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  auto page = manager->CreateFiberPage("0", 0);
  auto overlay = manager->CreateFiberElement("overlay");
  auto sibling = manager->CreateFiberView();
  page->InsertNode(overlay);
  page->InsertNode(sibling);
  manager->ResolveSubtree(page.get());
  EXPECT_TRUE(context->overlay_attachments.empty());

  page->MoveNodeToIndex(overlay, 1);
  page->FlushActionsAsRoot();
  page->MoveNodeToIndex(overlay, 0);
  page->FlushActionsAsRoot();
  EXPECT_EQ(manager->dirty_overlay_attachments_.size(), 1u);
  page->MoveNodeToIndex(overlay, 1);
  manager->ResolveSubtree(page.get());
  EXPECT_EQ(page->last_render_child(), overlay.get());
  EXPECT_TRUE(context->overlay_attachments.empty());

  page->RemoveNode(overlay, false);
  manager->ResolveSubtree(page.get());
  EXPECT_THAT(
      context->overlay_attachments,
      ::testing::ElementsAre(::testing::Pair(overlay->impl_id(), false)));
}

TEST_F(FragmentDrawTest, OverlayAttachmentFollowsActualFragmentParent) {
  manager->GetConfig()->SetEnableFixedNew(true);
  manager->SetConfig(manager->GetConfig());
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  auto page = manager->CreateFiberPage("0", 0);
  auto parent = manager->CreateFiberView();
  auto overlay = manager->CreateFiberElement("overlay");
  auto fixed = manager->CreateFiberElement("x-overlay-ng");
  auto raised = manager->CreateFiberElement("overlay");
  fixed->SetStyle(kPropertyIDPosition, lepus::Value("fixed"));
  raised->SetStyle(kPropertyIDZIndex, lepus::Value(1));
  page->InsertNode(parent);
  manager->ResolveSubtree(page.get());
  page->RemoveNode(parent, false);
  manager->ResolveSubtree(page.get());

  // The DOM parent has been restored, but its fragment is still detached.
  page->InsertNode(parent);
  parent->InsertNode(overlay);
  parent->InsertNode(fixed);
  parent->InsertNode(raised);
  parent->FlushActions();
  ASSERT_TRUE(overlay->IsAttached());
  ASSERT_FALSE(overlay->fragment_impl()->IsAttachedToPage());
  ASSERT_TRUE(fixed->fragment_impl()->IsAttachedToPage());
  ASSERT_TRUE(raised->fragment_impl()->IsAttachedToPage());
  manager->FlushOverlayAttachments();
  EXPECT_THAT(
      context->overlay_attachments,
      ::testing::ElementsAre(::testing::Pair(overlay->impl_id(), false)));

  context->overlay_attachments.clear();
  manager->ResolveSubtree(page.get());
  EXPECT_THAT(
      context->overlay_attachments,
      ::testing::ElementsAre(::testing::Pair(overlay->impl_id(), true)));
}

TEST_F(FragmentDrawTest,
       DetachedFragmentWithPendingRestackingNoOpsAndReconcilesOnReinsert) {
  auto page = manager->CreateFiberPage("0", 0);
  auto container = manager->CreateFiberView();
  auto child = manager->CreateFiberView();
  page->InsertNode(container);
  container->InsertNode(child);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* container_fragment = container->fragment_impl();
  auto* child_fragment = child->fragment_impl();

  child->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  page->FlushActionsAsRoot();
  ASSERT_TRUE(child_fragment->NeedRestacking());

  container->RemoveNode(child, false);
  page->FlushActionsAsRoot();
  ASSERT_EQ(child_fragment->fragment_parent(), nullptr);

  // Detached fragment no-ops cleanly during OnPatchFinish().
  auto detach_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(detach_options);
  EXPECT_FALSE(child_fragment->NeedRestacking());
  EXPECT_EQ(child_fragment->fragment_parent(), nullptr);
  EXPECT_EQ(child_fragment->old_z_index(), 0);

  // Reinserting the fragment detects the pending style mismatch and reconciles
  // it to page_fragment on the following OnPatchFinish().
  container->InsertNode(child);
  page->FlushActionsAsRoot();
  EXPECT_TRUE(child_fragment->NeedRestacking());

  auto reinsert_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(reinsert_options);
  EXPECT_FALSE(child_fragment->NeedRestacking());
  EXPECT_EQ(child_fragment->fragment_parent(), page_fragment);
  EXPECT_EQ(child_fragment->fragment_from_element_parent(), container_fragment);
  EXPECT_EQ(child_fragment->old_z_index(), 1);
}

TEST_F(FragmentDrawTest,
       RemovedContainerSkipsPendingFixedDescendantAndReconcilesOnReinsert) {
  manager->GetConfig()->SetEnableFixedNew(true);
  manager->SetConfig(manager->GetConfig());
  auto page = manager->CreateFiberPage("0", 0);
  auto container = manager->CreateFiberView();
  auto child = manager->CreateFiberView();
  page->InsertNode(container);
  container->InsertNode(child);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* container_fragment = container->fragment_impl();
  auto* child_fragment = child->fragment_impl();
  ASSERT_EQ(child_fragment->fragment_parent(), container_fragment);

  child->SetStyle(CSSPropertyID::kPropertyIDPosition, lepus::Value("fixed"));
  page->FlushActionsAsRoot();
  ASSERT_TRUE(child_fragment->NeedRestacking());

  page->RemoveNode(container, false);
  page->FlushActionsAsRoot();
  ASSERT_EQ(container_fragment->fragment_parent(), nullptr);
  ASSERT_EQ(child_fragment->fragment_parent(), container_fragment);

  // Removing the ancestor container detaches the subtree; patch finish must not
  // hoist the detached fixed descendant into page_fragment.
  auto detach_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(detach_options);
  EXPECT_FALSE(child_fragment->NeedRestacking());
  EXPECT_TRUE(page_fragment->children_.empty());
  EXPECT_EQ(child_fragment->fragment_parent(), container_fragment);
  EXPECT_FALSE(child_fragment->was_position_fixed());

  // Reinserting the container restores pending restacking on its descendant.
  page->InsertNode(container);
  EXPECT_TRUE(child->IsAttached());
  EXPECT_EQ(child_fragment->fragment_parent(), container_fragment);
  EXPECT_FALSE(child_fragment->IsAttachedToPage());

  page->FlushActionsAsRoot();
  EXPECT_TRUE(child_fragment->IsAttachedToPage());
  EXPECT_TRUE(child_fragment->NeedRestacking());

  auto reinsert_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(reinsert_options);
  EXPECT_FALSE(child_fragment->NeedRestacking());
  EXPECT_TRUE(child_fragment->was_position_fixed());
  EXPECT_EQ(child_fragment->fragment_parent(), page_fragment);
  EXPECT_EQ(child_fragment->fragment_from_element_parent(), container_fragment);
  EXPECT_THAT(page_fragment->children_,
              ::testing::ElementsAre(container_fragment, child_fragment));
}

TEST_F(FragmentDrawTest,
       ReinsertedContainerRestoresPendingDescendantZIndexRestacking) {
  auto page = manager->CreateFiberPage("0", 0);
  auto container = manager->CreateFiberView();
  auto child = manager->CreateFiberView();
  child->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  page->InsertNode(container);
  container->InsertNode(child);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* container_fragment = container->fragment_impl();
  auto* child_fragment = child->fragment_impl();
  ASSERT_EQ(child_fragment->fragment_parent(), page_fragment);
  ASSERT_EQ(child_fragment->old_z_index(), 1);

  child->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(0));
  page->FlushActionsAsRoot();
  ASSERT_TRUE(child_fragment->NeedRestacking());

  page->RemoveNode(container, false);
  page->FlushActionsAsRoot();
  ASSERT_EQ(container_fragment->fragment_parent(), nullptr);
  ASSERT_EQ(child_fragment->fragment_parent(), nullptr);

  auto detach_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(detach_options);
  EXPECT_FALSE(child_fragment->NeedRestacking());
  EXPECT_EQ(child_fragment->fragment_parent(), nullptr);
  EXPECT_EQ(child_fragment->old_z_index(), 1);

  page->InsertNode(container);
  page->FlushActionsAsRoot();
  EXPECT_TRUE(child_fragment->NeedRestacking());

  auto reinsert_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(reinsert_options);
  EXPECT_FALSE(child_fragment->NeedRestacking());
  EXPECT_EQ(child_fragment->old_z_index(), 0);
  EXPECT_EQ(child_fragment->was_stacking_context(),
            child->IsStackingContextNode());
  EXPECT_EQ(child_fragment->fragment_parent(), container_fragment);
  EXPECT_EQ(child_fragment->fragment_from_element_parent(), nullptr);
  EXPECT_TRUE(child_fragment->IsReliableSibling());
  EXPECT_THAT(page_fragment->children_,
              ::testing::ElementsAre(container_fragment));
  EXPECT_THAT(container_fragment->children_,
              ::testing::ElementsAre(child_fragment));
}

TEST_F(FragmentDrawTest,
       ReinsertedZIndexContainerRestoresPendingDescendantRestacking) {
  manager->GetConfig()->SetEnableFixedNew(true);
  manager->SetConfig(manager->GetConfig());
  auto page = manager->CreateFiberPage("0", 0);
  auto container = manager->CreateFiberView();
  auto child = manager->CreateFiberView();
  auto fixed_child = manager->CreateFiberView();
  container->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(2));
  child->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  fixed_child->SetStyle(CSSPropertyID::kPropertyIDPosition,
                        lepus::Value("fixed"));
  page->InsertNode(container);
  container->InsertNode(child);
  container->InsertNode(fixed_child);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* container_fragment = container->fragment_impl();
  auto* child_fragment = child->fragment_impl();
  auto* fixed_fragment = fixed_child->fragment_impl();
  ASSERT_EQ(container_fragment->fragment_parent(), page_fragment);
  ASSERT_EQ(child_fragment->fragment_parent(), container_fragment);
  ASSERT_EQ(fixed_fragment->fragment_parent(), page_fragment);

  child->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(0));
  fixed_child->SetStyle(CSSPropertyID::kPropertyIDPosition,
                        lepus::Value("relative"));
  page->FlushActionsAsRoot();
  ASSERT_TRUE(child_fragment->NeedRestacking());
  ASSERT_TRUE(fixed_fragment->NeedRestacking());

  page->RemoveNode(container, false);
  page->FlushActionsAsRoot();
  auto detach_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(detach_options);
  EXPECT_FALSE(child_fragment->NeedRestacking());
  EXPECT_FALSE(fixed_fragment->NeedRestacking());
  EXPECT_TRUE(page_fragment->children_.empty());

  page->InsertNode(container);
  page->FlushActionsAsRoot();
  EXPECT_TRUE(child_fragment->NeedRestacking());
  EXPECT_TRUE(fixed_fragment->NeedRestacking());

  auto reinsert_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(reinsert_options);
  EXPECT_FALSE(child_fragment->NeedRestacking());
  EXPECT_FALSE(fixed_fragment->NeedRestacking());
  EXPECT_EQ(child_fragment->old_z_index(), 0);
  EXPECT_FALSE(fixed_fragment->was_position_fixed());
  EXPECT_EQ(child_fragment->fragment_parent(), container_fragment);
  EXPECT_EQ(fixed_fragment->fragment_parent(), container_fragment);
  EXPECT_EQ(child_fragment->fragment_from_element_parent(), nullptr);
  EXPECT_EQ(fixed_fragment->fragment_from_element_parent(), nullptr);
  EXPECT_THAT(page_fragment->children_,
              ::testing::ElementsAre(container_fragment));
  EXPECT_THAT(container_fragment->children_,
              ::testing::ElementsAre(child_fragment, fixed_fragment));
}

TEST_F(FragmentDrawTest,
       FixedZIndexDescendantStaysAtPageWhenContainerRestacks) {
  manager->GetConfig()->SetEnableFixedNew(true);
  manager->SetConfig(manager->GetConfig());
  auto page = manager->CreateFiberPage("0", 0);
  auto container = manager->CreateFiberView();
  auto child = manager->CreateFiberView();
  child->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  page->InsertNode(container);
  container->InsertNode(child);
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* container_fragment = container->fragment_impl();
  auto* child_fragment = child->fragment_impl();
  ASSERT_EQ(child_fragment->fragment_parent(), page_fragment);

  container->SetStyle(CSSPropertyID::kPropertyIDOpacity, lepus::Value(0.5));
  child->SetStyle(CSSPropertyID::kPropertyIDPosition, lepus::Value("fixed"));
  manager->ResolveSubtreeForLayout(container.get(), false);
  ASSERT_TRUE(container_fragment->NeedRestacking());
  ASSERT_TRUE(child_fragment->NeedRestacking());

  page->RemoveNode(container, false);
  auto detach_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(detach_options);
  ASSERT_TRUE(page_fragment->children_.empty());

  page->InsertNode(container);
  auto reinsert_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(reinsert_options);
  EXPECT_TRUE(container_fragment->was_stacking_context());
  EXPECT_TRUE(child_fragment->was_position_fixed());
  EXPECT_EQ(child_fragment->old_z_index(), 1);
  EXPECT_EQ(child_fragment->fragment_parent(), page_fragment);
  EXPECT_EQ(child_fragment->fragment_from_element_parent(), container_fragment);
}

TEST_F(FragmentDrawTest,
       InsertZIndexChildDuringPendingStackingContextRemovalDoesNotLeak) {
  auto page = manager->CreateFiberPage("0", 0);
  auto container = manager->CreateFiberView();
  container->SetStyle(CSSPropertyID::kPropertyIDOpacity, lepus::Value(0.5));
  page->InsertNode(container);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* container_fragment = container->fragment_impl();
  ASSERT_TRUE(container_fragment->was_stacking_context());

  // Remove opacity (deferred restacking) and insert a z-index child before
  // OnPatchFinish(). The child must attach to the committed stacking context
  // (container) so removing container detaches/destroys the subtree cleanly.
  container->SetStyle(CSSPropertyID::kPropertyIDOpacity, lepus::Value());
  auto child = manager->CreateFiberView();
  child->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  container->InsertNode(child);
  page->FlushActionsAsRoot();

  auto* child_fragment = child->fragment_impl();
  EXPECT_TRUE(container_fragment->NeedRestacking());
  EXPECT_EQ(child_fragment->fragment_parent(), container_fragment);

  page->RemoveNode(container, true);
  page->FlushActionsAsRoot();
  child = nullptr;
  container = nullptr;

  EXPECT_TRUE(page_fragment->children_.empty());
  auto finish_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(finish_options);
  EXPECT_TRUE(page_fragment->children_.empty());
}

TEST_F(FragmentDrawTest,
       InsertZIndexChildDuringPendingStackingContextGainRevertsCleanly) {
  auto page = manager->CreateFiberPage("0", 0);
  auto container = manager->CreateFiberView();
  page->InsertNode(container);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* container_fragment = container->fragment_impl();
  ASSERT_FALSE(container_fragment->was_stacking_context());

  // Add opacity (deferred restacking) and insert a z-index child, then revert
  // opacity before OnPatchFinish(). Keeping the child at the committed parent
  // (page) ensures reverting opacity leaves the tree consistent.
  container->SetStyle(CSSPropertyID::kPropertyIDOpacity, lepus::Value(0.5));
  auto child = manager->CreateFiberView();
  child->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  container->InsertNode(child);
  page->FlushActionsAsRoot();

  auto* child_fragment = child->fragment_impl();
  EXPECT_TRUE(container_fragment->NeedRestacking());
  EXPECT_EQ(child_fragment->fragment_parent(), page_fragment);

  container->SetStyle(CSSPropertyID::kPropertyIDOpacity, lepus::Value());
  page->FlushActionsAsRoot();
  EXPECT_FALSE(container_fragment->NeedRestacking());

  auto finish_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(finish_options);
  EXPECT_FALSE(container_fragment->was_stacking_context());
  EXPECT_EQ(child_fragment->fragment_parent(), page_fragment);
  EXPECT_TRUE(container_fragment->children_.empty());
  EXPECT_THAT(page_fragment->children_,
              ::testing::ElementsAre(container_fragment, child_fragment));
}

TEST_F(FragmentDrawTest,
       PendingPlacementZIndexWithDirtyParentTreeDefersAndReconciles) {
  auto page = manager->CreateFiberPage("0", 0);
  auto owner = manager->CreateFiberView();
  auto existing_child = manager->CreateFiberView();
  auto sibling = manager->CreateFiberView();
  page->InsertNode(owner);
  owner->InsertNode(existing_child);
  owner->InsertNode(sibling);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* owner_fragment = owner->fragment_impl();
  auto* child_fragment = existing_child->fragment_impl();
  ASSERT_EQ(child_fragment->fragment_parent(), owner_fragment);

  // Dirty owner's tree via an unrelated sibling removal so existing_child's
  // StyleChanged() runs during PrepareChildren() while
  // !IsStackingPositionFlushed().
  owner->RemoveNode(sibling);
  existing_child->computed_css_style()->SetValue(
      kPropertyIDZIndex, CSSValue(lepus::Value(1), CSSValuePattern::NUMBER),
      false);
  child_fragment->UpdatePlacementZIndex();
  existing_child->SetStyle(CSSPropertyID::kPropertyIDOpacity,
                           lepus::Value(0.5));
  page->FlushActionsAsRoot();

  EXPECT_TRUE(child_fragment->NeedRestacking());

  auto finish_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(finish_options);
  EXPECT_FALSE(child_fragment->NeedRestacking());
  EXPECT_EQ(child_fragment->old_z_index(), 1);
  EXPECT_TRUE(child_fragment->was_stacking_context());
  EXPECT_EQ(child_fragment->fragment_parent(), page_fragment);
}

TEST_F(FragmentDrawTest,
       PendingPlacementZIndexWithConcurrentFixedChangeDefersTogether) {
  manager->GetConfig()->SetEnableFixedNew(true);
  manager->SetConfig(manager->GetConfig());
  auto page = manager->CreateFiberPage("0", 0);
  auto container = manager->CreateFiberView();
  container->SetStyle(CSSPropertyID::kPropertyIDOpacity, lepus::Value(0.5));
  auto child = manager->CreateFiberView();
  auto sibling = manager->CreateFiberView();
  page->InsertNode(container);
  container->InsertNode(child);
  container->InsertNode(sibling);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* container_fragment = container->fragment_impl();
  auto* child_fragment = child->fragment_impl();
  ASSERT_EQ(child_fragment->fragment_parent(), container_fragment);

  // Queue a pending placement z-index while container has a dirty tree, then
  // flush with a concurrent position:fixed update.
  container->RemoveNode(sibling);
  child->computed_css_style()->SetValue(
      kPropertyIDZIndex, CSSValue(lepus::Value(2), CSSValuePattern::NUMBER),
      false);
  child_fragment->UpdatePlacementZIndex();
  child->SetStyle(CSSPropertyID::kPropertyIDPosition, lepus::Value("fixed"));
  page->FlushActionsAsRoot();

  EXPECT_TRUE(child_fragment->NeedRestacking());
  EXPECT_EQ(child_fragment->fragment_parent(), container_fragment);

  auto finish_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(finish_options);
  EXPECT_FALSE(child_fragment->NeedRestacking());
  EXPECT_TRUE(child_fragment->was_position_fixed());
  EXPECT_EQ(child_fragment->old_z_index(), 2);
  EXPECT_EQ(child_fragment->fragment_parent(), page_fragment);
  EXPECT_EQ(child_fragment->fragment_from_element_parent(), container_fragment);
  EXPECT_TRUE(container_fragment->children_.empty());
}

TEST_F(FragmentTest, ReplacingFiberPageClearsOldPageFromDirtyStackingSets) {
  auto old_page = manager->CreateFiberPage("0", 0);
  auto child = manager->CreateFiberView();
  child->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  old_page->InsertNode(child);
  old_page->FlushActionsAsRoot();

  auto* old_page_fragment = old_page->fragment_impl();
  old_page->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(2));
  old_page->FlushActionsAsRoot();
  ASSERT_TRUE(old_page_fragment->NeedRestacking());
  ASSERT_NE(manager->dirty_restacking_fragments_.find(old_page_fragment),
            manager->dirty_restacking_fragments_.end());
  ASSERT_NE(manager->dirty_stacking_contexts_.find(old_page_fragment),
            manager->dirty_stacking_contexts_.end());

  auto new_page = manager->CreateFiberPage("1", 0);
  old_page = nullptr;
  child = nullptr;

  EXPECT_EQ(manager->dirty_restacking_fragments_.find(old_page_fragment),
            manager->dirty_restacking_fragments_.end());
  EXPECT_EQ(manager->dirty_stacking_contexts_.find(old_page_fragment),
            manager->dirty_stacking_contexts_.end());

  new_page->FlushActionsAsRoot();
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options);
}

TEST_F(FragmentDrawTest,
       ContainerBeforeChildRestackOrderAvoidsSpuriousContainerSort) {
  manager->GetConfig()->SetEnableFixedNew(true);
  manager->SetConfig(manager->GetConfig());
  auto page = manager->CreateFiberPage("0", 0);
  auto container = manager->CreateFiberView();
  auto child = manager->CreateFiberView();
  child->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  page->InsertNode(container);
  container->InsertNode(child);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* container_fragment = container->fragment_impl();
  auto* child_fragment = child->fragment_impl();
  ASSERT_EQ(child_fragment->fragment_parent(), page_fragment);
  ASSERT_FALSE(container_fragment->has_z_child());

  // Flush container before child without detaching so container enters
  // dirty_restacking_fragments_ ahead of child.
  container->SetStyle(CSSPropertyID::kPropertyIDOpacity, lepus::Value(0.5));
  child->SetStyle(CSSPropertyID::kPropertyIDPosition, lepus::Value("fixed"));
  page->FlushActionsAsRoot();
  ASSERT_TRUE(container_fragment->NeedRestacking());
  ASSERT_TRUE(child_fragment->NeedRestacking());

  auto finish_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(finish_options);
  EXPECT_FALSE(container_fragment->NeedRestacking());
  EXPECT_FALSE(child_fragment->NeedRestacking());
  EXPECT_TRUE(container_fragment->was_stacking_context());
  EXPECT_TRUE(child_fragment->was_position_fixed());
  EXPECT_EQ(child_fragment->old_z_index(), 1);
  EXPECT_EQ(child_fragment->fragment_parent(), page_fragment);
  EXPECT_TRUE(container_fragment->children_.empty());
  EXPECT_EQ(child_fragment->fragment_from_element_parent(), container_fragment);
  EXPECT_FALSE(container_fragment->has_z_child());
}

TEST_F(FragmentDrawTest,
       GrandparentLosingAndParentGainingStackingContextSkipsPageBounce) {
  auto page = manager->CreateFiberPage("0", 0);
  auto grandparent = manager->CreateFiberView();
  grandparent->SetStyle(CSSPropertyID::kPropertyIDOpacity, lepus::Value(0.5));
  auto parent = manager->CreateFiberView();
  auto child = manager->CreateFiberView();
  child->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  page->InsertNode(grandparent);
  grandparent->InsertNode(parent);
  parent->InsertNode(child);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* grandparent_fragment = grandparent->fragment_impl();
  auto* parent_fragment = parent->fragment_impl();
  auto* child_fragment = child->fragment_impl();
  ASSERT_EQ(child_fragment->fragment_parent(), grandparent_fragment);
  ASSERT_FALSE(page_fragment->has_z_child());

  // Flush grandparent before parent so grandparent enters
  // dirty_restacking_fragments_ first. Bottom-up ordering moves child straight
  // from grandparent to parent without bouncing through page.
  grandparent->SetStyle(CSSPropertyID::kPropertyIDOpacity, lepus::Value());
  parent->SetStyle(CSSPropertyID::kPropertyIDOpacity, lepus::Value(0.5));
  page->FlushActionsAsRoot();
  ASSERT_TRUE(grandparent_fragment->NeedRestacking());
  ASSERT_TRUE(parent_fragment->NeedRestacking());

  auto finish_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(finish_options);
  EXPECT_FALSE(grandparent_fragment->was_stacking_context());
  EXPECT_TRUE(parent_fragment->was_stacking_context());
  EXPECT_EQ(child_fragment->fragment_parent(), parent_fragment);
  EXPECT_FALSE(page_fragment->has_z_child());
  EXPECT_THAT(page_fragment->children_,
              ::testing::ElementsAre(grandparent_fragment));
  EXPECT_THAT(parent_fragment->children_,
              ::testing::ElementsAre(child_fragment));
}

TEST_F(FragmentTest, CreateLayerIfNeededKeepsCompatibleComponentInitConfig) {
  auto element = manager->CreateFiberText("text");
  element->MarkAsDirectChildOfCompatibleComponent(true);
  Fragment fragment(element.get());
  auto behavior = std::make_unique<RecordingFragmentBehavior>(&fragment);
  auto* behavior_ptr = behavior.get();
  fragment.SetBehavior(std::move(behavior));

  ASSERT_TRUE(element->TendToFlatten());
  ASSERT_TRUE(fragment.CreateLayerIfNeeded(nullptr));

  EXPECT_FALSE(behavior_ptr->attributes_);
  EXPECT_EQ(behavior_ptr->init_config_.fragment_parent_id, -1);
  EXPECT_TRUE(
      behavior_ptr->init_config_.is_direct_child_of_compatible_component);
}

TEST_F(FragmentTest, UpdatePaintingNodeUsesCurrentFlattenStateForLayer) {
  auto parent_element = manager->CreateFiberPage("0", 0);
  Fragment parent_fragment(parent_element.get());

  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());
  parent_fragment.AddChildBefore(&fragment, nullptr);
  auto behavior = std::make_unique<RecordingFragmentBehavior>(&fragment);
  auto* behavior_ptr = behavior.get();
  fragment.SetBehavior(std::move(behavior));

  ASSERT_TRUE(element->TendToFlatten());
  ASSERT_FALSE(fragment.CreateLayerIfNeeded(nullptr));
  ASSERT_FALSE(fragment.has_platform_renderer_);

  parent_fragment.ResetDirtyState(BaseElementContainer::kNeedRedraw);
  fragment.ResetDirtyState(BaseElementContainer::kNeedRedraw);
  element->has_non_flatten_attrs_ = true;

  auto painting_data = PropBundleMock::CreateForMock();
  painting_data->SetProps(
      CSSProperty::GetPropertyNameCStr(CSSPropertyID::kPropertyIDTransform),
      "translateX(1px)");
  fragment.UpdatePaintingNode(true, painting_data);

  EXPECT_TRUE(fragment.has_platform_renderer_);
  EXPECT_TRUE(parent_fragment.NeedRedraw());
  EXPECT_TRUE(fragment.NeedRedraw());
  ASSERT_TRUE(behavior_ptr->attributes_);
  EXPECT_TRUE(behavior_ptr->attributes_->Contains(
      CSSProperty::GetPropertyNameCStr(CSSPropertyID::kPropertyIDTransform)));
}

TEST_F(FragmentTest, ComputedClipPathPreventsViewFlattening) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<RecordingFragmentBehavior>(&fragment));
  ASSERT_TRUE(element->TendToFlatten());
  EXPECT_FALSE(fragment.CreateLayerIfNeeded(nullptr));

  auto styles = UnitHandler::Process(
      kPropertyIDClipPath, lepus::Value("circle(0px)"), CSSParserConfigs());
  ASSERT_TRUE(element->computed_css_style()->SetValue(
      kPropertyIDClipPath, styles.at(kPropertyIDClipPath)));
  ASSERT_TRUE(element->TendToFlatten());
  EXPECT_TRUE(fragment.CreateLayerIfNeeded(nullptr));
}

TEST_F(FragmentTest, DrawFullSyncsOverflowToBeginOperation) {
  auto element = manager->CreateFiberView();
  element->set_is_layout_only(true);
  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<RecordingFragmentBehavior>(&fragment));

  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 100.f);
  fragment.UpdateLayout(layout);
  element->computed_css_style()->origin_overflow_ =
      starlight::ComputedCSSStyle::OVERFLOW_X;

  DisplayListBuilder builder;
  fragment.DrawFull(builder);
  DisplayList display_list = builder.Build();
  DisplayListReader reader(display_list);

  ASSERT_TRUE(reader.HasNext());
  const auto& begin = reader.Next();
  ASSERT_EQ(begin.type, DisplayListOpType::kBegin);
  EXPECT_EQ(begin.payload.begin.overflow_x, 1);
  EXPECT_EQ(begin.payload.begin.overflow_y, 0);
  EXPECT_EQ(begin.payload.begin.is_layout_only, 0);
}

TEST_F(FragmentTest, DrawFullSyncsLayoutOnlyWhenPageConfigEnabled) {
  auto element = manager->CreateFiberView();
  element->set_is_layout_only(true);
  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<RecordingFragmentBehavior>(&fragment));

  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 100.f);
  fragment.UpdateLayout(layout);

  manager->GetConfig()->SetEnableLayoutOnlyEventThrough(true);
  DisplayListBuilder builder;
  fragment.DrawFull(builder);
  DisplayList display_list = builder.Build();
  DisplayListReader reader(display_list);

  ASSERT_TRUE(reader.HasNext());
  const auto& begin = reader.Next();
  ASSERT_EQ(begin.type, DisplayListOpType::kBegin);
  EXPECT_EQ(begin.payload.begin.is_layout_only, 1);
}

TEST_F(FragmentTest, PublishedListStickyHitTestHandlesOverlapAndHandoff) {
  auto page = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  auto list =
      fml::MakeRefCounted<TestPlatformRenderer>(1, PlatformRendererType::kList);
  DisplayListBuilder page_builder, list_builder;
  page_builder.Begin(kRootId, PlatformRendererType::kPage, 0, 0, 200, 400)
      .DrawView(1, 0, 0)
      .End();
  list_builder.Begin(1, PlatformRendererType::kList, 0, 0, 200, 200)
      .DrawView(2, 0, 100)
      .DrawView(4, 0, 148)
      .DrawView(6, 0, 260)
      .End();
  page->UpdateDisplayList(page_builder.Build());
  list->UpdateDisplayList(list_builder.Build());
  page->AddChild(list);
  TestNativePaintingCtxPlatformRef platform;
  platform.renderers_.insert_or_assign(kRootId, page);
  platform.renderers_.insert_or_assign(1, list);
  auto create_item = [&](int sign, float top, float height) {
    auto renderer = fml::MakeRefCounted<TestPlatformRenderer>(
        sign, PlatformRendererType::kListItem);
    DisplayListBuilder builder;
    builder.Begin(sign, PlatformRendererType::kListItem, 0, top, 200, height)
        .Begin(sign + 1, PlatformRendererType::kView, 0, 8, 100, 32)
        .End()
        .End();
    renderer->UpdateDisplayList(builder.Build());
    list->AddChild(renderer);
    platform.renderers_.insert_or_assign(sign, renderer);
    return renderer;
  };
  auto item = create_item(2, 100, 48);
  create_item(4, 148, 80);
  auto next = create_item(6, 260, 48);
  auto root = platform.ReconstructEventTargetTreeRecursively();
  ASSERT_NE(root, nullptr);
  // Cover both ordinary tap traversal and registered gesture targets.
  for (int sign : {3, 5, 7}) {
    platform.event_target_helper_->event_targets_.at(sign)
        ->SetMinimumTouchTargetSize(0);
  }
  auto expect_button = [&](float y, int sign = 3) {
    float point[2] = {10, y};
    for (auto mode : {PlatformEventTarget::HitTestMode::kDefault,
                      PlatformEventTarget::HitTestMode::kRegisteredTargets}) {
      auto hit = root->HitTest(point, mode);
      ASSERT_NE(hit, nullptr);
      EXPECT_EQ(hit->Sign(), sign);
    }
  };
  expect_button(110);  // No state: use display-list layout.
  list->UpdateScrollOffset(0, 160);
  item->UpdateStickyOffset(0, 60, true);
  item->UpdateSiblingOrder(3);
  expect_button(10);  // Both buttons overlap: the raised sticky item must win.
  // Two raised items overlap. Published order wins, with original order for
  // ties.
  next->UpdateStickyOffset(0, -100, true);
  next->UpdateSiblingOrder(4);
  expect_button(10, 7);
  item->UpdateSiblingOrder(5);
  expect_button(10);
  item->UpdateSiblingOrder(4);
  expect_button(10, 7);
  for (int sign : {3, 7}) {
    platform.event_target_helper_->event_targets_.at(sign)->SetShareTouchTarget(
        true);
  }
  PlatformEventTarget::HitTestTargets shared;
  float shared_point[2] = {10, 10};
  root->HitTest(shared_point,
                PlatformEventTarget::HitTestMode::kRegisteredTargets, &shared);
  ASSERT_EQ(shared.size(), 3u);
  EXPECT_EQ(shared[0], 7);
  EXPECT_EQ(shared[1], 3);
  EXPECT_EQ(shared[2], 5);
  for (int sign : {3, 7}) {
    platform.event_target_helper_->event_targets_.at(sign)->SetShareTouchTarget(
        false);
  }
  next->UpdateStickyOffset(0, 0, false);
  next->UpdateSiblingOrder(2);
  list->UpdateScrollOffset(0, 228);
  item->UpdateStickyOffset(0, 112, true);
  expect_button(10);     // The next sticky item pushes this item upwards.
  expect_button(48, 7);  // The next item's exposed part remains clickable.
  list->UpdateScrollOffset(0, 260);
  item->UpdateStickyOffset(0, 0, false);
  item->UpdateSiblingOrder(0);
  next->UpdateStickyOffset(0, 0, true);
  next->UpdateSiblingOrder(3);
  expect_button(
      10, 7);  // A newly pinned item has priority even at zero translation.
  next->UpdateStickyOffset(0, 0, false);
  next->UpdateSiblingOrder(2);
  list->UpdateScrollOffset(0, 80);
  item->UpdateStickyOffset(0, 0, false);
  expect_button(
      30);  // Restore the item's layout position and ordinary sibling order.
  expect_button(80, 5);
  item->UpdateIsOnTree(false);
  EXPECT_FALSE(item->GetPlatformState()->sibling_order.has_value());
  auto item_target = platform.event_target_helper_->event_targets_.at(2);
  EXPECT_FALSE(item_target->IsVisible());
  float detached_point[2] = {10, 30};
  EXPECT_NE(root->HitTest(detached_point)->Sign(), 3);
  item->ClearPlatformState();
  EXPECT_FALSE(item_target->ShouldHitTest());
  item->UpdateIsOnTree(true);
  item->UpdateSiblingOrder(0);
  expect_button(30);
  item->UpdateStickyOffset(0, 400, true);
  item->RemoveFromParent();
  EXPECT_EQ(item->GetPlatformState()->sibling_order, 0);
  list->AddChild(item);
  expect_button(
      30);  // A reused host must not retain the previous sticky position.
}

TEST_F(FragmentTest,
       PublishedViewTransformOverridesCSSAndPreservesPerspective) {
  auto root = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  auto page = fml::MakeRefCounted<TestPlatformRenderer>(
      1, PlatformRendererType::kExtended);
  DisplayListBuilder root_builder;
  root_builder.Begin(kRootId, PlatformRendererType::kPage, 0, 0, 400, 200)
      .Begin(3, PlatformRendererType::kView, 55, 5, 20, 20)
      .End()
      .DrawView(1, 0, 0)
      .End();
  root->UpdateDisplayList(root_builder.Build());
  DisplayListBuilder page_builder;
  page_builder.Begin(1, PlatformRendererType::kExtended, 0, 0, 100, 100)
      .Begin(2, PlatformRendererType::kView, 10, 10, 20, 20)
      .End()
      .End();
  page->UpdateDisplayList(page_builder.Build());
  root->AddChild(page);
  TestNativePaintingCtxPlatformRef platform;
  platform.renderers_.insert_or_assign(kRootId, root);
  platform.renderers_.insert_or_assign(1, page);
  auto tree = platform.ReconstructEventTargetTreeRecursively();
  auto target = platform.event_target_helper_->event_targets_.at(1);
  const float css[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 200, 0, 0, 1};
  target->SetTransform(css);
  // Carry-like scale/translation and cover-flow-like projected rotation.
  for (const auto& matrix :
       {std::array<float, 9>{0.5f, 0, 50, 0, 0.5f, 0, 0, 0, 1},
        std::array<float, 9>{0.9f, 0, 50, 0, 1, 0, 0.002f, 0, 1}}) {
    page->UpdateViewTransform(matrix.data());
    page->UpdateViewSize(100, 100);
    float point[2] = {(matrix[0] * 15 + matrix[2]) / (matrix[6] * 15 + 1),
                      matrix[4] * 15 / (matrix[6] * 15 + 1)};
    auto hit = tree->HitTest(point);
    ASSERT_NE(hit, nullptr);
    EXPECT_EQ(hit->Sign(), 2);
    float local[2];
    ASSERT_TRUE(target->GetPointInTarget(local, tree, point));
    EXPECT_NEAR(local[0], 15, 0.001f);
    EXPECT_NEAR(local[1], 15, 0.001f);
    float untransformed[2] = {15, 15};
    EXPECT_NE(tree->HitTest(untransformed)->Sign(), 2);
  }
  // A smaller native page must not block an underlying sibling outside its
  // bounds, while its content retains the original layout dimensions.
  const float scaled[9] = {0.5f, 0, 50, 0, 0.5f, 0, 0, 0, 1};
  for (const auto& size :
       {std::array<float, 2>{10, 100}, std::array<float, 2>{100, 10}}) {
    page->UpdateViewTransform(scaled);
    page->UpdateViewSize(size[0], size[1]);
    float outside_view[2] = {57.5f, 7.5f};
    EXPECT_EQ(tree->HitTest(outside_view)->Sign(), 3);
    target->SetMinimumTouchTargetSize(48);
    auto sibling = platform.event_target_helper_->event_targets_.at(3);
    sibling->SetMinimumTouchTargetSize(0);
    EXPECT_EQ(
        tree->HitTest(outside_view,
                      PlatformEventTarget::HitTestMode::kRegisteredTargets)
            ->Sign(),
        3);
    target->SetMinimumTouchTargetSize(-1);
    sibling->SetMinimumTouchTargetSize(-1);
    EXPECT_FLOAT_EQ(target->Width(), size[0]);
    EXPECT_FLOAT_EQ(target->Height(), size[1]);
  }
  // Explicit hot zones extend the native box, including an identity matrix.
  // The larger layout box must not become either a default or a direct target.
  const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
  using Mode = PlatformEventTarget::HitTestMode;
  PlatformEventTarget::EventRegion slop{};
  for (int side : {0, 2}) {
    slop[side].type =
        PlatformEventTarget::EventRegionSizeValue::Type::kLayoutUnit;
    slop[side].value = 10;
  }
  for (const float* matrix : {identity, scaled}) {
    page->UpdateViewTransform(matrix);
    page->UpdateViewSize(20, 20);
    for (float x : {-5.f, 25.f}) {
      float point[2] = {matrix[0] * x + matrix[2], matrix[4] * 5};
      EXPECT_EQ(tree->HitTest(point)->Sign(), kRootId);
      EXPECT_EQ(tree->HitTest(point, Mode::kRegisteredTargets), nullptr);
      target->SetHitSlop(slop);
      EXPECT_EQ(tree->HitTest(point)->Sign(), 1);
      target->ResetHitSlop();
      target->SetMinimumTouchTargetSize(48);
      auto hit = tree->HitTest(point, Mode::kRegisteredTargets);
      ASSERT_NE(hit, nullptr);
      EXPECT_EQ(hit->Sign(), 1);
      target->SetMinimumTouchTargetSize(-1);
    }
    float inside[2] = {matrix[0] * 5 + matrix[2], matrix[4] * 5};
    EXPECT_EQ(tree->HitTest(inside)->Sign(), 1);
  }
  // Native right/bottom edges and empty boxes do not capture a default hit.
  // Registered targets may still explicitly expand these boxes.
  for (const auto& size :
       {std::array<float, 2>{20, 20}, {0, 20}, {20, 0}, {0, 0}}) {
    page->UpdateViewTransform(identity);
    page->UpdateViewSize(size[0], size[1]);
    for (auto point : {std::array<float, 2>{size[0], 0}, {0, size[1]}}) {
      EXPECT_EQ(tree->HitTest(point.data())->Sign(), kRootId);
      target->SetMinimumTouchTargetSize(0);
      EXPECT_EQ(tree->HitTest(point.data(), Mode::kRegisteredTargets), nullptr);
      target->SetMinimumTouchTargetSize(48);
      auto hit = tree->HitTest(point.data(), Mode::kRegisteredTargets);
      ASSERT_NE(hit, nullptr);
      EXPECT_EQ(hit->Sign(), 1);
      target->SetMinimumTouchTargetSize(-1);
    }
  }
  page->UpdateViewTransform(identity);
  page->UpdateViewSize(20, 20);
  lepus::Value bounds;
  platform.event_target_helper_->InvokeMethod(
      1, "boundingClientRect", lepus::Value(),
      [&bounds](int32_t, const lepus::Value& result) { bounds = result; });
  ASSERT_TRUE(bounds.IsTable());
  EXPECT_EQ(bounds.GetProperty("width").Number(), 20);
  EXPECT_EQ(bounds.GetProperty("height").Number(), 20);
  // The page has a 100-wide layout but only its 20-wide native view is visible.
  std::unordered_map<int32_t, CommonAncestorRect> ancestor_rects;
  float screen_origin[2] = {0, 0};
  const float inside_window[4] = {0, 0, 20, 100};
  const float outside_window[4] = {30, 0, 100, 20};
  EXPECT_TRUE(target->IsVisibleForExposure(ancestor_rects, screen_origin,
                                           inside_window));
  EXPECT_FALSE(target->IsVisibleForExposure(ancestor_rects, screen_origin,
                                            outside_window));

  float origin[2] = {0, 0};
  EXPECT_EQ(tree->HitTest(origin)->Sign(), 1);
  slop[3] = slop[2];
  target->SetHitSlop(slop);
  for (auto expanded : {std::array<float, 2>{20, 5}, {5, 20}}) {
    EXPECT_EQ(tree->HitTest(expanded.data())->Sign(), 1);
  }
  // The expanded native box is also half-open.
  for (auto edge : {std::array<float, 2>{30, 5}, {5, 30}}) {
    EXPECT_EQ(tree->HitTest(edge.data())->Sign(), kRootId);
  }
  // A 25% inset on a 20x40 native page leaves [5, 15) x [10, 30).
  page->UpdateViewTransform(identity);
  page->UpdateViewSize(20, 40);
  for (auto& side : slop) {
    side.type = PlatformEventTarget::EventRegionSizeValue::Type::kPercentage;
    side.value = -0.25f;
  }
  target->SetHitSlop(slop);
  for (auto point : {std::array<float, 2>{10, 20}, {5, 10}, {14, 29}}) {
    EXPECT_TRUE(target->ContainsPoint(point.data()));
  }
  for (auto point :
       {std::array<float, 2>{4, 20}, {10, 9}, {15, 20}, {10, 30}}) {
    EXPECT_FALSE(target->ContainsPoint(point.data()));
  }
  page->UpdateViewTransform(nullptr);
  EXPECT_FLOAT_EQ(target->Width(), 20);
  EXPECT_FLOAT_EQ(target->Height(), 40);
  page->ClearViewSize();
  EXPECT_FLOAT_EQ(target->Width(), 100);
  EXPECT_FLOAT_EQ(target->Height(), 100);
  float layout_slop_edge[2] = {75, 75};
  EXPECT_TRUE(target->ContainsPoint(layout_slop_edge));
  target->ResetHitSlop();
  float css_point[2] = {215, 15};
  EXPECT_EQ(tree->HitTest(css_point)->Sign(), 2);
  page->UpdateViewTransform(identity);
  page->UpdateViewSize(100, 100);
  page->UpdateIsOnTree(false);
  EXPECT_FALSE(page->GetPlatformState()->view_transform);
  EXPECT_FALSE(page->GetPlatformState()->view_size);
  page->UpdateIsOnTree(true);
  page->UpdateViewTransform(identity);
  page->UpdateViewSize(100, 100);
  page->ClearPlatformState();
  EXPECT_FALSE(page->GetPlatformState()->view_transform);
  EXPECT_FALSE(page->GetPlatformState()->view_size);
  float layout_edge[2] = {100, 100};
  EXPECT_TRUE(target->ContainsPoint(layout_edge));
}

TEST_F(FragmentTest, PublishedPlatformStateUpdatesAndTargetExclusions) {
  auto renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      1, PlatformRendererType::kExtended);
  renderer->UpdateLayoutPosition(40, 60);
  renderer->UpdateScrollOffset(12, 80);
  renderer->UpdateViewSize(30, 50);
  renderer->UpdateSiblingOrder(3);
  auto target =
      fml::MakeRefCounted<PlatformEventTarget>(nullptr, 1, 1, 5, 7, 100, 100);
  target->SetRendererHostSign(1);
  target->SetPlatformRenderer(renderer->WeakFromThis());
  EXPECT_FLOAT_EQ(target->Left(), 5);
  EXPECT_FLOAT_EQ(target->Top(), 7);
  EXPECT_FLOAT_EQ(target->Width(), 100);
  EXPECT_FLOAT_EQ(target->Height(), 100);
  EXPECT_FALSE(target->SiblingOrder().has_value());
  EXPECT_FALSE(target->IsScrollContainer());
  EXPECT_FLOAT_EQ(target->ScrollOffsetX(), 0);
  EXPECT_FLOAT_EQ(target->ScrollOffsetY(), 0);
  target = fml::MakeRefCounted<PlatformEventTarget>(nullptr, kRootId, 2, 5, 7,
                                                    100, 100);
  target->SetRendererHostSign(1);
  target->SetPlatformRenderer(renderer->WeakFromThis());
  EXPECT_FALSE(target->IsScrollContainer());
  EXPECT_FLOAT_EQ(target->Top(), 7);
  EXPECT_FALSE(target->SiblingOrder().has_value());
  EXPECT_FLOAT_EQ(target->ScrollOffsetX(), 0);
  EXPECT_FLOAT_EQ(target->ScrollOffsetY(), 0);
  target->SetRendererHostSign(2);
  EXPECT_EQ(target->SiblingOrder(), 3);
  EXPECT_FLOAT_EQ(target->Top(), 60);
  EXPECT_TRUE(target->IsScrollContainer());
  EXPECT_FLOAT_EQ(target->ScrollOffsetX(), 12);
  EXPECT_FLOAT_EQ(target->ScrollOffsetY(), 80);
  // Reuse the host target to check that each published field stays independent.
  renderer->ClearPlatformState();
  renderer->UpdateIsOnTree(true);
  EXPECT_FALSE(target->IsScrollContainer());
  EXPECT_FLOAT_EQ(target->ScrollOffsetX(), 0);
  renderer->UpdateLayoutPosition(10, 20);
  renderer->UpdateScrollOffset(0, 80);
  renderer->UpdateStickyOffset(3, 40, true);
  EXPECT_FLOAT_EQ(target->Left(), 13);
  EXPECT_FLOAT_EQ(target->Top(), 60);
  EXPECT_FLOAT_EQ(target->ScrollOffsetY(), 80);
  renderer->UpdateLayoutPosition(15, 25);
  EXPECT_FLOAT_EQ(target->Top(), 65);
  renderer->UpdateScrollOffset(0, 0);
  EXPECT_FLOAT_EQ(target->ScrollOffsetY(), 0);
  EXPECT_TRUE(target->IsScrollContainer());
  EXPECT_EQ(target->SiblingOrder(), 3);
  renderer->UpdateStickyOffset(0, 0, false);
  EXPECT_FLOAT_EQ(target->Top(), 25);
  renderer->UpdateIsOnTree(false);
  EXPECT_FALSE(target->IsScrollContainer());
  EXPECT_FALSE(target->SiblingOrder().has_value());
  renderer->UpdateIsOnTree(true);
  EXPECT_FLOAT_EQ(target->Top(), 7);
  renderer->UpdateScrollOffset(15, 0);
  EXPECT_TRUE(target->IsScrollContainer());
  EXPECT_FLOAT_EQ(target->ScrollOffsetX(), 15);
  renderer->UpdateLayoutPosition(40, 60);
  renderer = nullptr;
  EXPECT_FLOAT_EQ(target->Top(), 7);
  EXPECT_FALSE(target->IsScrollContainer());
  EXPECT_FLOAT_EQ(target->ScrollOffsetX(), 0);
}

#if LYNX_ENABLE_WEB_POSITIONING
TEST_F(FragmentTest, ProjectedScrollHostKeepsItsOwnContentOffset) {
  auto page = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  auto outer = fml::MakeRefCounted<TestPlatformRenderer>(
      1, PlatformRendererType::kScroll);
  auto inner = fml::MakeRefCounted<TestPlatformRenderer>(
      2, PlatformRendererType::kExtended);
  // The outer scroller is a logical ancestor but absent from the hit path.
  DisplayListBuilder page_builder, inner_builder;
  page_builder.Begin(kRootId, PlatformRendererType::kPage, 0, 0, 200, 200)
      .DrawView(2, 0, 30)
      .End();
  inner_builder.Begin(2, PlatformRendererType::kExtended, 0, 30, 100, 80)
      .Begin(3, PlatformRendererType::kView, 0, 40, 20, 10)
      .End()
      .End();
  page->UpdateDisplayList(page_builder.Build());
  inner->UpdateDisplayList(inner_builder.Build());
  page->AddChild(inner);
  inner->AddScrollParent({1, ScrollParent::Mode::kFollow, 0, -30, 100, 120},
                         *outer);
  inner->UpdateLayoutPosition(5, 40);
  inner->UpdateStickyOffset(0, 5, true);
  inner->UpdateScrollOffset(0, 20);
  outer->UpdateScrollOffset(0, 15);

  TestNativePaintingCtxPlatformRef platform;
  platform.renderers_.insert_or_assign(kRootId, page);
  platform.renderers_.insert_or_assign(2, inner);
  auto root = platform.EnsureEventTargetTree(kRootId);
  ASSERT_TRUE(root);
  auto* helper = platform.GetEventTargetHelper();
  auto button = helper->GetEventTarget(3);
  ASSERT_TRUE(button);
  auto check = [&](float y) {
    SCOPED_TRACE(y);
    float point[] = {10, y};
    auto hit = root->HitTest(point);
    ASSERT_EQ(hit, button);
    float local[2], screen[2];
    ASSERT_TRUE(button->GetPointInTarget(local, root, point));
    EXPECT_FLOAT_EQ(local[0], 5);
    EXPECT_FLOAT_EQ(local[1], 5);
    helper->ConvertPointFromTargetToRootTarget(screen, button, local);
    EXPECT_FLOAT_EQ(screen[0], point[0]);
    EXPECT_FLOAT_EQ(screen[1], point[1]);
  };
  check(55);  // 40 layout + 5 sticky - 15 outer + 40 child - 20 inner + 5.
  inner->UpdateScrollOffset(0, 0);
  check(75);
  outer->UpdateIsOnTree(false);
  check(90);
  outer->UpdateIsOnTree(true);
  outer->UpdateScrollOffset(0, 25);
  check(65);
  inner->ClearScrollParents();
  inner->ApplyScrollProjection();
  check(90);
  EXPECT_EQ(root, platform.EnsureEventTargetTree(kRootId));
}
#endif  // LYNX_ENABLE_WEB_POSITIONING

TEST_F(FragmentTest, ReusedEventTargetTreeUsesPublishedScrollOffset) {
  auto root_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  DisplayListBuilder root_builder;
  root_builder
      .Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 100.f, 100.f)
      .DrawView(1, 0.f, 0.f)
      .End();
  root_renderer->UpdateDisplayList(root_builder.Build());

  auto scroll_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      1, PlatformRendererType::kExtended);
  DisplayListBuilder scroll_builder;
  scroll_builder.Begin(1, PlatformRendererType::kExtended, 0.f, 0.f, 100.f,
                       50.f, false, false);
  if constexpr (kSupportsWebPositioning) {
    scroll_builder.SetRootScrollInfo(nullptr, 0, 100, 80, true,
                                     ScrollClipSplit::kNone);
  }
  RoundedRectangle viewport;
  viewport.SetX(4);
  viewport.SetY(4);
  viewport.SetWidth(92);
  viewport.SetHeight(42);
  scroll_builder.ClipRect(viewport)
      .Begin(2, PlatformRendererType::kView, 0.f, 60.f, 20.f, 20.f)
      .End()
      .End();
  scroll_renderer->UpdateDisplayList(scroll_builder.Build());
  root_renderer->AddChild(scroll_renderer);

  TestNativePaintingCtxPlatformRef platform_ref;
  platform_ref.renderers_.insert_or_assign(kRootId, root_renderer);
  platform_ref.renderers_.insert_or_assign(1, scroll_renderer);
  auto root_target = platform_ref.EnsureEventTargetTree(kRootId);
  ASSERT_NE(root_target, nullptr);
  auto observed_target = platform_ref.GetEventTargetHelper()->GetEventTarget(2);
  ASSERT_NE(observed_target, nullptr);
  auto is_exposed = [&] {
    std::unordered_map<int32_t, CommonAncestorRect> ancestor_rects;
    float origin[2] = {0, 0};
    const float window[4] = {0, 0, 100, 100};
    return observed_target->IsVisibleForExposure(ancestor_rects, origin,
                                                 window);
  };
  EXPECT_TRUE(is_exposed());
  scroll_renderer->UpdateScrollOffset(0, 0);
  EXPECT_FALSE(is_exposed());

  float point[2] = {10.f, 40.f};
  auto hit_target = root_target->HitTest(point);
  ASSERT_NE(hit_target, nullptr);
  EXPECT_EQ(hit_target->Sign(), 1);

  int down[] = {PlatformInputEvent::kPointerEvent, 0, 0, 1};
  float down_point[] = {0.f, point[0], point[1]};
  ASSERT_TRUE(
      platform_ref.DispatchPlatformInputEvent(down, down_point, kRootId));
  EXPECT_TRUE(platform_ref.event_handler_->CanRespondFocus());

  scroll_renderer->UpdateScrollOffset(0, 30);
  EXPECT_FALSE(platform_ref.event_handler_->CanRespondFocus());
  EXPECT_TRUE(is_exposed());
  hit_target = root_target->HitTest(point);
  ASSERT_NE(hit_target, nullptr);
  EXPECT_EQ(hit_target->Sign(), 2);
  EXPECT_EQ(root_target, platform_ref.EnsureEventTargetTree(kRootId));

  if constexpr (kSupportsWebPositioning) {
    // Scrolling the child under the border leaves the border on the host.
    float left_edge[2] = {4.f, 40.f};
    float bottom_edge[2] = {10.f, 46.f};
    EXPECT_EQ(root_target->HitTest(left_edge)->Sign(), 2);
    EXPECT_EQ(root_target->HitTest(bottom_edge)->Sign(), 1);
  }
  scroll_renderer->UpdateScrollOffset(0, 0);
  EXPECT_FALSE(is_exposed());
  hit_target = root_target->HitTest(point);
  ASSERT_NE(hit_target, nullptr);
  EXPECT_EQ(hit_target->Sign(), 1);
}

TEST_F(FragmentTest, ProgrammaticPageChangeSuppressesTapAndRetargetsNextPress) {
  TestNativePaintingCtxPlatformRef platform_ref;
  auto root = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  auto swiper = fml::MakeRefCounted<TestPlatformRenderer>(
      1, PlatformRendererType::kExtended);
  DisplayListBuilder root_builder;
  root_builder.Begin(kRootId, PlatformRendererType::kPage, 0, 0, 100, 100)
      .DrawView(1, 0, 0)
      .End();
  root->UpdateDisplayList(root_builder.Build());
  DisplayListBuilder swiper_builder;
  swiper_builder.Begin(1, PlatformRendererType::kExtended, 0, 0, 100, 100)
      .Begin(2, PlatformRendererType::kView, 0, 0, 100, 100)
      .End()
      .Begin(3, PlatformRendererType::kView, 100, 0, 100, 100)
      .End()
      .End();
  swiper->UpdateDisplayList(swiper_builder.Build());
  root->AddChild(swiper);
  platform_ref.renderers_.insert_or_assign(kRootId, root);
  platform_ref.renderers_.insert_or_assign(1, swiper);
  swiper->UpdateScrollOffset(0, 0);
  ASSERT_NE(platform_ref.EnsureEventTargetTree(kRootId), nullptr);
  auto* helper = platform_ref.GetEventTargetHelper();
  auto first_page = helper->GetEventTarget(2);
  auto second_page = helper->GetEventTarget(3);
  ASSERT_NE(first_page, nullptr);
  ASSERT_NE(second_page, nullptr);
  first_page->SetEventSet({PlatformEventName::kTap, PlatformEventName::kClick});
  second_page->SetEventSet(
      {PlatformEventName::kTap, PlatformEventName::kClick});
  auto& handler = platform_ref.event_handler_;
  int down[] = {PlatformInputEvent::kPointerEvent, 0, 0, 1};
  int up[] = {PlatformInputEvent::kPointerEvent, 1, 0, 1};
  float point[] = {0.f, 20.f, 30.f};
  ASSERT_TRUE(platform_ref.DispatchPlatformInputEvent(down, point, kRootId));
  ASSERT_EQ(handler->first_target_sign_, first_page->Sign());
  ASSERT_TRUE(handler->CanDispatchRecognizedGesture());
  ASSERT_TRUE(handler->CanRespondTap(first_page));

  swiper->UpdateScrollOffset(100, 0);
  ASSERT_TRUE(platform_ref.DispatchPlatformInputEvent(up, point, kRootId));
  EXPECT_FALSE(handler->CanDispatchRecognizedGesture());
  EXPECT_FALSE(handler->CanRespondTap(first_page));
  platform_ref.DispatchPlatformTap();

  ASSERT_TRUE(platform_ref.DispatchPlatformInputEvent(down, point, kRootId));
  ASSERT_EQ(handler->first_target_sign_, second_page->Sign());
  ASSERT_TRUE(platform_ref.DispatchPlatformInputEvent(up, point, kRootId));
  EXPECT_TRUE(handler->CanDispatchRecognizedGesture());
  EXPECT_TRUE(handler->CanRespondTap(second_page));
}

TEST_F(FragmentTest, PlatformEventTargetHitTestAccountsForTransform) {
  auto root_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  DisplayListBuilder root_builder;
  root_builder
      .Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 200.f, 100.f)
      .DrawView(1, 0.f, 0.f)
      .End();
  root_renderer->UpdateDisplayList(root_builder.Build());

  auto child_renderer =
      fml::MakeRefCounted<TestPlatformRenderer>(1, PlatformRendererType::kView);
  gfx::Matrix44 transform;
  transform.preTranslate(40.f, 0.f, 0.f);
  DisplayListBuilder child_builder;
  child_builder.Begin(1, PlatformRendererType::kView, 20.f, 0.f, 20.f, 20.f)
      .End()
      .Transform(transform);
  child_renderer->UpdateDisplayList(child_builder.Build());
  root_renderer->AddChild(child_renderer);

  TestNativePaintingCtxPlatformRef platform_ref;
  platform_ref.renderers_.insert_or_assign(kRootId, root_renderer);
  platform_ref.renderers_.insert_or_assign(1, child_renderer);

  auto root_target = platform_ref.ReconstructEventTargetTreeRecursively();
  ASSERT_NE(root_target, nullptr);
  auto child_target = platform_ref.GetEventTargetHelper()->GetEventTarget(1);
  ASSERT_NE(child_target, nullptr);
  ASSERT_NE(child_target->Transform(), nullptr);

  float root_point[2] = {65.f, 5.f};
  auto hit_target = root_target->HitTest(root_point);
  ASSERT_NE(hit_target, nullptr);
  EXPECT_EQ(hit_target->Sign(), 1);

  float child_point[2] = {0.f, 0.f};
  platform_ref.GetEventTargetHelper()->ConvertPointFromAncestorToDescendant(
      child_point, root_target, child_target, root_point);
  EXPECT_FLOAT_EQ(child_point[0], 5.f);
  EXPECT_FLOAT_EQ(child_point[1], 5.f);

  float converted_root_point[2] = {0.f, 0.f};
  platform_ref.GetEventTargetHelper()->ConvertPointFromDescendantToAncestor(
      converted_root_point, child_target, root_target, child_point);
  EXPECT_FLOAT_EQ(converted_root_point[0], root_point[0]);
  EXPECT_FLOAT_EQ(converted_root_point[1], root_point[1]);
}

TEST_F(FragmentTest, PlatformEventTargetHitTestUsesDisjointRegions) {
  auto target = fml::MakeRefCounted<PlatformEventTarget>(nullptr, kRootId, 1,
                                                         0.f, 0.f, 100.f, 60.f);
  target->AddHitTestRegion({0.f, 0.f, 40.f, 20.f});
  target->AddHitTestRegion({60.f, 40.f, 100.f, 60.f});

  float first_line[2] = {20.f, 10.f};
  EXPECT_TRUE(target->ContainsPoint(first_line));
  float second_line[2] = {80.f, 50.f};
  EXPECT_TRUE(target->ContainsPoint(second_line));
  float gap[2] = {50.f, 30.f};
  EXPECT_FALSE(target->ContainsPoint(gap));
}

TEST_F(FragmentTest, PlatformEventTargetHitTestPrefersNestedInlineTarget) {
  auto root_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  DisplayListBuilder root_builder;
  root_builder
      .Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 100.f, 100.f)
      .DrawView(1, 0.f, 0.f)
      .End();
  root_renderer->UpdateDisplayList(root_builder.Build());

  auto text_renderer =
      fml::MakeRefCounted<TestPlatformRenderer>(1, PlatformRendererType::kText);
  DisplayListBuilder text_builder;
  text_builder.Begin(1, PlatformRendererType::kText, 0.f, 0.f, 100.f, 20.f)
      .End();
  text_renderer->UpdateDisplayList(text_builder.Build());
  root_renderer->AddChild(text_renderer);

  TestNativePaintingCtxPlatformRef platform_ref;
  platform_ref.renderers_.insert_or_assign(kRootId, root_renderer);
  platform_ref.renderers_.insert_or_assign(1, text_renderer);

  auto root_target = platform_ref.ReconstructEventTargetTreeRecursively();
  ASSERT_NE(root_target, nullptr);
  EXPECT_EQ(platform_ref.get_text_event_target_regions_call_count, 0);

  platform_ref.UpdateTextEventTargetRanges(1, {{2, 0, 2}, {3, 2, 4}});
  platform_ref.text_event_target_regions[1] = {{3, 20.f, 0.f, 20.f, 20.f},
                                               {2, 0.f, 0.f, 60.f, 20.f}};

  root_target = platform_ref.ReconstructEventTargetTreeRecursively();
  ASSERT_NE(root_target, nullptr);
  EXPECT_EQ(platform_ref.get_text_event_target_regions_call_count, 1);
  float point[2] = {30.f, 10.f};
  auto hit_target = root_target->HitTest(point);
  ASSERT_NE(hit_target, nullptr);
  EXPECT_EQ(hit_target->Sign(), 3);
}

TEST_F(FragmentTest,
       PlatformEventTargetHitTestDescendsIntoOverflowVisibleChild) {
  auto root_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  DisplayListBuilder builder;
  builder.Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 100.f, 100.f)
      .Begin(1, PlatformRendererType::kView, 0.f, 0.f, 20.f, 20.f, true, true)
      .Begin(2, PlatformRendererType::kView, 30.f, 0.f, 10.f, 10.f)
      .End()
      .End()
      .End();
  root_renderer->UpdateDisplayList(builder.Build());

  TestNativePaintingCtxPlatformRef platform_ref;
  platform_ref.renderers_.insert_or_assign(kRootId, root_renderer);

  auto root_target = platform_ref.ReconstructEventTargetTreeRecursively();
  ASSERT_NE(root_target, nullptr);
  auto overflow_target = platform_ref.GetEventTargetHelper()->GetEventTarget(1);
  ASSERT_NE(overflow_target, nullptr);
  EXPECT_TRUE(overflow_target->OverflowX());
  EXPECT_TRUE(overflow_target->OverflowY());

  float point[2] = {35.f, 5.f};
  auto hit_target = root_target->HitTest(point);
  ASSERT_NE(hit_target, nullptr);
  EXPECT_EQ(hit_target->Sign(), 2);

  // Outside both visual boxes, only the registered child's expanded target
  // hits.
  auto child = platform_ref.GetEventTargetHelper()->GetEventTarget(2);
  ASSERT_NE(child, nullptr);
  child->SetMinimumTouchTargetSize(48);
  float expanded_point[2] = {45.f, 5.f};
  EXPECT_EQ(root_target->HitTest(expanded_point), root_target);
  EXPECT_EQ(
      root_target->HitTest(
          expanded_point, PlatformEventTarget::HitTestMode::kRegisteredTargets),
      child);
}

TEST_F(FragmentTest,
       PlatformEventTargetHitTestSkipsLayoutOnlyButKeepsDescendants) {
  auto root_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  DisplayListBuilder builder;
  builder.Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 100.f, 100.f)
      .Begin(3, PlatformRendererType::kView, 0.f, 0.f, 100.f, 100.f)
      .End()
      .Begin(1, PlatformRendererType::kView, 0.f, 0.f, 20.f, 20.f, true, true,
             true)
      .Begin(4, PlatformRendererType::kView, 0.f, 0.f, 20.f, 20.f, true, true,
             true)
      .Begin(2, PlatformRendererType::kView, 30.f, 0.f, 10.f, 10.f)
      .End()
      .End()
      .End()
      .End();
  root_renderer->UpdateDisplayList(builder.Build());

  TestNativePaintingCtxPlatformRef platform_ref;
  platform_ref.renderers_.insert_or_assign(kRootId, root_renderer);

  auto root_target = platform_ref.ReconstructEventTargetTreeRecursively();
  ASSERT_NE(root_target, nullptr);
  auto layout_only_target =
      platform_ref.GetEventTargetHelper()->GetEventTarget(1);
  ASSERT_NE(layout_only_target, nullptr);
  EXPECT_TRUE(layout_only_target->IsLayoutOnly());
  auto nested_layout_only_target =
      platform_ref.GetEventTargetHelper()->GetEventTarget(4);
  ASSERT_NE(nested_layout_only_target, nullptr);
  EXPECT_TRUE(nested_layout_only_target->IsLayoutOnly());

  float descendant_point[2] = {35.f, 5.f};
  auto hit_target = root_target->HitTest(descendant_point);
  ASSERT_NE(hit_target, nullptr);
  EXPECT_EQ(hit_target->Sign(), 2);

  float event_through_point[2] = {5.f, 5.f};
  hit_target = root_target->HitTest(event_through_point);
  ASSERT_NE(hit_target, nullptr);
  EXPECT_EQ(hit_target->Sign(), 3);
}

TEST_F(FragmentTest, SplitPointerSequenceKeepsItsFirstTargetUntilTap) {
  TestNativePaintingCtxPlatformRef ref;
  auto root = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  DisplayListBuilder builder;
  builder.Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 200.f, 100.f)
      .Begin(1, PlatformRendererType::kView, 0.f, 0.f, 100.f, 100.f)
      .End()
      .Begin(2, PlatformRendererType::kView, 100.f, 0.f, 100.f, 100.f)
      .End()
      .End();
  root->UpdateDisplayList(builder.Build());
  ref.renderers_.insert_or_assign(kRootId, root);
  auto send = [&](int action, int id, float x) {
    int data[] = {0, action, 0, 1};
    float point[] = {static_cast<float>(id), x, 10.f};
    EXPECT_TRUE(ref.DispatchPlatformInputEvent(data, point, kRootId));
  };
  auto& handler = *ref.event_handler_;
  send(0, 0, 10.f);
  send(1, 0, 10.f);
  send(0, 1, 110.f);
  EXPECT_EQ(handler.FirstTargetSign(), 2);
  EXPECT_FLOAT_EQ(handler.first_pointer_down_point_[0], 110.f);
  send(0, 0, 10.f);
  send(2, 0, 80.f);
  EXPECT_TRUE(handler.CanRespondFocus());
  send(1, 1, 110.f);
  send(0, 1, 10.f);
  send(2, 1, 80.f);
  send(1, 1, 80.f);
  send(1, 0, 80.f);
  EXPECT_EQ(handler.FirstTargetSign(), 2);
  EXPECT_TRUE(handler.CanRespondFocus());
  send(0, 3, 10.f);
  send(2, 3, 80.f);
  EXPECT_FALSE(handler.CanRespondFocus());
  send(3, 3, 80.f);
  send(0, 4, 110.f);
  EXPECT_EQ(handler.FirstTargetSign(), 2);
  EXPECT_TRUE(handler.CanRespondFocus());
}

TEST_F(FragmentTest, PlatformPointerSequenceUpdatesEngineActiveResponseChain) {
  auto tasm = std::make_unique<TemplateAssembler>(
      *tasm_mediator, std::move(manager), tasm_mediator.get(),
      shell::kUnknownInstanceId);
  auto* element_manager = tasm->page_proxy()->element_manager().get();
  fml::MessageLoop::EnsureInitializedForCurrentThread();
  auto engine_actor = std::make_shared<shell::LynxActor<shell::LynxEngine>>(
      std::make_unique<shell::LynxEngine>(std::move(tasm), nullptr, nullptr,
                                          base::LogContext{},
                                          shell::kUnknownInstanceId),
      fml::MessageLoop::GetCurrent().GetTaskRunner());
  auto page = element_manager->CreateFiberPage("0", 0);
  auto parent = element_manager->CreateFiberView();
  auto child = element_manager->CreateFiberView();
  page->InsertNode(parent);
  parent->InsertNode(child);
  ASSERT_FALSE(child->IsDetached());

  TestNativePaintingCtxPlatformRef ref;
  ref.SetLynxEngineActorForPlatformContextRef(engine_actor);
  ref.UpdateEventInfo(true);
  auto root = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  DisplayListBuilder builder;
  builder.Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 200.f, 100.f)
      .Begin(parent->impl_id(), PlatformRendererType::kView, 10.f, 10.f, 80.f,
             80.f)
      .Begin(child->impl_id(), PlatformRendererType::kView, 10.f, 10.f, 40.f,
             40.f)
      .End()
      .End()
      .End();
  root->UpdateDisplayList(builder.Build());
  ref.renderers_.insert_or_assign(kRootId, root);

  constexpr int kDown = 0;
  constexpr int kUp = 1;
  constexpr int kCancel = 3;
  for (int terminal_action : {kUp, kCancel}) {
    SCOPED_TRACE(terminal_action);
    int down[] = {PlatformInputEvent::kPointerEvent, kDown, 0, 1};
    float point[] = {0.f, 30.f, 30.f};
    ASSERT_TRUE(ref.DispatchPlatformInputEvent(down, point, kRootId));
    EXPECT_EQ(child->data_model()->GetPseudoState(), kPseudoStateActive);
    EXPECT_EQ(parent->data_model()->GetPseudoState(), kPseudoStateActive);

    // The platform can cancel the sequence without reporting any contacts.
    int terminal[] = {PlatformInputEvent::kPointerEvent, terminal_action, 0,
                      terminal_action == kUp ? 1 : 0};
    ASSERT_TRUE(ref.DispatchPlatformInputEvent(terminal, point, kRootId));
    EXPECT_EQ(child->data_model()->GetPseudoState(), kPseudoStateNone);
    EXPECT_EQ(parent->data_model()->GetPseudoState(), kPseudoStateNone);
  }
}

TEST_F(FragmentTest, PlatformTapSlopMatchesThePlatformMovementBoundary) {
  TestNativePaintingCtxPlatformRef ref;
  auto root = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  DisplayListBuilder builder;
  builder.Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 200.f, 200.f)
      .Begin(1, PlatformRendererType::kView, 0.f, 0.f, 200.f, 200.f)
      .End()
      .End();
  root->UpdateDisplayList(builder.Build());
  ref.renderers_.insert_or_assign(kRootId, root);
  ref.UpdatePlatformEventBundle(
      1, PlatformEventBundle({{PlatformEventPropName::kMinimumTouchTargetSize,
                               lepus::Value(0.f)}},
                             {}));
  auto accepts = [&](float dx, float dy) {
    int data[] = {0, 0, 0, 1};
    float point[] = {0.f, 80.f, 80.f};
    ref.DispatchPlatformInputEvent(data, point, kRootId);
    EXPECT_EQ(ref.event_handler_->FirstTargetSign(), 1);
    data[1] = 2;
    point[1] += dx;
    point[2] += dy;
    ref.DispatchPlatformInputEvent(data, point, kRootId);
    data[1] = 1;
    ref.DispatchPlatformInputEvent(data, point, kRootId);
    const bool can_focus = ref.event_handler_->CanRespondFocus();
    EXPECT_EQ(ref.event_handler_->CanDispatchRecognizedGesture(),
              GetOSType() == OSType::kIOS || can_focus);
    return can_focus;
  };
  for (bool raw_input : {false, true}) {
    SCOPED_TRACE(::testing::Message() << "raw_input=" << raw_input);
    ref.SetRawInputEnabled(raw_input);
    EXPECT_TRUE(accepts(50.f, 0.f));
    EXPECT_EQ(accepts(-40.f, 40.f), GetOSType() == OSType::kAndroid);
    EXPECT_FALSE(accepts(0.f, -51.f));
  }
}

TEST_F(FragmentTest, PlatformEventHandlerUsesRebuiltTargetsForPointerState) {
  auto root_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  auto build_tree = [&](float parent_x, float parent_y) {
    DisplayListBuilder builder;
    builder.Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 200.f, 200.f)
        .Begin(1, PlatformRendererType::kView, parent_x, parent_y, 100.f, 100.f)
        .Begin(2, PlatformRendererType::kView, 5.f, 7.f, 40.f, 40.f)
        .End()
        .End()
        .End();
    root_renderer->UpdateDisplayList(builder.Build());
  };
  build_tree(10.f, 20.f);

  TestNativePaintingCtxPlatformRef platform_ref;
  platform_ref.renderers_.insert_or_assign(kRootId, root_renderer);
  auto* helper = platform_ref.GetEventTargetHelper();
  auto root = platform_ref.EnsureEventTargetTree(kRootId);
  auto target = helper->GetEventTarget(2);
  ASSERT_NE(root, nullptr);
  ASSERT_NE(target, nullptr);
  target->SetEventSet({PlatformEventName::kClick});
  auto old_root = root->WeakFromThis();
  auto old_target = target->WeakFromThis();

  int down_data[] = {0, 0, 0, 1};
  float down_point[] = {0.f, 20.f, 30.f};
  ASSERT_TRUE(
      platform_ref.DispatchPlatformInputEvent(down_data, down_point, kRootId));
  EXPECT_FALSE(platform_ref.event_handler_->EventThrough());

  build_tree(30.f, 40.f);
  platform_ref.MarkEventTargetRootDirty(kRootId);
  auto rebuilt_root = platform_ref.EnsureEventTargetTree(kRootId);
  ASSERT_NE(rebuilt_root, nullptr);
  ASSERT_NE(root.get(), rebuilt_root.get());
  ASSERT_NE(target.get(), helper->GetEventTarget(2).get());
  helper->GetEventTarget(1)->SetEventThrough(LynxEventPropStatus::kEnable);
  root = nullptr;
  target = nullptr;
  EXPECT_FALSE(old_root);
  EXPECT_FALSE(old_target);

  // Rebuilding the target tree does not change behavior cached on pointer down.
  EXPECT_FALSE(platform_ref.event_handler_->EventThrough());
  int move_data[] = {0, 2, 0, 1};
  float move_point[] = {0.f, 40.f, 50.f};
  PlatformPointerEvent move_event(move_data, move_point);
  auto pointer_map = lepus::Value(lepus::Dictionary::Create());
  platform_ref.event_handler_->AddTargetPointerMap(pointer_map, move_event);
  auto it = pointer_map.Table()->find("2");
  ASSERT_NE(it, pointer_map.Table()->end());
  ASSERT_EQ(it->second.Array()->size(), 1u);
  auto pointer = it->second.Array()->get(0).Array();
  EXPECT_FLOAT_EQ(pointer->get(3).Number(), 40.f);
  EXPECT_FLOAT_EQ(pointer->get(4).Number(), 50.f);
  EXPECT_FLOAT_EQ(pointer->get(5).Number(), 5.f);
  EXPECT_FLOAT_EQ(pointer->get(6).Number(), 3.f);
}

class PositionChangePointerTest : public FragmentTest,
                                  public ::testing::WithParamInterface<bool> {};

INSTANTIATE_TEST_SUITE_P(InputModes, PositionChangePointerTest,
                         ::testing::Bool());

TEST_P(PositionChangePointerTest, RefreshesOnTouchEndWithoutNativeTap) {
  TestNativePaintingCtxPlatformRef ref;
  ref.root_view_location = {100.f, 200.f};
  ref.SetRawInputEnabled(GetParam());
  auto root = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  DisplayListBuilder builder;
  builder.Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 200.f, 200.f)
      .Begin(1, PlatformRendererType::kView, 10.f, 20.f, 50.f, 40.f)
      .End()
      .End();
  root->UpdateDisplayList(builder.Build());
  ref.renderers_.insert_or_assign(kRootId, root);
  ref.UpdatePlatformEventBundle(
      1, PlatformEventBundle({}, {PlatformEventName::kPositionChange,
                                  PlatformEventName::kTouchEnd}));
  auto& observer = ref.position_change_observer_;
  observer.DispatchPositionChange();
  using Rect = std::array<float, 4>;
  EXPECT_EQ(observer.targets_[1], (Rect{110.f, 220.f, 50.f, 40.f}));

  int down[] = {0, 0, 0, 1};
  float point[] = {0.f, 20.f, 30.f};
  ASSERT_TRUE(ref.DispatchPlatformInputEvent(down, point, kRootId));
  ref.root_view_location[1] = 300.f;
  EXPECT_EQ(observer.targets_[1], (Rect{110.f, 220.f, 50.f, 40.f}));
  int up[] = {0, 1, 0, 1};
  ASSERT_TRUE(ref.DispatchPlatformInputEvent(up, point, kRootId));
  EXPECT_EQ(observer.targets_[1], (Rect{110.f, 320.f, 50.f, 40.f}));

  ref.root_view_location[1] = 400.f;
  ref.DispatchPlatformTap();
  EXPECT_EQ(observer.targets_[1], (Rect{110.f, 320.f, 50.f, 40.f}));
}

TEST_F(FragmentTest, AppliedListScrollStateRefreshesPositionChange) {
  fml::MessageLoop::EnsureInitializedForCurrentThread();
  auto& loop = fml::MessageLoop::GetCurrent();
  auto ref = std::make_shared<TestNativePaintingCtxPlatformRef>();
  ref->root_view_location = {100.f, 200.f};
  auto& observer = ref->position_change_observer_;
  observer.task_runner_ = loop.GetTaskRunner();
  auto platform = std::make_unique<MockPaintingContext>();
  platform->platform_ref_ = ref;
  PaintingContext painting(std::move(platform));
  auto root = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  auto list =
      fml::MakeRefCounted<TestPlatformRenderer>(1, PlatformRendererType::kList);
  DisplayListBuilder child;
  child.Begin(1, PlatformRendererType::kList, 0.f, 0.f, 100.f, 100.f)
      .Begin(100, PlatformRendererType::kView, 10.f, 60.f, 20.f, 30.f)
      .End()
      .End();
  DisplayListBuilder page;
  page.Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 300.f, 400.f)
      .DrawView(1, 0.f, 0.f)
      .End();
  ref->renderers_.insert_or_assign(kRootId, root);
  ref->renderers_.insert_or_assign(1, list);
  ref->UpdateDisplayList(1, child.Build());
  ref->UpdateDisplayList(kRootId, page.Build());
  ref->UpdatePlatformEventBundle(
      100, PlatformEventBundle({}, {PlatformEventName::kPositionChange}));
  loop.RunExpiredTasksNow();
  using Rect = std::array<float, 4>;
  ASSERT_EQ(observer.targets_[100], (Rect{110.f, 260.f, 20.f, 30.f}));

  // Scroll projections refresh positions without host movement or touch input.
  painting.ApplyListScrollState(1, 10.f, 30.f, 200.f, 400.f, true);
  EXPECT_TRUE(observer.check_pending_);
  loop.RunExpiredTasksNow();
  EXPECT_EQ(observer.targets_[100], (Rect{100.f, 230.f, 20.f, 30.f}));

  painting.ApplyListScrollState(1, 15.f, 35.f, 200.f, 400.f, true);
  painting.ApplyListScrollState(1, 20.f, 40.f, 200.f, 400.f, true);
  EXPECT_TRUE(observer.check_pending_);
  loop.RunExpiredTasksNow();
  EXPECT_EQ(observer.targets_[100], (Rect{90.f, 220.f, 20.f, 30.f}));

  // Handing scrolling back to the platform still publishes its final state.
  painting.ApplyListScrollState(1, 0.f, 0.f, 200.f, 400.f, false);
  loop.RunExpiredTasksNow();
  EXPECT_EQ(observer.targets_[100], (Rect{110.f, 260.f, 20.f, 30.f}));
  ref->UpdatePlatformEventBundle(100, {});
  painting.ApplyListScrollState(1, 10.f, 30.f, 200.f, 400.f, true);
  EXPECT_TRUE(observer.targets_.empty());
  EXPECT_FALSE(observer.check_pending_);
}

TEST_F(FragmentTest, PositionChangeTracksListenerWindowRect) {
  auto root_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  DisplayListBuilder builder;
  builder.Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 200.f, 200.f)
      .Begin(1, PlatformRendererType::kView, 10.f, 20.f, 50.f, 40.f)
      .End()
      .End();
  root_renderer->UpdateDisplayList(builder.Build());

  TestNativePaintingCtxPlatformRef platform_ref;
  platform_ref.renderers_.insert_or_assign(kRootId, root_renderer);
  // The event bundle registers the listener.
  platform_ref.UpdatePlatformEventBundle(
      1, PlatformEventBundle({}, {PlatformEventName::kPositionChange}));
  platform_ref.root_view_location = {100.f, 200.f};
  ASSERT_NE(platform_ref.EnsureEventTargetTree(kRootId), nullptr);
  auto& observer = platform_ref.position_change_observer_;
  ASSERT_EQ(observer.targets_.count(1), 1u);
  observer.DispatchPositionChange();
  using Rect = std::array<float, 4>;
  EXPECT_EQ(observer.targets_[1], (Rect{110.f, 220.f, 50.f, 40.f}));

  // Moving the host view is picked up by the frame-rate sampling.
  platform_ref.root_view_location = {100.f, 150.f};
  observer.CheckRootViewLocation();
  EXPECT_TRUE(observer.check_pending_);
  observer.DispatchPositionChange();
  EXPECT_EQ(observer.targets_[1], (Rect{110.f, 170.f, 50.f, 40.f}));

  // A synchronous check samples the latest host position.
  platform_ref.root_view_location = {100.f, 100.f};
  observer.DispatchPositionChange();
  EXPECT_EQ(observer.targets_[1], (Rect{110.f, 120.f, 50.f, 40.f}));

  // While detached nothing is sent; re-attaching at the same location still
  // forces a check and drops the dedup cache so every target is reported.
  platform_ref.root_view_in_window = false;
  observer.DispatchPositionChange();
  EXPECT_TRUE(observer.window_origin_lost_);
  observer.UpdateTarget(99, true);
  observer.targets_[99] = Rect{};
  platform_ref.root_view_in_window = true;
  observer.CheckRootViewLocation();
  EXPECT_TRUE(observer.check_pending_);
  observer.DispatchPositionChange();
  EXPECT_FALSE(observer.window_origin_lost_);
  EXPECT_FALSE(observer.targets_[99].has_value());
  observer.UpdateTarget(99, false);
  EXPECT_EQ(observer.targets_[1], (Rect{110.f, 120.f, 50.f, 40.f}));

  platform_ref.UpdatePlatformEventBundle(1, PlatformEventBundle());
  EXPECT_TRUE(observer.targets_.empty());
}

TEST_F(FragmentTest, PositionChangeUsesPhysicalPixelsAcrossLayoutUnits) {
  for (const auto& config : {LynxEnvConfig(1080, 1920, 1.f, 3.0),
                             LynxEnvConfig(1080, 1920, 3.f, 1.0)}) {
    const float unit = config.LayoutsUnitPerPx();
    auto root_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
        kRootId, PlatformRendererType::kPage);
    DisplayListBuilder builder;
    builder
        .Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 200.f * unit,
               200.f * unit)
        .Begin(1, PlatformRendererType::kView, 10.f * unit, 20.f * unit,
               50.f * unit, 40.f * unit)
        .End()
        .End();
    root_renderer->UpdateDisplayList(builder.Build());
    TestNativePaintingCtxPlatformRef platform_ref;
    platform_ref.renderers_.insert_or_assign(kRootId, root_renderer);
    auto* helper = platform_ref.GetEventTargetHelper();
    helper->SetLayoutsUnitPerPx(unit);
    helper->SetPhysicalPixelsPerLayoutUnit(
        config.PhysicalPixelsPerLayoutUnit());
    platform_ref.root_view_location = {100.f * unit, 200.f * unit};
    platform_ref.UpdatePlatformEventBundle(
        1, PlatformEventBundle({}, {PlatformEventName::kPositionChange}));
    platform_ref.position_change_observer_.DispatchPositionChange();
    using Rect = std::array<float, 4>;
    EXPECT_EQ(platform_ref.position_change_observer_.targets_[1],
              (Rect{330.f, 660.f, 150.f, 120.f}));
  }
}

TEST_F(FragmentTest, PositionChangeTasksUsePlatformRefLifetime) {
  fml::MessageLoop::EnsureInitializedForCurrentThread();
  auto& loop = fml::MessageLoop::GetCurrent();
  auto ref = std::make_shared<TestNativePaintingCtxPlatformRef>();
  auto& observer = ref->position_change_observer_;
  observer.task_runner_ = loop.GetTaskRunner();
  observer.UpdateTarget(1, true);
  EXPECT_TRUE(observer.check_pending_);
  loop.RunExpiredTasksNow();
  EXPECT_FALSE(observer.check_pending_);

  observer.RequestCheck();
  std::weak_ptr<TestNativePaintingCtxPlatformRef> weak_ref = ref;
  ref.reset();
  EXPECT_TRUE(weak_ref.expired());
  loop.RunExpiredTasksNow();
}

TEST_F(FragmentTest, PositionChangeTracksIndependentRootOffset) {
  constexpr int32_t kIndependentRootId = 20;
  auto page_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  auto independent_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      kIndependentRootId, PlatformRendererType::kView);
  DisplayListBuilder page_builder;
  page_builder
      .Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 200.f, 200.f)
      .End();
  page_renderer->UpdateDisplayList(page_builder.Build());
  DisplayListBuilder independent_builder;
  independent_builder
      .Begin(kIndependentRootId, PlatformRendererType::kView, 0.f, 0.f, 100.f,
             100.f)
      .Begin(21, PlatformRendererType::kView, 3.f, 4.f, 50.f, 50.f)
      .End()
      .End();
  independent_renderer->UpdateDisplayList(independent_builder.Build());

  TestNativePaintingCtxPlatformRef platform_ref;
  platform_ref.renderers_.insert_or_assign(kRootId, page_renderer);
  platform_ref.renderers_.insert_or_assign(kIndependentRootId,
                                           independent_renderer);
  platform_ref.UpdatePlatformEventBundle(
      21, PlatformEventBundle({}, {PlatformEventName::kPositionChange}));
  auto& observer = platform_ref.position_change_observer_;
  observer.DispatchPositionChange();
  ASSERT_FALSE(observer.check_pending_);
  platform_ref.SetPlatformEventRootActive(kIndependentRootId, true);
  EXPECT_TRUE(observer.check_pending_);
  platform_ref.SetPlatformEventRootOffset(kIndependentRootId, 30.f, 40.f);
  observer.DispatchPositionChange();
  using Rect = std::array<float, 4>;
  EXPECT_EQ(observer.targets_[21], (Rect{33.f, 44.f, 50.f, 50.f}));

  platform_ref.SetPlatformEventRootOffset(kIndependentRootId, 60.f, 40.f);
  EXPECT_TRUE(observer.check_pending_);
  observer.DispatchPositionChange();
  EXPECT_EQ(observer.targets_[21], (Rect{63.f, 44.f, 50.f, 50.f}));

  // A dirty independent root is rebuilt before positions are read.
  DisplayListBuilder moved_builder;
  moved_builder
      .Begin(kIndependentRootId, PlatformRendererType::kView, 0.f, 0.f, 100.f,
             100.f)
      .Begin(21, PlatformRendererType::kView, 13.f, 4.f, 50.f, 50.f)
      .End()
      .End();
  independent_renderer->UpdateDisplayList(moved_builder.Build());
  platform_ref.MarkEventTargetRootDirty(kIndependentRootId);
  observer.DispatchPositionChange();
  EXPECT_EQ(observer.targets_[21], (Rect{73.f, 44.f, 50.f, 50.f}));
}

TEST_F(FragmentTest, PositionChangeObserverUsesConfiguredFrameRate) {
  TestNativePaintingCtxPlatformRef platform_ref;
  platform_ref.SetPositionEventConfig(10);
  EXPECT_EQ(platform_ref.GetExposureIntervalMs(), 100);
}

TEST_F(FragmentTest, PlatformEventHandlerSkipsDeletedPointerTargets) {
  auto root_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  DisplayListBuilder builder;
  builder.Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 200.f, 100.f)
      .Begin(1, PlatformRendererType::kView, 0.f, 0.f, 50.f, 50.f)
      .End()
      .Begin(2, PlatformRendererType::kView, 100.f, 0.f, 50.f, 50.f)
      .End()
      .End();
  root_renderer->UpdateDisplayList(builder.Build());

  TestNativePaintingCtxPlatformRef platform_ref;
  platform_ref.renderers_.insert_or_assign(kRootId, root_renderer);
  ASSERT_NE(platform_ref.EnsureEventTargetTree(kRootId), nullptr);
  platform_ref.GetEventTargetHelper()->GetEventTarget(1)->SetEventSet(
      {PlatformEventName::kClick});
  int down_data[] = {0, 0, 0, 2};
  float points[] = {0.f, 10.f, 10.f, 1.f, 110.f, 10.f};
  ASSERT_TRUE(
      platform_ref.DispatchPlatformInputEvent(down_data, points, kRootId));
  ASSERT_TRUE(platform_ref.event_handler_->CanRespondFocus());

  DisplayListBuilder rebuilt_builder;
  rebuilt_builder
      .Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 200.f, 100.f)
      .Begin(2, PlatformRendererType::kView, 100.f, 0.f, 50.f, 50.f)
      .End()
      .End();
  root_renderer->UpdateDisplayList(rebuilt_builder.Build());
  platform_ref.MarkEventTargetRootDirty(kRootId);
  ASSERT_NE(platform_ref.EnsureEventTargetTree(kRootId), nullptr);
  ASSERT_EQ(platform_ref.GetEventTargetHelper()->GetEventTarget(1), nullptr);
  EXPECT_FALSE(platform_ref.event_handler_->CanRespondFocus());

  int move_data[] = {0, 2, 0, 2};
  PlatformPointerEvent move_event(move_data, points);
  auto pointer_map = lepus::Value(lepus::Dictionary::Create());
  platform_ref.event_handler_->AddTargetPointerMap(pointer_map, move_event);
  EXPECT_EQ(pointer_map.Table()->size(), 1u);
  EXPECT_EQ(pointer_map.Table()->find("1"), pointer_map.Table()->end());
  auto it = pointer_map.Table()->find("2");
  ASSERT_NE(it, pointer_map.Table()->end());
  ASSERT_EQ(it->second.Array()->size(), 1u);
  auto pointer = it->second.Array()->get(0).Array();
  EXPECT_EQ(pointer->get(0).Number(), 1);
  EXPECT_FLOAT_EQ(pointer->get(5).Number(), 10.f);
  EXPECT_FLOAT_EQ(pointer->get(6).Number(), 10.f);

  // Up and cancel must also tolerate deleted signs in the saved response chain.
  int up_data[] = {0, 1, 0, 2};
  EXPECT_TRUE(
      platform_ref.DispatchPlatformInputEvent(up_data, points, kRootId));
  EXPECT_TRUE(platform_ref.event_handler_->pseudo_statuses_.empty());
  platform_ref.DispatchPlatformTap();
  int cancel_data[] = {0, 3, 0, 2};
  EXPECT_TRUE(
      platform_ref.DispatchPlatformInputEvent(cancel_data, points, kRootId));
}

TEST_F(FragmentTest,
       PlatformEventHandlerKeepsClickChainIdentityAcrossRebuilds) {
  auto root_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  auto build_tree = [&](int32_t parent_sign) {
    DisplayListBuilder builder;
    builder.Begin(kRootId, PlatformRendererType::kPage, 0.f, 0.f, 100.f, 100.f)
        .Begin(parent_sign, PlatformRendererType::kView, 0.f, 0.f, 100.f, 100.f)
        .Begin(2, PlatformRendererType::kView, 0.f, 0.f, 50.f, 50.f)
        .End()
        .End()
        .End();
    root_renderer->UpdateDisplayList(builder.Build());
  };
  build_tree(1);

  TestNativePaintingCtxPlatformRef platform_ref;
  platform_ref.renderers_.insert_or_assign(kRootId, root_renderer);
  auto* helper = platform_ref.GetEventTargetHelper();
  ASSERT_NE(platform_ref.EnsureEventTargetTree(kRootId), nullptr);
  helper->GetEventTarget(2)->SetEventSet({PlatformEventName::kClick});
  int down_data[] = {0, 0, 0, 1};
  float point[] = {0.f, 10.f, 10.f};
  ASSERT_TRUE(
      platform_ref.DispatchPlatformInputEvent(down_data, point, kRootId));

  auto old_target = helper->GetEventTarget(2)->WeakFromThis();
  platform_ref.MarkEventTargetRootDirty(kRootId);
  ASSERT_NE(platform_ref.EnsureEventTargetTree(kRootId), nullptr);
  EXPECT_FALSE(old_target);
  EXPECT_FALSE(platform_ref.event_handler_->IsPointerMoveOutside(
      helper->GetEventTarget(2)));

  // Reparenting keeps the leaf sign but changes the chain captured on down.
  build_tree(3);
  platform_ref.MarkEventTargetRootDirty(kRootId);
  ASSERT_NE(platform_ref.EnsureEventTargetTree(kRootId), nullptr);
  EXPECT_TRUE(platform_ref.event_handler_->IsPointerMoveOutside(
      helper->GetEventTarget(2)));
}

TEST_F(FragmentTest,
       PlatformEventHandlerRejectsPointerTargetMovedToAnotherRoot) {
  constexpr int32_t kIndependentRootId = 20;
  TestNativePaintingCtxPlatformRef platform_ref;
  auto page_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      kRootId, PlatformRendererType::kPage);
  auto independent_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
      kIndependentRootId, PlatformRendererType::kView);
  auto build_tree = [](const fml::RefPtr<TestPlatformRenderer>& renderer,
                       bool has_child) {
    DisplayListBuilder builder;
    builder.Begin(renderer->GetId(), renderer->GetPlatformRendererType(), 0.f,
                  0.f, 100.f, 100.f);
    if (has_child) {
      builder.Begin(21, PlatformRendererType::kView, 3.f, 4.f, 50.f, 50.f)
          .End();
    }
    builder.End();
    renderer->UpdateDisplayList(builder.Build());
  };
  build_tree(page_renderer, false);
  build_tree(independent_renderer, true);
  platform_ref.renderers_.insert_or_assign(kRootId, page_renderer);
  platform_ref.renderers_.insert_or_assign(kIndependentRootId,
                                           independent_renderer);
  platform_ref.SetPlatformEventRootActive(kIndependentRootId, true);
  int down_data[] = {0, 0, 0, 1};
  float point[] = {0.f, 10.f, 10.f};
  ASSERT_TRUE(platform_ref.DispatchPlatformInputEvent(down_data, point,
                                                      kIndependentRootId));
  ASSERT_TRUE(platform_ref.event_handler_->CanRespondFocus());

  build_tree(independent_renderer, false);
  platform_ref.MarkEventTargetRootDirty(kIndependentRootId);
  ASSERT_NE(platform_ref.EnsureEventTargetTree(kIndependentRootId), nullptr);
  build_tree(page_renderer, true);
  platform_ref.MarkEventTargetRootDirty(kRootId);
  ASSERT_NE(platform_ref.EnsureEventTargetTree(kRootId), nullptr);
  auto* helper = platform_ref.GetEventTargetHelper();
  ASSERT_NE(helper->GetEventTarget(21), nullptr);
  ASSERT_EQ(helper->GetEventTarget(21)->RootId(), kRootId);
  EXPECT_TRUE(helper->IsActiveEventRoot(kIndependentRootId));
  EXPECT_FALSE(platform_ref.event_handler_->CanRespondFocus());

  int move_data[] = {0, 2, 0, 1};
  PlatformPointerEvent move_event(move_data, point);
  auto pointer_map = lepus::Value(lepus::Dictionary::Create());
  platform_ref.event_handler_->AddTargetPointerMap(pointer_map, move_event);
  EXPECT_TRUE(pointer_map.Table()->empty());
}

TEST_F(FragmentTest, PlatformEventHandlerGesturesUseRebuiltEventRoot) {
  constexpr int32_t kIndependentRootId = 20;
  for (int32_t root_id : {kRootId, kIndependentRootId}) {
    for (bool long_press : {false, true}) {
      SCOPED_TRACE(::testing::Message()
                   << "root=" << root_id << " long_press=" << long_press);
      TestNativePaintingCtxPlatformRef platform_ref;
      auto page_renderer = fml::MakeRefCounted<TestPlatformRenderer>(
          kRootId, PlatformRendererType::kPage);
      auto renderer = root_id == kRootId
                          ? page_renderer
                          : fml::MakeRefCounted<TestPlatformRenderer>(
                                root_id, PlatformRendererType::kView);
      platform_ref.renderers_.insert_or_assign(kRootId, page_renderer);
      platform_ref.renderers_.insert_or_assign(root_id, renderer);
      DisplayListBuilder builder;
      builder
          .Begin(root_id, renderer->GetPlatformRendererType(), 0.f, 0.f, 100.f,
                 100.f)
          .Begin(21, PlatformRendererType::kView, 0.f, 0.f, 50.f, 50.f)
          .End()
          .End();
      renderer->UpdateDisplayList(builder.Build());
      if (root_id != kRootId) {
        platform_ref.SetPlatformEventRootActive(root_id, true);
      }
      int down_data[] = {0, 0, 0, 1};
      float point[] = {0.f, 10.f, 10.f};
      ASSERT_TRUE(
          platform_ref.DispatchPlatformInputEvent(down_data, point, root_id));
      auto* helper = platform_ref.GetEventTargetHelper();
      auto old_root = helper->GetEventRootTree(root_id)->WeakFromThis();
      auto old_target = helper->GetEventTarget(21)->WeakFromThis();
      platform_ref.MarkEventTargetRootDirty(root_id);
      ASSERT_TRUE(platform_ref.IsEventTargetRootDirty(root_id));
      ASSERT_NE(platform_ref.EnsureEventTargetTree(root_id), nullptr);

      if (long_press) {
        platform_ref.DispatchPlatformLongPress();
      } else {
        platform_ref.DispatchPlatformTap();
      }

      EXPECT_FALSE(platform_ref.IsEventTargetRootDirty(root_id));
      EXPECT_FALSE(old_root);
      EXPECT_FALSE(old_target);
      ASSERT_NE(helper->GetEventTarget(21), nullptr);
      EXPECT_EQ(helper->GetEventTarget(21)->RootId(), root_id);
      EXPECT_TRUE(platform_ref.event_handler_->CanRespondFocus());
      if (root_id != kRootId) {
        platform_ref.SetPlatformEventRootActive(root_id, false);
        EXPECT_FALSE(platform_ref.event_handler_->CanRespondFocus());
        platform_ref.DispatchPlatformTap();
        platform_ref.DispatchPlatformLongPress();
        EXPECT_FALSE(platform_ref.event_handler_->EventThrough());
      }
    }
  }
}

TEST_F(FragmentTest, PlatformEventTargetInheritsEventThroughFromPage) {
  auto root_target = fml::MakeRefCounted<PlatformEventTarget>(
      nullptr, kRootId, kRootId, 0.f, 0.f, 100.f, 100.f);
  auto child_target = fml::MakeRefCounted<PlatformEventTarget>(
      nullptr, kRootId, 1, 0.f, 0.f, 100.f, 100.f);
  root_target->SetEventThrough(LynxEventPropStatus::kEnable);
  root_target->AddChildTarget(child_target);

  PlatformEventThroughConfig config;
  float point[2] = {10.f, 10.f};
  EXPECT_FALSE(child_target->EventThrough(point));
  config.enable_event_through_inherit_from_page = true;
  EXPECT_TRUE(child_target->EventThrough(point, config));

  child_target->SetEventThrough(LynxEventPropStatus::kDisable);
  EXPECT_FALSE(child_target->EventThrough(point, config));
}

TEST_F(FragmentTest, PlatformEventTargetDoesNotInheritEventsPassThrough) {
  constexpr int32_t kOverlayRootId = 20;
  auto overlay_root = fml::MakeRefCounted<PlatformEventTarget>(
      nullptr, kOverlayRootId, kOverlayRootId, 0.f, 0.f, 100.f, 100.f);
  auto overlay_child = fml::MakeRefCounted<PlatformEventTarget>(
      nullptr, kOverlayRootId, 21, 0.f, 0.f, 100.f, 100.f);
  overlay_root->SetEventThrough(LynxEventPropStatus::kDisable);
  overlay_root->SetEventsPassThrough(LynxEventPropStatus::kEnable);
  overlay_root->AddChildTarget(overlay_child);

  float point[2] = {10.f, 10.f};
  EXPECT_TRUE(overlay_root->EventThrough(point));
  EXPECT_FALSE(overlay_child->EventThrough(point));

  overlay_child->SetEventsPassThrough(LynxEventPropStatus::kEnable);
  EXPECT_TRUE(overlay_child->EventThrough(point));
}

TEST_F(FragmentTest, PlatformEventTargetAppliesEventThroughConfigAtPageRoot) {
  auto root_target = fml::MakeRefCounted<PlatformEventTarget>(
      nullptr, kRootId, kRootId, 0.f, 0.f, 100.f, 100.f);
  auto child_target = fml::MakeRefCounted<PlatformEventTarget>(
      nullptr, kRootId, 1, 0.f, 0.f, 100.f, 100.f);
  root_target->AddChildTarget(child_target);

  PlatformEventThroughConfig config;
  config.enable_event_through = true;
  float point[2] = {10.f, 10.f};
  EXPECT_TRUE(root_target->EventThrough(point, config));
  EXPECT_FALSE(child_target->EventThrough(point, config));

  config.enable_event_through_inherit_from_page = true;
  EXPECT_TRUE(child_target->EventThrough(point, config));

  child_target->SetEventThrough(LynxEventPropStatus::kDisable);
  EXPECT_FALSE(child_target->EventThrough(point, config));

  root_target->SetEventThrough(LynxEventPropStatus::kDisable);
  EXPECT_TRUE(root_target->EventThrough(point, config));
}

TEST_F(FragmentTest,
       PlatformEventTargetAppliesPageConfigBeforeEventThroughRegions) {
  TestNativePaintingCtxPlatformRef platform_ref;
  auto root_target = fml::MakeRefCounted<PlatformEventTarget>(
      platform_ref.GetEventTargetHelper(), kRootId, kRootId, 0.f, 0.f, 100.f,
      100.f);
  auto css_px = [](float value) {
    PlatformEventTarget::EventRegionSizeValue result;
    result.value = value;
    return result;
  };
  PlatformEventTarget::EventRegion region{css_px(0.f), css_px(0.f),
                                          css_px(50.f), css_px(100.f)};
  root_target->SetEventThroughActiveRegions({region});

  PlatformEventThroughConfig config;
  config.enable_event_through = true;
  float inside_point[2] = {25.f, 50.f};
  float outside_point[2] = {75.f, 50.f};
  EXPECT_TRUE(root_target->EventThrough(inside_point, config));
  EXPECT_FALSE(root_target->EventThrough(outside_point, config));
}

TEST_F(FragmentTest, PlatformEventTargetDoesNotApplyPageConfigToOverlayRoot) {
  constexpr int32_t kOverlayRootId = 20;
  auto overlay_root = fml::MakeRefCounted<PlatformEventTarget>(
      nullptr, kOverlayRootId, kOverlayRootId, 0.f, 0.f, 100.f, 100.f);
  auto overlay_child = fml::MakeRefCounted<PlatformEventTarget>(
      nullptr, kOverlayRootId, 21, 0.f, 0.f, 100.f, 100.f);
  overlay_root->AddChildTarget(overlay_child);

  PlatformEventThroughConfig config;
  config.enable_event_through = true;
  config.enable_event_through_inherit_from_page = true;
  float point[2] = {10.f, 10.f};
  EXPECT_FALSE(overlay_root->EventThrough(point, config));
  EXPECT_FALSE(overlay_child->EventThrough(point, config));
}

TEST_F(FragmentTest, ValidExposureEventPropsBypassEqualCheck) {
  auto element = manager->CreateFiberText("text");
  Fragment fragment(element.get());

  EXPECT_FALSE(fragment.event_bundle_dirty_);

  fragment.SetEventProp(PlatformEventPropName::kUnknown, lepus::Value("id"));
  EXPECT_FALSE(fragment.event_bundle_dirty_);

  fragment.SetEventProp(PlatformEventPropName::kIDSelector, lepus::Value("id"));
  EXPECT_TRUE(fragment.event_bundle_dirty_);

  fragment.event_bundle_dirty_ = false;
  fragment.SetEventProp(PlatformEventPropName::kIDSelector, lepus::Value("id"));
  EXPECT_FALSE(fragment.event_bundle_dirty_);

  fragment.SetEventProp(PlatformEventPropName::kIDSelector,
                        lepus::Value("next-id"));
  EXPECT_TRUE(fragment.event_bundle_dirty_);

  fragment.event_bundle_dirty_ = false;
  fragment.SetEventProp(PlatformEventPropName::kExposureId,
                        lepus::Value("exposure-id"));
  EXPECT_TRUE(fragment.event_bundle_dirty_);

  fragment.event_bundle_dirty_ = false;
  fragment.SetEventProp(PlatformEventPropName::kExposureId,
                        lepus::Value("exposure-id"));
  EXPECT_TRUE(fragment.event_bundle_dirty_);

  fragment.event_bundle_dirty_ = false;
  fragment.SetEventProp(PlatformEventPropName::kExposureScene,
                        lepus::Value("scene"));
  EXPECT_TRUE(fragment.event_bundle_dirty_);

  fragment.event_bundle_dirty_ = false;
  fragment.SetEventProp(PlatformEventPropName::kExposureScene,
                        lepus::Value("scene"));
  EXPECT_TRUE(fragment.event_bundle_dirty_);

  fragment.event_bundle_dirty_ = false;
  fragment.SetEventProp(PlatformEventPropName::kExposureScene, lepus::Value());
  EXPECT_TRUE(fragment.event_bundle_dirty_);

  fragment.event_bundle_dirty_ = false;
  fragment.SetEventProp(PlatformEventPropName::kExposureScene, lepus::Value());
  EXPECT_FALSE(fragment.event_bundle_dirty_);

  fragment.event_bundle_dirty_ = false;
  fragment.ClearEventProps();
  EXPECT_TRUE(fragment.event_bundle_dirty_);

  fragment.event_bundle_dirty_ = false;
  fragment.ClearEventProps();
  EXPECT_FALSE(fragment.event_bundle_dirty_);

  fragment.AddEventName(PlatformEventName::kUnknown);
  EXPECT_FALSE(fragment.event_bundle_dirty_);

  fragment.AddEventName(PlatformEventName::kUIAppear);
  EXPECT_TRUE(fragment.event_bundle_dirty_);

  fragment.event_bundle_dirty_ = false;
  fragment.AddEventName(PlatformEventName::kUIAppear);
  EXPECT_FALSE(fragment.event_bundle_dirty_);

  fragment.AddEventName(PlatformEventName::kUIDisappear);
  EXPECT_TRUE(fragment.event_bundle_dirty_);

  fragment.event_bundle_dirty_ = false;
  fragment.ClearEventNames();
  EXPECT_TRUE(fragment.event_bundle_dirty_);

  fragment.event_bundle_dirty_ = false;
  fragment.ClearEventNames();
  EXPECT_FALSE(fragment.event_bundle_dirty_);
}

TEST_F(FragmentDrawTest, FlattenedBoxShadowUpdatesParentDisplayList) {
  auto page = manager->CreateFiberPage("0", 0);
  auto view = manager->CreateFiberView();
  view->SetStyle(kPropertyIDBoxShadow, lepus::Value("3px 4px 5px red"));
  page->InsertNode(view);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* page_fragment = page->fragment_impl();
  auto* view_fragment = view->fragment_impl();
  ASSERT_FALSE(view->HasUIPrimitive());
  ASSERT_TRUE(view->TendToFlatten());

  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 60.f);
  view_fragment->UpdateLayout(layout);
  page_fragment->UpdateLayout(0.f, 0.f);

  auto* platform_ref = static_cast<NativeMockPaintingContext*>(
                           manager->painting_context()->impl())
                           ->GetNativePlatformRef();
  auto expect_shadow = [&](size_t count, uint32_t color, int32_t clip_mode) {
    EXPECT_FALSE(view->HasUIPrimitive());
    EXPECT_FALSE(view_fragment->has_platform_renderer_);
    const auto* display_list =
        platform_ref->GetDisplayListForRenderer(page_fragment->id());
    ASSERT_NE(display_list, nullptr);
    auto items = CollectDisplayListItems(*display_list);
    size_t shadow_count = 0;
    for (const auto& item : items) {
      EXPECT_NE(item.type, DisplayListOpType::kDrawView);
      if (item.type == DisplayListOpType::kBoxShadow) {
        ++shadow_count;
        EXPECT_EQ(item.payload.box_shadow.color, color);
        EXPECT_EQ(item.payload.box_shadow.clip_mode, clip_mode);
      }
    }
    EXPECT_EQ(shadow_count, count);
  };
  auto flush = [&]() {
    page->FlushActionsAsRoot();
    auto options = std::make_shared<PipelineOptions>();
    manager->OnPatchFinish(options);
    page_fragment->Draw();
  };

  page_fragment->Draw();
  expect_shadow(1u, 0xFFFF0000u, 0);

  view->SetStyle(kPropertyIDBoxShadow, lepus::Value("inset 2px 3px 4px blue"));
  flush();
  expect_shadow(1u, 0xFF0000FFu, 1);

  view->ResetStyle({kPropertyIDBoxShadow});
  flush();
  expect_shadow(0u, 0u, 0);

  view->SetStyle(kPropertyIDBoxShadow, lepus::Value("3px 4px 5px red"));
  flush();
  expect_shadow(1u, 0xFFFF0000u, 0);

  view->SetStyle(kPropertyIDTransform, lepus::Value("translateX(10px)"));
  flush();
  EXPECT_TRUE(view->HasUIPrimitive());
  EXPECT_TRUE(view_fragment->has_platform_renderer_);
}

TEST_F(FragmentTest, DrawBoxShadowWithOutsetShadow) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());

  starlight::LayoutResultForRendering layout;
  layout.border_ = starlight::DirectionValue<float>({1.f, 2.f, 3.f, 4.f});
  layout.padding_ = starlight::DirectionValue<float>({5.f, 6.f, 7.f, 8.f});
  layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(layout);

  // Set up a single outset box shadow
  element->computed_css_style()->box_shadow_ =
      base::InlineVector<starlight::ShadowData, 1>();
  starlight::ShadowData shadow;
  shadow.h_offset = 3.0f;
  shadow.v_offset = 4.0f;
  shadow.blur = 5.0f;
  shadow.spread = 2.0f;
  shadow.color = 0xFF000000;
  shadow.option = starlight::ShadowOption::kNone;
  element->computed_css_style()->box_shadow_->push_back(shadow);

  DisplayListBuilder builder;
  fragment.DrawBoxShadow(builder);

  DisplayList list = builder.Build();
  auto items = CollectDisplayListItems(list);
  ASSERT_GE(items.size(), 3u);

  EXPECT_EQ(items[0].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[1].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[2].type, DisplayListOpType::kBoxShadow);

  const auto& box_shadow = items[2].payload.box_shadow;
  EXPECT_EQ(box_shadow.shadow_box_index, 1);
  EXPECT_EQ(box_shadow.clip_box_index, 0);
  EXPECT_EQ(box_shadow.color, 0xFF000000u);
  EXPECT_EQ(box_shadow.clip_mode, 0);
  EXPECT_FLOAT_EQ(box_shadow.blur_radius, 5.0f);
}

TEST_F(FragmentTest, DrawBoxShadowWithInsetShadow) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());

  starlight::LayoutResultForRendering layout;
  layout.border_ = starlight::DirectionValue<float>({1.f, 2.f, 3.f, 4.f});
  layout.padding_ = starlight::DirectionValue<float>({5.f, 6.f, 7.f, 8.f});
  layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(layout);

  // Set up a single inset box shadow
  element->computed_css_style()->box_shadow_ =
      base::InlineVector<starlight::ShadowData, 1>();
  starlight::ShadowData shadow;
  shadow.h_offset = 2.0f;
  shadow.v_offset = 3.0f;
  shadow.blur = 4.0f;
  shadow.spread = 1.0f;
  shadow.color = 0x80FF0000;
  shadow.option = starlight::ShadowOption::kInset;
  element->computed_css_style()->box_shadow_->push_back(shadow);

  DisplayListBuilder builder;
  fragment.DrawBoxShadow(builder);

  DisplayList list = builder.Build();
  auto items = CollectDisplayListItems(list);
  ASSERT_GE(items.size(), 3u);

  EXPECT_EQ(items[0].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[1].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[2].type, DisplayListOpType::kBoxShadow);

  const auto& box_shadow = items[2].payload.box_shadow;
  EXPECT_EQ(box_shadow.shadow_box_index, 1);
  EXPECT_EQ(box_shadow.clip_box_index, 0);
  EXPECT_EQ(box_shadow.color, 0x80FF0000u);
  EXPECT_EQ(box_shadow.clip_mode, 1);
  EXPECT_FLOAT_EQ(box_shadow.blur_radius, 4.0f);
}

TEST_F(FragmentTest, DrawBoxShadowMultipleShadows) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());

  starlight::LayoutResultForRendering layout;
  layout.border_ = starlight::DirectionValue<float>({0.f, 0.f, 0.f, 0.f});
  layout.padding_ = starlight::DirectionValue<float>({5.f, 5.f, 5.f, 5.f});
  layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(layout);

  // Set up two shadows: first outset, then inset
  element->computed_css_style()->box_shadow_ =
      base::InlineVector<starlight::ShadowData, 1>();

  starlight::ShadowData shadow1;
  shadow1.h_offset = 1.0f;
  shadow1.v_offset = 2.0f;
  shadow1.blur = 3.0f;
  shadow1.spread = 0.0f;
  shadow1.color = 0xFFFF0000;
  shadow1.option = starlight::ShadowOption::kNone;
  element->computed_css_style()->box_shadow_->push_back(shadow1);

  starlight::ShadowData shadow2;
  shadow2.h_offset = -1.0f;
  shadow2.v_offset = -2.0f;
  shadow2.blur = 4.0f;
  shadow2.spread = 0.0f;
  shadow2.color = 0xFF00FF00;
  shadow2.option = starlight::ShadowOption::kInset;
  element->computed_css_style()->box_shadow_->push_back(shadow2);

  DisplayListBuilder builder;
  fragment.DrawBoxShadow(builder);

  DisplayList list = builder.Build();
  auto items = CollectDisplayListItems(list);
  ASSERT_GE(items.size(), 6u);

  // Shadows are drawn in reverse order (painter's algorithm):
  // shadow2 (inset) first, then shadow1 (outset)
  // For each shadow: RecordBox (clip), RecordBox (shadow), BoxShadow
  EXPECT_EQ(items[0].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[1].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[2].type, DisplayListOpType::kBoxShadow);
  EXPECT_EQ(items[3].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[4].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[5].type, DisplayListOpType::kBoxShadow);
}

TEST_F(FragmentTest, DrawBoxShadowNoShadowData) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());

  DisplayListBuilder builder;
  fragment.DrawBoxShadow(builder);

  DisplayList list = builder.Build();

  EXPECT_EQ(list.GetContentItemsSize(), 0u);
  EXPECT_EQ(list.GetContentDataSize(), 0u);
}

TEST_F(FragmentTest, ComputeOutsetAdjustedRadiusFollowsW3CSpec) {
  // W3C formula: radius + spread * (1 - (1 - ratio)^3 * (1 - coverage^3))
  //
  // With radius=10, spread=20, coverage=0.5:
  //   ratio = 10/20 = 0.5
  //   (1 - ratio)^3 = 0.5^3 = 0.125
  //   coverage^3 = 0.5^3 = 0.125
  //   (1 - coverage^3) = 0.875
  //   result = 10 + 20 * (1 - 0.125 * 0.875)
  //          = 10 + 20 * (1 - 0.109375)
  //          = 10 + 20 * 0.890625
  //          = 10 + 17.8125
  //          = 27.8125
  EXPECT_FLOAT_EQ(ComputeOutsetAdjustedRadius(10.f, 20.f, 0.5f), 27.8125f);

  EXPECT_FLOAT_EQ(ComputeOutsetAdjustedRadius(10.f, 0.f, 0.5f), 10.f);
  EXPECT_FLOAT_EQ(ComputeOutsetAdjustedRadius(10.f, -5.f, 0.5f), 5.0f);
  EXPECT_FLOAT_EQ(ComputeOutsetAdjustedRadius(10.f, 5.f, 0.5f), 15.f);
  EXPECT_FLOAT_EQ(ComputeOutsetAdjustedRadius(5.f, 10.f, 1.5f), 15.f);
  // When both radius and coverage are zero, formula reduces to:
  //   0 + spread * (1 - (1 - 0)^3 * (1 - 0)) = 0 + spread * (1 - 1) = 0
  EXPECT_FLOAT_EQ(ComputeOutsetAdjustedRadius(0.f, 20.f, 0.f), 0.f);
  EXPECT_FLOAT_EQ(ComputeOutsetAdjustedRadius(0.f, 10.f, 0.f), 0.f);
}

TEST_F(FragmentTest, ComputeOutsetAdjustedRadiusNegativeSpread) {
  // With negative spread, the function should return max(radius + spread, 0)
  // spread < 0 takes the fast path: std::max(radius + spread, 0.f)
  EXPECT_FLOAT_EQ(ComputeOutsetAdjustedRadius(10.f, -5.f, 0.5f), 5.0f);
  // Larger negative spread than radius: clamped to zero
  EXPECT_FLOAT_EQ(ComputeOutsetAdjustedRadius(5.f, -10.f, 0.5f), 0.0f);
  // Zero radius with negative spread: clamped to zero
  EXPECT_FLOAT_EQ(ComputeOutsetAdjustedRadius(0.f, -5.f, 0.5f), 0.0f);
}

TEST_F(FragmentTest, DrawBoxShadowInsetPreservesCollapsedHole) {
  for (const auto& size : {FloatSize(100.f, 20.f), FloatSize(20.f, 100.f),
                           FloatSize(20.f, 20.f)}) {
    for (float spread : {9.f, 10.f, 11.f}) {
      auto element = manager->CreateFiberView();
      Fragment fragment(element.get());
      starlight::LayoutResultForRendering layout;
      layout.size_ = size;
      fragment.UpdateLayout(layout);

      element->computed_css_style()->box_shadow_ =
          base::InlineVector<starlight::ShadowData, 1>();
      starlight::ShadowData shadow;
      shadow.h_offset = 5.f;
      shadow.v_offset = -5.f;
      shadow.blur = 10.f;
      shadow.spread = spread;
      shadow.color = 0x80FF00FF;
      shadow.option = starlight::ShadowOption::kInset;
      element->computed_css_style()->box_shadow_->push_back(shadow);

      DisplayListBuilder builder;
      fragment.DrawBoxShadow(builder);
      auto list = builder.Build();
      auto items = CollectDisplayListItems(list);
      ASSERT_EQ(items.size(), 3u);
      ASSERT_EQ(items[1].type, DisplayListOpType::kRecordBox);
      const auto& hole = items[1].payload.record_box;
      EXPECT_FLOAT_EQ(hole.w, std::max(size.width_ - 2 * spread, 0.f));
      EXPECT_FLOAT_EQ(hole.h, std::max(size.height_ - 2 * spread, 0.f));
      ASSERT_EQ(items[2].type, DisplayListOpType::kBoxShadow);
      const auto& operation = items[2].payload.box_shadow;
      EXPECT_EQ(operation.shadow_box_index, 1);
      EXPECT_EQ(operation.clip_box_index, 0);
      EXPECT_EQ(operation.clip_mode, 1);
      EXPECT_EQ(operation.color, 0x80FF00FFu);
      EXPECT_FLOAT_EQ(operation.blur_radius, 10.f);
    }
  }
}

TEST_F(FragmentTest, DrawBoxShadowInsetWithNegativeSpread) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());

  starlight::LayoutResultForRendering layout;
  layout.border_ = starlight::DirectionValue<float>({0.f, 0.f, 0.f, 0.f});
  layout.padding_ = starlight::DirectionValue<float>({0.f, 0.f, 0.f, 0.f});
  layout.size_ = FloatSize(40.f, 40.f);
  fragment.UpdateLayout(layout);

  auto* lcs = element->computed_css_style()->GetLayoutComputedStyle();
  lcs->surround_data_.border_data_ = starlight::BordersData();
  auto& bd = *lcs->surround_data_.border_data_;
  bd.radius_x_top_left = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_y_top_left = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_x_top_right = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_y_top_right = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_x_bottom_right = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_y_bottom_right = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_x_bottom_left = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_y_bottom_left = starlight::NLength::MakeUnitNLength(10.f);
  fragment.UpdateLayout(layout);

  // Inset shadow with negative spread expands outward.
  element->computed_css_style()->box_shadow_ =
      base::InlineVector<starlight::ShadowData, 1>();
  starlight::ShadowData shadow;
  shadow.h_offset = 0.0f;
  shadow.v_offset = 0.0f;
  shadow.blur = 0.0f;
  shadow.spread = -20.0f;
  shadow.color = 0xFF000000;
  shadow.option = starlight::ShadowOption::kInset;
  element->computed_css_style()->box_shadow_->push_back(shadow);

  DisplayListBuilder builder;
  fragment.DrawBoxShadow(builder);

  DisplayList list = builder.Build();
  auto items = CollectDisplayListItems(list);
  ASSERT_GE(items.size(), 3u);

  EXPECT_EQ(items[0].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[1].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[2].type, DisplayListOpType::kBoxShadow);

  // radius=10, effective outset=20, coverage=2*min(10/40, 10/40)=0.5:
  //   ratio = 10/20 = 0.5
  //   result = 10 + 20 * (1 - 0.5^3 * (1 - 0.5^3))
  //          = 10 + 20 * (1 - 0.125 * 0.875)
  //          = 27.8125
  const float kExpectedRadius = 27.8125f;
  const auto& shadow_box = items[1].payload.record_box;
  for (float radius : shadow_box.radii) {
    EXPECT_FLOAT_EQ(radius, kExpectedRadius);
  }
}

TEST_F(FragmentTest, PlainRectGeneratesClipRectOp) {
  auto element = manager->CreateFiberText("text");
  Fragment fragment(element.get());

  starlight::LayoutResultForRendering layout;
  layout.border_ = starlight::DirectionValue<float>({1.f, 2.f, 3.f, 4.f});
  layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(layout);

  element->computed_css_style()->origin_overflow_ = 0;

  DisplayListBuilder builder;
  fragment.DrawClip(builder);

  DisplayList list = builder.Build();
  auto items = CollectDisplayListItems(list);
  ASSERT_EQ(items.size(), 1u);

  EXPECT_EQ(items[0].type, DisplayListOpType::kClipRect);
  const auto& clip_rect = items[0].payload.clip_rect;
  EXPECT_EQ(clip_rect.has_radii, 0u);
  EXPECT_FLOAT_EQ(clip_rect.x, 1.f);
  EXPECT_FLOAT_EQ(clip_rect.y, 3.f);
  EXPECT_FLOAT_EQ(clip_rect.w, 100.f - 1.f - 2.f);
  EXPECT_FLOAT_EQ(clip_rect.h, 60.f - 3.f - 4.f);
}

TEST_F(FragmentTest, RoundedRectGeneratesClipPathOpParams) {
  auto element = manager->CreateFiberText("text");
  Fragment fragment(element.get());

  starlight::LayoutResultForRendering layout;
  layout.border_ = starlight::DirectionValue<float>({1.f, 2.f, 3.f, 4.f});
  layout.size_ = FloatSize(100.f, 60.f);

  element->computed_css_style()->origin_overflow_ =
      starlight::ComputedCSSStyle::OVERFLOW_HIDDEN;

  auto* lcs = element->computed_css_style()->GetLayoutComputedStyle();
  lcs->surround_data_.border_data_ = starlight::BordersData();
  auto& bd = *lcs->surround_data_.border_data_;
  bd.radius_x_top_left = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_y_top_left = starlight::NLength::MakeUnitNLength(12.f);
  bd.radius_x_top_right = starlight::NLength::MakeUnitNLength(14.f);
  bd.radius_y_top_right = starlight::NLength::MakeUnitNLength(16.f);
  bd.radius_x_bottom_right = starlight::NLength::MakeUnitNLength(18.f);
  bd.radius_y_bottom_right = starlight::NLength::MakeUnitNLength(20.f);
  bd.radius_x_bottom_left = starlight::NLength::MakeUnitNLength(22.f);
  bd.radius_y_bottom_left = starlight::NLength::MakeUnitNLength(24.f);

  fragment.UpdateLayout(layout);

  DisplayListBuilder builder;
  fragment.DrawClip(builder);

  DisplayList list = builder.Build();
  auto items = CollectDisplayListItems(list);
  ASSERT_EQ(items.size(), 1u);

  EXPECT_EQ(items[0].type, DisplayListOpType::kClipRect);
  const auto& clip_rect = items[0].payload.clip_rect;
  EXPECT_EQ(clip_rect.has_radii, 1u);
  EXPECT_FLOAT_EQ(clip_rect.x, 1.f);
  EXPECT_FLOAT_EQ(clip_rect.y, 3.f);
  EXPECT_FLOAT_EQ(clip_rect.w, 100.f - 1.f - 2.f);
  EXPECT_FLOAT_EQ(clip_rect.h, 60.f - 3.f - 4.f);

  EXPECT_FLOAT_EQ(clip_rect.radii[0], 10.f - 1.f);
  EXPECT_FLOAT_EQ(clip_rect.radii[1], 12.f - 3.f);
  EXPECT_FLOAT_EQ(clip_rect.radii[2], 14.f - 2.f);
  EXPECT_FLOAT_EQ(clip_rect.radii[3], 16.f - 3.f);
  EXPECT_FLOAT_EQ(clip_rect.radii[4], 18.f - 2.f);
  EXPECT_FLOAT_EQ(clip_rect.radii[5], 20.f - 4.f);
  EXPECT_FLOAT_EQ(clip_rect.radii[6], 22.f - 1.f);
  EXPECT_FLOAT_EQ(clip_rect.radii[7], 24.f - 4.f);
}

TEST_F(FragmentTest, DrawClipUsesNormalizedRadiiAfterLayoutUpdates) {
  auto element = manager->CreateFiberText("text");
  Fragment fragment(element.get());
  element->computed_css_style()->origin_overflow_ =
      starlight::ComputedCSSStyle::OVERFLOW_HIDDEN;
  auto* layout_style = element->computed_css_style()->GetLayoutComputedStyle();
  layout_style->surround_data_.border_data_ = starlight::BordersData();
  auto& border = *layout_style->surround_data_.border_data_;
  auto set_radius = [&](float value) {
    const auto radius = starlight::NLength::MakeUnitNLength(value);
    border.radius_x_top_left = border.radius_y_top_left = radius;
    border.radius_x_top_right = border.radius_y_top_right = radius;
    border.radius_x_bottom_right = border.radius_y_bottom_right = radius;
    border.radius_x_bottom_left = border.radius_y_bottom_left = radius;
  };
  starlight::LayoutResultForRendering layout;
  layout.border_ = starlight::DirectionValue<float>({20.f, 20.f, 20.f, 20.f});
  layout.size_ = FloatSize(240.f, 180.f);
  auto check_clip = [&](float expected_radius) {
    fragment.UpdateLayout(layout);
    DisplayListBuilder builder;
    fragment.DrawClip(builder);
    auto list = builder.Build();
    auto items = CollectDisplayListItems(list);
    ASSERT_EQ(items.size(), 1u);
    ASSERT_EQ(items[0].type, DisplayListOpType::kClipRect);
    const auto& clip = items[0].payload.clip_rect;
    EXPECT_EQ(clip.has_radii, 1u);
    EXPECT_FLOAT_EQ(clip.x, 20.f);
    EXPECT_FLOAT_EQ(clip.y, 20.f);
    EXPECT_FLOAT_EQ(clip.w, layout.size_.width_ - 40.f);
    EXPECT_FLOAT_EQ(clip.h, layout.size_.height_ - 40.f);
    for (int i = 0; i < 8; ++i) {
      EXPECT_FLOAT_EQ(clip.radii[i], expected_radius);
    }
  };
  set_radius(200.f);
  check_clip(70.f);
  layout.size_ = FloatSize(240.f, 300.f);
  check_clip(100.f);
  set_radius(40.f);
  check_clip(20.f);

  // A radius-only style update does not require another UpdateLayout call.
  auto check_redraw = [&](float radius, float expected_inner_radius) {
    set_radius(radius);
    DisplayListBuilder builder;
    fragment.DrawFull(builder);
    auto list = builder.Build();
    auto items = CollectDisplayListItems(list);
    bool found_clip = false;
    for (const auto& item : items) {
      if (item.type != DisplayListOpType::kClipRect) {
        continue;
      }
      found_clip = true;
      for (int i = 0; i < 8; ++i) {
        EXPECT_FLOAT_EQ(item.payload.clip_rect.radii[i], expected_inner_radius);
      }
    }
    EXPECT_TRUE(found_clip);
    ASSERT_TRUE(fragment.LayoutResult().border_radius_info.has_value());
    EXPECT_FLOAT_EQ(fragment.LayoutResult().border_radius_info->x_top_left,
                    expected_inner_radius + 20.f);
  };
  check_redraw(200.f, 100.f);
  check_redraw(40.f, 20.f);
}

TEST_F(FragmentTest, DrawClipNormalizesEllipticalRadiiBeforeSubtractingBorder) {
  auto element = manager->CreateFiberText("text");
  Fragment fragment(element.get());
  element->computed_css_style()->origin_overflow_ =
      starlight::ComputedCSSStyle::OVERFLOW_HIDDEN;
  auto* layout_style = element->computed_css_style()->GetLayoutComputedStyle();
  layout_style->surround_data_.border_data_ = starlight::BordersData();
  auto& border = *layout_style->surround_data_.border_data_;
  border.radius_x_top_left = starlight::NLength::MakeUnitNLength(240.f);
  border.radius_y_top_left = starlight::NLength::MakeUnitNLength(120.f);
  border.radius_x_top_right = starlight::NLength::MakeUnitNLength(240.f);
  border.radius_y_top_right = starlight::NLength::MakeUnitNLength(100.f);
  border.radius_x_bottom_right = starlight::NLength::MakeUnitNLength(80.f);
  border.radius_y_bottom_right = starlight::NLength::MakeUnitNLength(200.f);
  border.radius_x_bottom_left = starlight::NLength::MakeUnitNLength(160.f);
  border.radius_y_bottom_left = starlight::NLength::MakeUnitNLength(240.f);
  starlight::LayoutResultForRendering layout;
  layout.border_ = starlight::DirectionValue<float>({10.f, 20.f, 30.f, 40.f});
  layout.size_ = FloatSize(240.f, 180.f);
  fragment.UpdateLayout(layout);
  DisplayListBuilder builder;
  fragment.DrawClip(builder);
  auto list = builder.Build();
  auto items = CollectDisplayListItems(list);
  ASSERT_EQ(items.size(), 1u);
  ASSERT_EQ(items[0].type, DisplayListOpType::kClipRect);
  const auto& clip = items[0].payload.clip_rect;
  EXPECT_EQ(clip.has_radii, 1u);
  EXPECT_FLOAT_EQ(clip.x, 10.f);
  EXPECT_FLOAT_EQ(clip.y, 30.f);
  EXPECT_FLOAT_EQ(clip.w, 210.f);
  EXPECT_FLOAT_EQ(clip.h, 110.f);
  // The outer radii share a 0.5 normalization factor before border subtraction.
  const float expected[] = {110.f, 30.f, 100.f, 20.f, 20.f, 60.f, 70.f, 80.f};
  for (int i = 0; i < 8; ++i) {
    EXPECT_FLOAT_EQ(clip.radii[i], expected[i]);
  }
}

TEST_F(FragmentTest, UpdateLayoutNormalizesOversizedBorderRadii) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());

  auto* layout_style = element->computed_css_style()->GetLayoutComputedStyle();
  layout_style->surround_data_.border_data_ = starlight::BordersData();
  auto& border = *layout_style->surround_data_.border_data_;
  const auto radius = starlight::NLength::MakeUnitNLength(9999.f);
  border.radius_x_top_left = radius;
  border.radius_y_top_left = radius;
  border.radius_x_top_right = radius;
  border.radius_y_top_right = radius;
  border.radius_x_bottom_right = radius;
  border.radius_y_bottom_right = radius;
  border.radius_x_bottom_left = radius;
  border.radius_y_bottom_left = radius;

  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(382.f, 44.f);
  fragment.UpdateLayout(layout);

  const auto& radii = *fragment.LayoutResult().border_radius_info;
  EXPECT_FLOAT_EQ(radii.x_top_left, 22.f);
  EXPECT_FLOAT_EQ(radii.y_top_left, 22.f);
  EXPECT_FLOAT_EQ(radii.x_top_right, 22.f);
  EXPECT_FLOAT_EQ(radii.y_top_right, 22.f);
  EXPECT_FLOAT_EQ(radii.x_bottom_right, 22.f);
  EXPECT_FLOAT_EQ(radii.y_bottom_right, 22.f);
  EXPECT_FLOAT_EQ(radii.x_bottom_left, 22.f);
  EXPECT_FLOAT_EQ(radii.y_bottom_left, 22.f);
}

TEST_F(FragmentTest, TestUpdateLayoutAndDefineBoxAndDrawImage) {
  auto element = manager->CreateFiberImage("image");
  element->SetAttributeInternal("src", lepus::Value("image-src://"));
  element->SetAttributeInternal("mode", lepus::Value("aspectFit"));

  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
  TestNativePaintingContext native_painting_context;
  fragment.behavior_->painting_context_ = &native_painting_context;

  starlight::LayoutResultForRendering layout;
  layout.border_ = starlight::DirectionValue<float>({1.f, 2.f, 3.f, 4.f});
  layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(layout);

  element->computed_css_style()->origin_overflow_ =
      starlight::ComputedCSSStyle::OVERFLOW_HIDDEN;

  auto* lcs = element->computed_css_style()->GetLayoutComputedStyle();
  lcs->surround_data_.border_data_ = starlight::BordersData();
  auto& bd = *lcs->surround_data_.border_data_;
  bd.radius_x_top_left = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_y_top_left = starlight::NLength::MakeUnitNLength(12.f);
  bd.radius_x_top_right = starlight::NLength::MakeUnitNLength(14.f);
  bd.radius_y_top_right = starlight::NLength::MakeUnitNLength(16.f);
  bd.radius_x_bottom_right = starlight::NLength::MakeUnitNLength(18.f);
  bd.radius_y_bottom_right = starlight::NLength::MakeUnitNLength(20.f);
  bd.radius_x_bottom_left = starlight::NLength::MakeUnitNLength(22.f);
  bd.radius_y_bottom_left = starlight::NLength::MakeUnitNLength(24.f);

  fragment.UpdateLayout(layout);

  EXPECT_EQ(fragment.LayoutResult().layout_result.border_,
            starlight::DirectionValue<float>({1.f, 2.f, 3.f, 4.f}));
  EXPECT_EQ(fragment.LayoutResult().layout_result.padding_,
            starlight::DirectionValue<float>({0.f, 0.f, 0.f, 0.f}));
  EXPECT_EQ(fragment.LayoutResult().layout_result.margin_,
            starlight::DirectionValue<float>({0.f, 0.f, 0.f, 0.f}));

  EXPECT_EQ(fragment.LayoutResult().border_radius_info->x_top_left, 10.f);
  EXPECT_EQ(fragment.LayoutResult().border_radius_info->y_top_left, 12.f);
  EXPECT_EQ(fragment.LayoutResult().border_radius_info->x_top_right, 14.f);
  EXPECT_EQ(fragment.LayoutResult().border_radius_info->y_top_right, 16.f);
  EXPECT_EQ(fragment.LayoutResult().border_radius_info->x_bottom_right, 18.f);
  EXPECT_EQ(fragment.LayoutResult().border_radius_info->y_bottom_right, 20.f);
  EXPECT_EQ(fragment.LayoutResult().border_radius_info->x_bottom_left, 22.f);
  EXPECT_EQ(fragment.LayoutResult().border_radius_info->y_bottom_left, 24.f);

  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());

  DisplayListBuilder builder;
  EXPECT_EQ(fragment.DefineBorderBox(builder), 0);
  EXPECT_EQ(fragment.DefinePaddingBox(builder), 1);
  EXPECT_EQ(fragment.DefineContentBox(builder), 2);

  fragment.behavior_->OnDraw(builder);

  DisplayList list = builder.Build();
  auto items = CollectDisplayListItems(list);
  ASSERT_EQ(items.size(), 4u);

  EXPECT_EQ(items[0].type, DisplayListOpType::kRecordBox);
  const auto& border_box = items[0].payload.record_box;
  EXPECT_EQ(border_box.has_radii, 1u);
  EXPECT_FLOAT_EQ(border_box.x, 0.f);
  EXPECT_FLOAT_EQ(border_box.y, 0.f);
  EXPECT_FLOAT_EQ(border_box.w, 100.f);
  EXPECT_FLOAT_EQ(border_box.h, 60.f);
  EXPECT_FLOAT_EQ(border_box.radii[0], 10.f);
  EXPECT_FLOAT_EQ(border_box.radii[1], 12.f);
  EXPECT_FLOAT_EQ(border_box.radii[2], 14.f);
  EXPECT_FLOAT_EQ(border_box.radii[3], 16.f);
  EXPECT_FLOAT_EQ(border_box.radii[4], 18.f);
  EXPECT_FLOAT_EQ(border_box.radii[5], 20.f);
  EXPECT_FLOAT_EQ(border_box.radii[6], 22.f);
  EXPECT_FLOAT_EQ(border_box.radii[7], 24.f);

  EXPECT_EQ(items[1].type, DisplayListOpType::kRecordBox);
  const auto& padding_box = items[1].payload.record_box;
  EXPECT_EQ(padding_box.has_radii, 1u);
  EXPECT_FLOAT_EQ(padding_box.x, 1.f);
  EXPECT_FLOAT_EQ(padding_box.y, 3.f);
  EXPECT_FLOAT_EQ(padding_box.w, 97.f);
  EXPECT_FLOAT_EQ(padding_box.h, 53.f);
  EXPECT_FLOAT_EQ(padding_box.radii[0], 10.f - 1.f);
  EXPECT_FLOAT_EQ(padding_box.radii[1], 12.f - 3.f);
  EXPECT_FLOAT_EQ(padding_box.radii[2], 14.f - 2.f);
  EXPECT_FLOAT_EQ(padding_box.radii[3], 16.f - 3.f);
  EXPECT_FLOAT_EQ(padding_box.radii[4], 18.f - 2.f);
  EXPECT_FLOAT_EQ(padding_box.radii[5], 20.f - 4.f);
  EXPECT_FLOAT_EQ(padding_box.radii[6], 22.f - 1.f);
  EXPECT_FLOAT_EQ(padding_box.radii[7], 24.f - 4.f);

  EXPECT_EQ(items[2].type, DisplayListOpType::kRecordBox);
  const auto& content_box = items[2].payload.record_box;
  EXPECT_EQ(content_box.has_radii, 1u);
  EXPECT_FLOAT_EQ(content_box.x, 1.f);
  EXPECT_FLOAT_EQ(content_box.y, 3.f);
  EXPECT_FLOAT_EQ(content_box.w, 100.f - 1.f - 2.f);
  EXPECT_FLOAT_EQ(content_box.h, 60.f - 3.f - 4.f);
  EXPECT_FLOAT_EQ(content_box.radii[0], 10.f - 1.f);
  EXPECT_FLOAT_EQ(content_box.radii[1], 12.f - 3.f);
  EXPECT_FLOAT_EQ(content_box.radii[2], 14.f - 2.f);
  EXPECT_FLOAT_EQ(content_box.radii[3], 16.f - 3.f);
  EXPECT_FLOAT_EQ(content_box.radii[4], 18.f - 2.f);
  EXPECT_FLOAT_EQ(content_box.radii[5], 20.f - 4.f);
  EXPECT_FLOAT_EQ(content_box.radii[6], 22.f - 1.f);
  EXPECT_FLOAT_EQ(content_box.radii[7], 24.f - 4.f);

  EXPECT_EQ(items[3].type, DisplayListOpType::kImage);
  ASSERT_EQ(native_painting_context.created_images_.size(), 1u);
  EXPECT_EQ(native_painting_context.created_images_[0].id, fragment.id());
  EXPECT_EQ(native_painting_context.created_images_[0].mode,
            ImageFitMode::kAspectFit);
  const int32_t image_key =
      native_painting_context.created_images_[0].image_key;
  EXPECT_EQ(items[3].payload.image.image_id, image_key);
  EXPECT_EQ(items[3].payload.image.box_index, 2);
  ASSERT_EQ(list.Images().size(), 1u);
  ASSERT_NE(list.Images()[0], nullptr);
  EXPECT_EQ(list.Images()[0]->image_key_, image_key);
}

TEST_F(FragmentTest, ImageModesNormalizeBeforeCreation) {
  static_assert(static_cast<int32_t>(ImageFitMode::kScaleToFill) == 0);
  static_assert(static_cast<int32_t>(ImageFitMode::kAspectFit) == 1);
  static_assert(static_cast<int32_t>(ImageFitMode::kAspectFill) == 2);
  static_assert(static_cast<int32_t>(ImageFitMode::kCenter) == 3);

  struct ModeCase {
    const char* value;
    ImageFitMode expected;
  };
  constexpr std::array<ModeCase, 6> kModeCases = {{
      {"scaleToFill", ImageFitMode::kScaleToFill},
      {"aspectFit", ImageFitMode::kAspectFit},
      {"aspectFill", ImageFitMode::kAspectFill},
      {"center", ImageFitMode::kCenter},
      {"", ImageFitMode::kScaleToFill},
      {"unsupported", ImageFitMode::kScaleToFill},
  }};

  for (const auto& mode_case : kModeCases) {
    SCOPED_TRACE(mode_case.value);
    auto element = manager->CreateFiberImage("image");
    element->SetAttributeInternal("src", lepus::Value("image-src://mode"));
    element->SetAttributeInternal("mode", lepus::Value(mode_case.value));

    Fragment fragment(element.get());
    fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
    TestNativePaintingContext native_painting_context;
    fragment.behavior_->painting_context_ = &native_painting_context;

    starlight::LayoutResultForRendering layout;
    layout.size_ = FloatSize(100.f, 60.f);
    fragment.UpdateLayout(layout);
    fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());

    ASSERT_EQ(native_painting_context.created_images_.size(), 1u);
    EXPECT_EQ(native_painting_context.created_images_[0].mode,
              mode_case.expected);
  }

  auto element = manager->CreateFiberImage("image");
  element->SetAttributeInternal("src", lepus::Value("image-src://default"));
  element->SetAttributeInternal("mode", lepus::Value(42));
  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
  TestNativePaintingContext native_painting_context;
  fragment.behavior_->painting_context_ = &native_painting_context;
  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(layout);
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  ASSERT_EQ(native_painting_context.created_images_.size(), 1u);
  EXPECT_EQ(native_painting_context.created_images_[0].mode,
            ImageFitMode::kScaleToFill);
}

TEST_F(FragmentTest, ImageReloadIgnoresOnePhysicalPixelJitter) {
  for (float scale : {1.f, 2.f, 3.f, 4.f}) {
    SCOPED_TRACE(scale);
    manager->GetLynxEnvConfig().UpdateDevicePixelRatio(scale);
    auto element = manager->CreateFiberImage("image");
    element->SetAttributeInternal("src", lepus::Value("image-src://initial"));
    Fragment fragment(element.get());
    fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
    TestNativePaintingContext context;
    fragment.behavior_->painting_context_ = &context;

    auto update = [&](float width, float height) {
      starlight::LayoutResultForRendering layout;
      layout.size_ = FloatSize(width, height);
      fragment.UpdateLayout(layout);
      fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
      DisplayListBuilder builder;
      fragment.OnDraw(builder);
      auto items = CollectDisplayListItems(builder.Build());
      std::vector<DisplayListItem> boxes;
      bool drew_image = false;
      for (const auto& item : items) {
        if (item.type == DisplayListOpType::kRecordBox) {
          boxes.push_back(item);
        } else if (item.type == DisplayListOpType::kImage) {
          ASSERT_LT(item.payload.image.box_index, boxes.size());
          const auto& box =
              boxes[item.payload.image.box_index].payload.record_box;
          EXPECT_FLOAT_EQ(box.w, width);
          EXPECT_FLOAT_EQ(box.h, height);
          drew_image = true;
        }
      }
      EXPECT_TRUE(drew_image);
    };
    update(100.f, 60.f);
    ASSERT_EQ(context.created_images_.size(), 1u);
    update(100.f + .5f / scale, 60.f - .5f / scale);
    update(100.f + 1.f / scale, 60.f - 1.f / scale);
    EXPECT_EQ(context.created_images_.size(), 1u);
    // Accumulated movement is relative to the requested size, not the last
    // layout.
    update(100.f + 1.5f / scale, 60.f);
    ASSERT_EQ(context.created_images_.size(), 2u);
    update(100.f + 1.5f / scale, 60.f + 1.5f / scale);
    ASSERT_EQ(context.created_images_.size(), 3u);

    // Source and paint changes must still reload within the size tolerance.
    element->SetAttributeInternal("src", lepus::Value("image-src://next"));
    update(100.f + 1.5f / scale, 60.f + 1.5f / scale);
    ASSERT_EQ(context.created_images_.size(), 4u);
    element->SetAttributeInternal("mode", lepus::Value("aspectFit"));
    update(100.f + 1.5f / scale, 60.f + 1.5f / scale);
    EXPECT_EQ(context.created_images_.size(), 5u);
  }
}

TEST_F(FragmentTest, ImagePaintInfoDiffReportsChangedFields) {
  const ImagePaintInfo original;
  ImagePaintInfo current;
  EXPECT_EQ(current.Diff(original), 0u);
  current.request_priority = base::String("high");
  EXPECT_EQ(current.Diff(original), 0u);
  uint32_t expected = 0;
  current.mode = ImageFitMode::kAspectFit;
  expected |= ImagePaintInfo::kModeChanged;
  EXPECT_EQ(current.Diff(original), expected);
  current.blur_radius = base::String("2px");
  expected |= ImagePaintInfo::kBlurRadiusChanged;
  EXPECT_EQ(current.Diff(original), expected);
  current.auto_size = true;
  expected |= ImagePaintInfo::kAutoSizeChanged;
  EXPECT_EQ(current.Diff(original), expected);
  current.downsampling = true;
  expected |= ImagePaintInfo::kDownsamplingChanged;
  EXPECT_EQ(current.Diff(original), expected);
  current.prefetch_width = base::String("20px");
  expected |= ImagePaintInfo::kPrefetchWidthChanged;
  EXPECT_EQ(current.Diff(original), expected);
  current.prefetch_height = base::String("20px");
  expected |= ImagePaintInfo::kPrefetchHeightChanged;
  EXPECT_EQ(current.Diff(original), expected);
  current.placeholder = base::String("placeholder");
  expected |= ImagePaintInfo::kPlaceholderChanged;
  EXPECT_EQ(current.Diff(original), expected);
  current.tint_color = base::String("red");
  expected |= ImagePaintInfo::kTintColorChanged;
  EXPECT_EQ(current.Diff(original), expected);
  current.cap_insets = base::String("1px 1px 1px 1px");
  expected |= ImagePaintInfo::kCapInsetsChanged;
  EXPECT_EQ(current.Diff(original), expected);
  current.cap_insets_scale = 2.f;
  expected |= ImagePaintInfo::kCapInsetsScaleChanged;
  EXPECT_EQ(current.Diff(original), expected);
  current.skip_redirection = true;
  expected |= ImagePaintInfo::kSkipRedirectionChanged;
  EXPECT_EQ(current.Diff(original), expected);
  current.autoplay = false;
  expected |= ImagePaintInfo::kAutoplayChanged;
  EXPECT_EQ(current.Diff(original), expected);
  current.loop_count = 2;
  expected |= ImagePaintInfo::kLoopCountChanged;
  EXPECT_EQ(current.Diff(original), expected);
  EXPECT_EQ(expected, ImagePaintInfo::kAllChanged);
  EXPECT_EQ(original.Diff(current), expected);
  EXPECT_EQ(current.Diff(current), 0u);
}

TEST_F(FragmentTest, ImageResizeReusesOnlyCompatibleRequests) {
  manager->GetLynxEnvConfig().UpdateDevicePixelRatio(3.f);
  for (bool can_reuse : {false, true}) {
    for (bool downsampling : {false, true}) {
      SCOPED_TRACE(can_reuse);
      SCOPED_TRACE(downsampling);
      auto element = manager->CreateFiberImage("image");
      element->SetAttributeInternal("src", lepus::Value("image-src://resize"));
      // Exercise the platform opt-in independently of attribute support.
      element->paint_info_.downsampling = downsampling;
      Fragment fragment(element.get());
      fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
      TestNativePaintingContext context;
      context.can_reuse_image_on_resize_ = can_reuse;
      fragment.behavior_->painting_context_ = &context;
      size_t expected_requests = 0;
      auto update = [&](float width, float height, bool reload) {
        starlight::LayoutResultForRendering layout;
        layout.size_ = FloatSize(width, height);
        fragment.UpdateLayout(layout);
        fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
        DisplayListBuilder builder;
        fragment.OnDraw(builder);
        auto list = builder.Build();
        expected_requests += reload;
        ASSERT_EQ(context.created_images_.size(), expected_requests);
        ASSERT_EQ(list.Images().size(), 1u);
        EXPECT_EQ(list.Images()[0]->image_key_,
                  context.created_images_.back().image_key);
        std::vector<DisplayListItem> boxes;
        bool drew_image = false;
        for (const auto& item : CollectDisplayListItems(list)) {
          if (item.type == DisplayListOpType::kRecordBox) {
            boxes.push_back(item);
          } else if (item.type == DisplayListOpType::kImage) {
            ASSERT_LT(item.payload.image.box_index, boxes.size());
            const auto& box =
                boxes[item.payload.image.box_index].payload.record_box;
            EXPECT_FLOAT_EQ(box.w, width);
            EXPECT_FLOAT_EQ(box.h, height);
            drew_image = true;
          }
        }
        EXPECT_TRUE(drew_image);
      };
      update(100, 80, true);
      update(50, 40, !can_reuse);
      update(90, 70, !can_reuse);
      update(100.f + 1.f / 3.f, 70, !can_reuse);
      update(200, 160, !can_reuse || downsampling);
      // Growth in either dimension requires a larger downsampled request.
      update(150, 200, !can_reuse || downsampling);
      update(0, 0, true);
      update(100, 80, true);
      element->SetAttributeInternal("src", lepus::Value("image-src://next"));
      update(50, 40, true);
      element->SetAttributeInternal("mode", lepus::Value("aspectFit"));
      update(40, 30, true);
      element->SetAttributeInternal("auto-size", lepus::Value(true));
      update(40, 30, true);
      update(30, 20, true);
      element->ResetAttribute(base::String("auto-size"));
      // A failed request or newly configured custom fetcher disables reuse.
      context.can_reuse_image_on_resize_ = false;
      update(20, 10, true);
    }
  }
}

TEST_F(FragmentTest, ImageReloadHandlesThreePixelScaleAndZeroSize) {
  manager->GetLynxEnvConfig().UpdateDevicePixelRatio(3.f);
  auto element = manager->CreateFiberImage("image");
  element->SetAttributeInternal("src", lepus::Value("image-src://initial"));
  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
  TestNativePaintingContext context;
  fragment.behavior_->painting_context_ = &context;
  auto update = [&](float width, float height) {
    starlight::LayoutResultForRendering layout;
    layout.size_ = FloatSize(width, height);
    fragment.UpdateLayout(layout);
    fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  };
  update(0.f, 0.f);
  ASSERT_EQ(context.created_images_.size(), 1u);
  update(.25f, .25f);
  ASSERT_EQ(context.created_images_.size(), 2u);
  update(.5f, .5f);
  EXPECT_EQ(context.created_images_.size(), 2u);
  update(.75f, .5f);
  EXPECT_EQ(context.created_images_.size(), 3u);
  update(0.f, .5f);
  EXPECT_EQ(context.created_images_.size(), 4u);

  update(300.f / 3.f, 60.f);
  ASSERT_EQ(context.created_images_.size(), 5u);
  for (int i = 0; i < 3; ++i) {
    update(301.f / 3.f, 60.f);
    update(300.f / 3.f, 60.f);
  }
  EXPECT_EQ(context.created_images_.size(), 5u);
  update(302.f / 3.f, 60.f);
  ASSERT_EQ(context.created_images_.size(), 6u);
  update(301.f / 3.f, 60.f);
  EXPECT_EQ(context.created_images_.size(), 6u);
  update(300.f / 3.f, 60.f);
  EXPECT_EQ(context.created_images_.size(), 7u);
}

TEST_F(FragmentTest, ImageModeUpdateRecreatesOnlyForEffectiveChanges) {
  auto element = manager->CreateFiberImage("image");
  element->SetAttributeInternal("src", lepus::Value("image-src://initial"));
  element->SetAttributeInternal("mode", lepus::Value("aspectFit"));

  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
  TestNativePaintingContext native_painting_context;
  fragment.behavior_->painting_context_ = &native_painting_context;

  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(layout);
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  DisplayListBuilder initial_builder;
  fragment.OnDraw(initial_builder);
  ASSERT_EQ(native_painting_context.created_images_.size(), 1u);

  element->SetAttributeInternal("mode", lepus::Value("aspectFit"));
  fragment.UpdatePaintingNode(true, nullptr);
  EXPECT_EQ(native_painting_context.created_images_.size(), 1u);

  element->SetAttributeInternal("mode", lepus::Value("aspectFill"));
  fragment.UpdatePaintingNode(true, nullptr);
  EXPECT_EQ(native_painting_context.created_images_.size(), 1u);
  EXPECT_TRUE(fragment.NeedRedraw());
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  ASSERT_EQ(native_painting_context.created_images_.size(), 2u);
  EXPECT_EQ(native_painting_context.created_images_.back().mode,
            ImageFitMode::kAspectFill);

  element->SetAttributeInternal("mode", lepus::Value("unsupported"));
  fragment.UpdatePaintingNode(true, nullptr);
  EXPECT_EQ(native_painting_context.created_images_.size(), 2u);
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  ASSERT_EQ(native_painting_context.created_images_.size(), 3u);
  EXPECT_EQ(native_painting_context.created_images_.back().mode,
            ImageFitMode::kScaleToFill);

  element->SetAttributeInternal("mode", lepus::Value("still-unsupported"));
  fragment.UpdatePaintingNode(true, nullptr);
  EXPECT_EQ(native_painting_context.created_images_.size(), 3u);

  element->ResetAttribute(base::String("mode"));
  fragment.UpdatePaintingNode(true, nullptr);
  EXPECT_EQ(native_painting_context.created_images_.size(), 3u);
}

TEST_F(FragmentTest, ImageBlurRadiusUpdateRecreatesImage) {
  auto element = manager->CreateFiberImage("image");
  element->SetAttributeInternal("src", lepus::Value("image-src://initial"));
  element->SetAttributeInternal("blur-radius", lepus::Value("0px"));

  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
  TestNativePaintingContext native_painting_context;
  fragment.behavior_->painting_context_ = &native_painting_context;

  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(layout);
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());

  ASSERT_EQ(native_painting_context.created_images_.size(), 1u);
  EXPECT_EQ(native_painting_context.created_images_[0].blur_radius, "0px");

  element->SetAttributeInternal("blur-radius", lepus::Value("5px"));
  fragment.UpdatePaintingNode(true, nullptr);

  EXPECT_EQ(native_painting_context.created_images_.size(), 1u);
  EXPECT_TRUE(fragment.NeedRedraw());
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  ASSERT_EQ(native_painting_context.created_images_.size(), 2u);
  EXPECT_EQ(native_painting_context.created_images_.back().blur_radius, "5px");
}

TEST_F(FragmentTest, ImageRedirectionUsesPageDefaultUnlessOverridden) {
  auto options = manager->GetPageOptions();
  for (int mode : {0, 1, 5}) {
    options.SetEmbeddedMode(static_cast<EmbeddedMode>(mode));
    EXPECT_FALSE(options.ShouldSkipImageRedirectionByDefault());
  }
  for (int mode : {13, 29, 13 | EmbeddedMode::ENABLE_IMAGE_REDIRECTION,
                   29 | EmbeddedMode::ENABLE_IMAGE_REDIRECTION}) {
    const bool redirect = mode & EmbeddedMode::ENABLE_IMAGE_REDIRECTION;
    options.SetEmbeddedMode(static_cast<EmbeddedMode>(mode));
    manager->SetPageOptions(options);
    auto element = manager->CreateFiberImage("image");
    element->SetAttribute("src", lepus::Value("image-src://initial"));
    TestNativePaintingContext context;
    Fragment fragment(element.get());
    element->SetupFragmentBehavior(&fragment);
    fragment.behavior_->painting_context_ = &context;
    starlight::LayoutResultForRendering layout;
    layout.size_ = FloatSize(100.f, 60.f);
    fragment.UpdateLayout(layout);
    auto check_request = [&](size_t count, bool skip) {
      element->ConsumeAllAttributes();
      fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
      ASSERT_EQ(context.created_images_.size(), count);
      EXPECT_EQ(context.created_images_.back().skip_redirection, skip);
    };
    check_request(1u, !redirect);
    element->SetAttribute("skip-redirection", lepus::Value(!redirect));
    check_request(1u, !redirect);
    element->SetAttribute("skip-redirection", lepus::Value(redirect));
    check_request(2u, redirect);
    element->SetAttribute("skip-redirection", lepus::Value());
    check_request(3u, !redirect);
  }
}

TEST_F(FragmentTest, CreateFiberElementImageUsesPageRedirectionDefault) {
  auto options = manager->GetPageOptions();
  for (int mode : {13, 29, 13 | EmbeddedMode::ENABLE_IMAGE_REDIRECTION,
                   29 | EmbeddedMode::ENABLE_IMAGE_REDIRECTION}) {
    SCOPED_TRACE(mode);
    options.SetEmbeddedMode(static_cast<EmbeddedMode>(mode));
    manager->SetPageOptions(options);
    auto element = manager->CreateFiberElement("image");
    element->SetAttribute("src", lepus::Value("image-src://initial"));
    element->ConsumeAllAttributes();
    Fragment fragment(element.get());
    element->SetupFragmentBehavior(&fragment);
    const auto& info = static_cast<ImageElement*>(element.get())->paint_info();
    EXPECT_EQ(info.skip_redirection,
              !(mode & EmbeddedMode::ENABLE_IMAGE_REDIRECTION));
  }
}

TEST_F(FragmentTest, ImagePaintInfoAttributesReachNativePaintingContext) {
  auto element = manager->CreateFiberImage("image");
  element->SetAttributeInternal("src", lepus::Value("image-src://initial"));
  element->SetAttributeInternal("auto-size", lepus::Value(true));
  element->SetAttributeInternal("placeholder",
                                lepus::Value("image-src://placeholder"));
  element->SetAttributeInternal("tint-color", lepus::Value("#ff0000"));
  element->SetAttributeInternal("cap-insets", lepus::Value("1px 2px 3px 4px"));
  element->SetAttributeInternal("cap-insets-scale", lepus::Value("2.5"));
  element->SetAttributeInternal("skip-redirection", lepus::Value(false));
  element->SetAttributeInternal("autoplay", lepus::Value(false));
  element->SetAttributeInternal("loop-count", lepus::Value(3));

  Fragment fragment(element.get());
  element->SetupFragmentBehavior(&fragment);
  TestNativePaintingContext native_painting_context;
  fragment.behavior_->painting_context_ = &native_painting_context;

  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(layout);
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());

  ASSERT_EQ(native_painting_context.created_images_.size(), 1u);
  const auto& image = native_painting_context.created_images_.back();
  EXPECT_TRUE(image.auto_size);
  EXPECT_FALSE(image.is_background);
  EXPECT_EQ(image.placeholder, "image-src://placeholder");
  EXPECT_EQ(image.tint_color, "#ff0000");
  EXPECT_EQ(image.cap_insets, "1px 2px 3px 4px");
  EXPECT_FLOAT_EQ(image.cap_insets_scale, 2.5f);
  EXPECT_FALSE(image.skip_redirection);
  EXPECT_FALSE(image.autoplay);
  EXPECT_EQ(image.loop_count, 3);
}

TEST_F(FragmentTest, ImageSrcUpdateInvalidatesWithoutDuplicateImageCreation) {
  // Given: an image has completed its initial layout and draw.
  auto element = manager->CreateFiberImage("image");
  element->SetAttributeInternal("src", lepus::Value("image-src://initial"));

  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
  TestNativePaintingContext native_painting_context;
  fragment.behavior_->painting_context_ = &native_painting_context;

  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(layout);
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  DisplayListBuilder initial_builder;
  fragment.OnDraw(initial_builder);

  ASSERT_EQ(native_painting_context.created_images_.size(), 1u);
  EXPECT_EQ(native_painting_context.created_images_[0].mode,
            ImageFitMode::kScaleToFill);
  ASSERT_FALSE(fragment.NeedRedraw());

  // When: src changes on a repaint-only update without a layout pass.
  element->SetAttributeInternal("src", lepus::Value("image-src://updated"));
  fragment.UpdatePaintingNode(true, nullptr);

  // Then: the attribute update only invalidates; draw performs one request.
  EXPECT_TRUE(fragment.NeedRedraw());
  ASSERT_EQ(native_painting_context.created_images_.size(), 1u);

  DisplayListBuilder updated_builder;
  fragment.OnDraw(updated_builder);
  DisplayList updated_list = updated_builder.Build();

  EXPECT_EQ(native_painting_context.created_images_.size(), 2u);
  EXPECT_EQ(native_painting_context.created_images_.back().src,
            "image-src://updated");
  const int32_t updated_image_key =
      native_painting_context.created_images_.back().image_key;
  EXPECT_FALSE(fragment.NeedRedraw());
  ASSERT_EQ(updated_list.Images().size(), 1u);
  ASSERT_NE(updated_list.Images()[0], nullptr);
  EXPECT_EQ(updated_list.Images()[0]->image_key_, updated_image_key);
}

TEST_F(FragmentTest, ImageSrcUpdateRecreatesForChangedLayoutSize) {
  // Given: an image has completed its initial layout.
  auto element = manager->CreateFiberImage("image");
  element->SetAttributeInternal("src", lepus::Value("image-src://initial"));

  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
  TestNativePaintingContext native_painting_context;
  fragment.behavior_->painting_context_ = &native_painting_context;

  starlight::LayoutResultForRendering initial_layout;
  initial_layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(initial_layout);
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  ASSERT_EQ(native_painting_context.created_images_.size(), 1u);

  // When: src changes before the following layout changes the content size.
  element->SetAttributeInternal("src", lepus::Value("image-src://updated"));
  fragment.UpdatePaintingNode(true, nullptr);
  ASSERT_EQ(native_painting_context.created_images_.size(), 1u);

  starlight::LayoutResultForRendering updated_layout;
  updated_layout.size_ = FloatSize(120.f, 80.f);
  fragment.UpdateLayout(updated_layout);
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());

  // Then: the image is recreated once with the final dimensions and retained.
  ASSERT_EQ(native_painting_context.created_images_.size(), 2u);
  const auto& updated_image = native_painting_context.created_images_.back();
  EXPECT_EQ(updated_image.src, "image-src://updated");
  EXPECT_FLOAT_EQ(updated_image.width, 120.f);
  EXPECT_FLOAT_EQ(updated_image.height, 80.f);

  DisplayListBuilder updated_builder;
  fragment.OnDraw(updated_builder);
  DisplayList updated_list = updated_builder.Build();
  EXPECT_EQ(native_painting_context.created_images_.size(), 2u);
  ASSERT_EQ(updated_list.Images().size(), 1u);
  ASSERT_NE(updated_list.Images()[0], nullptr);
  EXPECT_EQ(updated_list.Images()[0]->image_key_, updated_image.image_key);
}

TEST_F(FragmentTest, ImageUpdateWaitsForNativePaintingContext) {
  // Given: image behavior exists before a native painting context is available.
  auto element = manager->CreateFiberImage("image");
  element->SetAttributeInternal("src", lepus::Value("image-src://initial"));

  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
  ASSERT_EQ(fragment.behavior_->painting_context_, nullptr);

  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(layout);

  // When: the attribute update arrives without a native context.
  fragment.UpdatePaintingNode(true, nullptr);

  // Then: the image remains pending and is created by a later valid layout.
  TestNativePaintingContext native_painting_context;
  fragment.behavior_->painting_context_ = &native_painting_context;
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  ASSERT_EQ(native_painting_context.created_images_.size(), 1u);
  EXPECT_EQ(native_painting_context.created_images_.back().src,
            "image-src://initial");
  EXPECT_FLOAT_EQ(native_painting_context.created_images_.back().width, 100.f);
  EXPECT_FLOAT_EQ(native_painting_context.created_images_.back().height, 60.f);
}

TEST_F(FragmentTest, ImageSrcResetCreatesEmptyReplacement) {
  // Given: an image has completed layout with a non-empty src.
  auto element = manager->CreateFiberImage("image");
  element->SetAttributeInternal("src", lepus::Value("image-src://initial"));

  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
  TestNativePaintingContext native_painting_context;
  fragment.behavior_->painting_context_ = &native_painting_context;

  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(layout);
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  ASSERT_EQ(native_painting_context.created_images_.size(), 1u);

  // When: the src attribute is removed through the production update path.
  element->ResetAttribute(BASE_STATIC_STRING(kSrc));
  fragment.UpdatePaintingNode(true, nullptr);

  // Then: draw creates one empty replacement and clears the retained image.
  ASSERT_EQ(native_painting_context.created_images_.size(), 1u);
  EXPECT_TRUE(fragment.NeedRedraw());

  DisplayListBuilder updated_builder;
  fragment.OnDraw(updated_builder);
  DisplayList updated_list = updated_builder.Build();
  ASSERT_EQ(native_painting_context.created_images_.size(), 2u);
  EXPECT_TRUE(native_painting_context.created_images_.back().src.empty());
  ASSERT_EQ(updated_list.Images().size(), 1u);
  ASSERT_NE(updated_list.Images()[0], nullptr);
  EXPECT_EQ(updated_list.Images()[0]->image_key_,
            native_painting_context.created_images_.back().image_key);
}

TEST_F(FragmentTest, ImagePlaceholderLoadsAndClearsWithoutSource) {
  auto element = manager->CreateFiberImage("image");
  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
  TestNativePaintingContext context;
  fragment.behavior_->painting_context_ = &context;
  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(layout);
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  EXPECT_TRUE(context.created_images_.empty());

  for (const char* placeholder : {"image-src://first", "image-src://second"}) {
    element->SetAttributeInternal("placeholder", lepus::Value(placeholder));
    fragment.UpdatePaintingNode(true, nullptr);
    EXPECT_TRUE(fragment.NeedRedraw());
    DisplayListBuilder builder;
    fragment.OnDraw(builder);
    ASSERT_FALSE(context.created_images_.empty());
    EXPECT_TRUE(context.created_images_.back().src.empty());
    EXPECT_EQ(context.created_images_.back().placeholder, placeholder);
    EXPECT_EQ(builder.Build().Images().size(), 1u);
  }
  ASSERT_EQ(context.created_images_.size(), 2u);
  element->ResetAttribute(base::String("placeholder"));
  fragment.UpdatePaintingNode(true, nullptr);
  EXPECT_TRUE(fragment.NeedRedraw());
  DisplayListBuilder builder;
  fragment.OnDraw(builder);
  ASSERT_EQ(context.created_images_.size(), 3u);
  EXPECT_TRUE(context.created_images_.back().placeholder.empty());
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  EXPECT_EQ(context.created_images_.size(), 3u);
}

TEST_F(FragmentTest, ImageLoadStartListenerIsForwardedToImageRequest) {
  class Listener : public event::EventListener {
   public:
    Listener() : EventListener(Type::kClosureEventListener) {}
    void Invoke(fml::RefPtr<event::Event>) override {}
    bool Matches(EventListener* listener) override { return this == listener; }
  };
  for (bool listen : {false, true}) {
    auto element = manager->CreateFiberImage("image");
    element->SetAttributeInternal(
        "src", lepus::Value("https://example.com/image.png"));
    if (listen) {
      ASSERT_TRUE(
          element->AddEventListener("loadstart", std::make_shared<Listener>()));
    }
    Fragment fragment(element.get());
    fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
    TestNativePaintingContext context;
    fragment.behavior_->painting_context_ = &context;
    starlight::LayoutResultForRendering layout;
    layout.size_ = FloatSize(100.f, 60.f);
    fragment.UpdateLayout(layout);
    fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
    ASSERT_EQ(context.created_images_.size(), 1u);
    EXPECT_EQ(context.created_images_[0].event_mask,
              listen ? kFlagImageLoadStartEvent : 0);
    fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
    EXPECT_EQ(context.created_images_.size(), 1u);
  }
}

TEST_F(FragmentTest, ImageRequestAttributesReloadOnlyWhenChanged) {
  auto element = manager->CreateFiberImage("image");
  element->SetAttributeInternal("src", lepus::Value("image-src://initial"));
  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
  TestNativePaintingContext context;
  fragment.behavior_->painting_context_ = &context;
  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(layout);
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  const auto& info = static_cast<ImageElement*>(element.get())->paint_info();
  const auto initial_info = info;
  size_t requests = 1;
  auto custom_info = lepus::Dictionary::Create();
  custom_info->SetValue("scene", lepus::Value("cover"));
  element->SetAttributeInternal("additional-custom-info",
                                lepus::Value(custom_info));
  element->SetAttributeInternal("request-priority", lepus::Value("high"));
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  EXPECT_EQ(context.created_images_.size(), requests);
  const std::pair<const char*, lepus::Value> attributes[] = {
      {"downsampling", lepus::Value(true)},
      {"prefetch-width", lepus::Value("120px")},
      {"prefetch-height", lepus::Value("80px")}};
  for (const auto& [key, value] : attributes) {
    SCOPED_TRACE(key);
    element->SetAttributeInternal(key, value);
    fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
    if constexpr (GetOSType() == OSType::kIOS) {
      ++requests;
    }
    EXPECT_EQ(context.created_images_.size(), requests);
    element->SetAttributeInternal(key, value);
    fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
    EXPECT_EQ(context.created_images_.size(), requests);
  }
  if constexpr (GetOSType() == OSType::kIOS) {
    EXPECT_TRUE(info.downsampling);
    EXPECT_EQ(info.request_priority, "high");
    EXPECT_EQ(info.prefetch_width, "120px");
    EXPECT_EQ(info.prefetch_height, "80px");
  } else {
    EXPECT_EQ(info, initial_info);
  }
  for (const auto& [key, value] : attributes) {
    element->ResetAttribute(base::String(key));
    fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
    if constexpr (GetOSType() == OSType::kIOS) {
      ++requests;
    }
    EXPECT_EQ(context.created_images_.size(), requests);
  }
  ASSERT_TRUE(info.additional_custom_info.IsTable());
  EXPECT_EQ(info.additional_custom_info.GetProperty("scene").String(), "cover");
  element->ResetAttribute(base::String("additional-custom-info"));
  EXPECT_TRUE(info.additional_custom_info.IsNil());
  element->ResetAttribute(base::String("request-priority"));
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  EXPECT_EQ(context.created_images_.size(), requests);
  EXPECT_TRUE(info.request_priority.empty());
  EXPECT_EQ(info, initial_info);
}

TEST_F(FragmentTest, ImageUpdateRetriesAfterFailedCreation) {
  auto element = manager->CreateFiberImage("image");
  element->SetAttributeInternal("src", lepus::Value("image-src://initial"));

  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));
  TestNativePaintingContext native_painting_context;
  native_painting_context.fail_image_creation_ = true;
  fragment.behavior_->painting_context_ = &native_painting_context;

  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 60.f);
  fragment.UpdateLayout(layout);
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  EXPECT_TRUE(native_painting_context.created_images_.empty());

  native_painting_context.fail_image_creation_ = false;
  fragment.behavior_->OnUpdateLayout(fragment.LayoutResult());
  ASSERT_EQ(native_painting_context.created_images_.size(), 1u);
  EXPECT_EQ(native_painting_context.created_images_.back().src,
            "image-src://initial");
  EXPECT_FLOAT_EQ(native_painting_context.created_images_.back().width, 100.f);
  EXPECT_FLOAT_EQ(native_painting_context.created_images_.back().height, 60.f);
}

TEST_F(FragmentTest, TestCheckRootIfNeedClipBounds) {
  auto element = manager->CreateFiberImage("image");
  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));

  element->computed_css_style()->origin_overflow_ =
      starlight::ComputedCSSStyle::OVERFLOW_HIDDEN;

  DisplayListBuilder builder;
  fragment.CheckRootIfNeedClipBounds(builder);

  DisplayList list = builder.Build();
  EXPECT_TRUE(list.RootNeedClipBounds());
}

TEST_F(FragmentTest, TestCheckRootIfNeedClipBounds1) {
  auto element = manager->CreateFiberImage("image");
  Fragment fragment(element.get());
  fragment.SetBehavior(std::make_unique<ImageFragmentBehavior>(&fragment));

  element->computed_css_style()->origin_overflow_ =
      starlight::ComputedCSSStyle::OVERFLOW_Y;

  DisplayListBuilder builder;
  fragment.CheckRootIfNeedClipBounds(builder);

  DisplayList list = builder.Build();
  EXPECT_FALSE(list.RootNeedClipBounds());
}

TEST_F(FragmentDrawTest, PlatformShadowPreservesContentClipAfterShadow) {
  auto page = manager->CreateFiberPage("0", 0);
  auto view = manager->CreateFiberView();
  auto child = manager->CreateFiberView();
  view->SetStyle(kPropertyIDOpacity, lepus::Value(0.5));
  view->SetStyle(kPropertyIDOverflow, lepus::Value("hidden"));
  view->SetStyle(kPropertyIDBorderRadius, lepus::Value("8px"));
  view->SetStyle(kPropertyIDBoxShadow, lepus::Value("3px 4px 5px red"));
  child->SetStyle(kPropertyIDTransform, lepus::Value("translateX(10px)"));
  page->InsertNode(view);
  view->InsertNode(child);
  page->FlushActionsAsRoot();
  auto initial_options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(initial_options);

  auto* fragment = view->fragment_impl();
  ASSERT_TRUE(view->HasUIPrimitive());
  ASSERT_TRUE(child->HasUIPrimitive());
  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 60.f);
  fragment->UpdateLayout(layout);
  page->fragment_impl()->UpdateLayout(0.f, 0.f);

  auto* platform_ref = static_cast<NativeMockPaintingContext*>(
                           manager->painting_context()->impl())
                           ->GetNativePlatformRef();
  auto expect_clip = [&](bool clip_bounds, size_t shadow_count) {
    const auto* list = platform_ref->GetDisplayListForRenderer(fragment->id());
    ASSERT_NE(list, nullptr);
    EXPECT_EQ(list->RootNeedClipBounds(), clip_bounds);
    auto items = CollectDisplayListItems(*list);
    size_t shadows_before_clip = 0;
    bool has_content_clip = false;
    bool has_child = false;
    for (const auto& item : items) {
      if (item.type == DisplayListOpType::kBoxShadow) {
        EXPECT_FALSE(has_content_clip);
        ++shadows_before_clip;
      } else if (item.type == DisplayListOpType::kClipRect) {
        EXPECT_EQ(shadows_before_clip, shadow_count);
        EXPECT_TRUE(item.payload.clip_rect.has_radii);
        has_content_clip = true;
      } else if (item.type == DisplayListOpType::kDrawView) {
        EXPECT_TRUE(has_content_clip);
        EXPECT_EQ(item.payload.draw_view.view_id, child->impl_id());
        has_child = true;
      }
    }
    EXPECT_EQ(shadows_before_clip, shadow_count);
    EXPECT_TRUE(has_content_clip);
    EXPECT_TRUE(has_child);
  };
  auto flush = [&]() {
    page->FlushActionsAsRoot();
    auto options = std::make_shared<PipelineOptions>();
    manager->OnPatchFinish(options);
    page->fragment_impl()->Draw();
  };

  page->fragment_impl()->Draw();
  expect_clip(false, 1u);

  view->SetStyle(kPropertyIDBoxShadow, lepus::Value("inset 3px 4px 5px red"));
  flush();
  expect_clip(true, 1u);

  view->SetStyle(kPropertyIDBoxShadow,
                 lepus::Value("inset 3px 4px 5px red, 3px 4px 5px blue"));
  view->ResetStyle({kPropertyIDOpacity});
  view->SetStyle(kPropertyIDTransform, lepus::Value("translateX(10px)"));
  flush();
  EXPECT_TRUE(view->HasUIPrimitive());
  expect_clip(false, 2u);

  view->ResetStyle({kPropertyIDBoxShadow});
  flush();
  expect_clip(true, 0u);
}

TEST_F(FragmentTest, TestDrawNodeCapacity) {
  auto root = manager->CreateFiberPage("0", 0);

  auto root_child_0 = manager->CreateFiberView();
  root->InsertNode(root_child_0);

  auto root_child_1 = manager->CreateFiberView();
  root->InsertNode(root_child_1);

  auto root_child_0_child_0 = manager->CreateFiberView();
  root_child_0->InsertNode(root_child_0_child_0);

  auto root_child_0_child_1 = manager->CreateFiberView();
  root_child_0->InsertNode(root_child_0_child_1);

  root->FlushActionsAsRoot();
  EXPECT_TRUE(root->HasElementContainer());
  EXPECT_TRUE(root_child_0->HasElementContainer());
  EXPECT_TRUE(root_child_1->HasElementContainer());

  EXPECT_TRUE(root->element_container()->is_fragment());
  static_cast<Fragment*>(root->element_container())->UpdateLayout(0, 0);
  EXPECT_EQ(
      static_cast<Fragment*>(root->element_container())->PlatformLayerCount(),
      1u);
  EXPECT_EQ(
      static_cast<Fragment*>(root->element_container())->draw_node_capacity_,
      5);

  static_cast<Fragment*>(root_child_0->element_container())
      ->has_platform_renderer_ = true;
  static_cast<Fragment*>(root->element_container())->UpdateLayout(0, 0);
  EXPECT_EQ(
      static_cast<Fragment*>(root->element_container())->PlatformLayerCount(),
      2u);
  EXPECT_EQ(
      static_cast<Fragment*>(root->element_container())->draw_node_capacity_,
      2);
  EXPECT_EQ(static_cast<Fragment*>(root_child_0->element_container())
                ->draw_node_capacity_,
            3);
}

TEST_F(FragmentTest, LinearGradientGeneratesLinearGradientOp) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());

  auto* style = element->computed_css_style();
  style->background_data_ = starlight::BackgroundData();
  style->background_data_->image_data =
      starlight::BackgroundData::BackgroundImageData();
  auto& image_data = *style->background_data_->image_data;
  image_data.image_count = 1;
  image_data.repeat.push_back(starlight::BackgroundRepeatType::kRepeat);
  image_data.repeat.push_back(starlight::BackgroundRepeatType::kNoRepeat);

  auto color_array = lepus::CArray::Create();
  color_array->emplace_back(0xFFFF0000);  // Red
  color_array->emplace_back(0xFF0000FF);  // Blue

  auto position_array = lepus::CArray::Create();
  position_array->emplace_back(0.0f);
  position_array->emplace_back(100.0f);

  auto gradient_obj = lepus::CArray::Create();
  gradient_obj->emplace_back(90.0f);  // Angle
  gradient_obj->emplace_back(std::move(color_array));
  gradient_obj->emplace_back(std::move(position_array));
  gradient_obj->emplace_back(
      static_cast<int32_t>(starlight::LinearGradientDirection::kRight));

  auto image_array = lepus::CArray::Create();
  image_array->emplace_back(
      static_cast<int32_t>(starlight::BackgroundImageType::kLinearGradient));
  image_array->emplace_back(std::move(gradient_obj));

  image_data.image = lepus::Value(std::move(image_array));

  DisplayListBuilder builder;
  fragment.DrawBackground(builder);

  DisplayList list = builder.Build();
  auto items = CollectDisplayListItems(list);
  ASSERT_GE(items.size(), 4u);

  EXPECT_EQ(items[0].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[1].type, DisplayListOpType::kFill);
  EXPECT_EQ(items[2].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[3].type, DisplayListOpType::kLinearGradient);

  const auto& gradient = items[3].payload.linear_gradient;
  EXPECT_EQ(gradient.color_count, 2u);
  EXPECT_EQ(gradient.stop_count, 2u);
  EXPECT_EQ(gradient.repeat_x,
            static_cast<int32_t>(starlight::BackgroundRepeatType::kRepeat));
  EXPECT_EQ(gradient.repeat_y,
            static_cast<int32_t>(starlight::BackgroundRepeatType::kNoRepeat));
  EXPECT_FLOAT_EQ(gradient.angle, 90.0f);

  DisplayListReader reader(list);
  const uint32_t* colors = reader.Colors(items[3]);
  const float* stops = reader.Stops(items[3]);
  ASSERT_NE(colors, nullptr);
  ASSERT_NE(stops, nullptr);
  EXPECT_EQ(colors[0], 0xFFFF0000u);
  EXPECT_EQ(colors[1], 0xFF0000FFu);
  EXPECT_FLOAT_EQ(stops[0], 0.0f);
  EXPECT_FLOAT_EQ(stops[1], 1.0f);
}

TEST_F(FragmentTest, LinearGradientCornerDirectionUsesTilingBoxSize) {
  struct TestCase {
    starlight::LinearGradientDirection direction;
    float expected_angle;
  };
  const TestCase test_cases[] = {
      {starlight::LinearGradientDirection::kTopRight, 63.434948f},
      {starlight::LinearGradientDirection::kTopLeft, 296.565063f},
      {starlight::LinearGradientDirection::kBottomRight, 116.565048f},
      {starlight::LinearGradientDirection::kBottomLeft, 243.434952f},
  };

  for (const auto& test_case : test_cases) {
    SCOPED_TRACE(static_cast<int32_t>(test_case.direction));
    auto element = manager->CreateFiberView();
    Fragment fragment(element.get());

    starlight::LayoutResultForRendering layout;
    layout.size_ = FloatSize(300.f, 300.f);
    fragment.UpdateLayout(layout);

    auto* style = element->computed_css_style();
    style->background_data_ = starlight::BackgroundData();
    style->background_data_->image_data =
        starlight::BackgroundData::BackgroundImageData();
    auto& image_data = *style->background_data_->image_data;
    image_data.image_count = 1;
    image_data.size.push_back(starlight::NLength::MakeUnitNLength(100.f));
    image_data.size.push_back(starlight::NLength::MakeUnitNLength(200.f));

    auto color_array = lepus::CArray::Create();
    color_array->emplace_back(0xFFFF0000);
    color_array->emplace_back(0xFF0000FF);

    auto position_array = lepus::CArray::Create();
    position_array->emplace_back(0.0f);
    position_array->emplace_back(100.0f);

    auto gradient_obj = lepus::CArray::Create();
    gradient_obj->emplace_back(45.0f);
    gradient_obj->emplace_back(std::move(color_array));
    gradient_obj->emplace_back(std::move(position_array));
    gradient_obj->emplace_back(static_cast<int32_t>(test_case.direction));

    auto image_array = lepus::CArray::Create();
    image_array->emplace_back(
        static_cast<int32_t>(starlight::BackgroundImageType::kLinearGradient));
    image_array->emplace_back(std::move(gradient_obj));
    image_data.image = lepus::Value(std::move(image_array));

    DisplayListBuilder builder;
    fragment.DrawBackground(builder);

    DisplayList list = builder.Build();
    DisplayListReader reader(list);
    ASSERT_TRUE(reader.HasNext());
    reader.Next();  // clip box
    ASSERT_TRUE(reader.HasNext());
    reader.Next();  // background color
    ASSERT_TRUE(reader.HasNext());
    reader.Next();  // tiling box
    ASSERT_TRUE(reader.HasNext());
    const auto& gradient_item = reader.Next();
    ASSERT_EQ(gradient_item.type, DisplayListOpType::kLinearGradient);
    EXPECT_NEAR(gradient_item.payload.linear_gradient.angle,
                test_case.expected_angle, 0.0001f);
  }
}

TEST_F(FragmentTest, ConicGradientPreservesGeometryBeforeAndAfterNativeExport) {
  auto element = manager->CreateFiberView();
  auto* style = element->computed_css_style();
  auto& border = style->GetLayoutComputedStyle()->surround_data_.border_data_;
  border = starlight::BordersData();
  border->radius_x_top_left = border->radius_y_top_left =
      starlight::NLength::MakeUnitNLength(8.f);
  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(200.f, 80.f);

  constexpr char css[] =
      "conic-gradient(from 35deg at 25% 75%, red 0%, blue 90%)";
  CSSParserConfigs configs;
  CSSStringParser parser(css, sizeof(css) - 1, configs);
  ASSERT_TRUE(style->SetValue(CSSPropertyID::kPropertyIDBackgroundImage,
                              parser.ParseBackgroundImage()));
  auto& background = style->GetBackgroundData();
  background->image_data->size.push_back(
      starlight::NLength::MakeUnitNLength(120.f));
  background->image_data->size.push_back(
      starlight::NLength::MakeUnitNLength(60.f));
  for (bool export_to_native : {false, true}) {
    SCOPED_TRACE(export_to_native);
    if (export_to_native) {
      starlight::ComputedCSSStyleUtilsMethod::BackgroundOrMaskImageToLepus(
          background, style->GetMeasureContext(), configs);
    }
    Fragment fragment(element.get());
    fragment.UpdateLayout(layout);
    DisplayListBuilder builder;
    fragment.DrawBackground(builder);
    auto list = builder.Build();
    DisplayListReader reader(list);
    std::vector<DisplayListItem> boxes;
    bool found = false;
    while (reader.HasNext()) {
      const auto& item = reader.Next();
      if (item.type == DisplayListOpType::kRecordBox) boxes.push_back(item);
      if (item.type != DisplayListOpType::kConicGradient) continue;
      found = true;
      const auto& g = item.payload.conic_gradient;
      EXPECT_FLOAT_EQ(g.angle, 35.f);
      EXPECT_FLOAT_EQ(g.center_x, 30.f);
      EXPECT_FLOAT_EQ(g.center_y, 45.f);
      ASSERT_LT(static_cast<size_t>(g.clip_index), boxes.size());
      EXPECT_FLOAT_EQ(boxes[g.clip_index].payload.record_box.radii[0], 8.f);
      ASSERT_EQ(g.color_count, 2u);
      EXPECT_EQ(reader.Colors(item)[0], 0xffff0000u);
      EXPECT_EQ(reader.Colors(item)[1], 0xff0000ffu);
      ASSERT_EQ(g.stop_count, 2u);
      EXPECT_FLOAT_EQ(reader.Stops(item)[1], 0.9f);
    }
    EXPECT_TRUE(found);
  }
}

TEST_F(FragmentTest, RadialGradientResolvesRawExplicitRadius) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());

  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 80.f);
  fragment.UpdateLayout(layout);

  constexpr char kGradient[] = "radial-gradient(ellipse 10px 5px, red, blue)";
  CSSParserConfigs configs;
  CSSStringParser parser(kGradient, sizeof(kGradient) - 1, configs);
  auto value = parser.ParseBackgroundImage();
  ASSERT_TRUE(value.IsArray());
  auto shape_array = value.GetArray()->get(1).Array()->get(0).Array();
  ASSERT_EQ(shape_array->size(), 10u);
  ASSERT_TRUE(element->computed_css_style()->SetValue(
      CSSPropertyID::kPropertyIDBackgroundImage, value));

  DisplayListBuilder builder;
  fragment.DrawBackground(builder);

  auto items = CollectDisplayListItems(builder.Build());
  auto gradient =
      std::find_if(items.begin(), items.end(), [](const auto& item) {
        return item.type == DisplayListOpType::kRadialGradient;
      });
  ASSERT_NE(gradient, items.end());
  EXPECT_FLOAT_EQ(gradient->payload.radial_gradient.radius_x, 10.f);
  EXPECT_FLOAT_EQ(gradient->payload.radial_gradient.radius_y, 5.f);
}

TEST_F(FragmentDrawTest, BackgroundUrlGeneratesBackgroundImageOp) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());

  starlight::LayoutResultForRendering layout;
  layout.border_ = starlight::DirectionValue<float>({0.f, 0.f, 0.f, 0.f});
  layout.padding_ = starlight::DirectionValue<float>({0.f, 0.f, 0.f, 0.f});
  layout.size_ = FloatSize(100.f, 80.f);
  fragment.UpdateLayout(layout);

  auto* style = element->computed_css_style();
  style->background_data_ = starlight::BackgroundData();
  style->background_data_->image_data =
      starlight::BackgroundData::BackgroundImageData();
  auto& image_data = *style->background_data_->image_data;
  image_data.image_count = 1;
  image_data.origin.push_back(starlight::BackgroundOriginType::kBorderBox);
  image_data.clip.push_back(starlight::BackgroundClipType::kBorderBox);
  image_data.repeat.push_back(starlight::BackgroundRepeatType::kRepeat);
  image_data.repeat.push_back(starlight::BackgroundRepeatType::kNoRepeat);
  image_data.size.push_back(starlight::NLength::MakeUnitNLength(40.f));
  image_data.size.push_back(starlight::NLength::MakeUnitNLength(20.f));
  image_data.position.push_back(starlight::NLength::MakeUnitNLength(10.f));
  image_data.position.push_back(starlight::NLength::MakeUnitNLength(15.f));

  auto image_array = lepus::CArray::Create();
  image_array->emplace_back(
      static_cast<int32_t>(starlight::BackgroundImageType::kUrl));
  image_array->emplace_back("https://example.com/bg.png");
  image_data.image = lepus::Value(std::move(image_array));

  auto* native_context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());

  DisplayListBuilder builder;
  fragment.DrawBackground(builder);

  ASSERT_EQ(native_context->created_images_.size(), 1u);
  EXPECT_EQ(native_context->created_images_[0].src.str(),
            "https://example.com/bg.png");
  EXPECT_FLOAT_EQ(native_context->created_images_[0].width, 40.f);
  EXPECT_FLOAT_EQ(native_context->created_images_[0].height, 20.f);
  EXPECT_EQ(native_context->created_images_[0].event_mask, 0);
  EXPECT_TRUE(native_context->created_images_[0].disable_default_resize);
  EXPECT_TRUE(native_context->created_images_[0].is_background);

  DisplayList list = builder.Build();
  auto items = CollectDisplayListItems(list);
  ASSERT_EQ(items.size(), 4u);
  EXPECT_EQ(items[0].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[1].type, DisplayListOpType::kFill);
  EXPECT_EQ(items[2].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[3].type, DisplayListOpType::kBackgroundImage);

  const auto& tiling_box = items[2].payload.record_box;
  EXPECT_FLOAT_EQ(tiling_box.x, 10.f);
  EXPECT_FLOAT_EQ(tiling_box.y, 15.f);
  EXPECT_FLOAT_EQ(tiling_box.w, 40.f);
  EXPECT_FLOAT_EQ(tiling_box.h, 20.f);

  const auto& background_image = items[3].payload.background_image;
  EXPECT_EQ(background_image.image_id,
            native_context->created_images_[0].image_key);
  EXPECT_EQ(background_image.tiling_index, 1);
  EXPECT_EQ(background_image.clip_index, 0);
  EXPECT_EQ(background_image.repeat_x,
            static_cast<int32_t>(starlight::BackgroundRepeatType::kRepeat));
  EXPECT_EQ(background_image.repeat_y,
            static_cast<int32_t>(starlight::BackgroundRepeatType::kNoRepeat));
  ASSERT_EQ(list.Images().size(), 1u);
  ASSERT_NE(list.Images()[0], nullptr);
  EXPECT_EQ(list.Images()[0]->image_key_, background_image.image_id);

  image_data.size.clear();
  image_data.size.push_back(starlight::NLength::MakeUnitNLength(60.f));
  image_data.size.push_back(starlight::NLength::MakeUnitNLength(30.f));

  DisplayListBuilder repaint_builder;
  fragment.DrawBackground(repaint_builder);

  EXPECT_EQ(native_context->created_images_.size(), 1u);
  DisplayList repaint_list = repaint_builder.Build();
  auto repaint_items = CollectDisplayListItems(repaint_list);
  ASSERT_EQ(repaint_items.size(), 3u);
  EXPECT_EQ(repaint_items[2].type, DisplayListOpType::kBackgroundImage);
  EXPECT_EQ(repaint_items[2].payload.background_image.image_id,
            native_context->created_images_[0].image_key);
}

TEST_F(FragmentDrawTest, BackgroundUrlPreservesAutoSizeAndPosition) {
  using Mode = BackgroundSizeMode;
  const float auto_size =
      -static_cast<float>(starlight::BackgroundSizeType::kAuto);
  struct TestCase {
    const char* name;
    bool omit_size;
    float width;
    float height;
    Mode mode;
    float fallback_width;
    float fallback_height;
    bool percent_width = false;
    bool percent_height = false;
  };
  const TestCase cases[] = {
      {"initial", true, 0.f, 0.f, Mode::kAutoBoth, 100.f, 80.f},
      {"auto auto", false, auto_size, auto_size, Mode::kAutoBoth, 100.f, 80.f},
      {"auto length", false, auto_size, 20.f, Mode::kAutoWidth, 100.f, 20.f},
      {"length auto", false, 40.f, auto_size, Mode::kAutoHeight, 40.f, 80.f},
      {"length length", false, 40.f, 20.f, Mode::kResolved, 40.f, 20.f},
      {"percent auto", false, 50.f, auto_size, Mode::kAutoHeight, 50.f, 80.f,
       true, false},
      {"auto percent", false, auto_size, 25.f, Mode::kAutoWidth, 100.f, 20.f,
       false, true},
      {"percent percent", false, 50.f, 25.f, Mode::kResolved, 50.f, 20.f, true,
       true},
  };
  for (const auto& test : cases) {
    SCOPED_TRACE(test.name);
    auto element = manager->CreateFiberView();
    Fragment fragment(element.get());
    starlight::LayoutResultForRendering layout;
    layout.border_ = starlight::DirectionValue<float>({0.f, 0.f, 0.f, 0.f});
    layout.padding_ = starlight::DirectionValue<float>({0.f, 0.f, 0.f, 0.f});
    layout.size_ = FloatSize(100.f, 80.f);
    fragment.UpdateLayout(layout);

    auto* style = element->computed_css_style();
    style->background_data_ = starlight::BackgroundData();
    style->background_data_->image_data =
        starlight::BackgroundData::BackgroundImageData();
    auto& image_data = *style->background_data_->image_data;
    image_data.image_count = 1;
    if (!test.omit_size) {
      image_data.size.push_back(
          test.percent_width
              ? starlight::NLength::MakePercentageNLength(test.width)
              : starlight::NLength::MakeUnitNLength(test.width));
      image_data.size.push_back(
          test.percent_height
              ? starlight::NLength::MakePercentageNLength(test.height)
              : starlight::NLength::MakeUnitNLength(test.height));
    }
    image_data.position.push_back(
        starlight::NLength::MakePercentageNLength(50.f));
    image_data.position.push_back(
        starlight::NLength::MakePercentageNLength(25.f));
    auto image_array = lepus::CArray::Create();
    image_array->emplace_back(
        static_cast<int32_t>(starlight::BackgroundImageType::kUrl));
    image_array->emplace_back("https://example.com/background.png");
    image_data.image = lepus::Value(std::move(image_array));

    DisplayListBuilder builder;
    fragment.DrawBackground(builder);
    auto items = CollectDisplayListItems(builder.Build());
    ASSERT_EQ(items.size(), 4u);
    const auto& tiling = items[2].payload.record_box;
    EXPECT_FLOAT_EQ(tiling.w, test.fallback_width);
    EXPECT_FLOAT_EQ(tiling.h, test.fallback_height);
    EXPECT_FLOAT_EQ(tiling.x, (100.f - test.fallback_width) * 0.5f);
    EXPECT_FLOAT_EQ(tiling.y, (80.f - test.fallback_height) * 0.25f);
    const auto& image = items[3].payload.background_image;
    EXPECT_EQ(image.size_mode, test.mode);
    EXPECT_FLOAT_EQ(image.position_x, 0.5f);
    EXPECT_FLOAT_EQ(image.position_y, 0.25f);

    // Absolute positions must not move when the intrinsic size becomes known.
    image_data.position.clear();
    image_data.position.push_back(starlight::NLength::MakeUnitNLength(10.f));
    image_data.position.push_back(starlight::NLength::MakeUnitNLength(15.f));
    DisplayListBuilder repaint_builder;
    fragment.DrawBackground(repaint_builder);
    auto repaint_items = CollectDisplayListItems(repaint_builder.Build());
    const auto& repainted_image = repaint_items.back().payload.background_image;
    EXPECT_EQ(repainted_image.size_mode, test.mode);
    EXPECT_FLOAT_EQ(repainted_image.position_x, 0.f);
    EXPECT_FLOAT_EQ(repainted_image.position_y, 0.f);
  }
}

TEST_F(FragmentDrawTest, BackgroundUrlPreservesFitModesAndOrigin) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());
  starlight::LayoutResultForRendering layout;
  layout.border_ = starlight::DirectionValue<float>({5.f, 5.f, 5.f, 5.f});
  layout.padding_ = starlight::DirectionValue<float>({7.f, 7.f, 7.f, 7.f});
  layout.size_ = FloatSize(100.f, 80.f);
  fragment.UpdateLayout(layout);

  constexpr char kImages[] =
      "url(https://example.com/top.png), url(https://example.com/middle.png), "
      "url(https://example.com/bottom.png)";
  CSSParserConfigs configs;
  CSSStringParser image_parser(kImages, sizeof(kImages) - 1, configs);
  auto* style = element->computed_css_style();
  ASSERT_TRUE(style->SetValue(CSSPropertyID::kPropertyIDBackgroundImage,
                              image_parser.ParseBackgroundImage()));
  constexpr char kSize[] = "cover, contain";
  CSSStringParser size_parser(kSize, sizeof(kSize) - 1, configs);
  ASSERT_TRUE(style->SetValue(CSSPropertyID::kPropertyIDBackgroundSize,
                              size_parser.ParseBackgroundSize()));
  auto& data = *style->background_data_->image_data;
  data.origin = {starlight::BackgroundOriginType::kContentBox};
  data.clip = {starlight::BackgroundClipType::kBorderBox};
  data.position = {starlight::NLength::MakePercentageNLength(50.f),
                   starlight::NLength::MakePercentageNLength(25.f),
                   starlight::NLength::MakeUnitNLength(10.f),
                   starlight::NLength::MakeUnitNLength(15.f)};

  DisplayListBuilder builder;
  fragment.DrawBackground(builder);
  auto list = builder.Build();
  std::vector<DisplayListItem> boxes;
  std::vector<DisplayListItem> images;
  for (const auto& item : CollectDisplayListItems(list)) {
    if (item.type == DisplayListOpType::kRecordBox) {
      boxes.push_back(item);
    } else if (item.type == DisplayListOpType::kBackgroundImage) {
      images.push_back(item);
    }
  }
  ASSERT_EQ(images.size(), 3u);
  // Paint back to front while cycling fit and position by the CSS layer index.
  const BackgroundSizeMode expected_modes[] = {BackgroundSizeMode::kCover,
                                               BackgroundSizeMode::kContain,
                                               BackgroundSizeMode::kCover};
  for (size_t i = 0; i < images.size(); ++i) {
    SCOPED_TRACE(i);
    const auto& image = images[i].payload.background_image;
    EXPECT_EQ(image.size_mode, expected_modes[i]);
    const auto& tile = boxes.at(image.tiling_index).payload.record_box;
    EXPECT_FLOAT_EQ(tile.w, 76.f);
    EXPECT_FLOAT_EQ(tile.h, 56.f);
    EXPECT_FLOAT_EQ(tile.x, i == 1 ? 22.f : 12.f);
    EXPECT_FLOAT_EQ(tile.y, i == 1 ? 27.f : 12.f);
    EXPECT_FLOAT_EQ(image.position_x, i == 1 ? 0.f : 0.5f);
    EXPECT_FLOAT_EQ(image.position_y, i == 1 ? 0.f : 0.25f);
    const auto& clip = boxes.at(image.clip_index).payload.record_box;
    EXPECT_FLOAT_EQ(clip.x, 0.f);
    EXPECT_FLOAT_EQ(clip.y, 0.f);
    EXPECT_FLOAT_EQ(clip.w, 100.f);
    EXPECT_FLOAT_EQ(clip.h, 80.f);
  }
}

TEST_F(FragmentDrawTest, NonePreservesBackgroundLayerIndices) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());
  starlight::LayoutResultForRendering layout;
  layout.size_ = FloatSize(100.f, 80.f);
  fragment.UpdateLayout(layout);

  constexpr char kImages[] =
      "none, url(https://example.com/image.png), none, "
      "linear-gradient(red, blue), none";
  CSSParserConfigs configs;
  CSSStringParser parser(kImages, sizeof(kImages) - 1, configs);
  auto* style = element->computed_css_style();
  ASSERT_TRUE(style->SetValue(kPropertyIDBackgroundImage,
                              parser.ParseBackgroundImage()));
  auto& data = *style->background_data_->image_data;
  data.repeat = {starlight::BackgroundRepeatType::kRepeat,
                 starlight::BackgroundRepeatType::kRepeat,
                 starlight::BackgroundRepeatType::kNoRepeat,
                 starlight::BackgroundRepeatType::kRepeat};

  DisplayListBuilder builder;
  fragment.DrawBackground(builder);
  auto list = builder.Build();
  auto items = CollectDisplayListItems(list);
  ASSERT_EQ(items.size(), 6u);
  EXPECT_EQ(items[3].type, DisplayListOpType::kLinearGradient);
  ASSERT_EQ(items[5].type, DisplayListOpType::kBackgroundImage);
  EXPECT_EQ(items[5].payload.background_image.repeat_x,
            static_cast<int32_t>(starlight::BackgroundRepeatType::kNoRepeat));
  ASSERT_EQ(fragment.background_image_resources_.size(), 5u);
  EXPECT_TRUE(fragment.background_image_resources_[1].image);
  EXPECT_EQ(list.Images().size(), 1u);
}

TEST_F(FragmentDrawTest, BackgroundLayersPaintBackToFrontWithOriginalIndices) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());
  starlight::LayoutResultForRendering layout;
  layout.border_ = starlight::DirectionValue<float>({5.f, 5.f, 5.f, 5.f});
  layout.padding_ = starlight::DirectionValue<float>({7.f, 7.f, 7.f, 7.f});
  layout.size_ = FloatSize(100.f, 80.f);
  fragment.UpdateLayout(layout);

  constexpr char kImages[] =
      "url(https://example.com/top.png), linear-gradient(#222, #222), "
      "radial-gradient(red, blue), url(https://example.com/bottom.png)";
  CSSParserConfigs configs;
  CSSStringParser parser(kImages, sizeof(kImages) - 1, configs);
  auto value = parser.ParseBackgroundImage();
  ASSERT_TRUE(value.IsArray());
  auto* style = element->computed_css_style();
  ASSERT_TRUE(
      style->SetValue(CSSPropertyID::kPropertyIDBackgroundImage, value));
  style->background_data_->color = 0xFF00FF00;
  auto& data = *style->background_data_->image_data;
  ASSERT_EQ(data.image_count, 4u);
  // Short property lists repeat using CSS layer indices, not painting order.
  data.origin = {starlight::BackgroundOriginType::kBorderBox,
                 starlight::BackgroundOriginType::kPaddingBox};
  data.clip = {starlight::BackgroundClipType::kBorderBox,
               starlight::BackgroundClipType::kContentBox};
  data.repeat = {starlight::BackgroundRepeatType::kRepeat,
                 starlight::BackgroundRepeatType::kNoRepeat,
                 starlight::BackgroundRepeatType::kNoRepeat,
                 starlight::BackgroundRepeatType::kRepeat};
  data.size = {starlight::NLength::MakeUnitNLength(40.f),
               starlight::NLength::MakeUnitNLength(20.f),
               starlight::NLength::MakeUnitNLength(60.f),
               starlight::NLength::MakeUnitNLength(30.f)};
  data.position = {starlight::NLength::MakeUnitNLength(10.f),
                   starlight::NLength::MakeUnitNLength(15.f),
                   starlight::NLength::MakePercentageNLength(25.f),
                   starlight::NLength::MakePercentageNLength(50.f)};

  DisplayListBuilder builder;
  fragment.DrawBackground(builder);
  auto list = builder.Build();
  std::vector<DisplayListItem> boxes;
  std::vector<DisplayListItem> draws;
  for (const auto& item : CollectDisplayListItems(list)) {
    (item.type == DisplayListOpType::kRecordBox ? boxes : draws)
        .push_back(item);
  }
  ASSERT_EQ(draws.size(), 5u);
  ASSERT_EQ(draws[0].type, DisplayListOpType::kFill);
  ASSERT_EQ(draws[1].type, DisplayListOpType::kBackgroundImage);
  ASSERT_EQ(draws[2].type, DisplayListOpType::kRadialGradient);
  ASSERT_EQ(draws[3].type, DisplayListOpType::kLinearGradient);
  ASSERT_EQ(draws[4].type, DisplayListOpType::kBackgroundImage);
  EXPECT_EQ(draws[0].payload.fill.color, 0xFF00FF00u);

  const auto& bottom = draws[1].payload.background_image;
  const auto& middle = draws[3].payload.linear_gradient;
  const auto& top = draws[4].payload.background_image;
  const auto& bottom_tile = boxes.at(bottom.tiling_index).payload.record_box;
  EXPECT_FLOAT_EQ(bottom_tile.x, 12.5f);
  EXPECT_FLOAT_EQ(bottom_tile.y, 25.f);
  EXPECT_FLOAT_EQ(bottom_tile.w, 60.f);
  EXPECT_FLOAT_EQ(bottom_tile.h, 30.f);
  const auto& middle_tile = boxes.at(middle.tiling_index).payload.record_box;
  EXPECT_FLOAT_EQ(middle_tile.x, bottom_tile.x);
  EXPECT_FLOAT_EQ(middle_tile.y, bottom_tile.y);
  EXPECT_FLOAT_EQ(middle_tile.w, bottom_tile.w);
  EXPECT_FLOAT_EQ(middle_tile.h, bottom_tile.h);
  const auto& top_tile = boxes.at(top.tiling_index).payload.record_box;
  EXPECT_FLOAT_EQ(top_tile.x, 10.f);
  EXPECT_FLOAT_EQ(top_tile.y, 15.f);
  EXPECT_FLOAT_EQ(top_tile.w, 40.f);
  EXPECT_FLOAT_EQ(top_tile.h, 20.f);
  EXPECT_EQ(bottom.repeat_x,
            static_cast<int32_t>(starlight::BackgroundRepeatType::kNoRepeat));
  EXPECT_EQ(bottom.repeat_y,
            static_cast<int32_t>(starlight::BackgroundRepeatType::kRepeat));
  EXPECT_EQ(middle.repeat_x, bottom.repeat_x);
  EXPECT_EQ(middle.repeat_y, bottom.repeat_y);
  EXPECT_EQ(top.repeat_x, bottom.repeat_y);
  EXPECT_EQ(top.repeat_y, bottom.repeat_x);
  EXPECT_EQ(draws[0].payload.fill.clip_index, bottom.clip_index);
  EXPECT_EQ(middle.clip_index, bottom.clip_index);
  const auto& bottom_clip = boxes.at(bottom.clip_index).payload.record_box;
  EXPECT_FLOAT_EQ(bottom_clip.x, 12.f);
  EXPECT_FLOAT_EQ(bottom_clip.y, 12.f);
  EXPECT_FLOAT_EQ(bottom_clip.w, 76.f);
  EXPECT_FLOAT_EQ(bottom_clip.h, 56.f);
  const auto& top_clip = boxes.at(top.clip_index).payload.record_box;
  EXPECT_FLOAT_EQ(top_clip.x, 0.f);
  EXPECT_FLOAT_EQ(top_clip.y, 0.f);
  EXPECT_FLOAT_EQ(top_clip.w, 100.f);
  EXPECT_FLOAT_EQ(top_clip.h, 80.f);
  DisplayListReader reader(list);
  ASSERT_NE(reader.Colors(draws[3]), nullptr);
  EXPECT_EQ(reader.Colors(draws[3])[0], 0xFF222222u);

  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  ASSERT_EQ(context->created_images_.size(), 2u);
  EXPECT_EQ(context->created_images_[0].src.str(),
            "https://example.com/bottom.png");
  EXPECT_EQ(context->created_images_[1].src.str(),
            "https://example.com/top.png");
  EXPECT_EQ(bottom.image_id, context->created_images_[0].image_key);
  EXPECT_EQ(top.image_id, context->created_images_[1].image_key);
  ASSERT_EQ(fragment.background_image_resources_.size(), 4u);
  EXPECT_EQ(fragment.background_image_resources_[0].image->image_key_,
            top.image_id);
  EXPECT_EQ(fragment.background_image_resources_[3].image->image_key_,
            bottom.image_id);
  EXPECT_EQ(fragment.background_image_resources_[2].image, nullptr);

  DisplayListBuilder repaint;
  fragment.DrawBackground(repaint);
  EXPECT_EQ(context->created_images_.size(), 2u);
  std::vector<int> repainted_images;
  for (const auto& item : CollectDisplayListItems(repaint.Build())) {
    if (item.type == DisplayListOpType::kBackgroundImage) {
      repainted_images.push_back(item.payload.background_image.image_id);
    }
  }
  EXPECT_EQ(repainted_images,
            (std::vector<int>{bottom.image_id, top.image_id}));
}

TEST_F(FragmentTest, EmptyBackgroundImageListPaintsOnlyColor) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());
  auto* style = element->computed_css_style();
  style->background_data_ = starlight::BackgroundData();
  style->background_data_->image_data =
      starlight::BackgroundData::BackgroundImageData();
  style->background_data_->image_data->image =
      lepus::Value(lepus::CArray::Create());

  DisplayListBuilder builder;
  fragment.DrawBackground(builder);
  auto items = CollectDisplayListItems(builder.Build());
  ASSERT_EQ(items.size(), 2u);
  EXPECT_EQ(items[0].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[1].type, DisplayListOpType::kFill);
  EXPECT_TRUE(fragment.background_image_resources_.empty());
}

TEST_F(FragmentTest, BackgroundColorUsesBottomImageLayerClip) {
  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());

  starlight::LayoutResultForRendering layout;
  layout.border_ = starlight::DirectionValue<float>({3.f, 5.f, 7.f, 11.f});
  layout.padding_ = starlight::DirectionValue<float>({13.f, 17.f, 19.f, 23.f});
  layout.size_ = FloatSize(100.f, 80.f);
  fragment.UpdateLayout(layout);

  auto* style = element->computed_css_style();
  style->background_data_ = starlight::BackgroundData();
  style->background_data_->color = 0xFF00FF00;
  style->background_data_->image_data =
      starlight::BackgroundData::BackgroundImageData();
  auto& image_data = *style->background_data_->image_data;
  image_data.image_count = 2;
  image_data.clip.push_back(starlight::BackgroundClipType::kBorderBox);
  image_data.clip.push_back(starlight::BackgroundClipType::kContentBox);
  image_data.clip.push_back(starlight::BackgroundClipType::kBorderBox);

  DisplayListBuilder builder;
  fragment.DrawBackground(builder);

  DisplayList list = builder.Build();
  auto items = CollectDisplayListItems(list);
  ASSERT_GE(items.size(), 2u);

  EXPECT_EQ(items[0].type, DisplayListOpType::kRecordBox);
  EXPECT_EQ(items[1].type, DisplayListOpType::kFill);

  const auto& box = items[0].payload.record_box;
  EXPECT_FLOAT_EQ(box.x, 16.f);
  EXPECT_FLOAT_EQ(box.y, 26.f);
  EXPECT_FLOAT_EQ(box.w, 62.f);
  EXPECT_FLOAT_EQ(box.h, 20.f);
  EXPECT_EQ(items[1].payload.fill.color, 0xFF00FF00u);
  EXPECT_EQ(items[1].payload.fill.clip_index, 0);
}

TEST_F(FragmentTest, OutsetShadowWithZeroSizeElement) {
  // Zero-sized element with border-radius and outset box-shadow.
  // Previously caused division-by-zero in apply_outset_radius.
  // Should produce valid ops without crash.

  auto element = manager->CreateFiberView();
  Fragment fragment(element.get());

  starlight::LayoutResultForRendering layout;
  layout.border_ = starlight::DirectionValue<float>({0.f, 0.f, 0.f, 0.f});
  layout.padding_ = starlight::DirectionValue<float>({0.f, 0.f, 0.f, 0.f});
  layout.size_ = FloatSize(0.f, 0.f);  // zero size
  fragment.UpdateLayout(layout);

  // Set border radius on the element
  auto* lcs = element->computed_css_style()->GetLayoutComputedStyle();
  lcs->surround_data_.border_data_ = starlight::BordersData();
  auto& bd = *lcs->surround_data_.border_data_;
  bd.radius_x_top_left = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_y_top_left = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_x_top_right = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_y_top_right = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_x_bottom_right = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_y_bottom_right = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_x_bottom_left = starlight::NLength::MakeUnitNLength(10.f);
  bd.radius_y_bottom_left = starlight::NLength::MakeUnitNLength(10.f);

  // Outset shadow with negative spread (triggers negative spread in
  // apply_outset_radius, and zero-size triggers division-by-zero guard)
  element->computed_css_style()->box_shadow_ =
      base::InlineVector<starlight::ShadowData, 1>();
  starlight::ShadowData shadow;
  shadow.h_offset = 0.0f;
  shadow.v_offset = 0.0f;
  shadow.blur = 0.0f;
  shadow.spread = -5.0f;
  shadow.color = 0xFF000000;
  shadow.option = starlight::ShadowOption::kNone;  // outset (default)
  element->computed_css_style()->box_shadow_->push_back(shadow);

  DisplayListBuilder builder;
  ASSERT_NO_FATAL_FAILURE(fragment.DrawBoxShadow(builder));

  DisplayList list = builder.Build();
  // Should produce at least one op without crash
  EXPECT_GE(list.GetContentItemsSize(), 1u);
}

TEST_F(FragmentDrawTest, NonVisibleFragmentsHideVisibleChildren) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto element = manager->CreateFiberView();
  auto child = manager->CreateFiberView();
  element->InsertNode(child);
  page->InsertNode(element);
  element->SetStyle(kPropertyIDBackgroundColor, lepus::Value("red"));
  element->SetStyle(kPropertyIDOverflow, lepus::Value("hidden"));
  element->SetStyle(kPropertyIDWidth, lepus::Value("100px"));
  element->SetStyle(kPropertyIDHeight, lepus::Value("60px"));
  element->SetStyle(kPropertyIDTransform, lepus::Value("translateX(12px)"));
  child->SetStyle(kPropertyIDBackgroundColor, lepus::Value("blue"));
  child->SetStyle(kPropertyIDVisibility, lepus::Value("visible"));
  int parent_draws = 0;
  int child_draws = 0;
  TestCustomDrawCallbacks functions;
  functions.draw_behind = [&parent_draws](Fragment&, DisplayListBuilder&) {
    ++parent_draws;
  };
  functions.draw_foreground = functions.draw_behind;
  element->SetCustomDrawHandler(MakeCustomDrawHandler(functions));
  functions.draw_behind = [&child_draws](Fragment&, DisplayListBuilder&) {
    ++child_draws;
  };
  functions.draw_foreground = functions.draw_behind;
  child->SetCustomDrawHandler(MakeCustomDrawHandler(functions));
  page->FlushActionsAsRoot();
  page->Layout(std::make_shared<PipelineOptions>());

  auto* fragment = element->fragment_impl();
  for (bool has_platform_renderer : {false, true}) {
    SCOPED_TRACE(has_platform_renderer);
    fragment->has_platform_renderer_ = has_platform_renderer;
    for (bool child_has_platform_renderer : {false, true}) {
      SCOPED_TRACE(child_has_platform_renderer);
      child->fragment_impl()->has_platform_renderer_ =
          child_has_platform_renderer;
      for (auto visibility : {starlight::VisibilityType::kHidden,
                              starlight::VisibilityType::kNone,
                              starlight::VisibilityType::kCollapse}) {
        SCOPED_TRACE(static_cast<int>(visibility));
        element->SetStyleInternal(kPropertyIDVisibility, CSSValue(visibility));
        fragment->InvalidateForSubtreeProperty();
        parent_draws = child_draws = 0;
        DisplayListBuilder builder;
        fragment->OnDraw(builder);
        auto list = builder.Build();
        EXPECT_EQ(list.GetContentItemsSize(), 0u);
        EXPECT_EQ(list.GetSubtreePropertiesSize(), 0u);
        EXPECT_EQ(parent_draws, 0);
        EXPECT_EQ(child_draws, 0);
        EXPECT_FALSE(fragment->NeedRedraw());
        // Cached ancestors must also stop before entering the hidden subtree.
        page->fragment_impl()->DispatchUpdateDisplayList();
        EXPECT_EQ(child_draws, 0);
      }
    }
  }
}

TEST_F(FragmentDrawTest,
       HiddenPaintSubtreesSuppressAndRestoreCachedDescendants) {
  // Cover hidden flattened and platform fragments without reparenting.
  for (int mode : {0, 1}) {
    SCOPED_TRACE(mode);
    auto page = manager->CreateFiberPage("0", 0);
    manager->SetFiberPageElement(page);
    auto element = manager->CreateFiberView();
    auto child = manager->CreateFiberView();
    if (mode == 1) {
      element->SetStyle(kPropertyIDOpacity, lepus::Value(0.5));
    }
    child->SetStyle(kPropertyIDVisibility, lepus::Value("visible"));
    child->SetStyle(kPropertyIDBackgroundColor, lepus::Value("blue"));
    int draws = 0;
    TestCustomDrawCallbacks functions;
    functions.draw_foreground = [&draws](Fragment&, DisplayListBuilder&) {
      ++draws;
    };
    child->SetCustomDrawHandler(MakeCustomDrawHandler(std::move(functions)));
    element->InsertNode(child);
    page->InsertNode(element);
    page->FlushActionsAsRoot();
    page->Layout(std::make_shared<PipelineOptions>());
    ASSERT_EQ(element->fragment_impl()->has_platform_renderer_, mode == 1);
    ASSERT_TRUE(child->fragment_impl()->has_platform_renderer_);
    ASSERT_EQ(child->fragment_impl()->fragment_parent(),
              element->fragment_impl());
    auto* native_ref = static_cast<NativeMockPaintingContext*>(
                           manager->painting_context()->impl())
                           ->GetNativePlatformRef();
    auto* owner = mode == 1 ? element->fragment_impl() : page->fragment_impl();
    auto has_child_view = [&]() {
      const auto* list = native_ref->GetDisplayListForRenderer(owner->id());
      if (list == nullptr) return false;
      const auto items = CollectDisplayListItems(*list);
      return std::any_of(items.begin(), items.end(), [&](const auto& item) {
        return item.type == DisplayListOpType::kDrawView &&
               item.payload.draw_view.view_id == child->fragment_impl()->id();
      });
    };

    page->fragment_impl()->Draw();
    ASSERT_GT(draws, 0);
    ASSERT_TRUE(has_child_view());
    const int initial_draws = draws;
    element->SetStyleInternal(kPropertyIDVisibility,
                              CSSValue(starlight::VisibilityType::kHidden));
    page->fragment_impl()->Draw();
    page->fragment_impl()->Draw();
    EXPECT_EQ(draws, initial_draws);
    EXPECT_FALSE(has_child_view());

    element->ResetStyleInternal(kPropertyIDVisibility);
    page->fragment_impl()->Draw();
    EXPECT_TRUE(has_child_view());
    const auto* list =
        native_ref->GetDisplayListForRenderer(child->fragment_impl()->id());
    ASSERT_NE(list, nullptr);
    const auto items = CollectDisplayListItems(*list);
    EXPECT_TRUE(std::any_of(items.begin(), items.end(), [](const auto& item) {
      return item.type == DisplayListOpType::kFill &&
             item.payload.fill.color == 0xff0000ff;
    }));
  }
}

TEST_F(FragmentDrawTest, HiddenFlattenedDescendantsCanInvalidateAgain) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto parent = manager->CreateFiberView();
  auto middle = manager->CreateFiberView();
  auto child = manager->CreateFiberView();
  auto platform_child = manager->CreateFiberView();
  child->SetStyle(kPropertyIDBackgroundColor, lepus::Value("red"));
  platform_child->SetStyle(kPropertyIDBackgroundColor, lepus::Value("blue"));
  platform_child->SetStyle(kPropertyIDOpacity, lepus::Value(0.5));
  page->InsertNode(parent);
  parent->InsertNode(middle);
  middle->InsertNode(child);
  parent->InsertNode(platform_child);
  page->FlushActionsAsRoot();
  page->Layout(std::make_shared<PipelineOptions>());
  auto* root = page->fragment_impl();
  auto* parent_fragment = parent->fragment_impl();
  auto* middle_fragment = middle->fragment_impl();
  auto* child_fragment = child->fragment_impl();
  auto* platform_fragment = platform_child->fragment_impl();
  ASSERT_FALSE(parent_fragment->has_platform_renderer_);
  ASSERT_FALSE(middle_fragment->has_platform_renderer_);
  ASSERT_FALSE(child_fragment->has_platform_renderer_);
  ASSERT_TRUE(root->has_platform_renderer_);
  ASSERT_TRUE(platform_fragment->has_platform_renderer_);
  root->Draw();
  ASSERT_FALSE(root->NeedRedraw());
  ASSERT_FALSE(child_fragment->NeedRedraw());

  parent->SetStyleInternal(kPropertyIDVisibility,
                           CSSValue(starlight::VisibilityType::kHidden));
  child->SetStyleInternal(kPropertyIDBackgroundColor,
                          CSSValue(0xff0000ff, CSSValuePattern::NUMBER));
  platform_child->SetStyleInternal(
      kPropertyIDBackgroundColor,
      CSSValue(0xffffff00, CSSValuePattern::NUMBER));
  middle->SetStyleInternal(kPropertyIDOpacity,
                           CSSValue(0.5, CSSValuePattern::NUMBER));
  root->Draw();
  EXPECT_FALSE(root->NeedRedraw());
  EXPECT_FALSE(parent_fragment->NeedRedraw());
  EXPECT_FALSE(middle_fragment->NeedRedraw());
  EXPECT_FALSE(child_fragment->NeedRedraw());
  EXPECT_TRUE(middle_fragment->NeedUpdateSubtreeProperty());
  EXPECT_TRUE(platform_fragment->NeedRedraw());

  // A property update uses the cached dispatch path while the ancestor stays
  // hidden. It must remain pending until the subtree is drawn again.
  middle->SetStyleInternal(kPropertyIDOpacity,
                           CSSValue(0.25, CSSValuePattern::NUMBER));
  ASSERT_FALSE(root->NeedRedraw());
  root->Draw();
  EXPECT_TRUE(middle_fragment->NeedUpdateSubtreeProperty());
  EXPECT_TRUE(platform_fragment->NeedRedraw());

  // A second update must reach the owning display list through clean flattened
  // ancestors, even though they were skipped by the hidden-parent draw.
  child->SetStyleInternal(kPropertyIDBackgroundColor,
                          CSSValue(0xff00ff00, CSSValuePattern::NUMBER));
  EXPECT_TRUE(child_fragment->NeedRedraw());
  EXPECT_TRUE(middle_fragment->NeedRedraw());
  EXPECT_TRUE(parent_fragment->NeedRedraw());
  EXPECT_TRUE(root->NeedRedraw());
  root->Draw();
  EXPECT_FALSE(root->NeedRedraw());
  EXPECT_FALSE(child_fragment->NeedRedraw());
  EXPECT_TRUE(platform_fragment->NeedRedraw());

  parent->SetStyleInternal(kPropertyIDVisibility,
                           CSSValue(starlight::VisibilityType::kVisible));
  root->Draw();
  auto* native_ref = static_cast<NativeMockPaintingContext*>(
                         manager->painting_context()->impl())
                         ->GetNativePlatformRef();
  auto has_fill = [&](int id, uint32_t color) {
    const auto* list = native_ref->GetDisplayListForRenderer(id);
    if (list == nullptr) return false;
    const auto items = CollectDisplayListItems(*list);
    return std::any_of(items.begin(), items.end(), [&](const auto& item) {
      return item.type == DisplayListOpType::kFill &&
             item.payload.fill.color == color;
    });
  };
  EXPECT_TRUE(has_fill(root->id(), 0xff00ff00));
  EXPECT_TRUE(has_fill(platform_fragment->id(), 0xffffff00));
  const auto* root_list = native_ref->GetDisplayListForRenderer(root->id());
  ASSERT_NE(root_list, nullptr);
  const auto* opacity = LastSubtreeProperty(
      *root_list, DisplayListSubtreePropertyOpType::kOpacity);
  ASSERT_NE(opacity, nullptr);
  EXPECT_FLOAT_EQ(opacity->data.opacity, 0.25f);
  EXPECT_FALSE(root->NeedRedraw());
  EXPECT_FALSE(platform_fragment->NeedRedraw());
  EXPECT_FALSE(middle_fragment->NeedUpdateSubtreeProperty());
}

TEST_F(FragmentDrawTest, ReparentedFragmentsFollowOwnVisibility) {
  // Legacy native visibility follows the mounted paint tree. A child moved
  // outside a hidden logical parent remains visible when its own style is.
  for (int mode : {0, 1, 2}) {
    SCOPED_TRACE(mode);
    auto page = manager->CreateFiberPage("0", 0);
    manager->SetFiberPageElement(page);
    auto parent = manager->CreateFiberView();
    auto child = manager->CreateFiberView();
    parent->SetStyle(kPropertyIDVisibility, lepus::Value("hidden"));
    child->SetStyle(kPropertyIDVisibility, lepus::Value("visible"));
    child->SetStyle(kPropertyIDBackgroundColor, lepus::Value("blue"));
    if (mode == 0) {
      child->SetStyle(kPropertyIDPosition, lepus::Value("fixed"));
    } else {
      child->SetStyle(kPropertyIDZIndex, lepus::Value(mode == 1 ? 1 : -1));
    }
    int draws = 0;
    TestCustomDrawCallbacks functions;
    functions.draw_foreground = [&draws](Fragment&, DisplayListBuilder&) {
      ++draws;
    };
    child->SetCustomDrawHandler(MakeCustomDrawHandler(std::move(functions)));
    parent->InsertNode(child);
    page->InsertNode(parent);
    page->FlushActionsAsRoot();
    page->Layout(std::make_shared<PipelineOptions>());
    ASSERT_EQ(child->fragment_impl()->fragment_parent(), page->fragment_impl());
    auto* native_ref = static_cast<NativeMockPaintingContext*>(
                           manager->painting_context()->impl())
                           ->GetNativePlatformRef();
    auto has_blue_content = [&]() {
      const auto* list =
          native_ref->GetDisplayListForRenderer(child->fragment_impl()->id());
      if (list == nullptr) return false;
      const auto items = CollectDisplayListItems(*list);
      return std::any_of(items.begin(), items.end(), [](const auto& item) {
        return item.type == DisplayListOpType::kFill &&
               item.payload.fill.color == 0xff0000ff;
      });
    };

    page->fragment_impl()->Draw();
    EXPECT_GT(draws, 0);
    EXPECT_TRUE(has_blue_content());
    for (auto visibility : {starlight::VisibilityType::kVisible,
                            starlight::VisibilityType::kHidden}) {
      parent->SetStyleInternal(kPropertyIDVisibility, CSSValue(visibility));
      child->fragment_impl()->InvalidateForRedraw();
      const int previous_draws = draws;
      page->fragment_impl()->Draw();
      EXPECT_GT(draws, previous_draws);
      EXPECT_TRUE(has_blue_content());
      const int full_draws = draws;
      page->fragment_impl()->Draw();
      EXPECT_EQ(draws, full_draws);
      EXPECT_TRUE(has_blue_content());
    }

    child->SetStyleInternal(kPropertyIDVisibility,
                            CSSValue(starlight::VisibilityType::kHidden));
    const int visible_draws = draws;
    page->fragment_impl()->Draw();
    EXPECT_EQ(draws, visible_draws);
    EXPECT_FALSE(has_blue_content());
    const auto* hidden_list =
        native_ref->GetDisplayListForRenderer(child->fragment_impl()->id());
    ASSERT_NE(hidden_list, nullptr);
    EXPECT_EQ(hidden_list->GetContentItemsSize(), 2u);

    child->SetStyleInternal(kPropertyIDVisibility,
                            CSSValue(starlight::VisibilityType::kVisible));
    page->fragment_impl()->Draw();
    EXPECT_GT(draws, visible_draws);
    EXPECT_TRUE(has_blue_content());
  }
}

TEST_F(FragmentDrawTest, VisibilityChangesClearAndRestoreRetainedContent) {
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto element = manager->CreateFiberView();
  element->SetStyle(kPropertyIDVisibility, lepus::Value("visible"));
  element->SetStyle(kPropertyIDBackgroundColor, lepus::Value("red"));
  page->InsertNode(element);
  page->FlushActionsAsRoot();
  auto* fragment = element->fragment_impl();
  ASSERT_TRUE(fragment->has_platform_renderer_);
  auto* native_ref = static_cast<NativeMockPaintingContext*>(
                         manager->painting_context()->impl())
                         ->GetNativePlatformRef();
  auto draw = [&]() {
    fragment->Draw();
    return native_ref->GetDisplayListForRenderer(fragment->id());
  };

  const auto* initial_list = draw();
  ASSERT_NE(initial_list, nullptr);
  EXPECT_GT(initial_list->GetContentItemsSize(), 2u);
  EXPECT_FALSE(fragment->NeedRedraw());
  for (auto visibility :
       {starlight::VisibilityType::kHidden, starlight::VisibilityType::kNone,
        starlight::VisibilityType::kCollapse}) {
    SCOPED_TRACE(static_cast<int>(visibility));
    for (bool reset : {false, true}) {
      SCOPED_TRACE(reset);
      element->SetStyleInternal(kPropertyIDVisibility, CSSValue(visibility));
      EXPECT_TRUE(fragment->NeedRedraw());
      const auto items = CollectDisplayListItems(*draw());
      ASSERT_EQ(items.size(), 2u);
      EXPECT_EQ(items[0].type, DisplayListOpType::kBegin);
      EXPECT_EQ(items[1].type, DisplayListOpType::kEnd);
      EXPECT_TRUE(fragment->NeedRedraw());
      // Verify style updates request a redraw independently of retained state.
      fragment->ClearPaintDirtyState();
      if (reset) {
        element->ResetStyleInternal(kPropertyIDVisibility);
      } else {
        element->SetStyleInternal(
            kPropertyIDVisibility,
            CSSValue(starlight::VisibilityType::kVisible));
      }
      EXPECT_TRUE(fragment->NeedRedraw());
      EXPECT_GT(draw()->GetContentItemsSize(), 2u);
      EXPECT_FALSE(fragment->NeedRedraw());
    }
  }
}

TEST_F(FragmentDrawTest,
       DisplayNoneEmitsEmptyDisplayListAndReconstructsExposure) {
  auto page = manager->CreateFiberPage("0", 0);
  ASSERT_NE(page, nullptr);
  page->FlushActionsAsRoot();
  ASSERT_TRUE(page->HasElementContainer());

  auto* fragment = static_cast<Fragment*>(page->element_container());
  ASSERT_NE(fragment, nullptr);

  // Ensure the page fragment has a behavior and a backing platform renderer.
  page->SetupFragmentBehavior(fragment);
  auto* native_ctx = static_cast<NativeMockPaintingContext*>(
                         fragment->painting_context()->impl())
                         ->GetNativePlatformRef();
  ASSERT_NE(native_ctx, nullptr);
  native_ctx->CreatePlatformRenderer(fragment->id(),
                                     PlatformRendererType::kPage, nullptr);
  fragment->has_platform_renderer_ = true;

  starlight::LayoutResultForRendering layout;
  layout.border_ = starlight::DirectionValue<float>({0.f, 0.f, 0.f, 0.f});
  layout.padding_ = starlight::DirectionValue<float>({0.f, 0.f, 0.f, 0.f});
  layout.size_ = FloatSize(100.f, 60.f);
  fragment->UpdateLayout(layout);

  // Give the page a background so the visible draw produces more than
  // Begin/End.
  page->computed_css_style()->background_data_ = starlight::BackgroundData();
  page->computed_css_style()->background_data_->color = 0xFF00FF00;

  auto renderer_it = native_ctx->renderers_.find(fragment->id());
  ASSERT_NE(renderer_it, native_ctx->renderers_.end());
  auto* renderer =
      static_cast<TestPlatformRenderer*>(renderer_it->second.get());

  // When visible, Draw() produces a display list with background content.
  page->display_none_ = false;
  fragment->Draw();
  const size_t visible_op_count = renderer->display_list_.GetContentItemsSize();
  EXPECT_GT(visible_op_count, 2u);

  // When display_none becomes true, Draw() must still send a display list that
  // contains only this node's Begin/End so the platform layer clears stale
  // content / sublayers / event-target state instead of keeping the previous
  // frame. It must also still run ReconstructEventTargetTreeForExposure for the
  // root.
  page->display_none_ = true;
  manager->MarkNeedReconstructEventTargetTreeForExposure();
  fragment->Draw();
  EXPECT_FALSE(manager->NeedReconstructEventTargetTreeForExposure());
  auto display_none_items = CollectDisplayListItems(renderer->display_list_);
  ASSERT_EQ(display_none_items.size(), 2u);
  EXPECT_EQ(display_none_items[0].type, DisplayListOpType::kBegin);
  EXPECT_EQ(display_none_items[1].type, DisplayListOpType::kEnd);
}

TEST_F(FragmentDrawTest, FragmentLayerRenderFinishesLayoutAfterDisplayList) {
  auto page = manager->CreateFiberPage("0", 0);
  ASSERT_NE(page, nullptr);
  page->FlushActionsAsRoot();
  ASSERT_TRUE(page->HasElementContainer());

  auto* fragment = static_cast<Fragment*>(page->element_container());
  ASSERT_NE(fragment, nullptr);
  page->SetupFragmentBehavior(fragment);

  auto* native_context = static_cast<NativeMockPaintingContext*>(
      fragment->painting_context()->impl());
  auto* native_ref = native_context->GetNativePlatformRef();
  ASSERT_NE(native_ref, nullptr);
  native_ref->CreatePlatformRenderer(fragment->id(),
                                     PlatformRendererType::kPage, nullptr);
  fragment->has_platform_renderer_ = true;

  auto options = std::make_shared<PipelineOptions>();
  options->need_timestamps = true;
  native_context->operations.clear();
  page->Layout(options);

  EXPECT_TRUE(options->has_layout);
  EXPECT_TRUE(native_context->operations.empty());
  ASSERT_EQ(manager->painting_context()->options_for_timing_.size(), 1u);
  auto additional_options = std::make_shared<PipelineOptions>();
  additional_options->need_timestamps = true;
  manager->painting_context()->AppendOptionsForTiming(additional_options);

  fragment->Draw();
  fragment->FinishLayoutOperation(options);

  ASSERT_EQ(native_context->operations.size(), 2u);
  EXPECT_EQ(native_context->operations[0], "update_display_list");
  EXPECT_EQ(native_context->operations[1], "finish_layout");
  EXPECT_TRUE(manager->painting_context()->options_for_timing_.empty());
  EXPECT_THAT(native_ref->paint_end_pipeline_ids,
              ::testing::ElementsAre(options->pipeline_id,
                                     additional_options->pipeline_id));
}

TEST_F(FragmentDrawTest, StylingPipelineInvalidatesChangedAndResetBackground) {
  for (bool new_styling : {false, true}) {
    SCOPED_TRACE(new_styling);
    manager->enable_new_styling_pipeline_ = new_styling;
    auto page = manager->CreateFiberPage("0", 0);
    manager->SetFiberPageElement(page);
    auto view = manager->CreateFiberView();
    view->config_flatten_ = true;
    view->SetStyle(kPropertyIDWidth, lepus::Value("100px"));
    view->SetStyle(kPropertyIDHeight, lepus::Value("100px"));
    view->SetStyle(kPropertyIDBackgroundColor, lepus::Value("red"));
    page->InsertNode(view);
    page->FlushActionsAsRoot();
    page->Layout(std::make_shared<PipelineOptions>());
    manager->Repaint();

    auto* fragment = view->fragment_impl();
    auto* context = static_cast<NativeMockPaintingContext*>(
        manager->painting_context()->impl());
    auto has_blue_fill = [&]() {
      const auto* list =
          context->GetNativePlatformRef()->GetDisplayListForRenderer(
              page->fragment_impl()->id());
      if (list == nullptr) return false;
      for (const auto& item : CollectDisplayListItems(*list)) {
        if (item.type == DisplayListOpType::kFill &&
            item.payload.fill.color == 0xFF0000FF) {
          return true;
        }
      }
      return false;
    };
    EXPECT_FALSE(has_blue_fill());

    view->SetStyle(kPropertyIDBackgroundColor, lepus::Value("blue"));
    page->FlushActionsAsRoot();
    EXPECT_TRUE(fragment->NeedRedraw());
    EXPECT_TRUE(manager->need_repaint_.load());
    manager->Repaint();
    EXPECT_TRUE(has_blue_fill());

    view->SetStyle(kPropertyIDBackgroundColor, lepus::Value("blue"));
    page->FlushActionsAsRoot();
    EXPECT_FALSE(fragment->NeedRedraw());
    EXPECT_FALSE(manager->need_repaint_.load());

    view->SetStyle(kPropertyIDBackgroundColor, lepus::Value());
    page->FlushActionsAsRoot();
    EXPECT_TRUE(fragment->NeedRedraw());
    EXPECT_TRUE(manager->need_repaint_.load());
    manager->Repaint();
    EXPECT_FALSE(has_blue_fill());
  }
}

TEST_F(FragmentDrawTest, NewStylingOpacityUpdatesRetainPaintedContent) {
  manager->enable_new_styling_pipeline_ = true;
  auto page = manager->CreateFiberPage("0", 0);
  manager->SetFiberPageElement(page);
  auto view = manager->CreateFiberView();
  view->SetStyle(kPropertyIDWidth, lepus::Value("100px"));
  view->SetStyle(kPropertyIDHeight, lepus::Value("100px"));
  view->SetStyle(kPropertyIDBackgroundColor, lepus::Value("red"));
  view->SetStyle(kPropertyIDOpacity, lepus::Value(0.8));
  page->InsertNode(view);
  page->FlushActionsAsRoot();
  page->Layout(std::make_shared<PipelineOptions>());
  manager->Repaint();

  auto* fragment = view->fragment_impl();
  ASSERT_TRUE(fragment->has_platform_renderer_);
  for (const auto& opacity : {lepus::Value(0.3), lepus::Value()}) {
    view->SetStyle(kPropertyIDOpacity, opacity);
    page->FlushActionsAsRoot();
    EXPECT_TRUE(fragment->NeedUpdateSubtreeProperty());
    EXPECT_FALSE(fragment->NeedRedraw());
    EXPECT_TRUE(manager->need_repaint_.load());
    manager->Repaint();
  }
}

TEST_F(FragmentDrawTest, NativeReadyObservesChildrenAfterDisplayListBatch) {
  auto page = manager->CreateFiberPage("0", 0);
  auto parent = manager->CreateFiberNode("native-parent");
  auto child = manager->CreateFiberNode("native-child");
  page->InsertNode(parent);
  parent->InsertNode(child);
  page->FlushActionsAsRoot();
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  auto* platform_ref = context->GetNativePlatformRef();
  platform_ref->ready_child_counts.clear();
  page->Layout(std::make_shared<PipelineOptions>());
  EXPECT_TRUE(platform_ref->ready_child_counts.empty());

  manager->Repaint();
  EXPECT_THAT(
      platform_ref->ready_child_counts,
      ::testing::Contains(std::make_pair(parent->impl_id(), size_t{1})));
  EXPECT_THAT(platform_ref->ready_child_counts,
              ::testing::Contains(std::make_pair(child->impl_id(), size_t{0})));

  // A property update without layout still needs a ready callback after draw.
  platform_ref->ready_child_counts.clear();
  parent->fragment_impl()->MarkNodeReadyIfNeeded();
  page->fragment_impl()->UpdateLayoutWithoutChange();
  EXPECT_TRUE(platform_ref->ready_child_counts.empty());
  manager->need_layout_ = false;
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options);
  EXPECT_THAT(
      platform_ref->ready_child_counts,
      ::testing::ElementsAre(std::make_pair(parent->impl_id(), size_t{1})));
}

TEST_F(FragmentDrawTest,
       NoPatchSkipsEmptySubmissionButPreservesCompletionAndDirtyChildren) {
  auto page = manager->CreateFiberPage("0", 0);
  auto child = manager->CreateFiberNode("native-child");
  page->InsertNode(child);
  page->FlushActionsAsRoot();
  page->Layout(std::make_shared<PipelineOptions>());
  manager->Repaint();
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  context->operations.clear();
  context->display_list_batch_sizes.clear();
  context->display_list_batch_ids.clear();
  context->ResetFlushFlag();

  manager->MarkNeedReconstructEventTargetTreeForExposure();
  manager->need_layout_ = false;
  bool completed = false;
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinishForFiber(
      options,
      [&completed](bool has_patch) {
        completed = true;
        EXPECT_FALSE(has_patch);
      },
      page.get());
  EXPECT_TRUE(completed);
  EXPECT_TRUE(context->HasFlushed());
  EXPECT_NE(std::find(context->operations.begin(), context->operations.end(),
                      "finish_layout"),
            context->operations.end());
  EXPECT_TRUE(context->display_list_batch_sizes.empty());
  EXPECT_EQ(std::count(context->operations.begin(), context->operations.end(),
                       "update_display_list"),
            0);
  EXPECT_FALSE(manager->NeedReconstructEventTargetTreeForExposure());

  EXPECT_THAT(context->operations,
              ::testing::Contains("reconstruct_event_target_tree"));

  child->fragment_impl()->InvalidateForRedraw();
  completed = false;
  manager->OnPatchFinishForFiber(
      options,
      [&completed](bool has_patch) {
        completed = true;
        EXPECT_FALSE(has_patch);
      },
      page.get());
  EXPECT_TRUE(completed);
  ASSERT_FALSE(context->display_list_batch_ids.empty());
  ASSERT_EQ(context->display_list_batch_ids.back().size(), 1u);
  EXPECT_EQ(context->display_list_batch_ids.back()[0], child->impl_id());
}

TEST_F(FragmentDrawTest, UnchangedNativeChildrenDoNotRebuildHierarchy) {
  auto page = manager->CreateFiberPage("0", 0);
  auto first = manager->CreateFiberNode("native-first");
  auto second = manager->CreateFiberNode("native-second");
  page->InsertNode(first);
  page->InsertNode(second);
  page->FlushActionsAsRoot();
  page->Layout(std::make_shared<PipelineOptions>());
  manager->Repaint();
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  auto* ref = context->GetNativePlatformRef();
  auto renderer = fml::static_ref_ptr_cast<TestPlatformRenderer>(
      ref->renderers_.at(page->impl_id()));
  int rebuild_count = renderer->rebuild_count;

  page->fragment_impl()->InvalidateForRedraw();
  manager->Repaint();
  EXPECT_EQ(renderer->rebuild_count, rebuild_count);

  DisplayListBuilder builder;
  builder.Begin(page->impl_id(), PlatformRendererType::kPage, 0, 0, 100, 100);
  builder.DrawView(second->impl_id(), 0, 0)
      .DrawView(first->impl_id(), 0, 0)
      .End();
  ref->UpdateDisplayList(page->impl_id(), builder.Build());
  EXPECT_EQ(renderer->rebuild_count, rebuild_count + 1);
  ASSERT_EQ(renderer->Children().size(), 2u);
  EXPECT_EQ(renderer->Children()[0]->GetId(), second->impl_id());
  EXPECT_EQ(renderer->Children()[1]->GetId(), first->impl_id());
}

TEST_F(FragmentDrawTest, RedrawInvalidationStopsAtNearestPaintRoot) {
  auto page = manager->CreateFiberPage("0", 0);
  auto platform_parent = manager->CreateFiberView();
  auto flattened_child = manager->CreateFiberView();

  page->InsertNode(platform_parent);
  platform_parent->InsertNode(flattened_child);
  page->FlushActionsAsRoot();

  auto* page_fragment = page->fragment_impl();
  auto* parent_fragment = platform_parent->fragment_impl();
  auto* child_fragment = flattened_child->fragment_impl();
  ASSERT_NE(page_fragment, nullptr);
  ASSERT_NE(parent_fragment, nullptr);
  ASSERT_NE(child_fragment, nullptr);

  page_fragment->has_platform_renderer_ = true;
  parent_fragment->has_platform_renderer_ = true;
  child_fragment->has_platform_renderer_ = false;
  page_fragment->ResetDirtyState(BaseElementContainer::kNeedRedraw);
  parent_fragment->ResetDirtyState(BaseElementContainer::kNeedRedraw);
  child_fragment->ResetDirtyState(BaseElementContainer::kNeedRedraw);

  child_fragment->InvalidateForRedraw();

  EXPECT_TRUE(child_fragment->NeedRedraw());
  EXPECT_TRUE(parent_fragment->NeedRedraw());
  EXPECT_FALSE(page_fragment->NeedRedraw());
}

TEST_F(FragmentDrawTest, ReparentToCurrentParentPreservesOrderAndCleanState) {
  auto page = manager->CreateFiberPage("0", 0);
  auto first = manager->CreateFiberView();
  auto second = manager->CreateFiberView();
  first->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(1));
  second->SetStyle(CSSPropertyID::kPropertyIDZIndex, lepus::Value(2));
  page->InsertNode(first);
  page->InsertNode(second);
  page->FlushActionsAsRoot();
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options);

  auto* page_fragment = page->fragment_impl();
  auto* first_fragment = first->fragment_impl();
  auto* second_fragment = second->fragment_impl();
  ASSERT_NE(page_fragment, nullptr);
  ASSERT_NE(first_fragment, nullptr);
  ASSERT_NE(second_fragment, nullptr);
  ASSERT_EQ(first_fragment->fragment_parent(), page_fragment);
  ASSERT_THAT(page_fragment->children_,
              ::testing::ElementsAre(first_fragment, second_fragment));
  page_fragment->ResetDirtyState(BaseElementContainer::kNeedRedraw);
  page_fragment->ResetDirtyState(BaseElementContainer::kNeedSortZChild);
  page_fragment->ResetDirtyState(BaseElementContainer::kNeedSortFixedChild);

  // A same-parent request must not detach and append the first child. That
  // would reorder equal-parent siblings and unnecessarily dirty the parent.
  first_fragment->ReparentStackingNode(page_fragment);

  EXPECT_EQ(first_fragment->fragment_parent(), page_fragment);
  EXPECT_THAT(page_fragment->children_,
              ::testing::ElementsAre(first_fragment, second_fragment));
  EXPECT_FALSE(page_fragment->NeedRedraw());
  EXPECT_FALSE(page_fragment->NeedSortZChild());
  EXPECT_FALSE(page_fragment->NeedSortFixedChild());
}

TEST_F(FragmentDrawTest, ListAnimationFramesSubmitPaintedPositions) {
  auto page = manager->CreateFiberPage("page", 0);
  manager->SetFiberPageElement(page);
  auto item = manager->CreateFiberElement("list-item");
  item->MarkAsListItem();
  item->SetRawInlineStyles("width:80px;height:40px;background-color:red;");
  page->InsertNode(item);
  page->FlushActionsAsRoot();
  page->Layout(std::make_shared<PipelineOptions>());
  page->fragment_impl()->UpdateLayout(0, 0);
  page->fragment_impl()->Draw();
  ASSERT_TRUE(item->fragment_impl()->HasUIPrimitive());
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  auto* ref = context->GetNativePlatformRef();
  ListItemMediator mediator(item.get());
  auto painted_top = [&]() {
    const auto* list = ref->GetDisplayListForRenderer(item->impl_id());
    EXPECT_NE(list, nullptr);
    if (!list) return -1.f;
    for (const auto& op : CollectDisplayListItems(*list)) {
      if (op.type == DisplayListOpType::kBegin &&
          op.payload.begin.id == item->impl_id()) {
        return op.payload.begin.y;
      }
    }
    ADD_FAILURE() << "Missing painted list item";
    return -1.f;
  };
  context->operations.clear();
  mediator.UpdateAnimatedLayout(12, 34, true);
  EXPECT_FLOAT_EQ(painted_top(), 34);
  EXPECT_THAT(context->operations,
              ::testing::ElementsAre("update_display_list"));
  ASSERT_FALSE(context->display_list_batch_ids.empty());
  EXPECT_THAT(context->display_list_batch_ids.back(),
              ::testing::ElementsAre(item->impl_id()));

  context->operations.clear();
  mediator.UpdateAnimatedLayout(21, 55, false);
  EXPECT_TRUE(context->operations.empty());
  EXPECT_FLOAT_EQ(painted_top(), 34);
  mediator.FlushPatching();
  EXPECT_FLOAT_EQ(painted_top(), 55);
}

TEST_F(FragmentDrawTest, ListAnimationFramesSubmitPaintedOpacity) {
  auto page = manager->CreateFiberPage("page", 0);
  manager->SetFiberPageElement(page);
  auto item = manager->CreateFiberElement("list-item");
  item->MarkAsListItem();
  item->SetRawInlineStyles(
      "width:80px;height:40px;background-color:red;opacity:0.4;");
  page->InsertNode(item);
  page->FlushActionsAsRoot();
  page->Layout(std::make_shared<PipelineOptions>());
  page->fragment_impl()->UpdateLayout(0, 0);
  page->fragment_impl()->Draw();
  ASSERT_TRUE(item->fragment_impl()->HasUIPrimitive());
  auto* context = static_cast<NativeMockPaintingContext*>(
      manager->painting_context()->impl());
  auto* style = item->computed_css_style();
  ListItemMediator mediator(item.get());
  ASSERT_FLOAT_EQ(style->GetOpacity(), .4f);
  ASSERT_THAT(context->enqueued_opacity_updates, ::testing::Contains(.4f));
  context->operations.clear();
  context->enqueued_opacity_updates.clear();
  auto expect_painted_opacity = [&](float opacity) {
    EXPECT_THAT(context->enqueued_opacity_updates,
                ::testing::ElementsAre(::testing::FloatEq(opacity)));
    EXPECT_THAT(context->operations,
                ::testing::ElementsAre("update_display_list"));
    context->operations.clear();
    context->enqueued_opacity_updates.clear();
  };

  style->ClearChanged();
  mediator.UpdateAnimatedStyle(kPropertyIDOpacity,
                               CSSValue(.5, CSSValuePattern::NUMBER), true);
  expect_painted_opacity(.2f);
  EXPECT_FLOAT_EQ(style->GetOpacity(), .4f);
  EXPECT_FALSE(style->OpacityChanged());
  mediator.UpdateAnimatedStyle(kPropertyIDOpacity,
                               CSSValue(1., CSSValuePattern::NUMBER), true);
  expect_painted_opacity(.4f);

  // Deferred frames use the latest CSS value. The cancellation reset is also
  // deferred and must publish the CSS opacity even when CSS is clean.
  style->SetValue(kPropertyIDOpacity, CSSValue(.6, CSSValuePattern::NUMBER));
  ASSERT_TRUE(style->OpacityChanged());
  mediator.UpdateAnimatedStyle(kPropertyIDOpacity,
                               CSSValue(.25, CSSValuePattern::NUMBER), false);
  EXPECT_FLOAT_EQ(style->GetOpacity(), .6f);
  EXPECT_TRUE(context->operations.empty());
  mediator.FlushPatching();
  expect_painted_opacity(.15f);
  style->ClearChanged();
  mediator.UpdateAnimatedStyle(kPropertyIDOpacity,
                               CSSValue(1., CSSValuePattern::NUMBER), false);
  EXPECT_TRUE(context->operations.empty());
  mediator.FlushPatching();
  expect_painted_opacity(.6f);

  style->SetValue(kPropertyIDOpacity, CSSValue(.4, CSSValuePattern::NUMBER));
  item->fragment_impl()->InvalidateForSubtreeProperty();
  mediator.FlushPatching();
  expect_painted_opacity(.4f);
  style->ClearChanged();
  mediator.FlushAnimatedStyle(kPropertyIDOpacity,
                              CSSValue(.5, CSSValuePattern::NUMBER));
  expect_painted_opacity(.2f);
  mediator.FlushAnimatedStyle(kPropertyIDOpacity,
                              CSSValue(1., CSSValuePattern::NUMBER));
  expect_painted_opacity(.4f);
  EXPECT_FLOAT_EQ(style->GetOpacity(), .4f);
}

}  // namespace tasm
}  // namespace lynx
