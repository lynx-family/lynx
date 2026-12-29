// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#define private public
#define protected public

#include "core/renderer/dom/fiber/element_template_instance.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include "core/event/event_dispatcher.h"
#include "core/event/touch_event.h"
#include "core/public/page_options.h"
#include "core/public/pipeline_option.h"
#include "core/renderer/css/css_style_sheet_manager.h"
#include "core/renderer/css/ng/parser/css_tokenizer.h"
#include "core/renderer/css/ng/selector/css_parser_context.h"
#include "core/renderer/css/ng/selector/css_selector_parser.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/list_element.h"
#include "core/renderer/dom/fiber/list_item_scheduler_adapter.h"
#include "core/renderer/dom/fiber/page_element.h"
#include "core/renderer/dom/fiber/tree_resolver.h"
#include "core/renderer/dom/fiber/view_element.h"
#include "core/renderer/dom/testing/element_template_instance_test.h"
#include "core/renderer/events/closure_event_listener.h"
#include "core/renderer/template_assembler.h"
#include "core/renderer/template_entry.h"
#include "core/renderer/utils/base/element_template_info.h"
#include "core/renderer/utils/base/tasm_constants.h"
#include "core/renderer/utils/lynx_env.h"
#include "core/runtime/common/bindings/event/message_event.h"
#include "core/runtime/lepus/bindings/renderer.h"
#include "core/runtime/lepus/bindings/renderer_functions.h"
#include "core/runtime/lepus/bytecode_generator.h"
#include "core/runtime/lepusng/quick_context.h"
#include "core/shell/runtime/mts/mts_runtime.h"
#include "core/value_wrapper/value_impl_lepus.h"
#include "core/value_wrapper/value_wrapper_utils.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace lynx {
namespace tasm {
namespace testing {

namespace {

class RecordingInspectorElementObserver final
    : public InspectorElementObserver {
 public:
  void OnDocumentUpdated() override {}
  void OnElementNodeAdded(Element* ptr) override {
    added_nodes.push_back(ptr);
    added_node_parents.push_back(ptr != nullptr ? ptr->parent() : nullptr);
  }
  void OnElementNodeRemoved(Element* ptr) override {
    removed_nodes.push_back(ptr);
    removed_node_parents.push_back(ptr != nullptr ? ptr->parent() : nullptr);
  }
  void OnCharacterDataModified(Element* ptr) override {}
  void OnElementDataModelSet(Element* ptr) override {
    modified_nodes.push_back(ptr);
    const auto& attributes = ptr->data_model()->attributes();
    auto text = attributes.find(base::String("text"));
    modified_texts.push_back(text == attributes.end() ? lepus::Value()
                                                      : text->second);
  }
  void OnElementManagerWillDestroy() override {}
  void OnCSSStyleSheetAdded(Element* ptr) override {}
  void OnComponentUselessUpdate(const std::string& component_name,
                                const lepus::Value& properties) override {}
  void OnSetNativeProps(Element* ptr, const std::string& name,
                        const std::string& value, bool is_style) override {}
  void OnCSSMediaQueryResultChanged() override {}

  std::map<lynx::devtool::DevToolFunction,
           std::function<void(const base::any&)>>
  GetDevToolFunction() override {
    auto noop = [](const base::any&) {};
    return {
        {lynx::devtool::DevToolFunction::InitForInspector,
         [this](const base::any& data) {
           auto* node = std::get<0>(base::any_cast<std::tuple<Element*>>(data));
           node->set_inspector_attribute(
               std::make_unique<InspectorAttribute>());
           initialized_nodes.push_back(node);
         }},
        {lynx::devtool::DevToolFunction::InitPlugForInspector, noop},
        {lynx::devtool::DevToolFunction::InitStyleValueElement, noop},
        {lynx::devtool::DevToolFunction::InitStyleRoot, noop},
        {lynx::devtool::DevToolFunction::SetDocElement, noop},
        {lynx::devtool::DevToolFunction::SetStyleValueElement, noop},
        {lynx::devtool::DevToolFunction::SetStyleRoot, noop},
    };
  }

  std::vector<Element*> added_nodes;
  std::vector<Element*> added_node_parents;
  std::vector<Element*> removed_nodes;
  std::vector<Element*> removed_node_parents;
  std::vector<Element*> modified_nodes;
  std::vector<Element*> initialized_nodes;
  std::vector<lepus::Value> modified_texts;
};

const lepus::Value* DatasetValue(const Element* element,
                                 const base::String& key) {
  auto it = element->data_model_->dataset().find(key);
  if (it == element->data_model_->dataset().end()) {
    return nullptr;
  }
  return &it->second;
}

class ScopedClipRadiusFlattenEnv {
 public:
  explicit ScopedClipRadiusFlattenEnv(bool enabled) {
    auto& env = LynxEnv::GetInstance();
    std::lock_guard<std::recursive_mutex> lock(env.external_env_mutex_);
    auto it = env.external_env_map_.find(kKey);
    if (it != env.external_env_map_.end()) {
      previous_value_ = it->second;
    }
    env.external_env_map_[kKey] =
        enabled ? LynxEnv::kLocalEnvValueTrue : LynxEnv::kLocalEnvValueFalse;
  }

  ~ScopedClipRadiusFlattenEnv() {
    auto& env = LynxEnv::GetInstance();
    std::lock_guard<std::recursive_mutex> lock(env.external_env_mutex_);
    if (previous_value_.has_value()) {
      env.external_env_map_[kKey] = *previous_value_;
    } else {
      env.external_env_map_.erase(kKey);
    }
  }

 private:
  static constexpr auto kKey = LynxEnv::Key::CLIP_RADIUS_FLATTEN;
  std::optional<std::string> previous_value_;
};
}  // namespace

TEST_P(ElementTemplateInstanceTest, CompiledCSSUsesOwningEntryAndRootScope) {
  CreateCSSEntry(DEFAULT_ENTRY_NAME, "white", "red");
  CreateCSSEntry("lazy", "yellow", "green");
  auto page = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  page->SetTASM(tasm.get());
  page->SetTypedTag(base::String("page"));
  auto page_root = page->GetRoot();

  for (const auto* entry : {DEFAULT_ENTRY_NAME, "lazy"}) {
    for (bool scoped : {false, true}) {
      SCOPED_TRACE(entry);
      SCOPED_TRACE(scoped);
      auto instance = CreateCSSInstance(entry, scoped);
      page->InsertNodeIntoChildSlot(0, lepus::Value(instance), lepus::Value());
      auto options = std::make_shared<PipelineOptions>();
      manager->OnPatchFinish(options, page_root.get());
      const auto main_entry = std::string(entry) == DEFAULT_ENTRY_NAME;
      ExpectCSSColor(instance.get(), main_entry
                                         ? (scoped ? 0xffff0000 : 0xffffffff)
                                         : (scoped ? 0xff008000 : 0xffffff00));
    }
  }
}

TEST_P(ElementTemplateInstanceTest, CompiledCSSUsesLatestScopeAfterPrepare) {
  CreateCSSEntry(DEFAULT_ENTRY_NAME, "white", "red");
  CreateCSSEntry("lazy", "yellow", "green");
  auto& info = tasm->template_entries_["lazy"]
                   ->template_bundle_.element_template_infos_["default"];
  info->elements_[0].attributes_ = std::make_shared<const TemplateAttributes>(
      TemplateAttributes{Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC,
                                   base::String("css-id"), lepus::Value(), 0}});
  auto page = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  page->SetTASM(tasm.get());
  page->SetTypedTag(base::String("page"));
  auto page_root = page->GetRoot();

  auto instance = CreateCSSInstance("lazy", false);
  instance->SetAttributeSlot(0, lepus::Value(0));
  instance->EnsureCreateElementTreeTaskScheduled();
  ASSERT_NE(instance->create_element_tree_task_, nullptr);
  instance->create_element_tree_task_->Run();
  ASSERT_EQ(instance->PeekMaterializedRoot(), nullptr);

  instance->SetAttributeSlot(0, lepus::Value(42));
  page->InsertNodeIntoChildSlot(0, lepus::Value(instance), lepus::Value());
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page_root.get());
  ExpectCSSColor(instance.get(), 0xff008000);
}

TEST_P(ElementTemplateInstanceTest, CompiledCSSOwnershipSurvivesNestedRemount) {
  CreateCSSEntry(DEFAULT_ENTRY_NAME, "white", "red");
  CreateCSSEntry("lazy-parent", "blue", "green");
  CreateCSSEntry("lazy-child", "yellow", "cyan");
  auto page = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  page->SetTASM(tasm.get());
  page->SetTypedTag(base::String("page"));
  auto page_root = page->GetRoot();
  auto parent = CreateCSSInstance("lazy-parent", true);
  auto child = CreateCSSInstance("lazy-child", false);
  auto main_child = CreateCSSInstance(DEFAULT_ENTRY_NAME, false);
  child->InsertNodeIntoChildSlot(0, lepus::Value(main_child), lepus::Value());
  parent->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());
  page->InsertNodeIntoChildSlot(0, lepus::Value(parent), lepus::Value());
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page_root.get());
  ExpectCSSColor(parent.get(), 0xff008000);
  ExpectCSSColor(child.get(), 0xffffff00);
  ExpectCSSColor(main_child.get(), 0xffffffff);

  auto child_root = child->PeekMaterializedRoot();
  parent->RemoveNodeFromChildSlot(0, lepus::Value(child));
  options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page_root.get());
  page->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());
  options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page_root.get());
  EXPECT_EQ(child->PeekMaterializedRoot(), child_root);
  ExpectCSSColor(child.get(), 0xffffff00);
  ExpectCSSColor(main_child.get(), 0xffffffff);

  auto remounted = CreateCSSInstance("lazy-child", false);
  parent->InsertNodeIntoChildSlot(0, lepus::Value(remounted), lepus::Value());
  options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page_root.get());
  ExpectCSSColor(remounted.get(), 0xffffff00);
  ExpectCSSColor(parent.get(), 0xff008000);
}

TEST_P(ElementTemplateInstanceTest,
       CompiledPreparedObjectStyleRemainsVisibleToInspector) {
  if (!ENABLE_INSPECTOR) {
    GTEST_SKIP();
  }
  manager->SetInspectorElementObserver(
      std::make_shared<RecordingInspectorElementObserver>());
  manager->devtool_flag_ = true;
  manager->dom_tree_enabled_ = true;
  auto instance = CreateCompiledSpreadInstance();
  instance->EnsureCreateElementTreeTaskScheduled();
  ASSERT_NE(instance->create_element_tree_task_, nullptr);
  instance->create_element_tree_task_->Run();
  auto attributes = lepus::Dictionary::Create();
  auto style = lepus::Dictionary::Create();
  style->SetValue("width", lepus::Value("23px"));
  attributes->SetValue("style", lepus::Value(style));
  instance->SetAttributeSlot(0, lepus::Value(attributes));
  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  const auto& styles = root->data_model()->inline_styles();
  const auto width = styles.find(kPropertyIDWidth);
  ASSERT_NE(width, styles.end());
  EXPECT_EQ(width->second.GetValue().Number(), 23);
}

TEST_P(ElementTemplateInstanceTest, ClassUpdatesInvalidateDescendantSelectors) {
  for (bool new_styling : {false, true}) {
    for (bool typed : {false, true}) {
      SCOPED_TRACE(new_styling);
      SCOPED_TRACE(typed);
      manager->config_->SetEnableStandardCSSSelector(true);
      manager->config_->SetEnableNewStylingPipeline(new_styling);
      manager->SetConfig(manager->config_);
      auto styles = std::make_shared<CSSStyleSheetManager>(nullptr);
      auto fragment = std::make_unique<SharedCSSFragment>(0);
      fragment->SetEnableCSSInvalidation();
      fragment->SetEnableCSSSelector();
      auto add_rule = [&](const char* selector, double opacity) {
        auto token = fml::MakeRefCounted<CSSParseToken>(CSSParserConfigs{});
        token->raw_attributes_[kPropertyIDOpacity] =
            CSSValue(opacity, CSSValuePattern::NUMBER);
        css::CSSParserContext context;
        css::CSSTokenizer tokenizer(selector);
        const auto tokens = tokenizer.TokenizeToEOF();
        css::CSSParserTokenRange range(tokens);
        auto selectors = css::CSSSelectorParser::ParseSelector(range, &context);
        const auto size = css::CSSSelectorParser::FlattenedSize(selectors);
        auto selector_array = std::make_unique<css::LynxCSSSelector[]>(size);
        css::CSSSelectorParser::AdoptSelectorVector(selectors,
                                                    selector_array.get(), size);
        fragment->AddStyleRule(std::move(selector_array), token);
      };
      add_rule(".child", 0.75);
      add_rule(".active .child", 0.5);
      styles->AddSharedCSSFragment(std::move(fragment));
      auto page = manager->CreateFiberPage("page", 0);
      page->set_style_sheet_manager(styles);
      manager->SetFiberPageElement(page);
      auto instance = CreateCompiledSpreadInstance();
      // Compiled roots use their owning entry's CSS, while typed nodes use page
      // CSS. Both paths must resolve the fixture's descendant rules.
      tasm->template_entries_.at(DEFAULT_ENTRY_NAME)
          ->template_bundle_.css_style_manager_ = styles;
      if (typed) {
        instance->SetTypedTag(base::String("view"));
      } else {
        auto info = tasm->template_entries_.at(DEFAULT_ENTRY_NAME)
                        ->template_bundle_.element_template_infos_.at(
                            "spread_template");
        info->elements_[0].attributes_ =
            std::make_shared<const TemplateAttributes>(TemplateAttributes{
                Attribute{ATTRIBUTE_BINDING_TYPE_STATIC, base::String("class"),
                          lepus::Value("active"), 0},
                Attribute{ATTRIBUTE_BINDING_TYPE_SPREAD, base::String("spread"),
                          lepus::Value(), 0}});
      }
      auto set_class = [&](const lepus::Value& value) {
        auto attributes = lepus::Dictionary::Create();
        attributes->SetValue("class", value);
        instance->SetAttributeSlot(0, lepus::Value(attributes));
      };
      set_class(lepus::Value("other"));
      auto root = instance->GetRoot();
      ASSERT_NE(root, nullptr);
      auto child = manager->CreateFiberNode("view");
      root->SetParentComponentUniqueIdForFiber(page->impl_id());
      child->SetParentComponentUniqueIdForFiber(page->impl_id());
      child->SetClass(base::String("child"));
      root->InsertNode(child);
      page->InsertNode(root);
      auto expect_opacity = [&](double expected) {
        SCOPED_TRACE(expected);
        page->FlushActionsAsRoot();
        platform_impl_->Flush();
        auto node = platform_impl_->node_map_.find(child->impl_id());
        ASSERT_NE(node, platform_impl_->node_map_.end());
        auto opacity = node->second->props_.find("opacity");
        ASSERT_NE(opacity, node->second->props_.end());
        EXPECT_DOUBLE_EQ(opacity->second.Number(), expected);
        ASSERT_FALSE(child->StyleDirty());
      };
      expect_opacity(0.75);
      set_class(lepus::Value("active other"));
      expect_opacity(0.5);
      set_class(lepus::Value("other"));
      expect_opacity(0.75);
      instance->SetAttributeSlot(0, lepus::Value(lepus::Dictionary::Create()));
      expect_opacity(typed ? 0.75 : 0.5);
      set_class(lepus::Value());
      expect_opacity(0.75);
      set_class(lepus::Value("active"));
      expect_opacity(0.5);
      set_class(lepus::Value(""));
      expect_opacity(0.75);
      instance->SetAttributeSlot(0, lepus::Value());
      expect_opacity(typed ? 0.75 : 0.5);
    }
  }
}

TEST_P(ElementTemplateInstanceTest, PAPIHandlesRoundTripThroughJSChildSlots) {
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
  lepus::Value child_args[] = {lepus::Value("view"), lepus::Value(),
                               lepus::Value(), lepus::Value(1.5)};
  auto child =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, child_args, 4);
  ASSERT_TRUE(child.IsRefCounted());
  EXPECT_EQ(child.RefCounted()->GetRefType(), lepus::RefType::kElementTemplate);

  runtime->SetGlobalData("etChild", child);
  lepus::BytecodeGenerator::GenerateBytecode(
      runtime->GetMTSContext(),
      "let compiledSlots = []; compiledSlots[2] = [etChild]; "
      "let typedSlots = [[etChild]];",
      runtime->GetSdkVersion(), "");
  ASSERT_TRUE(runtime->Execute(nullptr));
  auto compiled_slots = runtime->GetGlobalData("compiledSlots");
  auto typed_slots = runtime->GetGlobalData("typedSlots");
  ASSERT_TRUE(compiled_slots.IsJSValue());
  ASSERT_TRUE(typed_slots.IsJSValue());

  auto attributes = lepus::CArray::Create();
  attributes->emplace_back(lepus::Value("initial"));
  auto options = lepus::Dictionary::Create();
  options->SetValue("enabled", lepus::Value(true));
  lepus::Value compiled_args[] = {lepus::Value("parent_template"),
                                  lepus::Value("bundle.js"),
                                  lepus::Value(attributes),
                                  compiled_slots,
                                  lepus::Value(7),
                                  lepus::Value(options)};
  auto compiled =
      RendererFunctions::FiberCreateElementTemplate(ctx, compiled_args, 6);
  ASSERT_TRUE(compiled.IsRefCounted());
  EXPECT_EQ(compiled.RefCounted()->GetRefType(),
            lepus::RefType::kElementTemplate);
  lepus::Value serialize_args[] = {compiled};
  auto serialized =
      RendererFunctions::FiberSerializeElementTemplate(ctx, serialize_args, 1);
  EXPECT_EQ(serialized.GetProperty("templateKey").StdString(),
            "parent_template");
  EXPECT_EQ(serialized.GetProperty("bundleUrl").StdString(), "bundle.js");
  EXPECT_EQ(serialized.GetProperty("uid").Number(), 7);
  EXPECT_EQ(serialized.GetProperty("attributeSlots").GetProperty(0).StdString(),
            "initial");
  EXPECT_TRUE(serialized.GetProperty("options").GetProperty("enabled").Bool());
  auto slots = serialized.GetProperty("childSlots");
  ASSERT_EQ(slots.GetLength(), 3);
  EXPECT_TRUE(slots.GetProperty(0).IsUndefined());
  EXPECT_TRUE(slots.GetProperty(1).IsUndefined());
  ASSERT_EQ(slots.GetProperty(2).GetLength(), 1);
  auto serialized_child = slots.GetProperty(2).GetProperty(0);
  EXPECT_EQ(serialized_child.GetProperty("tag").StdString(), "view");
  ASSERT_TRUE(serialized_child.GetProperty("uid").IsNumber());
  EXPECT_EQ(serialized_child.GetProperty("uid").Number(), 1.5);

  auto typed_attributes = lepus::Dictionary::Create();
  typed_attributes->SetValue("data-state", lepus::Value("initial"));
  lepus::Value typed_args[] = {lepus::Value("view"),
                               lepus::Value(typed_attributes), typed_slots,
                               lepus::Value(8), lepus::Value(options)};
  auto typed =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, typed_args, 5);
  ASSERT_TRUE(typed.IsRefCounted());
  EXPECT_EQ(typed.RefCounted()->GetRefType(), lepus::RefType::kElementTemplate);
  serialize_args[0] = typed;
  serialized =
      RendererFunctions::FiberSerializeElementTemplate(ctx, serialize_args, 1);
  EXPECT_EQ(serialized.GetProperty("tag").StdString(), "view");
  EXPECT_EQ(serialized.GetProperty("uid").Number(), 8);
  EXPECT_EQ(serialized.GetProperty("attributes")
                .GetProperty("data-state")
                .StdString(),
            "initial");
  EXPECT_TRUE(serialized.GetProperty("options").GetProperty("enabled").Bool());
  slots = serialized.GetProperty("childSlots");
  ASSERT_EQ(slots.GetLength(), 1);
  ASSERT_EQ(slots.GetProperty(0).GetLength(), 1);
  EXPECT_EQ(slots.GetProperty(0).GetProperty(0).GetProperty("uid").Number(),
            1.5);
}

TEST_P(ElementTemplateInstanceTest, PAPIAttributesSnapshotJSObjects) {
  for (bool typed : {false, true}) {
    SCOPED_TRACE(typed);
    auto runtime = CreatePAPIRuntime();
    auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
    lepus::BytecodeGenerator::GenerateBytecode(
        runtime->GetMTSContext(),
        "let callback = () => 42;"
        "let attributes = {nested: {values: [1]}, callback};"
        "let attributeSlots = [attributes];"
        "let mutate = () => { attributes.nested.values[0] = 2; "
        "attributes.callback = null; attributeSlots[0] = null; };",
        runtime->GetSdkVersion(), "");
    ASSERT_TRUE(runtime->Execute(nullptr));
    auto attributes = runtime->GetGlobalData("attributes");
    auto attribute_slots = runtime->GetGlobalData("attributeSlots");
    auto callback = runtime->GetGlobalData("callback");
    ASSERT_TRUE(attributes.IsJSValue());
    ASSERT_TRUE(attribute_slots.IsJSValue());
    ASSERT_TRUE(callback.IsCallable());

    lepus::Value instance;
    if (typed) {
      lepus::Value args[] = {lepus::Value("view"), attributes, lepus::Value(),
                             lepus::Value(1)};
      instance =
          RendererFunctions::FiberCreateTypedElementTemplate(ctx, args, 4);
    } else {
      lepus::Value args[] = {lepus::Value("logical_template"), lepus::Value(),
                             attribute_slots, lepus::Value(), lepus::Value(1)};
      instance = RendererFunctions::FiberCreateElementTemplate(ctx, args, 5);
    }
    ASSERT_TRUE(instance.IsRefCounted());
    runtime->CallClosure(runtime->GetGlobalData("mutate"));
    lepus::Value serialize_args[] = {instance};
    auto serialized = RendererFunctions::FiberSerializeElementTemplate(
        ctx, serialize_args, 1);
    auto stored = typed
                      ? serialized.GetProperty("attributes")
                      : serialized.GetProperty("attributeSlots").GetProperty(0);
    EXPECT_EQ(stored.GetProperty("nested")
                  .GetProperty("values")
                  .GetProperty(0)
                  .Number(),
              1);
    EXPECT_TRUE(stored.GetProperty("callback").IsEqual(callback));
    EXPECT_EQ(runtime->CallClosure(stored.GetProperty("callback")).Number(),
              42);

    attributes.SetProperty("callback", callback);
    lepus::Value update_args[] = {instance, lepus::Value(0), attributes};
    RendererFunctions::FiberSetAttributeOfElementTemplate(ctx, update_args, 3);
    attributes.GetProperty("nested").GetProperty("values").SetProperty(
        0, lepus::Value(3));
    attributes.SetProperty("callback", lepus::Value());
    serialized = RendererFunctions::FiberSerializeElementTemplate(
        ctx, serialize_args, 1);
    stored = typed ? serialized.GetProperty("attributes")
                   : serialized.GetProperty("attributeSlots").GetProperty(0);
    EXPECT_EQ(stored.GetProperty("nested")
                  .GetProperty("values")
                  .GetProperty(0)
                  .Number(),
              2);
    EXPECT_TRUE(stored.GetProperty("callback").IsEqual(callback));
    EXPECT_EQ(runtime->CallClosure(stored.GetProperty("callback")).Number(),
              42);
  }
}

TEST_P(ElementTemplateInstanceTest, PAPIMutationsUpdateSerializedLogicalSlots) {
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
  lepus::Value child_args[] = {lepus::Value("view"), lepus::Value(),
                               lepus::Value(), lepus::Value(1)};
  auto first =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, child_args, 4);
  child_args[3] = lepus::Value(2);
  auto second =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, child_args, 4);
  ASSERT_TRUE(first.IsRefCounted());
  ASSERT_TRUE(second.IsRefCounted());
  auto children = lepus::CArray::Create();
  children->emplace_back(first);
  auto slots = lepus::CArray::Create();
  slots->emplace_back(lepus::Value(children));
  auto attributes = lepus::CArray::Create();
  attributes->emplace_back(lepus::Value("before"));
  lepus::Value create_args[] = {lepus::Value("logical_template"),
                                lepus::Value(), lepus::Value(attributes),
                                lepus::Value(slots), lepus::Value(3)};
  auto parent =
      RendererFunctions::FiberCreateElementTemplate(ctx, create_args, 5);
  ASSERT_TRUE(parent.IsRefCounted());

  lepus::Value update_args[] = {parent, lepus::Value(0), lepus::Value("after")};
  RendererFunctions::FiberSetAttributeOfElementTemplate(ctx, update_args, 3);
  lepus::Value insert_args[] = {parent, lepus::Value(0), second, first};
  RendererFunctions::FiberInsertNodeToElementTemplate(ctx, insert_args, 4);
  lepus::Value serialize_args[] = {parent};
  auto serialized =
      RendererFunctions::FiberSerializeElementTemplate(ctx, serialize_args, 1);
  EXPECT_EQ(serialized.GetProperty("attributeSlots").GetProperty(0).StdString(),
            "after");
  auto serialized_children =
      serialized.GetProperty("childSlots").GetProperty(0);
  ASSERT_EQ(serialized_children.GetLength(), 2);
  EXPECT_EQ(serialized_children.GetProperty(0).GetProperty("uid").Number(), 2);
  EXPECT_EQ(serialized_children.GetProperty(1).GetProperty("uid").Number(), 1);

  lepus::Value remove_args[] = {parent, lepus::Value(0), first};
  RendererFunctions::FiberRemoveNodeFromElementTemplate(ctx, remove_args, 3);
  serialized_children =
      RendererFunctions::FiberSerializeElementTemplate(ctx, serialize_args, 1)
          .GetProperty("childSlots")
          .GetProperty(0);
  ASSERT_EQ(serialized_children.GetLength(), 1);
  EXPECT_EQ(serialized_children.GetProperty(0).GetProperty("uid").Number(), 2);
}

TEST_P(ElementTemplateInstanceTest, PAPITypedPageAppliesAttributesAndChildren) {
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
  auto observer = std::make_shared<RecordingInspectorElementObserver>();
  manager->SetInspectorElementObserver(observer);
  manager->dom_tree_enabled_ = true;

  auto attributes = lepus::Dictionary::Create();
  attributes->SetValue("data-old", lepus::Value("old"));
  lepus::Value child_args[] = {lepus::Value("view"), lepus::Value(attributes),
                               lepus::Value(), lepus::Value(1)};
  auto child =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, child_args, 4);
  ASSERT_TRUE(child.IsRefCounted());
  auto updated_attributes = lepus::Dictionary::Create();
  updated_attributes->SetValue("data-state", lepus::Value("before-mount"));
  lepus::Value update_args[] = {child, lepus::Value(0),
                                lepus::Value(updated_attributes)};
  RendererFunctions::FiberSetAttributeOfElementTemplate(ctx, update_args, 3);
  lepus::Value serialize_args[] = {child};
  auto serialized_attributes =
      RendererFunctions::FiberSerializeElementTemplate(ctx, serialize_args, 1)
          .GetProperty("attributes");
  EXPECT_TRUE(serialized_attributes.GetProperty("data-old").IsEmpty());
  EXPECT_EQ(serialized_attributes.GetProperty("data-state").StdString(),
            "before-mount");

  auto children = lepus::CArray::Create();
  children->emplace_back(child);
  auto slots = lepus::CArray::Create();
  slots->emplace_back(lepus::Value(children));
  lepus::Value page_args[] = {lepus::Value("page"), lepus::Value(),
                              lepus::Value(slots), lepus::Value(0)};
  auto page =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, page_args, 4);
  ASSERT_TRUE(page.IsRefCounted());
  auto* page_root = manager->root();
  ASSERT_NE(page_root, nullptr);
  EXPECT_TRUE(page_root->is_page());
  ASSERT_EQ(page_root->children().size(), 1u);
  auto* child_root = static_cast<Element*>(page_root->children()[0].get());
  EXPECT_TRUE(child_root->is_view());
  EXPECT_EQ(child_root->dataset().find("old"), child_root->dataset().end());
  auto state = child_root->dataset().find("state");
  ASSERT_NE(state, child_root->dataset().end());
  EXPECT_EQ(state->second.StdString(), "before-mount");
  if (ENABLE_INSPECTOR) {
    EXPECT_EQ(std::count(observer->added_nodes.begin(),
                         observer->added_nodes.end(), page_root),
              1);
  }

  auto mounted_attributes = lepus::Dictionary::Create();
  mounted_attributes->SetValue("data-state", lepus::Value("after-mount"));
  update_args[2] = lepus::Value(mounted_attributes);
  RendererFunctions::FiberSetAttributeOfElementTemplate(ctx, update_args, 3);
  state = child_root->dataset().find("state");
  ASSERT_NE(state, child_root->dataset().end());
  EXPECT_EQ(state->second.StdString(), "after-mount");

  lepus::Value remove_args[] = {page, lepus::Value(0), child};
  RendererFunctions::FiberRemoveNodeFromElementTemplate(ctx, remove_args, 3);
  EXPECT_TRUE(page_root->children().empty());
  lepus::Value insert_args[] = {page, lepus::Value(0), child, lepus::Value()};
  RendererFunctions::FiberInsertNodeToElementTemplate(ctx, insert_args, 4);
  ASSERT_EQ(page_root->children().size(), 1u);
  EXPECT_EQ(page_root->children()[0].get(), child_root);
}

TEST_P(ElementTemplateInstanceTest,
       PAPICreationRejectsInvalidUidAndArrayOptions) {
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
  lepus::Value missing_uid_args[] = {lepus::Value("template"), lepus::Value(),
                                     lepus::Value(), lepus::Value()};
  for (int argc = 1; argc < 5; ++argc) {
    SCOPED_TRACE(argc);
    base::ErrorStorage::GetInstance().Reset();
    auto result = RendererFunctions::FiberCreateElementTemplate(
        ctx, missing_uid_args, argc);
    EXPECT_TRUE(result.IsEmpty());
    EXPECT_NE(base::ErrorStorage::GetInstance().GetError(), nullptr);
  }
  base::ErrorStorage::GetInstance().Reset();
  for (bool invalid_uid : {true, false}) {
    SCOPED_TRACE(invalid_uid ? "nonnumeric uid" : "array options");
    auto uid = invalid_uid ? lepus::Value("invalid") : lepus::Value(1);
    auto options =
        invalid_uid ? lepus::Value() : lepus::Value(lepus::CArray::Create());
    lepus::Value compiled_args[] = {lepus::Value("template"),
                                    lepus::Value(),
                                    lepus::Value(),
                                    lepus::Value(),
                                    uid,
                                    options};
    base::ErrorStorage::GetInstance().Reset();
    auto compiled =
        RendererFunctions::FiberCreateElementTemplate(ctx, compiled_args, 6);
    EXPECT_TRUE(compiled.IsEmpty());
    EXPECT_NE(base::ErrorStorage::GetInstance().GetError(), nullptr);

    lepus::Value typed_args[] = {lepus::Value("view"), lepus::Value(),
                                 lepus::Value(), uid, options};
    base::ErrorStorage::GetInstance().Reset();
    auto typed =
        RendererFunctions::FiberCreateTypedElementTemplate(ctx, typed_args, 5);
    EXPECT_TRUE(typed.IsEmpty());
    EXPECT_NE(base::ErrorStorage::GetInstance().GetError(), nullptr);
    base::ErrorStorage::GetInstance().Reset();
  }
}

TEST_P(ElementTemplateInstanceTest, PAPITypedCreationList) {
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
  // Use a valid list tag with empty attributes and children to exercise the
  // minimal creation case.
  lepus::Value args[] = {lepus::Value("list"), lepus::Value(), lepus::Value(),
                         lepus::Value(0)};
  base::ErrorStorage::GetInstance().Reset();
  auto result =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, args, 4);
  EXPECT_EQ(base::ErrorStorage::GetInstance().GetError(), nullptr);
  base::ErrorStorage::GetInstance().Reset();
  ASSERT_TRUE(result.IsRefCounted());
  auto instance =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(result);
  ASSERT_NE(instance, nullptr);
  EXPECT_TRUE(instance->IsTypedTemplate());
  EXPECT_EQ(instance->GetTypedTag(), base::String("list"));

  // Creation only builds the logical instance; GetRoot materializes its
  // ListElement. Check both states and the root type to verify lazy creation.
  EXPECT_EQ(instance->PeekMaterializedRoot(), nullptr);
  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  EXPECT_TRUE(root->is_list());
}

TEST_P(ElementTemplateInstanceTest,
       PAPIMutationsRejectOrdinaryElementChildren) {
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
  lepus::Value create_args[] = {lepus::Value("view"), lepus::Value(),
                                lepus::Value(), lepus::Value(1)};
  auto parent =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, create_args, 4);
  create_args[3] = lepus::Value(2);
  auto child =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, create_args, 4);
  ASSERT_TRUE(parent.IsRefCounted());
  ASSERT_TRUE(child.IsRefCounted());
  lepus::Value ordinary(manager->CreateFiberView());
  lepus::Value insert_args[] = {parent, lepus::Value(0), ordinary,
                                lepus::Value()};
  base::ErrorStorage::GetInstance().Reset();
  RendererFunctions::FiberInsertNodeToElementTemplate(ctx, insert_args, 4);
  EXPECT_NE(base::ErrorStorage::GetInstance().GetError(), nullptr);

  insert_args[2] = child;
  insert_args[3] = ordinary;
  base::ErrorStorage::GetInstance().Reset();
  RendererFunctions::FiberInsertNodeToElementTemplate(ctx, insert_args, 4);
  EXPECT_NE(base::ErrorStorage::GetInstance().GetError(), nullptr);

  lepus::Value remove_args[] = {parent, lepus::Value(0), ordinary};
  base::ErrorStorage::GetInstance().Reset();
  RendererFunctions::FiberRemoveNodeFromElementTemplate(ctx, remove_args, 3);
  EXPECT_NE(base::ErrorStorage::GetInstance().GetError(), nullptr);
  base::ErrorStorage::GetInstance().Reset();
}

TEST_P(ElementTemplateInstanceTest, UsesIndependentLepusRefType) {
  auto instance = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));

  EXPECT_EQ(instance->GetRefType(), lepus::RefType::kElementTemplate);
  static_assert(!std::is_base_of_v<Element, ElementTemplateInstance>);
}

TEST_P(ElementTemplateInstanceTest, ResolvesFlattenForAllConstraintAttributes) {
  // Use a fresh element for each case and read the queued flatten value.
  const auto resolve_flatten =
      [this](std::initializer_list<Attribute> attributes,
             const lepus::Value& attribute_slots = lepus::Value()) {
        auto target = manager->CreateFiberView();
        target->SetTemplateAttributes(
            std::make_shared<const TemplateAttributes>(attributes));
        TreeResolver::ApplyTemplateAttributesToElement(target.get(),
                                                       attribute_slots);
        const auto& updates = target->updated_attr_map();
        const auto flatten = updates.find("flatten");
        return flatten == updates.end() ? lepus::Value() : flatten->second;
      };
  const Attribute flatten_true{ATTRIBUTE_BINDING_TYPE_STATIC,
                               base::String(kFlatten), lepus::Value(true), 0};
  const auto expect_flatten = [&](const char* key, const lepus::Value& value,
                                  bool expected) {
    SCOPED_TRACE(key);
    EXPECT_EQ(
        resolve_flatten({flatten_true, Attribute{ATTRIBUTE_BINDING_TYPE_STATIC,
                                                 base::String(key), value, 0}}),
        lepus::Value(expected));
  };

  // With no constraint, preserve the explicit value. A missing value or an
  // explicit null yields an empty value.
  EXPECT_TRUE(resolve_flatten({}).IsEmpty());
  for (const auto& value : {lepus::Value(true), lepus::Value(false),
                            lepus::Value("false"), lepus::Value()}) {
    EXPECT_EQ(resolve_flatten({Attribute{ATTRIBUTE_BINDING_TYPE_STATIC,
                                         base::String(kFlatten), value, 0}}),
              value);
  }

  // Unconditional constraints depend only on the key. A false or empty value
  // still forces flatten=false.
  expect_flatten("name", lepus::Value("anchor"), false);
  expect_flatten("native-interaction-enabled", lepus::Value(false), false);
  expect_flatten("user-interaction-enabled", lepus::Value(false), false);
  expect_flatten("overlap", lepus::Value(true), false);
  expect_flatten("name", lepus::Value(), false);

  // Check every AutoNonFlatten key with the page flag off and on.
  constexpr const char* kAutoNonFlattenKeys[] = {
      "text-selection",          "custom-context-menu",
      "custom-text-selection",   "selection-background-color",
      "selection-handle-color",  "selection-handle-size",
      "hardware-layer",          "shared-element",
      "pan-intercept-direction", "pan-intercept-scope",
      "lynx-test-tag",
  };
  manager->GetConfig()->SetAutoNonFlattenPlatformSupported(true);
  for (bool enabled : {false, true}) {
    SCOPED_TRACE(::testing::Message() << "AutoNonFlatten=" << enabled);
    manager->GetConfig()->SetEnableAutoNonFlatten(enabled);
    for (const auto* key : kAutoNonFlattenKeys) {
      expect_flatten(key, lepus::Value(true), !enabled);
      expect_flatten(key, lepus::Value(), !enabled);
    }
  }

  // Exposure attributes prevent flattening only when Fragment Layer Render
  // is disabled and the value is nonempty.
  const PageOptions original_page_options = manager->GetPageOptions();
  for (bool enabled : {false, true}) {
    SCOPED_TRACE(::testing::Message() << "FragmentLayerRender=" << enabled);
    auto options = original_page_options;
    options.SetEmbeddedMode(enabled ? EmbeddedMode::FRAGMENT_LAYER_RENDER
                                    : EmbeddedMode::UNSET);
    manager->SetPageOptions(options);
    for (const auto* key : {"exposure-scene", "exposure-id"}) {
      expect_flatten(key, lepus::Value("visible"), enabled);
      expect_flatten(key, lepus::Value(), true);
    }
  }
  manager->SetPageOptions(original_page_options);

  // Check clip-radius with the flag on and off and with boolean, string, and
  // empty values.
  const struct {
    const char* description;
    lepus::Value value;
    bool flatten_when_disabled;
    bool flatten_when_enabled;
  } clip_radius_cases[] = {
      {"bool true", lepus::Value(true), false, false},
      {"bool false", lepus::Value(false), true, false},
      {"string true", lepus::Value("true"), false, false},
      {"string false", lepus::Value("false"), true, false},
      {"number", lepus::Value(1), true, false},
      {"null", lepus::Value(), true, false},
  };
  for (bool enabled : {false, true}) {
    SCOPED_TRACE(::testing::Message() << "ClipRadiusFlatten=" << enabled);
    ScopedClipRadiusFlattenEnv env(enabled);
    for (const auto& test_case : clip_radius_cases) {
      SCOPED_TRACE(test_case.description);
      expect_flatten("clip-radius", test_case.value,
                     enabled ? test_case.flatten_when_enabled
                             : test_case.flatten_when_disabled);
    }
  }

  // A spread ref marker requires the boolean true. A direct ref declaration
  // prevents flattening even when its slot is empty.
  expect_flatten("has-react-ref", lepus::Value(true), false);
  expect_flatten("has-react-ref", lepus::Value(false), true);
  expect_flatten("has-react-ref", lepus::Value("true"), true);
  auto slots = lepus::CArray::Create();
  slots->emplace_back();
  EXPECT_EQ(resolve_flatten(
                {flatten_true, Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC,
                                         BASE_STATIC_STRING(kMainThreadRef),
                                         lepus::Value(), 0}},
                lepus::Value(slots)),
            lepus::Value(false));

  // An active gesture overrides explicit flatten. An empty gesture list
  // leaves the explicit value in effect.
  auto runtime = CreatePAPIRuntime();
  auto entry = std::make_shared<TemplateEntry>();
  entry->SetName(DEFAULT_ENTRY_NAME);
  entry->SetVm(runtime);
  tasm->template_entries_[DEFAULT_ENTRY_NAME] = entry;
  const Attribute gesture{ATTRIBUTE_BINDING_TYPE_DYNAMIC,
                          BASE_STATIC_STRING(kMainThreadGesture),
                          lepus::Value(), 0};
  slots->set(0, GestureDescriptor({1}, 1));
  EXPECT_EQ(resolve_flatten({flatten_true, gesture}, lepus::Value(slots)),
            lepus::Value(false));
  slots->set(0, GestureDescriptor({}, 1));
  EXPECT_EQ(resolve_flatten({flatten_true, gesture}, lepus::Value(slots)),
            lepus::Value(true));

  // A later spread can override the value-dependent has-react-ref constraint
  // and the flatten value from slot 0.
  const auto resolve_spread = [&](const lepus::Value& spread) {
    auto spread_slots = lepus::CArray::Create();
    spread_slots->emplace_back(lepus::Value(true));
    spread_slots->emplace_back(spread);
    return resolve_flatten(
        {Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC, base::String(kFlatten),
                   lepus::Value(), 0},
         Attribute{ATTRIBUTE_BINDING_TYPE_STATIC, base::String("has-react-ref"),
                   lepus::Value(true), 0},
         Attribute{ATTRIBUTE_BINDING_TYPE_SPREAD, base::String("spread"),
                   lepus::Value(), 1}},
        lepus::Value(spread_slots));
  };
  auto spread = lepus::Dictionary::Create();
  EXPECT_EQ(resolve_spread(lepus::Value(spread)), lepus::Value(false));
  spread->SetValue("has-react-ref", lepus::Value());
  EXPECT_EQ(resolve_spread(lepus::Value(spread)), lepus::Value(true));
  spread->SetValue("flatten", lepus::Value(false));
  EXPECT_EQ(resolve_spread(lepus::Value(spread)), lepus::Value(false));
  spread->SetValue("flatten", lepus::Value());
  EXPECT_TRUE(resolve_spread(lepus::Value(spread)).IsEmpty());
}

TEST_P(ElementTemplateInstanceTest,
       StaticLynxTestTagSetsFlattenFromPageConfigOnFirstScreen) {
  // The template is <view lynx-test-tag="anchor" /> with no attribute slots.
  // With AutoNonFlatten enabled, the first render should write flatten=false.
  manager->GetConfig()->SetEnableAutoNonFlatten(true);
  manager->GetConfig()->SetAutoNonFlattenPlatformSupported(true);
  auto instance = CreateCompiledSpreadInstance();
  auto& root_info =
      tasm->template_entries_[DEFAULT_ENTRY_NAME]
          ->template_bundle_.element_template_infos_["spread_template"]
          ->elements_[0];
  root_info.attributes_ =
      std::make_shared<const TemplateAttributes>(TemplateAttributes{
          Attribute{ATTRIBUTE_BINDING_TYPE_STATIC,
                    base::String("lynx-test-tag"), lepus::Value("anchor"), 0}});

  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  const auto flatten = root->updated_attr_map().find("flatten");
  ASSERT_NE(flatten, root->updated_attr_map().end());
  EXPECT_EQ(flatten->second, lepus::Value(false));
}

TEST_P(ElementTemplateInstanceTest, SpreadNameDiffsEffectiveFlatten) {
  // In <view flatten={allowFlatten} {...extra} />, slot 0 holds flatten and
  // slot 1 holds the spread.
  auto instance = CreateCompiledSpreadInstance();
  auto& root_info =
      tasm->template_entries_[DEFAULT_ENTRY_NAME]
          ->template_bundle_.element_template_infos_["spread_template"]
          ->elements_[0];
  root_info.attributes_ = std::make_shared<const TemplateAttributes>(
      TemplateAttributes{Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC,
                                   base::String("flatten"), lepus::Value(), 0},
                         Attribute{ATTRIBUTE_BINDING_TYPE_SPREAD,
                                   base::String("spread"), lepus::Value(), 1}});
  auto spread = lepus::Dictionary::Create();
  spread->SetValue("name", lepus::Value("anchor"));
  instance->SetAttributeSlot(0, lepus::Value(true));
  instance->SetAttributeSlot(1, lepus::Value(spread));

  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  root->ConsumeAllAttributes();
  // The initial slots [true, {name: "anchor"}] resolve to flatten=false.
  EXPECT_FALSE(root->config_flatten_);

  // Change the explicit flatten value twice. With name still present, the
  // effective value stays false.
  instance->SetAttributeSlot(0, lepus::Value(false));
  instance->SetAttributeSlot(0, lepus::Value(true));
  EXPECT_EQ(root->updated_attr_map().count("flatten"), 0u);

  // A null name leaves the key present, so the effective flatten stays false.
  auto spread_with_empty_name = lepus::Dictionary::Create();
  spread_with_empty_name->SetValue("name", lepus::Value());
  instance->SetAttributeSlot(1, lepus::Value(spread_with_empty_name));
  EXPECT_EQ(root->updated_attr_map().count("flatten"), 0u);

  // Removing name restores the true flatten value from slot 0.
  instance->SetAttributeSlot(1, lepus::Value(lepus::Dictionary::Create()));
  const auto flatten = root->updated_attr_map().find("flatten");
  ASSERT_NE(flatten, root->updated_attr_map().end());
  EXPECT_EQ(flatten->second, lepus::Value(true));
}

TEST_P(ElementTemplateInstanceTest,
       DirectMainThreadRefForcesNonFlattenWithEmptyNativeSlot) {
  auto instance = CreateCompiledSpreadInstance();
  const auto& entry = tasm->template_entries_[DEFAULT_ENTRY_NAME];
  auto& root_info =
      entry->template_bundle_.element_template_infos_["spread_template"]
          ->elements_[0];
  root_info.attributes_ =
      std::make_shared<const TemplateAttributes>(TemplateAttributes{
          Attribute{ATTRIBUTE_BINDING_TYPE_STATIC, base::String("flatten"),
                    lepus::Value(true), 0},
          Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC,
                    BASE_STATIC_STRING(kMainThreadRef), lepus::Value(), 0}});
  auto slots = lepus::CArray::Create();
  slots->emplace_back();
  instance->SetAttributeSlots(lepus::Value(slots));

  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  root->ConsumeAllAttributes();
  // The native ref slot is empty on the first render. The ref declaration
  // still overrides flatten={true}.
  EXPECT_FALSE(root->config_flatten_);
}

TEST_P(ElementTemplateInstanceTest, SpreadHasReactRefDiffsEffectiveFlatten) {
  auto instance = CreateCompiledSpreadInstance();
  auto spread_with_ref = lepus::Dictionary::Create();
  spread_with_ref->SetValue("flatten", lepus::Value(true));
  spread_with_ref->SetValue("has-react-ref", lepus::Value(true));
  instance->SetAttributeSlot(0, lepus::Value(spread_with_ref));

  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  root->ConsumeAllAttributes();
  // The spread ref marker alone prevents flattening on the first render.
  EXPECT_FALSE(root->config_flatten_);

  // Add accessibility-label and keep has-react-ref=true in this spread slot.
  // The effective flatten stays false, so the update skips writing it.
  auto spread_with_new_ref = lepus::Dictionary::Create();
  spread_with_new_ref->SetValue("flatten", lepus::Value(true));
  spread_with_new_ref->SetValue("has-react-ref", lepus::Value(true));
  spread_with_new_ref->SetValue("accessibility-label", lepus::Value("updated"));
  instance->SetAttributeSlot(0, lepus::Value(spread_with_new_ref));
  EXPECT_EQ(root->updated_attr_map().count("flatten"), 0u);

  auto spread_without_ref = lepus::Dictionary::Create();
  spread_without_ref->SetValue("flatten", lepus::Value(true));
  instance->SetAttributeSlot(0, lepus::Value(spread_without_ref));
  root->ConsumeAllAttributes();
  // Removing the marker restores the explicit flatten={true}.
  EXPECT_TRUE(root->config_flatten_);
}

TEST_P(ElementTemplateInstanceTest, SpreadGestureDiffsEffectiveFlatten) {
  auto runtime = CreatePAPIRuntime();
  auto instance = CreateCompiledSpreadInstance();
  tasm->template_entries_[DEFAULT_ENTRY_NAME]->SetVm(runtime);
  auto make_spread = [](const lepus::Value& gesture) {
    auto spread = lepus::Dictionary::Create();
    spread->SetValue("flatten", lepus::Value(true));
    if (!gesture.IsEmpty()) {
      spread->SetValue("main-thread:gesture", gesture);
    }
    return lepus::Value(spread);
  };
  instance->SetAttributeSlot(0, make_spread(GestureDescriptor({1}, 1)));

  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  root->ConsumeAllAttributes();
  // Gesture A makes the effective flatten false on the first render.
  EXPECT_FALSE(root->config_flatten_);

  // Replacing it with gesture B keeps the effective flatten false.
  instance->SetAttributeSlot(0, make_spread(GestureDescriptor({2}, 2)));
  EXPECT_EQ(root->gesture_map().count(2), 1u);
  EXPECT_EQ(root->updated_attr_map().count("flatten"), 0u);

  // Removing the gesture restores the explicit flatten=true from the spread.
  instance->SetAttributeSlot(0, make_spread(lepus::Value()));
  const auto flatten = root->updated_attr_map().find("flatten");
  ASSERT_NE(flatten, root->updated_attr_map().end());
  EXPECT_EQ(flatten->second, lepus::Value(true));
}

TEST_P(ElementTemplateInstanceTest,
       PAPIAttributeSlotQueryReturnsDistinctNestedElements) {
  auto entry = std::make_shared<TemplateEntry>();
  entry->SetName(DEFAULT_ENTRY_NAME);
  tasm->template_entries_[DEFAULT_ENTRY_NAME] = entry;
  auto info = std::make_shared<ElementTemplateInfo>();
  info->exist_ = true;
  info->key_ = "ref_targets";
  ElementInfo root_info;
  root_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  for (uint32_t slot : {0u, 2u}) {
    ElementInfo child_info;
    child_info.tag_enum_ = slot == 0 ? ElementBuiltInTagEnum::ELEMENT_TEXT
                                     : ElementBuiltInTagEnum::ELEMENT_VIEW;
    child_info.attributes_ =
        std::make_shared<const TemplateAttributes>(TemplateAttributes{
            Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC,
                      base::String("main-thread:ref"), lepus::Value(), slot}});
    root_info.children_.emplace_back(std::move(child_info));
  }
  info->elements_.emplace_back(std::move(root_info));
  entry->template_bundle_.element_template_infos_["ref_targets"] = info;
  auto instance = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  instance->SetTASM(tasm.get());
  instance->SetBundleUrl(base::String(DEFAULT_ENTRY_NAME));
  instance->SetTemplateKey(base::String("ref_targets"));

  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
  auto query = [&](uint32_t slot) {
    lepus::Value args[] = {lepus::Value(instance), lepus::Value(slot)};
    return RendererFunctions::FiberGetElementByAttrSlot(ctx, args, 2);
  };
  auto first_target = query(0);
  ASSERT_TRUE(first_target.IsRefCounted());
  EXPECT_TRUE(instance->materialization_requested_);
  auto root = instance->PeekMaterializedRoot();
  ASSERT_NE(root, nullptr);
  ASSERT_EQ(root->children().size(), 2u);
  for (uint32_t slot : {0u, 2u}) {
    auto target = query(slot);
    ASSERT_TRUE(target.IsRefCounted());
    EXPECT_EQ(target.RefCounted()->GetRefType(), lepus::RefType::kElement);
    EXPECT_EQ(target.RefCounted().get(), root->children()[slot / 2].get());
    EXPECT_NE(target.RefCounted().get(), root.get());
    EXPECT_EQ(query(slot).RefCounted().get(), target.RefCounted().get());
    lepus::Value args[] = {target, lepus::Value("accessibility-label"),
                           lepus::Value(slot == 0 ? "text" : "view")};
    RendererFunctions::FiberSetAttribute(ctx, args, 3);
    const auto& attributes =
        root->children()[slot / 2]->data_model()->attributes();
    auto written = attributes.find(base::String("accessibility-label"));
    ASSERT_NE(written, attributes.end());
    EXPECT_EQ(written->second.StdString(), slot == 0 ? "text" : "view");
  }
  EXPECT_TRUE(query(1).IsNil());
  EXPECT_TRUE(query(3).IsNil());

  Renderer::RegisterBuiltin(runtime.get(), ArchOption::FIBER_ARCH);
  runtime->SetGlobalData("et", lepus::Value(instance));
  lepus::BytecodeGenerator::GenerateBytecode(
      runtime->GetMTSContext(),
      "let slotTarget = __GetElementByAttrSlot(et, 2);"
      "let missingTarget = __GetElementByAttrSlot(et, 1) === null;",
      runtime->GetSdkVersion(), "");
  ASSERT_TRUE(runtime->Execute(nullptr));
  auto global_target = runtime->GetGlobalData("slotTarget");
  ASSERT_TRUE(global_target.IsRefCounted());
  EXPECT_EQ(global_target.RefCounted().get(), root->children()[1].get());
  EXPECT_TRUE(runtime->GetGlobalData("missingTarget").Bool());
}

TEST_P(ElementTemplateInstanceTest,
       PAPIAttributeSlotQueryMaterializesTypedRoot) {
  auto instance = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  instance->SetTypedTag(base::String("view"));
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
  lepus::Value args[] = {lepus::Value(instance), lepus::Value(0)};
  auto target = RendererFunctions::FiberGetElementByAttrSlot(ctx, args, 2);
  auto root = instance->PeekMaterializedRoot();
  ASSERT_NE(root, nullptr);
  ASSERT_TRUE(target.IsRefCounted());
  EXPECT_EQ(target.RefCounted()->GetRefType(), lepus::RefType::kElement);
  EXPECT_EQ(target.RefCounted().get(), root.get());
  args[1] = lepus::Value(1);
  EXPECT_TRUE(
      RendererFunctions::FiberGetElementByAttrSlot(ctx, args, 2).IsNil());
}

TEST_P(ElementTemplateInstanceTest,
       PAPIAttributeSlotQueryRejectsInvalidHandleAndIndex) {
  auto instance = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  instance->SetTypedTag(base::String("view"));
  ASSERT_NE(instance->GetRoot(), nullptr);
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
  for (const auto& index :
       {lepus::Value(-1), lepus::Value(0.5), lepus::Value("0"), lepus::Value(),
        lepus::Value(std::numeric_limits<double>::quiet_NaN()),
        lepus::Value(std::numeric_limits<double>::infinity()),
        lepus::Value(static_cast<double>(std::numeric_limits<uint32_t>::max()) +
                     1)}) {
    lepus::Value args[] = {lepus::Value(instance), index};
    EXPECT_TRUE(
        RendererFunctions::FiberGetElementByAttrSlot(ctx, args, 2).IsNil());
  }
  for (const auto& handle :
       {lepus::Value(), lepus::Value(manager->CreateFiberView())}) {
    lepus::Value args[] = {handle, lepus::Value(0)};
    EXPECT_TRUE(
        RendererFunctions::FiberGetElementByAttrSlot(ctx, args, 2).IsNil());
  }
}

TEST_P(ElementTemplateInstanceTest, PAPISlotMutationsRejectInvalidIndex) {
  auto parent = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  parent->SetTypedTag(base::String("view"));
  auto child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  child->SetTypedTag(base::String("view"));
  auto attributes = lepus::Dictionary::Create();
  attributes->SetValue("data-state", lepus::Value("unchanged"));
  parent->SetAttributeSlot(0, lepus::Value(attributes));
  auto changed_attributes = lepus::Dictionary::Create();
  changed_attributes->SetValue("data-state", lepus::Value("changed"));
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());

  for (const auto& index :
       {lepus::Value(-1), lepus::Value(0.5), lepus::Value("0"), lepus::Value(),
        lepus::Value(std::numeric_limits<double>::quiet_NaN()),
        lepus::Value(std::numeric_limits<double>::infinity()),
        lepus::Value(-std::numeric_limits<double>::infinity()),
        lepus::Value(static_cast<double>(std::numeric_limits<uint32_t>::max()) +
                     1)}) {
    SCOPED_TRACE(index.IsNumber() ? std::to_string(index.Number())
                                  : "nonnumeric");
    parent->SetAttributeSlot(0, lepus::Value(attributes));
    lepus::Value set_args[] = {lepus::Value(parent), index,
                               lepus::Value(changed_attributes)};
    RendererFunctions::FiberSetAttributeOfElementTemplate(ctx, set_args, 3);
    EXPECT_EQ(parent->attribute_slots_.GetProperty(0)
                  .GetProperty("data-state")
                  .StdString(),
              "unchanged");

    lepus::Value insert_args[] = {lepus::Value(parent), index,
                                  lepus::Value(child), lepus::Value()};
    RendererFunctions::FiberInsertNodeToElementTemplate(ctx, insert_args, 4);
    EXPECT_EQ(child->logical_parent_, nullptr);

    parent->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());
    lepus::Value remove_args[] = {lepus::Value(parent), index,
                                  lepus::Value(child)};
    RendererFunctions::FiberRemoveNodeFromElementTemplate(ctx, remove_args, 3);
    EXPECT_EQ(child->logical_parent_, parent.get());
    parent->RemoveNodeFromChildSlot(0, lepus::Value(child));
    base::ErrorStorage::GetInstance().Reset();
  }
}

TEST_P(ElementTemplateInstanceTest, PAPISlotIndexAcceptsUint32Boundaries) {
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
  auto parent = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  parent->SetTypedTag(base::String("view"));
  auto attributes = lepus::Dictionary::Create();
  attributes->SetValue("data-state", lepus::Value("valid"));
  for (const auto& index : {lepus::Value(0), lepus::Value(-0.0)}) {
    lepus::Value set_args[] = {lepus::Value(parent), index,
                               lepus::Value(attributes)};
    RendererFunctions::FiberSetAttributeOfElementTemplate(ctx, set_args, 3);
    EXPECT_EQ(parent->attribute_slots_.GetProperty(0)
                  .GetProperty("data-state")
                  .StdString(),
              "valid");
  }
  // Exercise the upper bound without allocating a UINT32_MAX-sized slot array.
  lepus::Value insert_args[] = {
      lepus::Value(parent),
      lepus::Value(static_cast<double>(std::numeric_limits<uint32_t>::max())),
      lepus::Value(parent), lepus::Value()};
  base::ErrorStorage::GetInstance().Reset();
  RendererFunctions::FiberInsertNodeToElementTemplate(ctx, insert_args, 4);
  EXPECT_NE(base::ErrorStorage::GetInstance().GetError(), nullptr);
  base::ErrorStorage::GetInstance().Reset();
}

TEST_P(ElementTemplateInstanceTest, SerializeElementTemplateRecursively) {
  auto child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  child->SetTemplateKey(base::String("child_template"));
  child->SetBundleUrl(base::String("child_bundle.js"));

  auto child_attribute_slots = lepus::CArray::Create();
  child_attribute_slots->emplace_back(lepus::Value(true));
  child->SetAttributeSlots(lepus::Value(std::move(child_attribute_slots)));

  auto child_child_slots = lepus::CArray::Create();
  child_child_slots->emplace_back(lepus::Value(lepus::CArray::Create()));
  child->InitializeChildSlots(lepus::Value(std::move(child_child_slots)));

  auto root = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  root->SetTemplateKey(base::String("root_template"));
  root->SetBundleUrl(base::String("root_bundle.js"));

  auto root_attribute_slots = lepus::CArray::Create();
  root_attribute_slots->emplace_back(lepus::Value("slot_0"));
  root_attribute_slots->emplace_back(lepus::Value(42));
  root->SetAttributeSlots(lepus::Value(std::move(root_attribute_slots)));

  auto slot_children = lepus::CArray::Create();
  slot_children->emplace_back(lepus::Value(child));
  auto root_child_slots = lepus::CArray::Create();
  root_child_slots->emplace_back(lepus::Value(std::move(slot_children)));
  root->InitializeChildSlots(lepus::Value(std::move(root_child_slots)));

  auto serialized = root->Serialize();
  EXPECT_TRUE(serialized.IsObject());
  EXPECT_EQ(serialized.GetProperty("templateKey").StdString(), "root_template");
  EXPECT_EQ(serialized.GetProperty("bundleUrl").StdString(), "root_bundle.js");
  EXPECT_FALSE(serialized.GetProperty("kind").IsString());

  auto serialized_attribute_slots = serialized.GetProperty("attributeSlots");
  EXPECT_TRUE(serialized_attribute_slots.IsArrayOrJSArray());
  ASSERT_EQ(serialized_attribute_slots.GetLength(), 2);
  EXPECT_EQ(serialized_attribute_slots.GetProperty(0).StdString(), "slot_0");
  EXPECT_EQ(serialized_attribute_slots.GetProperty(1).Number(), 42);

  auto serialized_child_slots = serialized.GetProperty("childSlots");
  EXPECT_TRUE(serialized_child_slots.IsArrayOrJSArray());
  ASSERT_EQ(serialized_child_slots.GetLength(), 1);
  auto serialized_slot_children = serialized_child_slots.GetProperty(0);
  EXPECT_TRUE(serialized_slot_children.IsArrayOrJSArray());
  ASSERT_EQ(serialized_slot_children.GetLength(), 1);

  auto serialized_child = serialized_slot_children.GetProperty(0);
  EXPECT_TRUE(serialized_child.IsObject());
  EXPECT_EQ(serialized_child.GetProperty("templateKey").StdString(),
            "child_template");
  EXPECT_EQ(serialized_child.GetProperty("bundleUrl").StdString(),
            "child_bundle.js");
  EXPECT_FALSE(serialized_child.GetProperty("kind").IsString());
  EXPECT_TRUE(
      serialized_child.GetProperty("attributeSlots").IsArrayOrJSArray());
  EXPECT_EQ(
      serialized_child.GetProperty("attributeSlots").GetProperty(0).Bool(),
      true);
  EXPECT_TRUE(serialized_child.GetProperty("childSlots").IsArrayOrJSArray());
}

TEST_P(ElementTemplateInstanceTest,
       ElementTemplateInitializationOwnsCallerSlotArrays) {
  auto child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  child->SetTypedTag(base::String("raw-text"));
  child->SetUid(lepus::Value(7));

  auto first_slot_children = lepus::CArray::Create();
  first_slot_children->emplace_back(lepus::Value(child));
  auto second_slot_children = lepus::CArray::Create();
  second_slot_children->emplace_back(lepus::Value(child));
  auto child_slots = lepus::CArray::Create();
  child_slots->emplace_back(lepus::Value(first_slot_children));
  child_slots->emplace_back(lepus::Value(second_slot_children));

  auto root = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  root->InitializeChildSlots(lepus::Value(child_slots));

  ASSERT_TRUE(first_slot_children->Erase(0, first_slot_children->size()));
  ASSERT_TRUE(second_slot_children->Erase(0, second_slot_children->size()));
  ASSERT_TRUE(child_slots->Erase(0, child_slots->size()));

  auto serialized_slots = root->Serialize().GetProperty("childSlots");
  ASSERT_TRUE(serialized_slots.IsArrayOrJSArray());
  ASSERT_EQ(serialized_slots.GetLength(), 2);
  ASSERT_TRUE(serialized_slots.GetProperty(0).IsArrayOrJSArray());
  EXPECT_EQ(serialized_slots.GetProperty(0).GetLength(), 0);
  ASSERT_TRUE(serialized_slots.GetProperty(1).IsArrayOrJSArray());
  ASSERT_EQ(serialized_slots.GetProperty(1).GetLength(), 1);
  EXPECT_EQ(serialized_slots.GetProperty(1)
                .GetProperty(0)
                .GetProperty("uid")
                .Number(),
            7);
}

TEST_P(
    ElementTemplateInstanceTest,
    ElementTemplateInitializationPreservesSlotShapesAndFiltersNonETChildren) {
  auto root = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  root->SetTemplateKey(base::String("root_template"));
  root->SetBundleUrl(base::String("root_bundle.js"));

  auto invalid_slot_children = lepus::CArray::Create();
  invalid_slot_children->emplace_back(lepus::Value(manager->CreateFiberView()));
  invalid_slot_children->emplace_back(lepus::Value(1));

  auto root_child_slots = lepus::CArray::Create();
  root_child_slots->emplace_back(
      lepus::Value(std::move(invalid_slot_children)));
  root_child_slots->emplace_back(lepus::Value("invalid_slot_shape"));
  root->InitializeChildSlots(lepus::Value(std::move(root_child_slots)));

  auto serialized = root->Serialize();
  EXPECT_TRUE(serialized.IsObject());

  auto serialized_child_slots = serialized.GetProperty("childSlots");
  EXPECT_TRUE(serialized_child_slots.IsArrayOrJSArray());
  ASSERT_EQ(serialized_child_slots.GetLength(), 2);
  EXPECT_TRUE(serialized_child_slots.GetProperty(0).IsArrayOrJSArray());
  EXPECT_EQ(serialized_child_slots.GetProperty(0).GetLength(), 0);
  EXPECT_EQ(serialized_child_slots.GetProperty(1).StdString(),
            "invalid_slot_shape");
}

TEST_P(ElementTemplateInstanceTest, SerializeTypedElementTemplate) {
  auto child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  child->SetTypedTag(base::String("raw-text"));
  child->SetUid(lepus::Value(1));

  auto slot_children = lepus::CArray::Create();
  slot_children->emplace_back(lepus::Value(child));
  auto child_slots = lepus::CArray::Create();
  child_slots->emplace_back(lepus::Value(slot_children));

  auto root = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  root->InitializeChildSlots(lepus::Value(child_slots));
  root->SetUid(lepus::Value(2));
  root->SetTypedTag(base::String("view"));
  auto attributes = lepus::Dictionary::Create();
  attributes->SetValue(base::String("data-test"), lepus::Value("root_attr"));
  root->SetAttributes(lepus::Value(attributes));

  auto serialized = root->Serialize();
  EXPECT_TRUE(serialized.IsObject());
  EXPECT_FALSE(serialized.GetProperty("templateKey").IsString());
  EXPECT_FALSE(serialized.Contains("attributeSlots"));
  EXPECT_EQ(serialized.GetProperty("tag").StdString(), "view");
  EXPECT_EQ(serialized.GetProperty("uid").Number(), 2);
  EXPECT_EQ(
      serialized.GetProperty("attributes").GetProperty("data-test").StdString(),
      "root_attr");

  auto serialized_slots = serialized.GetProperty("childSlots");
  EXPECT_TRUE(serialized_slots.IsArrayOrJSArray());
  ASSERT_EQ(serialized_slots.GetLength(), 1);
  auto serialized_child = serialized_slots.GetProperty(0).GetProperty(0);
  EXPECT_EQ(serialized_child.GetProperty("tag").StdString(), "raw-text");
  EXPECT_EQ(serialized_child.GetProperty("uid").Number(), 1);
}

TEST_P(ElementTemplateInstanceTest,
       ElementTemplateUidPreservesRuntimeNumberValues) {
  auto instance = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  instance->SetTypedTag(base::String("view"));

  instance->SetUid(lepus::Value(1.5));
  EXPECT_EQ(instance->Serialize().GetProperty("uid").Number(), 1.5);

  instance->SetUid(lepus::Value(std::numeric_limits<double>::quiet_NaN()));
  EXPECT_TRUE(std::isnan(instance->Serialize().GetProperty("uid").Number()));
}

TEST_P(ElementTemplateInstanceTest,
       MovingMaterializedChildToSparseMountPointHoleDetachesSource) {
  auto default_entry = std::make_shared<TemplateEntry>();
  default_entry->SetName(DEFAULT_ENTRY_NAME);
  tasm->template_entries_[DEFAULT_ENTRY_NAME] = default_entry;

  auto template_info = std::make_shared<ElementTemplateInfo>();
  template_info->exist_ = true;
  template_info->key_ = "sparse_slot";
  auto root_info = ElementInfo();
  root_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  auto child_slot_info = ElementInfo();
  child_slot_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_SLOT;
  child_slot_info.slot_index_ = 2;
  root_info.children_.emplace_back(std::move(child_slot_info));
  template_info->elements_.emplace_back(std::move(root_info));
  default_entry->template_bundle_.element_template_infos_["sparse_slot"] =
      std::move(template_info);

  auto child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  child->SetTypedTag(base::String("raw-text"));
  auto source = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  source->SetTypedTag(base::String("view"));
  source->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());
  auto source_root = source->GetRoot();
  auto child_root = child->PeekMaterializedRoot();
  ASSERT_NE(source_root, nullptr);
  ASSERT_NE(child_root, nullptr);
  ASSERT_EQ(child_root->parent(), source_root.get());

  auto destination = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  destination->SetTASM(tasm.get());
  destination->SetBundleUrl(base::String(DEFAULT_ENTRY_NAME));
  destination->SetTemplateKey(base::String("sparse_slot"));
  ASSERT_NE(destination->GetRoot(), nullptr);

  destination->InsertNodeIntoChildSlot(1, lepus::Value(child), lepus::Value());

  EXPECT_EQ(child_root->parent(), nullptr);
  EXPECT_TRUE(source_root->children().empty());
  EXPECT_EQ(destination->Serialize()
                .GetProperty("childSlots")
                .GetProperty(1)
                .GetLength(),
            1);

  destination->RemoveNodeFromChildSlot(1, lepus::Value(child));

  EXPECT_EQ(child_root->parent(), nullptr);
  EXPECT_EQ(destination->Serialize()
                .GetProperty("childSlots")
                .GetProperty(1)
                .GetLength(),
            0);
}

TEST_P(ElementTemplateInstanceTest,
       MaterializedElementTemplatesBoundPartsAndTemplateScopeClones) {
  auto part = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  part->SetTypedTag(base::String("view"));
  part->SetUid(lepus::Value(3));

  auto inner = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  inner->SetTypedTag(base::String("view"));
  inner->SetUid(lepus::Value(4));
  inner->InsertNodeIntoChildSlot(0, lepus::Value(part), lepus::Value());

  auto page = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  page->SetTASM(tasm.get());
  page->SetTypedTag(base::String("page"));
  page->SetUid(lepus::Value(0));
  page->InsertNodeIntoChildSlot(0, lepus::Value(inner), lepus::Value());

  auto page_root = page->GetRoot();
  ASSERT_NE(page_root, nullptr);
  auto inner_root = inner->PeekMaterializedRoot();
  auto part_root = part->PeekMaterializedRoot();
  ASSERT_NE(inner_root, nullptr);
  ASSERT_NE(part_root, nullptr);
  ASSERT_TRUE(page_root->IsTemplateElement());
  ASSERT_TRUE(inner_root->IsTemplateElement());
  ASSERT_TRUE(part_root->IsTemplateElement());
  part_root->MarkPartElement(base::String("inner-part"));

  auto page_parts = TreeResolver::GetTemplateParts(page_root);
  EXPECT_FALSE(page_parts->GetValueOrNull("inner-part").has_value());
  auto inner_parts = TreeResolver::GetTemplateParts(inner_root);
  auto inner_part = inner_parts->GetValueOrNull("inner-part");
  ASSERT_TRUE(inner_part.has_value());
  ASSERT_TRUE(inner_part->IsRefCounted());
  EXPECT_EQ(inner_part->RefCounted().get(), part_root.get());

  auto scope_clone = TreeResolver::CloneElements(
      page_root, tasm->style_sheet_manager(DEFAULT_ENTRY_NAME), false,
      TreeResolver::CloningDepth::kTemplateScope);
  ASSERT_NE(scope_clone, nullptr);
  EXPECT_TRUE(scope_clone->children().empty());
}

TEST_P(ElementTemplateInstanceTest,
       DetachedMaterializedElementTemplateUpdatesAndReattachesDirectly) {
  auto initial_attributes = lepus::Dictionary::Create();
  initial_attributes->SetValue(base::String("data-state"),
                               lepus::Value("initial"));
  auto child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  child->SetTypedTag(base::String("view"));
  child->SetUid(lepus::Value(1));
  child->SetAttributes(lepus::Value(initial_attributes));
  auto parent = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  parent->SetTypedTag(base::String("view"));
  parent->SetUid(lepus::Value(5));
  parent->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());
  auto page = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  page->SetTASM(tasm.get());
  page->SetTypedTag(base::String("page"));
  page->SetUid(lepus::Value(0));
  page->InsertNodeIntoChildSlot(0, lepus::Value(parent), lepus::Value());

  auto page_root = page->GetRoot();
  ASSERT_NE(page_root, nullptr);
  auto parent_root = parent->PeekMaterializedRoot();
  auto child_root = child->PeekMaterializedRoot();
  ASSERT_NE(parent_root, nullptr);
  ASSERT_NE(child_root, nullptr);
  ASSERT_EQ(DatasetValue(child_root.get(), "state")->StdString(), "initial");

  parent->RemoveNodeFromChildSlot(0, lepus::Value(child));
  ASSERT_EQ(child_root->parent(), nullptr);

  auto updated_attributes = lepus::Dictionary::Create();
  updated_attributes->SetValue(base::String("data-state"),
                               lepus::Value("reattached"));
  child->SetAttributes(lepus::Value(updated_attributes));
  ASSERT_EQ(DatasetValue(child_root.get(), "state")->StdString(), "reattached");

  parent->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());

  ASSERT_EQ(child_root->parent(), parent_root.get());
  ASSERT_NE(DatasetValue(child_root.get(), "state"), nullptr);
  EXPECT_EQ(DatasetValue(child_root.get(), "state")->StdString(), "reattached");
}

TEST_P(ElementTemplateInstanceTest,
       TypedPageRemoveAndInsertExposeBothDirectMutations) {
  auto observer = std::make_shared<RecordingInspectorElementObserver>();
  manager->SetInspectorElementObserver(observer);
  manager->dom_tree_enabled_ = true;

  auto child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  child->SetTypedTag(base::String("view"));
  child->SetUid(lepus::Value(1));

  auto page = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  page->SetTASM(tasm.get());
  page->SetTypedTag(base::String("page"));
  page->SetUid(lepus::Value(0));
  page->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());

  auto page_root = page->GetRoot();
  ASSERT_NE(page_root, nullptr);
  auto child_root = child->PeekMaterializedRoot();
  ASSERT_NE(child_root, nullptr);
  ASSERT_EQ(page_root->children().size(), 1u);
  EXPECT_EQ(page_root->children()[0].get(), child_root.get());

  observer->removed_nodes.clear();
  observer->removed_node_parents.clear();
  observer->added_nodes.clear();
  observer->added_node_parents.clear();

  page->RemoveNodeFromChildSlot(0, lepus::Value(child));
  page->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());

  ASSERT_EQ(page_root->children().size(), 1u);
  EXPECT_EQ(page_root->children()[0].get(), child_root.get());
  if (ENABLE_INSPECTOR) {
    ASSERT_EQ(observer->removed_nodes.size(), 1u);
    EXPECT_EQ(observer->removed_nodes[0], child_root.get());
    EXPECT_EQ(observer->removed_node_parents[0], page_root.get());
    ASSERT_EQ(observer->added_nodes.size(), 1u);
    EXPECT_EQ(observer->added_nodes[0], child_root.get());
    EXPECT_EQ(observer->added_node_parents[0], page_root.get());
  }
}

TEST_P(ElementTemplateInstanceTest,
       TypedElementTemplateAppliesAttributesAsSpread) {
  auto root = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  root->SetTypedTag(base::String("view"));

  auto initial_attributes = lepus::Dictionary::Create();
  initial_attributes->SetValue(base::String("data-test"),
                               lepus::Value("before"));
  initial_attributes->SetValue(base::String("data-stale"),
                               lepus::Value("stale"));
  root->SetAttributes(lepus::Value(initial_attributes));
  EXPECT_EQ(root->PeekMaterializedRoot(), nullptr);

  auto updated_attributes = lepus::Dictionary::Create();
  updated_attributes->SetValue(base::String("data-test"),
                               lepus::Value("after"));
  updated_attributes->SetValue(base::String("data-added"),
                               lepus::Value("added"));
  updated_attributes->SetValue(base::String("bindtap"), lepus::Value("onTap"));
  root->SetAttributes(lepus::Value(updated_attributes));
  EXPECT_EQ(root->PeekMaterializedRoot(), nullptr);

  auto serialized_before_resolve = root->Serialize();
  EXPECT_EQ(serialized_before_resolve.GetProperty("attributes")
                .GetProperty("data-test")
                .StdString(),
            "after");
  EXPECT_EQ(serialized_before_resolve.GetProperty("attributes")
                .GetProperty("data-added")
                .StdString(),
            "added");
  EXPECT_FALSE(serialized_before_resolve.GetProperty("attributes")
                   .Contains(base::String("data-stale")));

  auto resolved = root->GetRoot();
  ASSERT_NE(resolved, nullptr);
  auto* test_data = DatasetValue(resolved.get(), "test");
  ASSERT_NE(test_data, nullptr);
  EXPECT_EQ(test_data->StdString(), "after");
  auto* added_data = DatasetValue(resolved.get(), "added");
  ASSERT_NE(added_data, nullptr);
  EXPECT_EQ(added_data->StdString(), "added");
  EXPECT_EQ(DatasetValue(resolved.get(), "stale"), nullptr);
  EXPECT_EQ(resolved->data_model_->attributes().count("data-test"), 0u);
  EXPECT_EQ(resolved->event_map().count("tap"), 1u);

  auto reset_attributes = lepus::Dictionary::Create();
  reset_attributes->SetValue(base::String("data-added"),
                             lepus::Value("updated"));
  root->SetAttributeSlot(0, lepus::Value(reset_attributes));

  EXPECT_EQ(DatasetValue(resolved.get(), "test"), nullptr);
  added_data = DatasetValue(resolved.get(), "added");
  ASSERT_NE(added_data, nullptr);
  EXPECT_EQ(added_data->StdString(), "updated");
  EXPECT_EQ(resolved->event_map().count("tap"), 0u);

  root->SetAttributes(lepus::Value(lepus::Dictionary::Create()));
  EXPECT_EQ(DatasetValue(resolved.get(), "added"), nullptr);
  EXPECT_TRUE(root->Serialize().GetProperty("attributes").IsEmpty());

  root->SetAttributes(lepus::Value(updated_attributes));
  root->SetAttributes(lepus::Value());
  EXPECT_EQ(DatasetValue(resolved.get(), "test"), nullptr);
  EXPECT_EQ(DatasetValue(resolved.get(), "added"), nullptr);
  EXPECT_EQ(resolved->event_map().count("tap"), 0u);
  EXPECT_FALSE(root->Serialize().Contains("attributes"));
}

TEST_P(ElementTemplateInstanceTest,
       ElementTemplateEntryPointsUseBaselineStoragePolicy) {
  auto nested = lepus::Dictionary::Create();
  nested->SetValue(base::String("value"), lepus::Value("before"));

  auto attributes = lepus::Dictionary::Create();
  attributes->SetValue(base::String("payload"), lepus::Value(nested));
  auto options = lepus::Dictionary::Create();
  options->SetValue(base::String("payload"), lepus::Value(nested));
  auto attribute_slots = lepus::CArray::Create();
  attribute_slots->emplace_back(lepus::Value(nested));

  auto typed = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  typed->SetTypedTag(base::String("view"));
  typed->SetAttributes(lepus::Value(attributes));
  typed->SetOptions(lepus::Value(options));

  auto compiled = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  compiled->SetTemplateKey(base::String("template"));
  compiled->SetAttributeSlots(lepus::Value(attribute_slots));
  compiled->SetAttributeSlot(1, lepus::Value(nested));

  nested->SetValue(base::String("value"), lepus::Value("after"));
  attributes->SetValue(base::String("late"), lepus::Value(true));
  options->SetValue(base::String("late"), lepus::Value(true));
  attribute_slots->set(0, lepus::Value("after"));

  auto typed_serialized = typed->Serialize();
  EXPECT_EQ(typed_serialized.GetProperty("attributes")
                .GetProperty("payload")
                .GetProperty("value")
                .StdString(),
            "before");
  EXPECT_FALSE(typed_serialized.GetProperty("attributes").Contains("late"));
  EXPECT_EQ(typed_serialized.GetProperty("options")
                .GetProperty("payload")
                .GetProperty("value")
                .StdString(),
            "after");
  EXPECT_TRUE(typed_serialized.GetProperty("options").Contains("late"));

  auto serialized_slots = compiled->Serialize().GetProperty("attributeSlots");
  EXPECT_EQ(serialized_slots.GetProperty(0).GetProperty("value").StdString(),
            "before");
  EXPECT_EQ(serialized_slots.GetProperty(1).GetProperty("value").StdString(),
            "before");
}

TEST_P(ElementTemplateInstanceTest,
       ElementTemplateInstanceMaterializesCompiledRoot) {
  auto default_entry = std::make_shared<TemplateEntry>();
  default_entry->SetName(DEFAULT_ENTRY_NAME);
  tasm->template_entries_[DEFAULT_ENTRY_NAME] = default_entry;

  auto template_info = std::make_shared<ElementTemplateInfo>();
  template_info->exist_ = true;
  template_info->key_ = "root_template";

  auto root_info = ElementInfo();
  root_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  root_info.attributes_ =
      std::make_shared<const TemplateAttributes>(TemplateAttributes{
          Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC, base::String("data-test"),
                    lepus::Value(), 0}});

  auto slot_info = ElementInfo();
  slot_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_SLOT;
  slot_info.slot_index_ = 0;
  root_info.children_.emplace_back(std::move(slot_info));

  auto sentinel_info = ElementInfo();
  sentinel_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  sentinel_info.attrs_[base::String("id")] = lepus::Value("sentinel");
  root_info.children_.emplace_back(std::move(sentinel_info));

  template_info->elements_.emplace_back(std::move(root_info));
  default_entry->template_bundle_.element_template_infos_["root_template"] =
      std::move(template_info);

  auto child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  child->SetTypedTag(base::String("raw-text"));
  child->SetUid(lepus::Value(1));

  auto slot_children = lepus::CArray::Create();
  slot_children->emplace_back(lepus::Value(child));
  auto child_slots = lepus::CArray::Create();
  child_slots->emplace_back(lepus::Value(slot_children));

  auto attribute_slots = lepus::CArray::Create();
  attribute_slots->emplace_back(lepus::Value("compiled-value"));

  auto root = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  root->SetTASM(tasm.get());
  root->SetBundleUrl(base::String(DEFAULT_ENTRY_NAME));
  root->SetTemplateKey(base::String("root_template"));
  root->SetAttributeSlots(lepus::Value(attribute_slots));
  root->InitializeChildSlots(lepus::Value(child_slots));

  EXPECT_EQ(root->PeekMaterializedRoot(), nullptr);

  auto resolved = root->GetRoot();
  ASSERT_NE(resolved, nullptr);
  EXPECT_TRUE(resolved->is_view());
  EXPECT_TRUE(resolved->IsTemplateElement());
  auto* test_data = DatasetValue(resolved.get(), "test");
  ASSERT_NE(test_data, nullptr);
  EXPECT_EQ(test_data->StdString(), "compiled-value");

  auto child_root = child->PeekMaterializedRoot();
  ASSERT_NE(child_root, nullptr);
  ASSERT_EQ(resolved->children().size(), 2u);
  EXPECT_EQ(resolved->children()[0].get(), child_root.get());
  EXPECT_TRUE(child_root->is_raw_text());
  EXPECT_TRUE(child_root->IsTemplateElement());
  auto* sentinel = static_cast<Element*>(resolved->children()[1].get());
  ASSERT_NE(sentinel, nullptr);
  EXPECT_TRUE(sentinel->is_view());

  auto serialized = root->Serialize();
  EXPECT_EQ(serialized.GetProperty("childSlots")
                .GetProperty(0)
                .GetProperty(0)
                .GetProperty("uid")
                .Number(),
            1);
}

TEST_P(ElementTemplateInstanceTest,
       ElementTemplateMaterializedUpdatesApplyDirectly) {
  auto page = manager->CreateFiberPage("page", 0);
  manager->SetFiberPageElement(page);

  auto default_entry = std::make_shared<TemplateEntry>();
  default_entry->SetName(DEFAULT_ENTRY_NAME);
  tasm->template_entries_[DEFAULT_ENTRY_NAME] = default_entry;

  auto template_info = std::make_shared<ElementTemplateInfo>();
  template_info->exist_ = true;
  template_info->key_ = "root_template";

  auto root_info = ElementInfo();
  root_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  root_info.attributes_ =
      std::make_shared<const TemplateAttributes>(TemplateAttributes{
          Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC, base::String("data-test"),
                    lepus::Value(), 0}});

  auto slot_info = ElementInfo();
  slot_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_SLOT;
  slot_info.slot_index_ = 0;
  root_info.children_.emplace_back(std::move(slot_info));

  auto sentinel_info = ElementInfo();
  sentinel_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  sentinel_info.attrs_[base::String("id")] = lepus::Value("sentinel");
  root_info.children_.emplace_back(std::move(sentinel_info));

  template_info->elements_.emplace_back(std::move(root_info));
  default_entry->template_bundle_.element_template_infos_["root_template"] =
      std::move(template_info);

  auto first = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  first->SetTypedTag(base::String("raw-text"));
  first->SetUid(lepus::Value(9));

  auto slot_children = lepus::CArray::Create();
  slot_children->emplace_back(lepus::Value(first));
  auto child_slots = lepus::CArray::Create();
  child_slots->emplace_back(lepus::Value(slot_children));

  auto attribute_slots = lepus::CArray::Create();
  attribute_slots->emplace_back(lepus::Value("initial-value"));

  auto root = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  root->SetTASM(tasm.get());
  root->SetBundleUrl(base::String(DEFAULT_ENTRY_NAME));
  root->SetTemplateKey(base::String("root_template"));
  root->SetAttributeSlots(lepus::Value(attribute_slots));
  root->InitializeChildSlots(lepus::Value(child_slots));

  auto resolved = root->GetRoot();
  ASSERT_NE(resolved, nullptr);
  auto first_root = first->PeekMaterializedRoot();
  ASSERT_NE(first_root, nullptr);
  ASSERT_EQ(resolved->children().size(), 2u);
  EXPECT_EQ(resolved->children()[0].get(), first_root.get());
  auto* test_data = DatasetValue(resolved.get(), "test");
  ASSERT_NE(test_data, nullptr);
  EXPECT_EQ(test_data->StdString(), "initial-value");

  auto second = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  second->SetTypedTag(base::String("raw-text"));
  second->SetUid(lepus::Value(10));
  auto third = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  third->SetTypedTag(base::String("raw-text"));
  third->SetUid(lepus::Value(11));
  auto fourth = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  fourth->SetTypedTag(base::String("raw-text"));
  fourth->SetUid(lepus::Value(12));

  root->SetAttributeSlot(0, lepus::Value("updated-value"));
  root->InsertNodeIntoChildSlot(0, lepus::Value(second), lepus::Value(first));
  root->InsertNodeIntoChildSlot(0, lepus::Value(third), lepus::Value(first));
  root->RemoveNodeFromChildSlot(0, lepus::Value(first));
  root->RemoveNodeFromChildSlot(0, lepus::Value(second));
  root->InsertNodeIntoChildSlot(0, lepus::Value(fourth), lepus::Value(third));

  EXPECT_FALSE(root->HasPendingChildMounts());
  test_data = DatasetValue(resolved.get(), "test");
  ASSERT_NE(test_data, nullptr);
  EXPECT_EQ(test_data->StdString(), "updated-value");
  auto fourth_root = fourth->PeekMaterializedRoot();
  ASSERT_NE(fourth_root, nullptr);
  auto third_root = third->PeekMaterializedRoot();
  ASSERT_NE(third_root, nullptr);
  ASSERT_EQ(resolved->children().size(), 3u);
  EXPECT_EQ(resolved->children()[0].get(), fourth_root.get());
  EXPECT_EQ(resolved->children()[1].get(), third_root.get());
  EXPECT_TRUE(fourth_root->is_raw_text());
  EXPECT_TRUE(fourth_root->IsTemplateElement());
  EXPECT_TRUE(third_root->is_raw_text());
  EXPECT_TRUE(third_root->IsTemplateElement());
  EXPECT_EQ(first_root->parent(), nullptr);
  auto second_root = second->PeekMaterializedRoot();
  ASSERT_NE(second_root, nullptr);
  EXPECT_EQ(second_root->parent(), nullptr);

  auto serialized = root->Serialize();
  auto serialized_slot_children =
      serialized.GetProperty("childSlots").GetProperty(0);
  ASSERT_TRUE(serialized_slot_children.IsArrayOrJSArray());
  ASSERT_EQ(serialized_slot_children.GetLength(), 2);
  EXPECT_EQ(serialized_slot_children.GetProperty(0).GetProperty("uid").Number(),
            12);
  EXPECT_EQ(serialized_slot_children.GetProperty(1).GetProperty("uid").Number(),
            11);
}

TEST_P(ElementTemplateInstanceTest,
       ElementTemplateInsertNodeIntoChildSlotKeepsOtherSlots) {
  auto root = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  root->SetTemplateKey(base::String("root_template"));

  auto child_in_other_slot = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  child_in_other_slot->SetTemplateKey(base::String("other_template"));
  auto child_to_insert = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  child_to_insert->SetTemplateKey(base::String("inserted_template"));
  auto ref_node = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  ref_node->SetTemplateKey(base::String("ref_template"));

  auto first_slot_children = lepus::CArray::Create();
  first_slot_children->emplace_back(lepus::Value(child_in_other_slot));
  auto second_slot_children = lepus::CArray::Create();
  second_slot_children->emplace_back(lepus::Value(ref_node));
  auto child_slots = lepus::CArray::Create();
  child_slots->emplace_back(lepus::Value(first_slot_children));
  child_slots->emplace_back(lepus::Value(second_slot_children));
  root->InitializeChildSlots(lepus::Value(child_slots));

  root->InsertNodeIntoChildSlot(1, lepus::Value(child_to_insert),
                                lepus::Value(ref_node));

  auto serialized = root->Serialize();
  auto serialized_slots = serialized.GetProperty("childSlots");
  ASSERT_TRUE(serialized_slots.IsArrayOrJSArray());
  auto first_serialized_slot = serialized_slots.GetProperty(0);
  ASSERT_TRUE(first_serialized_slot.IsArrayOrJSArray());
  ASSERT_EQ(first_serialized_slot.GetLength(), 1);
  EXPECT_EQ(first_serialized_slot.GetProperty(0)
                .GetProperty("templateKey")
                .StdString(),
            "other_template");

  auto second_serialized_slot = serialized_slots.GetProperty(1);
  ASSERT_TRUE(second_serialized_slot.IsArrayOrJSArray());
  ASSERT_EQ(second_serialized_slot.GetLength(), 2);
  EXPECT_EQ(second_serialized_slot.GetProperty(0)
                .GetProperty("templateKey")
                .StdString(),
            "inserted_template");
  EXPECT_EQ(second_serialized_slot.GetProperty(1)
                .GetProperty("templateKey")
                .StdString(),
            "ref_template");
}

TEST_P(ElementTemplateInstanceTest,
       ElementTemplateInsertMovesAcrossSlotsAndParents) {
  auto child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  child->SetTemplateKey(base::String("child_template"));
  auto first_parent = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  first_parent->SetTemplateKey(base::String("first_parent"));
  auto second_parent = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  second_parent->SetTemplateKey(base::String("second_parent"));

  first_parent->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());
  first_parent->InsertNodeIntoChildSlot(1, lepus::Value(child), lepus::Value());

  auto first_parent_slots = first_parent->Serialize().GetProperty("childSlots");
  auto first_slot = first_parent_slots.GetProperty(0);
  auto second_slot = first_parent_slots.GetProperty(1);
  ASSERT_TRUE(first_slot.IsArrayOrJSArray());
  EXPECT_EQ(first_slot.GetLength(), 0);
  ASSERT_TRUE(second_slot.IsArrayOrJSArray());
  ASSERT_EQ(second_slot.GetLength(), 1);
  EXPECT_EQ(second_slot.GetProperty(0).GetProperty("templateKey").StdString(),
            "child_template");

  second_parent->InsertNodeIntoChildSlot(0, lepus::Value(child),
                                         lepus::Value());

  second_slot =
      first_parent->Serialize().GetProperty("childSlots").GetProperty(1);
  auto moved_slot =
      second_parent->Serialize().GetProperty("childSlots").GetProperty(0);
  ASSERT_TRUE(second_slot.IsArrayOrJSArray());
  EXPECT_EQ(second_slot.GetLength(), 0);
  ASSERT_TRUE(moved_slot.IsArrayOrJSArray());
  ASSERT_EQ(moved_slot.GetLength(), 1);
  EXPECT_EQ(moved_slot.GetProperty(0).GetProperty("templateKey").StdString(),
            "child_template");
}

TEST_P(ElementTemplateInstanceTest,
       ElementTemplateSameSlotMovesConvergeBeforeAndAfterMaterialization) {
  auto first = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  first->SetTypedTag(base::String("raw-text"));
  first->SetUid(lepus::Value(9));
  auto second = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  second->SetTypedTag(base::String("raw-text"));
  second->SetUid(lepus::Value(10));
  auto third = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  third->SetTypedTag(base::String("raw-text"));
  third->SetUid(lepus::Value(11));

  auto parent = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  parent->SetTypedTag(base::String("view"));
  parent->SetUid(lepus::Value(5));
  parent->InsertNodeIntoChildSlot(0, lepus::Value(first), lepus::Value());
  parent->InsertNodeIntoChildSlot(0, lepus::Value(second), lepus::Value());
  parent->InsertNodeIntoChildSlot(0, lepus::Value(third), lepus::Value());

  parent->InsertNodeIntoChildSlot(0, lepus::Value(third), lepus::Value(first));
  parent->InsertNodeIntoChildSlot(0, lepus::Value(first), lepus::Value());
  EXPECT_EQ(parent->PeekMaterializedRoot(), nullptr);

  auto serialized_slot =
      parent->Serialize().GetProperty("childSlots").GetProperty(0);
  ASSERT_EQ(serialized_slot.GetLength(), 3);
  EXPECT_EQ(serialized_slot.GetProperty(0).GetProperty("uid").Number(), 11);
  EXPECT_EQ(serialized_slot.GetProperty(1).GetProperty("uid").Number(), 10);
  EXPECT_EQ(serialized_slot.GetProperty(2).GetProperty("uid").Number(), 9);

  auto page = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  page->SetTASM(tasm.get());
  page->SetTypedTag(base::String("page"));
  page->SetUid(lepus::Value(0));
  page->InsertNodeIntoChildSlot(0, lepus::Value(parent), lepus::Value());

  auto page_root = page->GetRoot();
  ASSERT_NE(page_root, nullptr);
  auto parent_root = parent->PeekMaterializedRoot();
  auto first_root = first->PeekMaterializedRoot();
  auto second_root = second->PeekMaterializedRoot();
  auto third_root = third->PeekMaterializedRoot();
  ASSERT_NE(parent_root, nullptr);
  ASSERT_NE(first_root, nullptr);
  ASSERT_NE(second_root, nullptr);
  ASSERT_NE(third_root, nullptr);
  ASSERT_EQ(parent_root->children().size(), 3u);
  EXPECT_EQ(parent_root->children()[0].get(), third_root.get());
  EXPECT_EQ(parent_root->children()[1].get(), second_root.get());
  EXPECT_EQ(parent_root->children()[2].get(), first_root.get());

  parent->InsertNodeIntoChildSlot(0, lepus::Value(first), lepus::Value(third));
  parent->InsertNodeIntoChildSlot(0, lepus::Value(second), lepus::Value(first));

  ASSERT_EQ(parent_root->children().size(), 3u);
  EXPECT_EQ(parent_root->children()[0].get(), second_root.get());
  EXPECT_EQ(parent_root->children()[1].get(), first_root.get());
  EXPECT_EQ(parent_root->children()[2].get(), third_root.get());

  serialized_slot =
      parent->Serialize().GetProperty("childSlots").GetProperty(0);
  ASSERT_EQ(serialized_slot.GetLength(), 3);
  EXPECT_EQ(serialized_slot.GetProperty(0).GetProperty("uid").Number(), 10);
  EXPECT_EQ(serialized_slot.GetProperty(1).GetProperty("uid").Number(), 9);
  EXPECT_EQ(serialized_slot.GetProperty(2).GetProperty("uid").Number(), 11);

  auto before_self_reference = parent->Serialize();
  parent->InsertNodeIntoChildSlot(0, lepus::Value(first), lepus::Value(first));
  EXPECT_FALSE(parent->HasPendingChildMounts());
  EXPECT_EQ(parent->Serialize(), before_self_reference);
  ASSERT_EQ(parent_root->children().size(), 3u);
  EXPECT_EQ(parent_root->children()[0].get(), second_root.get());
  EXPECT_EQ(parent_root->children()[1].get(), first_root.get());
  EXPECT_EQ(parent_root->children()[2].get(), third_root.get());
}

TEST_P(
    ElementTemplateInstanceTest,
    ElementTemplateInitializationMovesOwnershipAndClearsParentOnDestruction) {
  auto child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  child->SetTemplateKey(base::String("child_template"));
  auto first_parent = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  first_parent->SetTemplateKey(base::String("first_parent"));

  auto first_children = lepus::CArray::Create();
  first_children->emplace_back(lepus::Value(child));
  auto first_slots = lepus::CArray::Create();
  first_slots->emplace_back(lepus::Value(first_children));
  first_parent->InitializeChildSlots(lepus::Value(first_slots));
  EXPECT_EQ(first_parent->Serialize()
                .GetProperty("childSlots")
                .GetProperty(0)
                .GetProperty(0)
                .GetProperty("templateKey")
                .StdString(),
            "child_template");

  auto second_parent = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  second_parent->SetTemplateKey(base::String("second_parent"));
  auto second_children = lepus::CArray::Create();
  second_children->emplace_back(lepus::Value(child));
  auto second_slots = lepus::CArray::Create();
  second_slots->emplace_back(lepus::Value(second_children));
  second_parent->InitializeChildSlots(lepus::Value(second_slots));

  auto detached_slot =
      first_parent->Serialize().GetProperty("childSlots").GetProperty(0);
  ASSERT_TRUE(detached_slot.IsArrayOrJSArray());
  EXPECT_EQ(detached_slot.GetLength(), 0);
  EXPECT_EQ(second_parent->Serialize()
                .GetProperty("childSlots")
                .GetProperty(0)
                .GetProperty(0)
                .GetProperty("templateKey")
                .StdString(),
            "child_template");

  second_parent = nullptr;
  auto third_parent = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  third_parent->SetTemplateKey(base::String("third_parent"));
  third_parent->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());
  EXPECT_EQ(third_parent->Serialize()
                .GetProperty("childSlots")
                .GetProperty(0)
                .GetProperty(0)
                .GetProperty("templateKey")
                .StdString(),
            "child_template");
}

TEST_P(ElementTemplateInstanceTest,
       ElementTemplateInitializationLeavesDuplicateChildAtLastPosition) {
  auto moving_child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  moving_child->SetTemplateKey(base::String("moving_child"));
  auto first_parent = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  first_parent->SetTemplateKey(base::String("first_parent"));
  auto second_parent = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  second_parent->SetTemplateKey(base::String("second_parent"));

  auto first_children = lepus::CArray::Create();
  first_children->emplace_back(lepus::Value(moving_child));
  auto first_slots = lepus::CArray::Create();
  first_slots->emplace_back(lepus::Value(first_children));
  first_parent->InitializeChildSlots(lepus::Value(first_slots));

  auto duplicate_children = lepus::CArray::Create();
  duplicate_children->emplace_back(lepus::Value(moving_child));
  auto duplicate_children_other_slot = lepus::CArray::Create();
  duplicate_children_other_slot->emplace_back(lepus::Value(moving_child));
  auto duplicate_slots = lepus::CArray::Create();
  duplicate_slots->emplace_back(lepus::Value(duplicate_children));
  duplicate_slots->emplace_back(lepus::Value(duplicate_children_other_slot));

  second_parent->InitializeChildSlots(lepus::Value(duplicate_slots));
  auto first_slot =
      first_parent->Serialize().GetProperty("childSlots").GetProperty(0);
  auto second_slots = second_parent->Serialize().GetProperty("childSlots");
  auto second_first_slot = second_slots.GetProperty(0);
  auto second_last_slot = second_slots.GetProperty(1);
  ASSERT_TRUE(first_slot.IsArrayOrJSArray());
  ASSERT_TRUE(second_first_slot.IsArrayOrJSArray());
  ASSERT_TRUE(second_last_slot.IsArrayOrJSArray());
  EXPECT_EQ(first_slot.GetLength(), 0);
  EXPECT_EQ(second_first_slot.GetLength(), 0);
  ASSERT_EQ(second_last_slot.GetLength(), 1);
  EXPECT_EQ(
      second_last_slot.GetProperty(0).GetProperty("templateKey").StdString(),
      "moving_child");
}

TEST_P(ElementTemplateInstanceTest,
       ElementTemplateInitializationAppliesNestedOwnershipMovesInOrder) {
  auto nested_child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  nested_child->SetTemplateKey(base::String("nested_child"));
  auto nested_parent = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  nested_parent->SetTemplateKey(base::String("nested_parent"));
  nested_parent->InsertNodeIntoChildSlot(0, lepus::Value(nested_child),
                                         lepus::Value());

  auto target = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  target->SetTemplateKey(base::String("target"));
  auto proposed_children = lepus::CArray::Create();
  proposed_children->emplace_back(lepus::Value(nested_parent));
  proposed_children->emplace_back(lepus::Value(nested_child));
  auto proposed_slots = lepus::CArray::Create();
  proposed_slots->emplace_back(lepus::Value(std::move(proposed_children)));

  target->InitializeChildSlots(lepus::Value(proposed_slots));
  auto target_children =
      target->Serialize().GetProperty("childSlots").GetProperty(0);
  ASSERT_TRUE(target_children.IsArrayOrJSArray());
  ASSERT_EQ(target_children.GetLength(), 2);
  EXPECT_EQ(
      target_children.GetProperty(0).GetProperty("templateKey").StdString(),
      "nested_parent");
  EXPECT_EQ(
      target_children.GetProperty(1).GetProperty("templateKey").StdString(),
      "nested_child");
  EXPECT_EQ(nested_parent->Serialize()
                .GetProperty("childSlots")
                .GetProperty(0)
                .GetLength(),
            0);
}

TEST_P(ElementTemplateInstanceTest,
       ElementTemplateAdjacentChildSlotsPreserveDirectOrder) {
  auto default_entry = std::make_shared<TemplateEntry>();
  default_entry->SetName(DEFAULT_ENTRY_NAME);
  tasm->template_entries_[DEFAULT_ENTRY_NAME] = default_entry;

  auto template_info = std::make_shared<ElementTemplateInfo>();
  template_info->exist_ = true;
  template_info->key_ = "adjacent_slots";
  auto root_info = ElementInfo();
  root_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  auto first_slot_info = ElementInfo();
  first_slot_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_SLOT;
  first_slot_info.slot_index_ = 0;
  root_info.children_.emplace_back(std::move(first_slot_info));
  auto second_slot_info = ElementInfo();
  second_slot_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_SLOT;
  second_slot_info.slot_index_ = 1;
  root_info.children_.emplace_back(std::move(second_slot_info));
  auto sentinel_info = ElementInfo();
  sentinel_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  root_info.children_.emplace_back(std::move(sentinel_info));
  template_info->elements_.emplace_back(std::move(root_info));
  default_entry->template_bundle_.element_template_infos_["adjacent_slots"] =
      std::move(template_info);

  auto first = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  first->SetTypedTag(base::String("view"));
  auto second = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  second->SetTypedTag(base::String("view"));
  auto third = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  third->SetTypedTag(base::String("view"));
  auto first_slot_children = lepus::CArray::Create();
  first_slot_children->emplace_back(lepus::Value(first));
  auto second_slot_children = lepus::CArray::Create();
  second_slot_children->emplace_back(lepus::Value(second));
  auto child_slots = lepus::CArray::Create();
  child_slots->emplace_back(lepus::Value(first_slot_children));
  child_slots->emplace_back(lepus::Value(second_slot_children));

  auto root = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  root->SetTASM(tasm.get());
  root->SetBundleUrl(base::String(DEFAULT_ENTRY_NAME));
  root->SetTemplateKey(base::String("adjacent_slots"));
  root->InitializeChildSlots(lepus::Value(child_slots));
  auto resolved = root->GetRoot();
  auto first_root = first->PeekMaterializedRoot();
  auto second_root = second->PeekMaterializedRoot();
  ASSERT_NE(resolved, nullptr);
  ASSERT_NE(first_root, nullptr);
  ASSERT_NE(second_root, nullptr);
  ASSERT_EQ(resolved->children().size(), 3u);
  EXPECT_EQ(resolved->children()[0].get(), first_root.get());
  EXPECT_EQ(resolved->children()[1].get(), second_root.get());

  root->InsertNodeIntoChildSlot(0, lepus::Value(third), lepus::Value());
  auto third_root = third->PeekMaterializedRoot();
  ASSERT_NE(third_root, nullptr);
  ASSERT_EQ(resolved->children().size(), 4u);
  EXPECT_EQ(resolved->children()[0].get(), first_root.get());
  EXPECT_EQ(resolved->children()[1].get(), third_root.get());
  EXPECT_EQ(resolved->children()[2].get(), second_root.get());

  root->InsertNodeIntoChildSlot(0, lepus::Value(second), lepus::Value(third));
  ASSERT_EQ(resolved->children().size(), 4u);
  EXPECT_EQ(resolved->children()[0].get(), first_root.get());
  EXPECT_EQ(resolved->children()[1].get(), second_root.get());
  EXPECT_EQ(resolved->children()[2].get(), third_root.get());
}

TEST_P(ElementTemplateInstanceTest,
       ElementTemplateCrossSlotSwapAppliesInCallOrder) {
  auto page = manager->CreateFiberPage("page", 0);
  manager->SetFiberPageElement(page);

  auto observer = std::make_shared<RecordingInspectorElementObserver>();
  manager->SetInspectorElementObserver(observer);
  manager->dom_tree_enabled_ = true;

  auto default_entry = std::make_shared<TemplateEntry>();
  default_entry->SetName(DEFAULT_ENTRY_NAME);
  tasm->template_entries_[DEFAULT_ENTRY_NAME] = default_entry;

  auto template_info = std::make_shared<ElementTemplateInfo>();
  template_info->exist_ = true;
  template_info->key_ = "root_template";

  auto root_info = ElementInfo();
  root_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  auto first_slot_info = ElementInfo();
  first_slot_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_SLOT;
  first_slot_info.slot_index_ = 0;
  root_info.children_.emplace_back(std::move(first_slot_info));
  auto first_sentinel_info = ElementInfo();
  first_sentinel_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  first_sentinel_info.attrs_[base::String("id")] =
      lepus::Value("first-sentinel");
  root_info.children_.emplace_back(std::move(first_sentinel_info));
  auto second_slot_info = ElementInfo();
  second_slot_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_SLOT;
  second_slot_info.slot_index_ = 1;
  root_info.children_.emplace_back(std::move(second_slot_info));
  auto second_sentinel_info = ElementInfo();
  second_sentinel_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  second_sentinel_info.attrs_[base::String("id")] =
      lepus::Value("second-sentinel");
  root_info.children_.emplace_back(std::move(second_sentinel_info));

  template_info->elements_.emplace_back(std::move(root_info));
  default_entry->template_bundle_.element_template_infos_["root_template"] =
      std::move(template_info);

  auto first = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  first->SetTypedTag(base::String("raw-text"));
  first->SetUid(lepus::Value(9));
  auto second = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  second->SetTypedTag(base::String("raw-text"));
  second->SetUid(lepus::Value(10));

  auto first_slot_children = lepus::CArray::Create();
  first_slot_children->emplace_back(lepus::Value(first));
  auto second_slot_children = lepus::CArray::Create();
  second_slot_children->emplace_back(lepus::Value(second));
  auto child_slots = lepus::CArray::Create();
  child_slots->emplace_back(lepus::Value(first_slot_children));
  child_slots->emplace_back(lepus::Value(second_slot_children));

  auto root = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  root->SetTASM(tasm.get());
  root->SetBundleUrl(base::String(DEFAULT_ENTRY_NAME));
  root->SetTemplateKey(base::String("root_template"));
  root->InitializeChildSlots(lepus::Value(child_slots));

  auto resolved = root->GetRoot();
  ASSERT_NE(resolved, nullptr);
  auto first_root = first->PeekMaterializedRoot();
  auto second_root = second->PeekMaterializedRoot();
  ASSERT_NE(first_root, nullptr);
  ASSERT_NE(second_root, nullptr);
  ASSERT_EQ(resolved->children().size(), 4u);
  EXPECT_EQ(resolved->children()[0].get(), first_root.get());
  EXPECT_EQ(resolved->children()[2].get(), second_root.get());

  observer->removed_nodes.clear();
  observer->removed_node_parents.clear();
  observer->added_nodes.clear();
  observer->added_node_parents.clear();

  root->InsertNodeIntoChildSlot(0, lepus::Value(second), lepus::Value());
  root->InsertNodeIntoChildSlot(1, lepus::Value(first), lepus::Value());

  ASSERT_EQ(resolved->children().size(), 4u);
  EXPECT_EQ(resolved->children()[0].get(), second_root.get());
  EXPECT_EQ(resolved->children()[2].get(), first_root.get());

  auto serialized_slots = root->Serialize().GetProperty("childSlots");
  ASSERT_EQ(serialized_slots.GetLength(), 2);
  EXPECT_EQ(serialized_slots.GetProperty(0)
                .GetProperty(0)
                .GetProperty("uid")
                .Number(),
            10);
  EXPECT_EQ(serialized_slots.GetProperty(1)
                .GetProperty(0)
                .GetProperty("uid")
                .Number(),
            9);

  if (ENABLE_INSPECTOR) {
    EXPECT_EQ(std::count(observer->removed_nodes.begin(),
                         observer->removed_nodes.end(), first_root.get()),
              1);
    EXPECT_EQ(std::count(observer->removed_nodes.begin(),
                         observer->removed_nodes.end(), second_root.get()),
              1);
    EXPECT_EQ(std::count(observer->added_nodes.begin(),
                         observer->added_nodes.end(), first_root.get()),
              1);
    EXPECT_EQ(std::count(observer->added_nodes.begin(),
                         observer->added_nodes.end(), second_root.get()),
              1);
    for (auto* parent_snapshot : observer->removed_node_parents) {
      EXPECT_EQ(parent_snapshot, resolved.get());
    }
    for (auto* parent_snapshot : observer->added_node_parents) {
      EXPECT_EQ(parent_snapshot, resolved.get());
    }
  }

  observer->removed_nodes.clear();
  observer->removed_node_parents.clear();
  observer->added_nodes.clear();
  observer->added_node_parents.clear();

  // Swap back with the inverse sequence of direct moves.
  root->InsertNodeIntoChildSlot(1, lepus::Value(second), lepus::Value());
  root->InsertNodeIntoChildSlot(0, lepus::Value(first), lepus::Value());

  ASSERT_EQ(resolved->children().size(), 4u);
  EXPECT_EQ(resolved->children()[0].get(), first_root.get());
  EXPECT_EQ(resolved->children()[2].get(), second_root.get());
  serialized_slots = root->Serialize().GetProperty("childSlots");
  EXPECT_EQ(serialized_slots.GetProperty(0)
                .GetProperty(0)
                .GetProperty("uid")
                .Number(),
            9);
  EXPECT_EQ(serialized_slots.GetProperty(1)
                .GetProperty(0)
                .GetProperty("uid")
                .Number(),
            10);
  if (ENABLE_INSPECTOR) {
    EXPECT_EQ(std::count(observer->removed_nodes.begin(),
                         observer->removed_nodes.end(), first_root.get()),
              1);
    EXPECT_EQ(std::count(observer->removed_nodes.begin(),
                         observer->removed_nodes.end(), second_root.get()),
              1);
    EXPECT_EQ(std::count(observer->added_nodes.begin(),
                         observer->added_nodes.end(), first_root.get()),
              1);
    EXPECT_EQ(std::count(observer->added_nodes.begin(),
                         observer->added_nodes.end(), second_root.get()),
              1);
    for (auto* parent_snapshot : observer->removed_node_parents) {
      EXPECT_EQ(parent_snapshot, resolved.get());
    }
    for (auto* parent_snapshot : observer->added_node_parents) {
      EXPECT_EQ(parent_snapshot, resolved.get());
    }
  }
}

TEST_P(ElementTemplateInstanceTest,
       RemovingAndMovingChildrenPreservesPendingCompiledMounts) {
  auto pending_child = CreateCompiledSpreadInstance();
  pending_child->SetAttributeSlot(0, lepus::Value(lepus::Dictionary::Create()));
  auto removed_child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  removed_child->SetTypedTag(base::String("view"));
  auto moved_child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  moved_child->SetTypedTag(base::String("view"));
  auto source = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  source->SetTypedTag(base::String("view"));
  source->InsertNodeIntoChildSlot(0, lepus::Value(pending_child),
                                  lepus::Value());
  source->InsertNodeIntoChildSlot(0, lepus::Value(removed_child),
                                  lepus::Value());
  source->InsertNodeIntoChildSlot(0, lepus::Value(moved_child), lepus::Value());
  auto destination = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  destination->SetTypedTag(base::String("view"));
  auto page = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  page->SetTASM(tasm.get());
  page->SetTypedTag(base::String("page"));
  page->InsertNodeIntoChildSlot(0, lepus::Value(source), lepus::Value());
  page->InsertNodeIntoChildSlot(0, lepus::Value(destination), lepus::Value());
  auto page_root = page->GetRoot();
  ASSERT_NE(page_root, nullptr);
  auto source_root = source->PeekMaterializedRoot();
  auto destination_root = destination->PeekMaterializedRoot();
  ASSERT_NE(source_root, nullptr);
  ASSERT_NE(destination_root, nullptr);
  ASSERT_EQ(pending_child->PeekMaterializedRoot(), nullptr);

  source->RemoveNodeFromChildSlot(0, lepus::Value(removed_child));
  destination->InsertNodeIntoChildSlot(0, lepus::Value(moved_child),
                                       lepus::Value());
  manager->DrainPendingElementTemplateChildMounts(destination_root.get());
  EXPECT_EQ(pending_child->PeekMaterializedRoot(), nullptr);
  EXPECT_TRUE(source_root->children().empty());
  ASSERT_EQ(destination_root->children().size(), 1u);
  EXPECT_EQ(destination_root->children()[0].get(),
            moved_child->PeekMaterializedRoot().get());
  EXPECT_EQ(removed_child->PeekMaterializedRoot()->parent(), nullptr);

  manager->DrainPendingElementTemplateChildMounts(source_root.get());
  ASSERT_NE(pending_child->PeekMaterializedRoot(), nullptr);
  ASSERT_EQ(source_root->children().size(), 1u);
  EXPECT_EQ(source_root->children()[0].get(),
            pending_child->PeekMaterializedRoot().get());
  EXPECT_FALSE(source->HasPendingChildMounts());
}

TEST_P(ElementTemplateInstanceTest,
       ElementTemplateCrossParentMoveNotifiesAfterDirectAttributeUpdate) {
  auto observer = std::make_shared<RecordingInspectorElementObserver>();
  manager->SetInspectorElementObserver(observer);
  manager->dom_tree_enabled_ = true;

  auto child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  child->SetTypedTag(base::String("raw-text"));
  child->SetUid(lepus::Value(1));

  auto source = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  source->SetTypedTag(base::String("view"));
  source->SetUid(lepus::Value(7));
  source->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());

  auto destination = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  destination->SetTypedTag(base::String("view"));
  destination->SetUid(lepus::Value(8));

  auto page = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  page->SetTASM(tasm.get());
  page->SetTypedTag(base::String("page"));
  page->SetUid(lepus::Value(0));
  page->InsertNodeIntoChildSlot(0, lepus::Value(source), lepus::Value());
  page->InsertNodeIntoChildSlot(0, lepus::Value(destination), lepus::Value());

  auto page_root = page->GetRoot();
  ASSERT_NE(page_root, nullptr);
  auto source_root = source->PeekMaterializedRoot();
  auto destination_root = destination->PeekMaterializedRoot();
  auto child_root = child->PeekMaterializedRoot();
  ASSERT_NE(source_root, nullptr);
  ASSERT_NE(destination_root, nullptr);
  ASSERT_NE(child_root, nullptr);
  ASSERT_EQ(source_root->children().size(), 1u);
  EXPECT_EQ(source_root->children()[0].get(), child_root.get());
  EXPECT_TRUE(destination_root->children().empty());

  observer->removed_nodes.clear();
  observer->removed_node_parents.clear();
  observer->added_nodes.clear();
  observer->added_node_parents.clear();

  auto destination_attributes = lepus::Dictionary::Create();
  destination_attributes->SetValue(base::String("data-state"),
                                   lepus::Value("updated-first"));
  destination->SetAttributes(lepus::Value(destination_attributes));
  ASSERT_NE(DatasetValue(destination_root.get(), "state"), nullptr);
  EXPECT_EQ(DatasetValue(destination_root.get(), "state")->StdString(),
            "updated-first");
  destination->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());

  EXPECT_TRUE(source_root->children().empty());
  ASSERT_EQ(destination_root->children().size(), 1u);
  EXPECT_EQ(destination_root->children()[0].get(), child_root.get());
  EXPECT_EQ(child_root->parent(), destination_root.get());
  if (ENABLE_INSPECTOR) {
    ASSERT_EQ(observer->removed_nodes.size(), 1u);
    EXPECT_EQ(observer->removed_nodes[0], child_root.get());
    EXPECT_EQ(observer->removed_node_parents[0], source_root.get());
    ASSERT_EQ(observer->added_nodes.size(), 1u);
    EXPECT_EQ(observer->added_nodes[0], child_root.get());
    EXPECT_EQ(observer->added_node_parents[0], destination_root.get());
  }

  EXPECT_EQ(
      source->Serialize().GetProperty("childSlots").GetProperty(0).GetLength(),
      0);
  EXPECT_EQ(destination->Serialize()
                .GetProperty("childSlots")
                .GetProperty(0)
                .GetProperty(0)
                .GetProperty("uid")
                .Number(),
            1);
}

TEST_P(ElementTemplateInstanceTest,
       ElementTemplateMaterializesStaticEventListeners) {
  manager->config_->SetEnableEventHandleRefactor(true);
  manager->SetConfig(manager->config_);
  tasm->page_config_ = manager->config_;

  auto default_entry = std::make_shared<TemplateEntry>();
  default_entry->SetName(DEFAULT_ENTRY_NAME);
  tasm->template_entries_[DEFAULT_ENTRY_NAME] = default_entry;

  auto template_info = std::make_shared<ElementTemplateInfo>();
  template_info->exist_ = true;
  template_info->key_ = "root_template";

  auto target_info = ElementInfo();
  target_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  target_info.attributes_ =
      std::make_shared<const TemplateAttributes>(TemplateAttributes{
          Attribute{ATTRIBUTE_BINDING_TYPE_STATIC, base::String("bindtap"),
                    lepus::Value("onStaticTap"), 0}});
  template_info->elements_.emplace_back(std::move(target_info));
  default_entry->template_bundle_.element_template_infos_["root_template"] =
      std::move(template_info);

  auto root = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  root->SetTASM(tasm.get());
  root->SetBundleUrl(base::String(DEFAULT_ENTRY_NAME));
  root->SetTemplateKey(base::String("root_template"));

  auto resolved = root->GetRoot();

  ASSERT_NE(resolved, nullptr);
  EXPECT_EQ(resolved->element_manager(), manager);
  auto* listeners = resolved->GetEventListenerMap()->Find("tap");
  ASSERT_NE(listeners, nullptr);
  ASSERT_EQ(listeners->size(), 1u);
  EXPECT_FALSE(listeners->front()->GetOptions().IsCapture());
  EXPECT_FALSE(listeners->front()->GetOptions().IsCatch());
}

TEST_P(ElementTemplateInstanceTest,
       CompiledAttributeSlotsUpdatedAfterPrepareUseLatestState) {
  auto instance = CreateCompiledSpreadInstance();
  auto initial_slot = lepus::Dictionary::Create();
  initial_slot->SetValue(base::String("data-slot-stale"), lepus::Value("old"));
  instance->SetAttributeSlot(0, lepus::Value(initial_slot));
  // Finish detached preparation before updating the logical slot snapshot.
  instance->RequestMaterializationRecursively();
  instance->create_element_tree_task_->Run();

  auto latest_slot = lepus::Dictionary::Create();
  latest_slot->SetValue(base::String("data-slot-current"), lepus::Value("new"));
  instance->SetAttributeSlot(0, lepus::Value(latest_slot));

  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  EXPECT_EQ(DatasetValue(root.get(), "slot-stale"), nullptr);
  ASSERT_NE(DatasetValue(root.get(), "slot-current"), nullptr);
  EXPECT_EQ(DatasetValue(root.get(), "slot-current")->StdString(), "new");
}

TEST_P(ElementTemplateInstanceTest, CompiledSpreadUpdatesPreserveCallbacks) {
  auto lepus_runtime = runtime::MTSRuntime::CreateContext(
      runtime::ContextType::LepusNGContextType);
  lepus_runtime->Initialize();
  lepus_runtime->SetGlobalData(
      BASE_STATIC_STRING(tasm::kTemplateAssembler),
      lepus::Value(static_cast<runtime::MTSRuntime::Delegate*>(tasm.get())));
  lepus::BytecodeGenerator::GenerateBytecode(
      lepus_runtime->GetMTSContext(),
      "let initialCallback = () => 1; let updatedCallback = () => 2;",
      lepus_runtime->GetSdkVersion(), "");
  ASSERT_TRUE(lepus_runtime->Execute(nullptr));
  auto initial_callback = lepus_runtime->GetGlobalData("initialCallback");
  auto updated_callback = lepus_runtime->GetGlobalData("updatedCallback");
  ASSERT_TRUE(initial_callback.IsCallable());
  ASSERT_TRUE(updated_callback.IsCallable());

  for (bool materialize_before_update : {false, true}) {
    SCOPED_TRACE(materialize_before_update);
    auto instance = CreateCompiledSpreadInstance();
    auto initial = lepus::Dictionary::Create();
    initial->SetValue(base::String("main-thread:bindtap"), initial_callback);
    auto slots = lepus::CArray::Create();
    slots->emplace_back(lepus::Value(initial));
    instance->SetAttributeSlots(lepus::Value(slots));
    if (materialize_before_update) {
      ASSERT_NE(instance->GetRoot(), nullptr);
    } else {
      instance->RequestMaterializationRecursively();
      instance->create_element_tree_task_->Run();
    }

    auto updated = lepus::Dictionary::Create();
    updated->SetValue(base::String("main-thread:bindtap"), updated_callback);
    instance->SetAttributeSlot(0, lepus::Value(updated));

    auto stored_callback = instance->Serialize()
                               .GetProperty("attributeSlots")
                               .GetProperty(0)
                               .GetProperty("main-thread:bindtap");
    ASSERT_TRUE(stored_callback.IsCallable());
    EXPECT_TRUE(stored_callback.IsEqual(updated_callback));

    auto root = instance->GetRoot();
    ASSERT_NE(root, nullptr);
    auto event = root->event_map().find("tap");
    ASSERT_NE(event, root->event_map().end());
    EXPECT_FALSE(event->second->is_js_event());
    auto handler = event->second->lepus_function();
    ASSERT_TRUE(handler.IsCallable());
    EXPECT_TRUE(handler.IsEqual(updated_callback));
    EXPECT_EQ(lepus_runtime->CallClosure(handler).Number(), 2);
  }
}

TEST_P(ElementTemplateInstanceTest,
       MaterializedCompiledSpreadClearsRemovedKeys) {
  auto instance = CreateCompiledSpreadInstance();
  auto initial = lepus::Dictionary::Create();
  initial->SetValue(base::String("data-stale"), lepus::Value("old"));
  initial->SetValue(base::String("data-current"), lepus::Value("before"));
  instance->SetAttributeSlot(0, lepus::Value(initial));

  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  ASSERT_NE(DatasetValue(root.get(), "stale"), nullptr);
  ASSERT_NE(DatasetValue(root.get(), "current"), nullptr);
  EXPECT_EQ(DatasetValue(root.get(), "current")->StdString(), "before");

  auto updated = lepus::Dictionary::Create();
  updated->SetValue(base::String("data-current"), lepus::Value("after"));
  instance->SetAttributeSlot(0, lepus::Value(updated));

  EXPECT_EQ(DatasetValue(root.get(), "stale"), nullptr);
  ASSERT_NE(DatasetValue(root.get(), "current"), nullptr);
  EXPECT_EQ(DatasetValue(root.get(), "current")->StdString(), "after");

  instance->SetAttributeSlot(0, lepus::Value(lepus::Dictionary::Create()));
  EXPECT_EQ(DatasetValue(root.get(), "current"), nullptr);
}

TEST_P(ElementTemplateInstanceTest,
       PageFlushMountsCompiledSubtreeWithLatestAttributes) {
  manager->config_->SetEnableEventHandleRefactor(true);
  manager->SetConfig(manager->config_);
  tasm->page_config_ = manager->config_;

  auto default_entry = std::make_shared<TemplateEntry>();
  default_entry->SetName(DEFAULT_ENTRY_NAME);
  tasm->template_entries_[DEFAULT_ENTRY_NAME] = default_entry;

  auto template_info = std::make_shared<ElementTemplateInfo>();
  template_info->exist_ = true;
  template_info->key_ = "prepared_child";
  auto root_info = ElementInfo();
  root_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  root_info.attributes_ =
      std::make_shared<const TemplateAttributes>(TemplateAttributes{
          Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC, base::String("data-test"),
                    lepus::Value(), 0},
          Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC, base::String("bindtap"),
                    lepus::Value(), 1},
          Attribute{ATTRIBUTE_BINDING_TYPE_SPREAD, base::String("spread"),
                    lepus::Value(), 2}});
  auto child_slot_info = ElementInfo();
  child_slot_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_SLOT;
  child_slot_info.slot_index_ = 0;
  root_info.children_.emplace_back(std::move(child_slot_info));
  template_info->elements_.emplace_back(std::move(root_info));
  default_entry->template_bundle_.element_template_infos_["prepared_child"] =
      std::move(template_info);

  auto grandchild_template_info = std::make_shared<ElementTemplateInfo>();
  grandchild_template_info->exist_ = true;
  grandchild_template_info->key_ = "prepared_grandchild";
  auto grandchild_root_info = ElementInfo();
  grandchild_root_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  grandchild_template_info->elements_.emplace_back(
      std::move(grandchild_root_info));
  default_entry->template_bundle_
      .element_template_infos_["prepared_grandchild"] =
      std::move(grandchild_template_info);

  auto grandchild = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  grandchild->SetTASM(tasm.get());
  grandchild->SetBundleUrl(base::String(DEFAULT_ENTRY_NAME));
  grandchild->SetTemplateKey(base::String("prepared_grandchild"));

  auto initial_attribute_slots = lepus::CArray::Create();
  initial_attribute_slots->emplace_back(lepus::Value("before"));
  initial_attribute_slots->emplace_back(lepus::Value("onBeforeTap"));
  auto initial_spread = lepus::Dictionary::Create();
  initial_spread->SetValue("data-old", lepus::Value("old-value"));
  initial_attribute_slots->emplace_back(lepus::Value(initial_spread));
  auto child = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  child->SetTASM(tasm.get());
  child->SetBundleUrl(base::String(DEFAULT_ENTRY_NAME));
  child->SetTemplateKey(base::String("prepared_child"));
  child->SetAttributeSlots(lepus::Value(initial_attribute_slots));
  auto child_slot_children = lepus::CArray::Create();
  child_slot_children->emplace_back(lepus::Value(grandchild));
  auto child_slots = lepus::CArray::Create();
  child_slots->emplace_back(lepus::Value(child_slot_children));
  child->InitializeChildSlots(lepus::Value(child_slots));

  auto page = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  page->SetTASM(tasm.get());
  page->SetTypedTag(base::String("page"));
  page->SetUid(lepus::Value(0));
  page->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());

  EXPECT_EQ(child->PeekMaterializedRoot(), nullptr);
  EXPECT_EQ(grandchild->PeekMaterializedRoot(), nullptr);

  auto page_root = page->GetRoot();
  ASSERT_NE(page_root, nullptr);
  EXPECT_TRUE(page_root->children().empty());
  EXPECT_EQ(child->PeekMaterializedRoot(), nullptr);
  EXPECT_EQ(grandchild->PeekMaterializedRoot(), nullptr);

  child->SetAttributeSlot(0, lepus::Value("after"));
  child->SetAttributeSlot(1, lepus::Value("onAfterTap"));
  auto final_spread = lepus::Dictionary::Create();
  final_spread->SetValue("data-new", lepus::Value("new-value"));
  child->SetAttributeSlot(2, lepus::Value(final_spread));
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page_root.get());

  auto child_root = child->PeekMaterializedRoot();
  ASSERT_NE(child_root, nullptr);
  auto grandchild_root = grandchild->PeekMaterializedRoot();
  ASSERT_NE(grandchild_root, nullptr);
  ASSERT_EQ(page_root->children().size(), 1u);
  EXPECT_EQ(page_root->children()[0].get(), child_root.get());
  ASSERT_EQ(child_root->children().size(), 1u);
  EXPECT_EQ(child_root->children()[0].get(), grandchild_root.get());
  auto* test_data = DatasetValue(child_root.get(), "test");
  ASSERT_NE(test_data, nullptr);
  EXPECT_EQ(test_data->StdString(), "after");
  EXPECT_EQ(DatasetValue(child_root.get(), "old"), nullptr);
  auto* new_data = DatasetValue(child_root.get(), "new");
  ASSERT_NE(new_data, nullptr);
  EXPECT_EQ(new_data->StdString(), "new-value");
  auto event_iter = child_root->event_map().find("tap");
  ASSERT_NE(event_iter, child_root->event_map().end());
  EXPECT_EQ(event_iter->second->function(), "onAfterTap");
  auto* listeners = child_root->GetEventListenerMap()->Find("tap");
  ASSERT_NE(listeners, nullptr);
  EXPECT_EQ(listeners->size(), 1u);
}

TEST_P(ElementTemplateInstanceTest,
       PageFlushCompletesNestedAttrSlotMaterialization) {
  ExpectPageFlushCompletesNestedAttrSlotMaterialization(false);
}

TEST_P(ElementTemplateInstanceTest,
       PageFlushCompletesNestedAttrSlotMaterializationBeforeInsertion) {
  ExpectPageFlushCompletesNestedAttrSlotMaterialization(true);
}

TEST_P(ElementTemplateInstanceTest,
       AttrSlotMaterializedPendingDescendantsRespectFlushScope) {
  auto detached = CreateCompiledMountChain(3);
  auto attached = CreateCompiledMountChain(3);
  auto page_root = manager->CreateFiberPage("page", 0);
  manager->SetFiberPageElement(page_root);
  auto scope_root = manager->CreateFiberView();
  page_root->InsertNode(scope_root);
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
  for (const auto& instance :
       {detached[1], detached[0], attached[1], attached[0]}) {
    lepus::Value args[] = {lepus::Value(instance), lepus::Value(0)};
    ASSERT_TRUE(RendererFunctions::FiberGetElementByAttrSlot(ctx, args, 2)
                    .IsRefCounted());
  }
  page_root->InsertNode(attached[0]->PeekMaterializedRoot());
  ASSERT_EQ(manager->pending_element_template_child_mounts_.size(), 2u);

  // Neither subtree belongs to this scope, including the one attached elsewhere
  // on the same page. Repeated drains must return without resolving either
  // leaf.
  for (int i = 0; i < 2; ++i) {
    manager->DrainPendingElementTemplateChildMounts(scope_root.get());
    EXPECT_EQ(detached[2]->PeekMaterializedRoot(), nullptr);
    EXPECT_EQ(attached[2]->PeekMaterializedRoot(), nullptr);
    EXPECT_TRUE(detached[1]->HasPendingChildMounts());
    EXPECT_TRUE(attached[1]->HasPendingChildMounts());
    EXPECT_EQ(manager->pending_element_template_child_mounts_.size(), 2u);
  }

  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page_root.get());
  ASSERT_NE(attached[2]->PeekMaterializedRoot(), nullptr);
  EXPECT_EQ(attached[2]->PeekMaterializedRoot()->parent(),
            attached[1]->PeekMaterializedRoot().get());
  EXPECT_FALSE(attached[1]->HasPendingChildMounts());
  EXPECT_EQ(detached[2]->PeekMaterializedRoot(), nullptr);
  EXPECT_EQ(manager->pending_element_template_child_mounts_.size(), 1u);

  scope_root->InsertNode(detached[0]->PeekMaterializedRoot());
  options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page_root.get());
  ASSERT_NE(detached[2]->PeekMaterializedRoot(), nullptr);
  EXPECT_EQ(detached[2]->PeekMaterializedRoot()->parent(),
            detached[1]->PeekMaterializedRoot().get());
  EXPECT_FALSE(detached[1]->HasPendingChildMounts());
  EXPECT_TRUE(manager->pending_element_template_child_mounts_.empty());
}

TEST_P(ElementTemplateInstanceTest,
       DetachedPendingCompiledChildMountWakesOnReattach) {
  auto child = CreateCompiledSpreadInstance();

  auto page = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  page->SetTASM(tasm.get());
  page->SetTypedTag(base::String("page"));
  page->SetUid(lepus::Value(0));
  auto page_root = page->GetRoot();
  ASSERT_NE(page_root, nullptr);

  auto parent = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  parent->SetTypedTag(base::String("view"));
  auto parent_root = parent->GetRoot();
  ASSERT_NE(parent_root, nullptr);
  parent->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());

  ASSERT_TRUE(parent->HasPendingChildMounts());
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page_root.get());

  EXPECT_TRUE(parent->HasPendingChildMounts());
  EXPECT_EQ(child->PeekMaterializedRoot(), nullptr);

  page->InsertNodeIntoChildSlot(0, lepus::Value(parent), lepus::Value());
  EXPECT_EQ(parent_root->parent(), page_root.get());

  options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page_root.get());

  auto child_root = child->PeekMaterializedRoot();
  ASSERT_NE(child_root, nullptr);
  EXPECT_EQ(child_root->parent(), parent_root.get());
  EXPECT_FALSE(parent->HasPendingChildMounts());
}

TEST_P(ElementTemplateInstanceTest,
       PendingCompiledChildMoveUsesFinalParentAndScopedDrain) {
  auto child = CreateCompiledSpreadInstance();

  auto source = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  source->SetTypedTag(base::String("view"));
  auto destination = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  destination->SetTypedTag(base::String("view"));
  auto sibling = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  sibling->SetTypedTag(base::String("view"));
  destination->InsertNodeIntoChildSlot(0, lepus::Value(sibling),
                                       lepus::Value());

  auto page = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  page->SetTASM(tasm.get());
  page->SetTypedTag(base::String("page"));
  page->SetUid(lepus::Value(0));
  page->InsertNodeIntoChildSlot(0, lepus::Value(source), lepus::Value());
  page->InsertNodeIntoChildSlot(0, lepus::Value(destination), lepus::Value());
  auto page_root = page->GetRoot();
  ASSERT_NE(page_root, nullptr);
  auto source_root = source->PeekMaterializedRoot();
  auto destination_root = destination->PeekMaterializedRoot();
  auto sibling_root = sibling->PeekMaterializedRoot();
  ASSERT_NE(source_root, nullptr);
  ASSERT_NE(destination_root, nullptr);
  ASSERT_NE(sibling_root, nullptr);

  page_root->FlushActionsAsRoot();

  source->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());
  destination->InsertNodeIntoChildSlot(0, lepus::Value(child),
                                       lepus::Value(sibling));

  ASSERT_TRUE(source->HasPendingChildMounts());
  ASSERT_TRUE(destination->HasPendingChildMounts());
  source_root->FlushActionsAsRoot();
  EXPECT_FALSE(source->HasPendingChildMounts());
  EXPECT_TRUE(destination->HasPendingChildMounts());
  EXPECT_EQ(child->PeekMaterializedRoot(), nullptr);

  destination_root->FlushActionsAsRoot();

  auto child_root = child->PeekMaterializedRoot();
  ASSERT_NE(child_root, nullptr);
  ASSERT_EQ(destination_root->children().size(), 2u);
  EXPECT_EQ(destination_root->children()[0].get(), child_root.get());
  EXPECT_EQ(destination_root->children()[1].get(), sibling_root.get());
  EXPECT_EQ(child_root->parent(), destination_root.get());
  EXPECT_TRUE(source_root->children().empty());
  EXPECT_FALSE(destination->HasPendingChildMounts());
}

TEST_P(ElementTemplateInstanceTest, FlushSkipsRemovedPendingCompiledChild) {
  auto child = CreateCompiledSpreadInstance();
  auto page_root = manager->CreateFiberPage("page", 0);
  auto parent = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  parent->SetTypedTag(base::String("view"));
  auto parent_root = parent->GetRoot();
  ASSERT_NE(parent_root, nullptr);
  page_root->InsertNode(parent_root);
  page_root->FlushActionsAsRoot();
  parent->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());
  ASSERT_TRUE(parent->HasPendingChildMounts());

  parent->RemoveNodeFromChildSlot(0, lepus::Value(child));
  parent_root->FlushActionsAsRoot();

  EXPECT_TRUE(parent_root->children().empty());
  EXPECT_EQ(child->PeekMaterializedRoot(), nullptr);
  EXPECT_FALSE(parent->HasPendingChildMounts());
}

TEST_P(ElementTemplateInstanceTest, FlushDoesNotRetainPendingTemplateOwner) {
  auto child = CreateCompiledSpreadInstance();
  auto page_root = manager->CreateFiberPage("page", 0);
  auto parent = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  parent->SetTypedTag(base::String("view"));
  auto parent_root = parent->GetRoot();
  ASSERT_NE(parent_root, nullptr);
  page_root->InsertNode(parent_root);
  page_root->FlushActionsAsRoot();
  parent->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());
  ASSERT_TRUE(parent->HasPendingChildMounts());

  auto weak_parent = parent->WeakFromThis();
  parent = nullptr;
  EXPECT_FALSE(weak_parent);
  parent_root->FlushActionsAsRoot();

  EXPECT_TRUE(parent_root->children().empty());
  EXPECT_EQ(child->PeekMaterializedRoot(), nullptr);
}

TEST_P(ElementTemplateInstanceTest, ListSchedulerFlushMountsCompiledChild) {
  auto page_root = manager->CreateFiberPage("page", 0);
  for (auto strategy :
       {list::BatchRenderStrategy::kAsyncResolveProperty,
        list::BatchRenderStrategy::kAsyncResolvePropertyAndElementTree}) {
    SCOPED_TRACE(static_cast<int>(strategy));
    auto child = CreateCompiledSpreadInstance();
    auto parent = fml::AdoptRef<ElementTemplateInstance>(
        new ElementTemplateInstance(manager));
    parent->SetTypedTag(base::String("view"));
    auto parent_root = parent->GetRoot();
    ASSERT_NE(parent_root, nullptr);
    page_root->InsertNode(parent_root);
    page_root->FlushActionsAsRoot();
    parent_root->CreateListItemScheduler(strategy, true);
    parent_root->RecursivelyMarkRenderRootElement(parent_root.get());
    parent->InsertNodeIntoChildSlot(0, lepus::Value(child), lepus::Value());
    ASSERT_EQ(child->PeekMaterializedRoot(), nullptr);

    auto* scheduler = parent_root->GetSchedulerAdapter();
    auto& tasks = manager->ParallelResolveTreeTasks();
    scheduler->ResolveElementTree(tasks);
    while (!tasks.empty()) {
      tasks.front()->Run();
      tasks.front()->GetFuture().get()();
      tasks.pop_front();
    }

    auto child_root = child->PeekMaterializedRoot();
    ASSERT_NE(child_root, nullptr);
    ASSERT_EQ(parent_root->children().size(), 1u);
    EXPECT_EQ(parent_root->children()[0].get(), child_root.get());
    EXPECT_EQ(child_root->parent(), parent_root.get());
    EXPECT_FALSE(parent->HasPendingChildMounts());
  }
}

TEST_P(ElementTemplateInstanceTest,
       InspectorReceivesFinalTypedAndCompiledAttributeUpdates) {
  if (!ENABLE_INSPECTOR) {
    GTEST_SKIP();
  }
  auto observer = std::make_shared<RecordingInspectorElementObserver>();
  manager->SetInspectorElementObserver(observer);
  manager->devtool_flag_ = true;
  manager->dom_tree_enabled_ = true;

  auto typed = fml::AdoptRef<ElementTemplateInstance>(
      new ElementTemplateInstance(manager));
  typed->SetTypedTag(base::String("raw-text"));
  auto compiled = CreateCompiledSpreadInstance(true);
  for (const auto& instance : {typed, compiled}) {
    auto attributes = lepus::Dictionary::Create();
    attributes->SetValue("text", lepus::Value("before"));
    auto style = lepus::Dictionary::Create();
    style->SetValue("width", lepus::Value("10px"));
    attributes->SetValue("style", lepus::Value(style));
    instance->SetAttributeSlot(0, lepus::Value(attributes));
    observer->modified_nodes.clear();
    instance->RequestMaterializationRecursively();
    EXPECT_TRUE(observer->modified_nodes.empty());
    auto root = instance->GetRoot();
    ASSERT_NE(root, nullptr);
    auto* target = instance == typed ? root.get() : root->children()[0].get();
    ASSERT_NE(root->inspector_attribute(), nullptr);
    EXPECT_TRUE(observer->modified_nodes.empty());
    EXPECT_NE(target->data_model()->inline_styles().find(kPropertyIDWidth),
              target->data_model()->inline_styles().end());

    const auto initialized_count = observer->initialized_nodes.size();
    auto* inspector = root->inspector_attribute();
    EXPECT_EQ(instance->GetRoot(), root);
    EXPECT_EQ(root->inspector_attribute(), inspector);
    EXPECT_EQ(observer->initialized_nodes.size(), initialized_count);

    attributes = lepus::Dictionary::Create();
    attributes->SetValue("text", lepus::Value("after"));
    instance->SetAttributeSlot(0, lepus::Value(attributes));
    ASSERT_EQ(observer->modified_nodes.size(), 1u);
    EXPECT_EQ(observer->modified_nodes.back(), target);
    EXPECT_EQ(observer->modified_texts.back().StdString(), "after");
    EXPECT_EQ(instance->PeekMaterializedRoot(), root);
    instance->SetAttributeSlot(0, lepus::Value());
    ASSERT_EQ(observer->modified_nodes.size(), 2u);
    EXPECT_EQ(observer->modified_nodes.back(), target);
    EXPECT_TRUE(observer->modified_texts.back().IsEmpty());
  }
}

TEST_P(ElementTemplateInstanceTest,
       InspectorStringStyleUsesExistingFlushNotification) {
  if (!ENABLE_INSPECTOR) {
    GTEST_SKIP();
  }
  auto observer = std::make_shared<RecordingInspectorElementObserver>();
  manager->SetInspectorElementObserver(observer);
  manager->devtool_flag_ = true;
  manager->dom_tree_enabled_ = true;
  auto instance = CreateCompiledSpreadInstance();
  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  auto attributes = lepus::Dictionary::Create();
  attributes->SetValue("style", lepus::Value("width: 23px"));
  instance->SetAttributeSlot(0, lepus::Value(attributes));
  EXPECT_TRUE(observer->modified_nodes.empty());
  root->ProcessFullRawInlineStyle(nullptr);
  ASSERT_EQ(observer->modified_nodes.size(), 1u);
  EXPECT_EQ(observer->modified_nodes.back(), root.get());
  root->ProcessFullRawInlineStyle(nullptr);
  EXPECT_EQ(observer->modified_nodes.size(), 1u);
}

TEST_P(ElementTemplateInstanceTest,
       GestureValueConstructorPreservesCallableAndObjectCallbacks) {
  auto runtime = CreatePAPIRuntime();
  auto* context = runtime::MTSRuntime::ToQuickContext(runtime.get());
  ASSERT_NE(context, nullptr);
  lepus::Value value;
  constexpr char source[] = R"JS(({
    config: {enabled: true},
    callbacks: [
      {name: 'onUpdate', callback: {state: 0}},
      {name: 'onEnd', callback: function() { return 42; }},
      {name: 'invalid', callback: 42},
      {name: 42, callback: {}}
    ],
    relationMap: {waitFor: [11, 'ignored', 12],
      simultaneous: {first: 21, second: 22}, continueWith: []}
  }))JS";
  ASSERT_TRUE(context->EvalBuf(source, sizeof(source) - 1, value,
                               "gesture_constructor.js"));
  GestureDetectorImpl detector(1, GestureType::PAN, value,
                               value.GetProperty("relationMap"), runtime.get());
  EXPECT_EQ(detector.gesture_id(), 1u);
  EXPECT_EQ(detector.gesture_type(), GestureType::PAN);
  ASSERT_EQ(detector.gesture_callbacks().size(), 2u);
  const auto& object = detector.gesture_callbacks()[0];
  const auto& function = detector.gesture_callbacks()[1];
  EXPECT_EQ(object.name_, "onUpdate");
  EXPECT_EQ(function.name_, "onEnd");
  EXPECT_EQ(object.ctx_, runtime.get());
  EXPECT_EQ(function.ctx_, runtime.get());
  EXPECT_TRUE(object.lepus_object_.IsEqual(
      value.GetProperty("callbacks").GetProperty(0).GetProperty("callback")));
  EXPECT_TRUE(function.lepus_function_.IsCallable());
  EXPECT_TRUE(function.lepus_function_.IsEqual(
      value.GetProperty("callbacks").GetProperty(1).GetProperty("callback")));
  EXPECT_TRUE(function.lepus_object_.IsEmpty());
  EXPECT_EQ(detector.relation_map().at(kGestureWaitFor),
            std::vector<uint32_t>({11, 12}));
  auto simultaneous = detector.relation_map().at(kGestureSimultaneous);
  std::sort(simultaneous.begin(), simultaneous.end());
  EXPECT_EQ(simultaneous, std::vector<uint32_t>({21, 22}));
  EXPECT_TRUE(detector.relation_map().at(kGestureContinueWith).empty());
  value.GetProperty("config").SetProperty("enabled", lepus::Value(false));
  EXPECT_TRUE(
      detector.gesture_config_in_lepus_value().GetProperty("enabled").Bool());
}

TEST_P(ElementTemplateInstanceTest,
       GestureStoragePreservesLiveCallbacksAndIsolatesWorkerPreparation) {
  auto runtime = CreatePAPIRuntime();
  auto* context = runtime::MTSRuntime::ToQuickContext(runtime.get());
  ASSERT_NE(context, nullptr);
  auto instance = CreateCompiledCallbackInstance(runtime, true);
  lepus::Value descriptor;
  constexpr char source[] = R"JS(({
    type: 'gesture',
    value: [{id: 1, type: 0, config: {enabled: true},
      callbacks: [{name: 'onUpdate', callback: {state: 0}}],
      relationMap: {waitFor: [], simultaneous: [], continueWith: []}}]
  }))JS";
  ASSERT_TRUE(context->EvalBuf(source, sizeof(source) - 1, descriptor,
                               "gesture_storage.js"));
  const auto source_entry = descriptor.GetProperty("value").GetProperty(0);
  auto callback = source_entry.GetProperty("callbacks")
                      .GetProperty(0)
                      .GetProperty("callback");
  ASSERT_TRUE(callback.IsJSValue());
  auto slots = lepus::CArray::Create();
  slots->emplace_back(descriptor);
  instance->SetAttributeSlots(lepus::Value(slots));
  EXPECT_TRUE(instance->attribute_slots_.GetProperty(0).IsEqual(descriptor));
  auto stored_entry = instance->attribute_slots_.GetProperty(0)
                          .GetProperty("value")
                          .GetProperty(0);
  auto stored_callback = stored_entry.GetProperty("callbacks")
                             .GetProperty(0)
                             .GetProperty("callback");
  EXPECT_TRUE(stored_callback.IsEqual(callback));
  stored_callback.SetProperty("state", lepus::Value(7));
  EXPECT_EQ(callback.GetProperty("state").Number(), 7);
  GestureDetectorImpl detector(1, GestureType::PAN, stored_entry,
                               stored_entry.GetProperty("relationMap"),
                               runtime.get());
  source_entry.GetProperty("config").SetProperty("enabled",
                                                 lepus::Value(false));
  EXPECT_TRUE(
      detector.gesture_config_in_lepus_value().GetProperty("enabled").Bool());

  lepus::Value next_descriptor;
  constexpr char next_source[] = R"JS(({
    type: 'gesture',
    value: [{id: 1, type: 0, config: {enabled: false},
      callbacks: [{name: 'onUpdate', callback: {state: 7}}],
      relationMap: {waitFor: [], simultaneous: [], continueWith: []}}]
  }))JS";
  ASSERT_TRUE(context->EvalBuf(next_source, sizeof(next_source) - 1,
                               next_descriptor, "gesture_storage_next.js"));
  instance->SetAttributeSlot(0, next_descriptor);
  EXPECT_TRUE(
      instance->attribute_slots_.GetProperty(0).IsEqual(next_descriptor));
  stored_entry = instance->attribute_slots_.GetProperty(0)
                     .GetProperty("value")
                     .GetProperty(0);
  EXPECT_FALSE(
      stored_entry.GetProperty("config").GetProperty("enabled").Bool());
  auto task = instance->CreateElementTreeTask(
      tasm->template_entries_[DEFAULT_ENTRY_NAME].get());
  instance = nullptr;
  task->Run();
  auto prepared = task->GetFuture().get();
  EXPECT_TRUE(prepared.prepared_attribute_slots_.GetProperty(0).IsEmpty());
  ASSERT_NE(prepared.result_, nullptr);
  EXPECT_TRUE(prepared.result_->children()[0]->gesture_map().empty());
}

TEST_P(ElementTemplateInstanceTest,
       PAPIEventStoragePreservesContextIdentityAcrossDispatchAndUpdate) {
  manager->config_->SetEnableEventHandleRefactor(true);
  auto runtime = CreatePAPIRuntime();
  auto* context = runtime::MTSRuntime::ToQuickContext(runtime.get());
  ASSERT_NE(context, nullptr);
  auto instance =
      CreateCompiledCallbackInstance(runtime, true, "main-thread:bindtap");
  lepus::Value ignored;
  constexpr char source[] = R"JS(
    globalThis.originalContext = {state: {count: 0}, _jsFn: {cb: {_jsFnId: 7}}};
    globalThis.registry = new FinalizationRegistry(function() {});
    globalThis.descriptor = {type: 'worklet', value: originalContext};
    globalThis.runWorklet = function(ctx) {
      globalThis.sameContext = ctx === originalContext;
      registry.register(ctx._jsFn.cb, 1);
      globalThis.carrierAccepted = true;
      ctx.state.count++;
    };
  )JS";
  ASSERT_TRUE(context->EvalBuf(source, sizeof(source) - 1, ignored,
                               "event_storage.js"));
  auto descriptor = runtime->GetGlobalData("descriptor");
  auto original = runtime->GetGlobalData("originalContext");
  auto slots = lepus::CArray::Create();
  slots->emplace_back(descriptor);
  lepus::Value create_args[] = {lepus::Value("spread_template"), lepus::Value(),
                                lepus::Value(slots), lepus::Value(),
                                lepus::Value(1)};
  auto handle =
      RendererFunctions::FiberCreateElementTemplate(context, create_args, 5);
  ASSERT_TRUE(handle.IsRefCounted());
  instance =
      fml::static_ref_ptr_cast<ElementTemplateInstance>(handle.RefCounted())
          .strongify();
  ASSERT_NE(instance, nullptr);
  auto stored = instance->attribute_slots_.GetProperty(0);
  EXPECT_TRUE(stored.GetProperty("value").IsEqual(original));
  lepus::Value serialize_args[] = {handle};
  auto serialized = RendererFunctions::FiberSerializeElementTemplate(
      context, serialize_args, 1);
  auto message = fml::MakeRefCounted<runtime::MessageEvent>(
      runtime::ContextProxy::Type::kCoreContext,
      runtime::ContextProxy::Type::kJSContext,
      std::make_unique<pub::ValueImplLepus>(serialized));
  auto copied_message = runtime::MessageEvent::ShallowCopy(*message);
  auto copied_context =
      pub::ValueUtils::ConvertValueToLepusValue(*copied_message->message())
          .GetProperty("attributeSlots")
          .GetProperty(0)
          .GetProperty("value");
  EXPECT_FALSE(copied_context.IsJSValue());
  EXPECT_TRUE(instance->attribute_slots_.GetProperty(0)
                  .GetProperty("value")
                  .IsJSValue());
  original.GetProperty("state").SetProperty("count", lepus::Value(3));
  EXPECT_EQ(copied_context.GetProperty("state").GetProperty("count").Number(),
            0);
  EXPECT_TRUE(
      instance->attribute_slots_.GetProperty(0).GetProperty("value").IsEqual(
          original));
  original.GetProperty("state").SetProperty("count", lepus::Value(0));

  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  auto target = root->children()[0];
  // Replacing the caller's wrapper after installation must not replace the
  // installed context on the element.
  descriptor.SetProperty("value", lepus::Value());
  root->MarkAttached();
  target->MarkAttached();
  for (int count : {1, 2}) {
    auto event = fml::MakeRefCounted<event::TouchEvent>("tap");
    event::EventDispatcher::DispatchEvent(*target, event);
    EXPECT_TRUE(runtime->GetGlobalData("sameContext").Bool());
    EXPECT_TRUE(runtime->GetGlobalData("carrierAccepted").Bool());
    EXPECT_EQ(original.GetProperty("state").GetProperty("count").Number(),
              count);
  }
  // Hydration updates the original context's state in place.
  constexpr char hydrate[] = "originalContext.state = {count: 10}";
  ASSERT_TRUE(context->EvalBuf(hydrate, sizeof(hydrate) - 1, ignored,
                               "event_hydration.js"));
  auto event = fml::MakeRefCounted<event::TouchEvent>("tap");
  event::EventDispatcher::DispatchEvent(*target, event);
  EXPECT_EQ(original.GetProperty("state").GetProperty("count").Number(), 11);

  descriptor.SetProperty("value", original);
  lepus::Value update_args[] = {handle, lepus::Value(0), descriptor};
  RendererFunctions::FiberSetAttributeOfElementTemplate(context, update_args,
                                                        3);
  auto installed = target->lepus_event_map().find("tap");
  ASSERT_NE(installed, target->lepus_event_map().end());
  EXPECT_TRUE(installed->second->lepus_object().IsEqual(original));
  target->FiberAddEvent("bindEvent", "tap", lepus::Value("backgroundHandler"),
                        DEFAULT_ENTRY_NAME);
  update_args[2] = lepus::Value();
  RendererFunctions::FiberSetAttributeOfElementTemplate(context, update_args,
                                                        3);
  installed = target->lepus_event_map().find("tap");
  ASSERT_NE(installed, target->lepus_event_map().end());
  EXPECT_TRUE(installed->second->lepus_object().IsEmpty());
  ASSERT_NE(target->event_map().find("tap"), target->event_map().end());
  EXPECT_EQ(target->event_map().find("tap")->second->function().str(),
            "backgroundHandler");
  auto listeners = target->GetEventListenerMap()->Find("tap");
  ASSERT_NE(listeners, nullptr);
  ASSERT_EQ(listeners->size(), 1u);
  EXPECT_EQ(static_cast<event::ClosureEventListener*>(listeners->front().get())
                ->closure_type(),
            event::ClosureEventListener::ClosureType::kJS);
  auto cleared_event = fml::MakeRefCounted<event::TouchEvent>("tap");
  event::EventDispatcher::DispatchEvent(*target, cleared_event);
  EXPECT_EQ(original.GetProperty("state").GetProperty("count").Number(), 11);
  instance = nullptr;
  handle = lepus::Value();
  root = nullptr;
  target = nullptr;
}

TEST_P(ElementTemplateInstanceTest,
       MainThreadNullPreservesNativeCallableRemovalInBothEventModes) {
  auto runtime = CreatePAPIRuntime();
  auto* context = runtime::MTSRuntime::ToQuickContext(runtime.get());
  lepus::Value callable;
  constexpr char source[] = "(function() {})";
  ASSERT_TRUE(context->EvalBuf(source, sizeof(source) - 1, callable,
                               "callable_removal.js"));
  for (bool refactored : {false, true}) {
    manager->config_->SetEnableEventHandleRefactor(refactored);
    for (const auto* key :
         {"main-thread:bindtap", "main-thread:global-bindtap"}) {
      auto instance = CreateCompiledCallbackInstance(runtime, false, key);
      instance->SetAttributeSlot(0, callable);
      auto root = instance->GetRoot();
      const auto& events = std::string(key) == "main-thread:global-bindtap"
                               ? root->global_bind_event_map()
                               : root->event_map();
      ASSERT_NE(events.find("tap"), events.end());
      EXPECT_TRUE(events.find("tap")->second->lepus_function().IsCallable());
      instance->SetAttributeSlot(0, lepus::Value());
      EXPECT_EQ(events.find("tap"), events.end());
      if (refactored) {
        EXPECT_EQ(root->GetEventListenerMap()->Find("tap"), nullptr);
      }
    }
  }
}

TEST_P(ElementTemplateInstanceTest,
       EventStorageExcludesLiveContextsFromDetachedPreparation) {
  auto runtime = CreatePAPIRuntime();
  auto* context = runtime::MTSRuntime::ToQuickContext(runtime.get());
  ASSERT_NE(context, nullptr);
  lepus::Value descriptor;
  constexpr char source[] = "({type: 'worklet', value: {state: {count: 0}}})";
  ASSERT_TRUE(context->EvalBuf(source, sizeof(source) - 1, descriptor,
                               "event_preparation.js"));
  for (bool initially_empty : {false, true}) {
    auto instance =
        CreateCompiledCallbackInstance(runtime, true, "main-thread:bindtap");
    auto slots = lepus::CArray::Create();
    slots->emplace_back(initially_empty ? lepus::Value() : descriptor);
    slots->emplace_back(lepus::Value("label"));
    instance->SetAttributeSlots(lepus::Value(slots));
    auto task = instance->CreateElementTreeTask(
        tasm->template_entries_[DEFAULT_ENTRY_NAME].get());
    instance->SetAttributeSlot(0, descriptor);
    EXPECT_TRUE(
        instance->attribute_slots_.GetProperty(0).GetProperty("value").IsEqual(
            descriptor.GetProperty("value")));
    instance = nullptr;
    task->Run();
    auto prepared = task->GetFuture().get();
    EXPECT_TRUE(prepared.prepared_attribute_slots_.GetProperty(0).IsEmpty());
    EXPECT_EQ(prepared.prepared_attribute_slots_.GetProperty(1).StdString(),
              "label");
    ASSERT_NE(prepared.result_, nullptr);
    EXPECT_TRUE(prepared.result_->children()[0]->event_map().empty());
  }
}

TEST_P(ElementTemplateInstanceTest,
       OrdinaryAttributeStorageDefersTemplateMetadataLookup) {
  auto runtime = CreatePAPIRuntime();
  auto* context = runtime::MTSRuntime::ToQuickContext(runtime.get());
  ASSERT_NE(context, nullptr);
  lepus::Value js_array;
  const char* array_source = "([[-180, -135], [135, 180]])";
  ASSERT_TRUE(context->EvalBuf(array_source, strlen(array_source), js_array,
                               "ordinary_array.js"));
  auto expected_array = lepus::Value(js_array).ToLepusValue(true);
  auto object = lepus::Dictionary::Create();
  object->SetValue("type", lepus::Value(42));
  object->SetValue("payload", lepus::Value("ordinary"));
  auto other_type = lepus::Dictionary::Create();
  other_type->SetValue("type", lepus::Value("ordinary"));
  for (const auto& [value, expected] :
       std::initializer_list<std::pair<lepus::Value, lepus::Value>>{
           {lepus::Value(), lepus::Value()},
           {lepus::Value(42), lepus::Value(42)},
           {lepus::Value("label"), lepus::Value("label")},
           {lepus::Value(object), lepus::Value(object)},
           {lepus::Value(other_type), lepus::Value(other_type)},
           {js_array, expected_array}}) {
    auto instance = CreateCompiledSpreadInstance();
    auto& infos = tasm->template_entries_[DEFAULT_ENTRY_NAME]
                      ->template_bundle_.element_template_infos_;
    // A cold bundle has no cached metadata until preparation requests it.
    infos.clear();
    auto slots = lepus::CArray::Create();
    slots->emplace_back(value);
    instance->SetAttributeSlots(lepus::Value(slots));
    EXPECT_TRUE(infos.empty());
    instance->SetAttributeSlot(0, value);
    EXPECT_TRUE(infos.empty());
    EXPECT_TRUE(instance->attribute_slots_.GetProperty(0).IsEqual(expected));
  }
}

TEST_P(ElementTemplateInstanceTest,
       CallbackMarkersRemainOrdinaryDataOutsideDeclaredSlots) {
  auto runtime = CreatePAPIRuntime();
  auto* context = runtime::MTSRuntime::ToQuickContext(runtime.get());
  ASSERT_NE(context, nullptr);
  auto data = [](const lepus::Value& descriptor) {
    const auto value = descriptor.GetProperty("value");
    return value.IsArrayOrJSArray() ? value.GetProperty(0).GetProperty("config")
                                    : value.GetProperty("state");
  };
  for (const auto* source : {
           R"JS(({type: 'gesture', custom: 'retained', value: [{
             id: 1, type: 0, config: {count: 1}, callbacks: [],
             relationMap: {waitFor: [], simultaneous: [], continueWith: []}
           }]}))JS",
           "({type: 'worklet', value: {state: {count: 1}}, custom: "
           "'retained'})"}) {
    for (int host_kind : {0, 1, 2}) {
      lepus::Value descriptor;
      ASSERT_TRUE(context->EvalBuf(source, strlen(source), descriptor,
                                   "ordinary_callback.js"));
      auto instance = host_kind == 2 ? fml::AdoptRef<ElementTemplateInstance>(
                                           new ElementTemplateInstance(manager))
                                     : CreateCompiledSpreadInstance();
      if (host_kind == 0) {
        auto& info =
            tasm->template_entries_[DEFAULT_ENTRY_NAME]
                ->template_bundle_.element_template_infos_["spread_template"];
        info->elements_[0].attributes_ =
            std::make_shared<const TemplateAttributes>(TemplateAttributes{
                Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC,
                          base::String("payload"), lepus::Value(), 0}});
      }
      if (host_kind == 2) {
        instance->SetTypedTag(base::String("view"));
        instance->SetAttributes(descriptor);
      } else {
        auto slots = lepus::CArray::Create();
        slots->emplace_back(descriptor);
        instance->SetAttributeSlots(lepus::Value(slots));
      }
      data(descriptor).SetProperty("count", lepus::Value(2));
      auto serialized = instance->Serialize();
      auto stored =
          host_kind == 2
              ? serialized.GetProperty("attributes")
              : serialized.GetProperty("attributeSlots").GetProperty(0);
      EXPECT_EQ(stored.GetProperty("custom").StdString(), "retained");
      EXPECT_EQ(stored.GetProperty("type").StdString(),
                descriptor.GetProperty("type").StdString());
      EXPECT_EQ(stored.GetProperty("value").GetLength(),
                descriptor.GetProperty("value").GetLength());
      EXPECT_EQ(data(stored).GetProperty("count").Number(), 1);
      instance->SetAttributeSlot(0, descriptor);
      data(descriptor).SetProperty("count", lepus::Value(3));
      serialized = instance->Serialize();
      stored = host_kind == 2
                   ? serialized.GetProperty("attributes")
                   : serialized.GetProperty("attributeSlots").GetProperty(0);
      EXPECT_EQ(stored.GetProperty("custom").StdString(), "retained");
      EXPECT_EQ(data(stored).GetProperty("count").Number(), 2);
      auto root = instance->GetRoot();
      ASSERT_NE(root, nullptr);
      EXPECT_TRUE(root->gesture_map().empty());
    }
  }
}

TEST_P(ElementTemplateInstanceTest,
       PAPIArrayAndCallableSlotsPreserveTypesAndMatchSnapshot) {
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
  ASSERT_NE(ctx, nullptr);

  auto info = std::make_shared<ElementTemplateInfo>();
  info->key_ = "array_callable_template";
  ElementInfo root_info;
  root_info.tag_enum_ = ELEMENT_VIEW;
  root_info.tag_ = BASE_STATIC_STRING(kElementViewTag);
  root_info.id_selector_ = base::String("root");
  root_info.attributes_ =
      std::make_shared<const TemplateAttributes>(TemplateAttributes{
          Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC,
                    base::String("consume-slide-event"), lepus::Value(), 0},
          Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC, base::String("data-items"),
                    lepus::Value(), 1},
          Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC,
                    base::String("main-thread:bindtap"), lepus::Value(), 2},
          Attribute{ATTRIBUTE_BINDING_TYPE_SPREAD, base::String("spread"),
                    lepus::Value(), 3}});
  info->elements_.push_back(std::move(root_info));
  tasm->template_entries_[DEFAULT_ENTRY_NAME]
      ->template_bundle_.element_template_infos_["array_callable_template"] =
      info;

  auto nested_lepus_ref = lepus::Dictionary::Create();
  nested_lepus_ref->SetValue("fromLepusRef", lepus::Value("initial"));
  runtime->SetGlobalData("nestedLepusRef", lepus::Value(nested_lepus_ref));

  lepus::Value harness;
  const char* source = R"JS((() => {
    const slideRanges = [[-180, -135], [135, 180]];
    const items = [1, {label: 'before'}, [2, 3], globalThis.nestedLepusRef];
    const callback = function onTapOrFocus() { return 7; };
    const spread = {
      'extra-ranges': [[-90, -45]],
      'data-spread-items': [{nested: [4, 5], ref: globalThis.nestedLepusRef}],
      'data-direct-ref': globalThis.nestedLepusRef,
      'main-thread:bindfocus': callback,
    };
    const nextRanges = [[-120, -60]];
    return {
      slideRanges,
      items,
      callback,
      spread,
      slots: [slideRanges, items, callback, spread],
      nextRanges,
      mutateInitial() {
        slideRanges[0][0] = 0;
        slideRanges.push([0, 45]);
        items[1].label = 'mutated';
        items[2].push(4);
        spread['extra-ranges'][0][0] = 0;
        spread['data-spread-items'][0].nested[0] = 99;
      },
      mutateUpdated() {
        nextRanges[0][0] = -10;
      },
    };
  })())JS";
  ASSERT_TRUE(
      ctx->EvalBuf(source, strlen(source), harness, "array_callable_slots.js"));

  lepus::Value create_view_args[] = {lepus::Value(0)};
  auto snapshot_view_val =
      RendererFunctions::FiberCreateView(ctx, create_view_args, 1);
  ASSERT_TRUE(snapshot_view_val.IsRefCounted());
  auto snapshot_view =
      fml::static_ref_ptr_cast<Element>(snapshot_view_val.RefCounted());
  lepus::Value set_slide_args[] = {snapshot_view_val,
                                   lepus::Value("consume-slide-event"),
                                   harness.GetProperty("slideRanges")};
  RendererFunctions::FiberSetAttribute(ctx, set_slide_args, 3);
  lepus::Value set_dataset_args[] = {snapshot_view_val, lepus::Value("items"),
                                     harness.GetProperty("items")};
  RendererFunctions::FiberAddDataset(ctx, set_dataset_args, 3);
  lepus::Value add_event_args[] = {snapshot_view_val, lepus::Value("bindEvent"),
                                   lepus::Value("tap"),
                                   harness.GetProperty("callback")};
  RendererFunctions::FiberAddEvent(ctx, add_event_args, 4);

  lepus::Value create_args[] = {
      lepus::Value("array_callable_template"), lepus::Value(DEFAULT_ENTRY_NAME),
      harness.GetProperty("slots"), lepus::Value(), lepus::Value(1)};
  auto template_value =
      RendererFunctions::FiberCreateElementTemplate(ctx, create_args, 5);
  ASSERT_TRUE(template_value.IsRefCounted());

  lepus::Value typed_args[] = {lepus::Value("view"),
                               harness.GetProperty("spread"), lepus::Value(),
                               lepus::Value(2)};
  auto typed_value =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, typed_args, 4);
  ASSERT_TRUE(typed_value.IsRefCounted());

  auto mutate_initial = harness.GetProperty("mutateInitial");
  EXPECT_TRUE(runtime->CallClosure(mutate_initial).IsUndefined());

  auto instance = fml::static_ref_ptr_cast<ElementTemplateInstance>(
      template_value.RefCounted());
  auto serialized_slots = instance->Serialize().GetProperty("attributeSlots");
  EXPECT_TRUE(serialized_slots.GetProperty(0).IsArray());
  EXPECT_TRUE(serialized_slots.GetProperty(1).IsArray());
  EXPECT_TRUE(serialized_slots.GetProperty(2).IsCallable());
  EXPECT_TRUE(
      serialized_slots.GetProperty(2).IsEqual(harness.GetProperty("callback")));
  EXPECT_TRUE(serialized_slots.GetProperty(3)
                  .GetProperty("main-thread:bindfocus")
                  .IsEqual(harness.GetProperty("callback")));

  // Detached worker preparation must strip both declared callback slots (2) and
  // 1st-level callables inside spread maps (3) while keeping non-callable
  // spread entries intact.
  auto task = instance->CreateElementTreeTask(
      tasm->template_entries_[DEFAULT_ENTRY_NAME].get());
  task->Run();
  auto prepared = task->GetFuture().get();
  EXPECT_TRUE(prepared.prepared_attribute_slots_.GetProperty(0).IsArray());
  EXPECT_TRUE(prepared.prepared_attribute_slots_.GetProperty(1).IsArray());
  EXPECT_TRUE(prepared.prepared_attribute_slots_.GetProperty(2).IsEmpty());
  auto prepared_spread = prepared.prepared_attribute_slots_.GetProperty(3);
  EXPECT_TRUE(prepared_spread.IsTable());
  EXPECT_TRUE(prepared_spread.GetProperty("main-thread:bindfocus").IsEmpty());
  EXPECT_TRUE(prepared_spread.GetProperty("extra-ranges").IsArray());
  EXPECT_EQ(prepared_spread.GetProperty("extra-ranges")
                .GetProperty(0)
                .GetProperty(0)
                .Number(),
            -90);

  auto attribute_value = [](const Element* element,
                            const char* key) -> lepus::Value {
    const auto& attributes = element->data_model()->attributes();
    const auto it = attributes.find(base::String(key));
    return it == attributes.end() ? lepus::Value() : it->second;
  };

  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  const auto tap_event = root->event_map().find("tap");
  const auto snapshot_tap_event = snapshot_view->event_map().find("tap");
  ASSERT_NE(tap_event, root->event_map().end());
  ASSERT_NE(snapshot_tap_event, snapshot_view->event_map().end());
  EXPECT_TRUE(tap_event->second->lepus_function().IsEqual(
      snapshot_tap_event->second->lepus_function()));
  const auto focus_event = root->event_map().find("focus");
  ASSERT_NE(focus_event, root->event_map().end());
  EXPECT_TRUE(focus_event->second->lepus_function().IsEqual(
      harness.GetProperty("callback")));

  const auto slide_attr = attribute_value(root.get(), "consume-slide-event");
  const auto snapshot_slide_attr =
      attribute_value(snapshot_view.get(), "consume-slide-event");
  EXPECT_TRUE(slide_attr.IsArray());
  EXPECT_TRUE(slide_attr.IsEqual(snapshot_slide_attr));
  EXPECT_EQ(slide_attr.GetProperty(0).GetProperty(0).Number(), -180);

  const auto extra_ranges = attribute_value(root.get(), "extra-ranges");
  EXPECT_TRUE(extra_ranges.IsArray());
  EXPECT_EQ(extra_ranges.GetProperty(0).GetProperty(0).Number(), -90);

  const auto* items = DatasetValue(root.get(), base::String("items"));
  const auto* snapshot_items =
      DatasetValue(snapshot_view.get(), base::String("items"));
  ASSERT_NE(items, nullptr);
  ASSERT_NE(snapshot_items, nullptr);
  EXPECT_TRUE(items->IsArray());
  EXPECT_TRUE(items->IsEqual(*snapshot_items));
  // Element Template always deep-clones ordinary data on write, whereas
  // Snapshot's FiberAddDataset only deep-converts LepusRef when
  // GetEnableParallelElement() is true.
  nested_lepus_ref->SetValue("fromLepusRef", lepus::Value("mutated"));
  EXPECT_EQ(items->GetProperty(1).GetProperty("label").StdString(), "before");
  EXPECT_EQ(items->GetProperty(3).GetProperty("fromLepusRef").StdString(),
            "initial");
  EXPECT_EQ(
      snapshot_items->GetProperty(3).GetProperty("fromLepusRef").StdString(),
      manager->GetEnableParallelElement() ? "initial" : "mutated");
  const auto* spread_items =
      DatasetValue(root.get(), base::String("spread-items"));
  ASSERT_NE(spread_items, nullptr);
  EXPECT_EQ(spread_items->GetProperty(0)
                .GetProperty("nested")
                .GetProperty(0)
                .Number(),
            4);
  EXPECT_EQ(spread_items->GetProperty(0)
                .GetProperty("ref")
                .GetProperty("fromLepusRef")
                .StdString(),
            "initial");
  const auto* direct_ref = DatasetValue(root.get(), base::String("direct-ref"));
  ASSERT_NE(direct_ref, nullptr);
  EXPECT_TRUE(direct_ref->IsTable());
  EXPECT_EQ(direct_ref->GetProperty("fromLepusRef").StdString(), "initial");

  auto typed_instance = fml::static_ref_ptr_cast<ElementTemplateInstance>(
      typed_value.RefCounted());
  auto typed_root = typed_instance->GetRoot();
  ASSERT_NE(typed_root, nullptr);
  const auto typed_extra_ranges =
      attribute_value(typed_root.get(), "extra-ranges");
  EXPECT_TRUE(typed_extra_ranges.IsArray());
  EXPECT_EQ(typed_extra_ranges.GetProperty(0).GetProperty(0).Number(), -90);
  const auto typed_focus_event = typed_root->event_map().find("focus");
  ASSERT_NE(typed_focus_event, typed_root->event_map().end());
  EXPECT_TRUE(typed_focus_event->second->lepus_function().IsEqual(
      harness.GetProperty("callback")));

  lepus::Value update_args[] = {template_value, lepus::Value(0),
                                harness.GetProperty("nextRanges")};
  RendererFunctions::FiberSetAttributeOfElementTemplate(ctx, update_args, 3);
  auto mutate_updated = harness.GetProperty("mutateUpdated");
  EXPECT_TRUE(runtime->CallClosure(mutate_updated).IsUndefined());
  const auto updated_slide_attr =
      attribute_value(root.get(), "consume-slide-event");
  EXPECT_TRUE(updated_slide_attr.IsArray());
  EXPECT_EQ(updated_slide_attr.GetProperty(0).GetProperty(0).Number(), -120);
}

TEST_P(ElementTemplateInstanceTest,
       DirectGestureCanBindAfterInitiallyEmptySlotPreparation) {
  auto runtime = CreatePAPIRuntime();
  auto* context = runtime::MTSRuntime::ToQuickContext(runtime.get());
  ASSERT_NE(context, nullptr);
  auto instance = CreateCompiledCallbackInstance(runtime, true);
  auto slots = lepus::CArray::Create();
  slots->emplace_back();
  instance->SetAttributeSlots(lepus::Value(slots));
  auto preparation_task = instance->CreateElementTreeTask(
      tasm->template_entries_[DEFAULT_ENTRY_NAME].get());
  preparation_task->Run();
  auto prepared = preparation_task->GetFuture().get();
  EXPECT_TRUE(prepared.prepared_attribute_slots_.GetProperty(0).IsEmpty());
  instance->EnsureCreateElementTreeTaskScheduled();
  ASSERT_NE(instance->create_element_tree_task_, nullptr);
  auto* scheduled_task = instance->create_element_tree_task_.get();
  instance->create_element_tree_task_->Run();

  lepus::Value descriptor;
  constexpr char source[] = R"JS(({
    type: 'gesture',
    value: [{id: 1, type: 0, config: {enabled: true},
      callbacks: [{name: 'onUpdate', callback: {state: 0}}],
      relationMap: {waitFor: [], simultaneous: [], continueWith: []}}]
  }))JS";
  ASSERT_TRUE(context->EvalBuf(source, sizeof(source) - 1, descriptor,
                               "delayed_gesture.js"));
  auto callback = descriptor.GetProperty("value")
                      .GetProperty(0)
                      .GetProperty("callbacks")
                      .GetProperty(0)
                      .GetProperty("callback");
  instance->SetAttributeSlot(0, descriptor);
  EXPECT_EQ(instance->create_element_tree_task_.get(), scheduled_task);
  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  auto* target = static_cast<Element*>(root->children()[0].get());
  ASSERT_EQ(target->gesture_map().count(1), 1u);
  auto stored_callback = target->gesture_map()
                             .find(1)
                             ->second->gesture_callbacks()[0]
                             .lepus_object_;
  EXPECT_TRUE(stored_callback.IsEqual(callback));
  stored_callback.SetProperty("state", lepus::Value(7));
  EXPECT_EQ(callback.GetProperty("state").Number(), 7);
  EXPECT_TRUE(prepared.result_->children()[0]->gesture_map().empty());
}

TEST_P(ElementTemplateInstanceTest,
       DirectGestureWaitsForAttachmentAndUsesLatestPreparedValue) {
  for (bool nested_target : {false, true}) {
    auto runtime = CreatePAPIRuntime();
    auto instance = CreateCompiledCallbackInstance(runtime, nested_target);
    instance->SetAttributeSlot(0, GestureDescriptor({1}, 1));
    instance->EnsureCreateElementTreeTaskScheduled();
    ASSERT_NE(instance->create_element_tree_task_, nullptr);
    instance->create_element_tree_task_->Run();
    EXPECT_EQ(instance->PeekMaterializedRoot(), nullptr);
    instance->SetAttributeSlot(0, GestureDescriptor({2, 3}, 2));
    EXPECT_EQ(instance->PeekMaterializedRoot(), nullptr);

    auto root = instance->GetRoot();
    ASSERT_NE(root, nullptr);
    auto* target = nested_target
                       ? static_cast<Element*>(root->children()[0].get())
                       : root.get();
    EXPECT_EQ(target->gesture_map().count(1), 0u);
    ASSERT_EQ(target->gesture_map().size(), 2u);
    if (nested_target) {
      EXPECT_TRUE(root->gesture_map().empty());
    }
    target->ConsumeAllAttributes();
    EXPECT_FALSE(target->config_flatten_);
    EXPECT_EQ(target->data_model_->attributes().count("main-thread:gesture"),
              0u);
    const auto& detector = target->gesture_map().find(2)->second;
    EXPECT_EQ(detector->gesture_type(), GestureType::PAN);
    EXPECT_TRUE(detector->gesture_config_in_lepus_value()
                    .GetProperty("enabled")
                    .Bool());
    ASSERT_EQ(detector->gesture_callbacks().size(), 1u);
    const auto& callback = detector->gesture_callbacks()[0];
    EXPECT_EQ(callback.name_, "onUpdate");
    EXPECT_EQ(callback.ctx_, runtime.get());
    EXPECT_EQ(callback.lepus_object_.GetProperty("version").Number(), 2);
    for (const auto* key :
         {kGestureWaitFor, kGestureSimultaneous, kGestureContinueWith}) {
      EXPECT_EQ(detector->relation_map().at(key), std::vector<uint32_t>({12}));
    }
  }
}

TEST_P(ElementTemplateInstanceTest,
       DirectGesturePreservesLiveWorkletContextAcrossStorageAndUpdates) {
  auto runtime = CreatePAPIRuntime();
  auto* context = runtime::MTSRuntime::ToQuickContext(runtime.get());
  ASSERT_NE(context, nullptr);
  auto instance = CreateCompiledCallbackInstance(runtime, true);
  lepus::Value descriptor;
  constexpr char source[] = R"JS(({
    type: 'gesture',
    value: [{id: 1, type: 0, config: {enabled: true},
      callbacks: [{name: 'onUpdate', callback: {state: 0}}],
      relationMap: {waitFor: [], simultaneous: [], continueWith: []}}]
  }))JS";
  ASSERT_TRUE(context->EvalBuf(source, sizeof(source) - 1, descriptor,
                               "gesture_context.js"));
  auto prepared_callback = descriptor.GetProperty("value")
                               .GetProperty(0)
                               .GetProperty("callbacks")
                               .GetProperty(0)
                               .GetProperty("callback");
  ASSERT_TRUE(prepared_callback.IsJSValue());
  auto slots = lepus::CArray::Create();
  slots->emplace_back(descriptor);
  instance->SetAttributeSlots(lepus::Value(slots));
  auto preparation_task = instance->CreateElementTreeTask(
      tasm->template_entries_[DEFAULT_ENTRY_NAME].get());
  preparation_task->Run();
  auto prepared = preparation_task->GetFuture().get();
  EXPECT_TRUE(prepared.prepared_attribute_slots_.GetProperty(0).IsEmpty());
  ASSERT_NE(prepared.result_, nullptr);
  EXPECT_TRUE(prepared.result_->children()[0].get()->gesture_map().empty());
  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  auto* target = static_cast<Element*>(root->children()[0].get());
  ASSERT_EQ(target->gesture_map().size(), 1u);
  auto live_callback = target->gesture_map()
                           .find(1)
                           ->second->gesture_callbacks()[0]
                           .lepus_object_;
  ASSERT_TRUE(live_callback.IsJSValue());
  EXPECT_TRUE(live_callback.IsEqual(prepared_callback));
  live_callback.SetProperty("state", lepus::Value(7));
  EXPECT_EQ(prepared_callback.GetProperty("state").Number(), 7);

  instance->SetAttributeSlot(0, descriptor);
  auto updated_callback = target->gesture_map()
                              .find(1)
                              ->second->gesture_callbacks()[0]
                              .lepus_object_;
  EXPECT_TRUE(updated_callback.IsEqual(prepared_callback));
  updated_callback.SetProperty("state", lepus::Value(9));
  EXPECT_EQ(prepared_callback.GetProperty("state").Number(), 9);
  // Detector config is converted on consumption while the callback stays live.
  descriptor.GetProperty("value")
      .GetProperty(0)
      .GetProperty("config")
      .SetProperty("enabled", lepus::Value(false));
  EXPECT_TRUE(target->gesture_map()
                  .find(1)
                  ->second->gesture_config_in_lepus_value()
                  .GetProperty("enabled")
                  .Bool());
}

TEST_P(ElementTemplateInstanceTest,
       OrdinarySlotUpdatesKeepActiveDirectGestureDetector) {
  for (bool use_js_descriptor : {false, true}) {
    SCOPED_TRACE(use_js_descriptor);
    auto runtime = CreatePAPIRuntime();
    auto* context = runtime::MTSRuntime::ToQuickContext(runtime.get());
    ASSERT_NE(context, nullptr);
    auto instance = CreateCompiledCallbackInstance(runtime, true);
    lepus::Value descriptor;
    if (use_js_descriptor) {
      constexpr char source[] = R"JS(({
        type: 'gesture',
        value: [{id: 1, type: 0, config: {enabled: true},
          callbacks: [{name: 'onUpdate', callback: {activeState: 0}}],
          relationMap: {waitFor: [], simultaneous: [], continueWith: []}}]
      }))JS";
      ASSERT_TRUE(context->EvalBuf(source, sizeof(source) - 1, descriptor,
                                   "ordinary_slot_gesture.js"));
    } else {
      descriptor = GestureDescriptor({1}, 1);
    }
    instance->SetAttributeSlot(0, descriptor);
    auto root = instance->GetRoot();
    ASSERT_NE(root, nullptr);
    auto* target = static_cast<Element*>(root->children()[0].get());
    auto page = manager->CreateFiberPage("page", 0);
    manager->SetFiberPageElement(page);
    page->InsertNode(root);
    auto options = std::make_shared<PipelineOptions>();
    manager->OnPatchFinish(options);
    EXPECT_FALSE(target->dirty_ & Element::kDirtyGesture);
    ASSERT_EQ(target->gesture_map().count(1), 1u);
    auto detector = target->gesture_map().find(1)->second;
    auto callback = detector->gesture_callbacks()[0].lepus_object_;
    callback.SetProperty("activeState", lepus::Value(42));
    if (use_js_descriptor) {
      lepus::Value replacement_callback;
      constexpr char replacement[] = "({activeState: -1})";
      ASSERT_TRUE(context->EvalBuf(replacement, sizeof(replacement) - 1,
                                   replacement_callback,
                                   "replacement_callback.js"));
      descriptor.GetProperty("value")
          .GetProperty(0)
          .GetProperty("callbacks")
          .GetProperty(0)
          .SetProperty("callback", replacement_callback);
    }

    instance->SetAttributeSlot(1, lepus::Value("updated"));
    EXPECT_FALSE(target->dirty_ & Element::kDirtyGesture);
    EXPECT_EQ(target->gesture_map().find(1)->second.get(), detector.get());
    EXPECT_EQ(target->gesture_map()
                  .find(1)
                  ->second->gesture_callbacks()[0]
                  .lepus_object_.GetProperty("activeState")
                  .Number(),
              42);
    target->ConsumeAllAttributes();
    EXPECT_FALSE(target->config_flatten_);
  }
}

TEST_P(ElementTemplateInstanceTest,
       DirectGestureCallbackUpdatesKeepRecognizerAndRecognitionChangesDirtyIt) {
  auto runtime = CreatePAPIRuntime();
  auto instance = CreateCompiledCallbackInstance(runtime, true);
  instance->SetAttributeSlot(0, GestureDescriptor({1, 2}, 1, 2));
  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  auto* target = static_cast<Element*>(root->children()[0].get());
  auto page = manager->CreateFiberPage("page", 0);
  manager->SetFiberPageElement(page);
  page->InsertNode(root);
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options);
  ASSERT_EQ(target->gesture_map().count(1), 1u);
  auto detector = target->gesture_map().find(1)->second;
  ASSERT_EQ(target->gesture_map().count(2), 1u);
  auto second_detector = target->gesture_map().find(2)->second;
  instance->SetAttributeSlot(0, GestureDescriptor({1, 2}, 2, 2));
  EXPECT_FALSE(target->dirty_ & Element::kDirtyGesture);
  EXPECT_EQ(target->gesture_map().find(1)->second.get(), detector.get());
  EXPECT_EQ(target->gesture_map().find(2)->second.get(), second_detector.get());
  for (const auto& current : {detector, second_detector}) {
    ASSERT_EQ(current->gesture_callbacks().size(), 2u);
    EXPECT_EQ(current->gesture_callbacks()[0].name_, "onUpdate");
    EXPECT_EQ(current->gesture_callbacks()[1].name_, "onEnd");
    for (int index = 0; index < 2; ++index) {
      EXPECT_EQ(current->gesture_callbacks()[index]
                    .lepus_object_.GetProperty("version")
                    .Number(),
                2 + index);
    }
    for (const auto* key :
         {kGestureWaitFor, kGestureSimultaneous, kGestureContinueWith}) {
      const auto id = current->gesture_id();
      EXPECT_EQ(current->relation_map().at(key),
                std::vector<uint32_t>({id + 10, id + 11}));
    }
  }

  for (const auto* field : {"config", "type", "relationMap", "callbacks"}) {
    SCOPED_TRACE(field);
    instance->SetAttributeSlot(0, GestureDescriptor({1}, 1));
    manager->OnPatchFinish(options);
    auto previous = target->gesture_map().find(1)->second;
    auto next = GestureDescriptor({1}, 2);
    auto gesture = next.GetProperty("value").GetProperty(0);
    if (std::string(field) == "config") {
      gesture.GetProperty("config").SetProperty("enabled", lepus::Value(false));
    } else if (std::string(field) == "type") {
      gesture.SetProperty("type",
                          lepus::Value(static_cast<int>(GestureType::TAP)));
    } else if (std::string(field) == "relationMap") {
      auto wait_for = lepus::CArray::Create();
      wait_for->emplace_back(lepus::Value(77));
      gesture.GetProperty("relationMap")
          .SetProperty("waitFor", lepus::Value(wait_for));
    } else {
      gesture.GetProperty("callbacks")
          .GetProperty(0)
          .SetProperty("name", lepus::Value("onEnd"));
    }
    instance->SetAttributeSlot(0, next);
    EXPECT_TRUE(target->dirty_ & Element::kDirtyGesture);
    EXPECT_NE(target->gesture_map().find(1)->second.get(), previous.get());
  }
}

TEST_P(ElementTemplateInstanceTest,
       DirectGestureUpdateAndRemovalPreserveUnrelatedDetectors) {
  auto runtime = CreatePAPIRuntime();
  auto instance = CreateCompiledCallbackInstance(runtime, true);
  ElementInfo sibling_info;
  sibling_info.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  sibling_info.attributes_ =
      std::make_shared<const TemplateAttributes>(TemplateAttributes{
          Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC,
                    base::String("main-thread:gesture"), lepus::Value(), 2}});
  tasm->template_entries_[DEFAULT_ENTRY_NAME]
      ->template_bundle_.element_template_infos_["spread_template"]
      ->elements_[0]
      .children_.emplace_back(std::move(sibling_info));
  instance->SetAttributeSlot(0, GestureDescriptor({1, 2}, 1));
  instance->SetAttributeSlot(2, GestureDescriptor({7}, 5));
  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  ASSERT_EQ(root->children().size(), 2u);
  auto* target = static_cast<Element*>(root->children()[0].get());
  auto* sibling = static_cast<Element*>(root->children()[1].get());
  ASSERT_EQ(sibling->gesture_map().size(), 1u);
  auto sibling_detector = sibling->gesture_map().find(7)->second;
  ASSERT_NE(sibling_detector, nullptr);
  target->SetGestureDetector(99,
                             GestureDetectorImpl(99, GestureType::PAN, {}, {}));
  auto page = manager->CreateFiberPage("page", 0);
  manager->SetFiberPageElement(page);
  page->InsertNode(root);
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options);

  instance->SetAttributeSlot(0, GestureDescriptor({2, 3}, 0));
  EXPECT_EQ(target->gesture_map().count(1), 0u);
  EXPECT_EQ(target->gesture_map().count(99), 1u);
  ASSERT_EQ(target->gesture_map().size(), 3u);
  const auto& detector = target->gesture_map().find(2)->second;
  EXPECT_FALSE(
      detector->gesture_config_in_lepus_value().GetProperty("enabled").Bool());
  ASSERT_EQ(detector->gesture_callbacks().size(), 1u);
  EXPECT_EQ(detector->gesture_callbacks()[0]
                .lepus_object_.GetProperty("version")
                .Number(),
            0);
  EXPECT_EQ(detector->gesture_callbacks()[0].ctx_, runtime.get());
  target->ConsumeAllAttributes();
  EXPECT_FALSE(target->config_flatten_);
  EXPECT_EQ(target->data_model_->attributes().count("has-react-gesture"), 1u);
  EXPECT_FALSE(sibling->dirty_ & Element::kDirtyGesture);
  EXPECT_EQ(sibling->gesture_map().find(7)->second.get(),
            sibling_detector.get());

  instance->SetAttributeSlot(0, lepus::Value());
  ASSERT_EQ(target->gesture_map().size(), 1u);
  EXPECT_EQ(target->gesture_map().count(99), 1u);
  EXPECT_EQ(target->data_model_->attributes().count("has-react-gesture"), 0u);
  EXPECT_TRUE(target->dirty_ & Element::kDirtyGesture);
  ASSERT_EQ(sibling->gesture_map().size(), 1u);
  EXPECT_EQ(sibling->gesture_map().find(7)->second.get(),
            sibling_detector.get());
  EXPECT_EQ(sibling->data_model_->attributes().count("has-react-gesture"), 1u);
  EXPECT_FALSE(sibling->dirty_ & Element::kDirtyGesture);
  instance->SetAttributeSlot(2, GestureDescriptor({7}, 9));
  EXPECT_FALSE(sibling->dirty_ & Element::kDirtyGesture);
  EXPECT_EQ(sibling_detector->gesture_callbacks()[0]
                .lepus_object_.GetProperty("version")
                .Number(),
            9);
  EXPECT_TRUE(root->gesture_map().empty());
}

TEST_P(ElementTemplateInstanceTest,
       SpreadEventAndGestureStoragePreservesLiveContextAndSanitizesWorker) {
  for (bool refactored : {false, true}) {
    SCOPED_TRACE(refactored);
    manager->config_->SetEnableEventHandleRefactor(refactored);
    auto runtime = CreatePAPIRuntime();
    auto* context = runtime::MTSRuntime::ToQuickContext(runtime.get());
    ASSERT_NE(context, nullptr);
    auto instance = CreateCompiledSpreadInstance(true);
    tasm->template_entries_[DEFAULT_ENTRY_NAME]->SetVm(runtime);

    lepus::Value harness;
    constexpr char source[] = R"JS((() => {
      globalThis.tapCtx = {kind: 'tap', count: 0, _jsFn: {cb: {_jsFnId: 1}}};
      globalThis.moveCtx = {kind: 'move', count: 0, _jsFn: {cb: {_jsFnId: 2}}};
      globalThis.gestureCtx = {kind: 'gesture', state: 0};
      globalThis.registry = new FinalizationRegistry(function() {});
      globalThis.runWorklet = function(ctx) {
        if (ctx.kind === 'tap') {
          globalThis.sameTapCtx = ctx === globalThis.tapCtx;
        } else if (ctx.kind === 'move') {
          globalThis.sameMoveCtx = ctx === globalThis.moveCtx;
        }
        globalThis.registry.register(ctx._jsFn.cb, 1);
        ctx.count++;
      };
      const label = ['initial'];
      const spread = {
        class: 'spread-box',
        'data-label': label,
        'main-thread:catchtap': {type: 'worklet', value: globalThis.tapCtx},
        'main-thread:bindtouchmove': {
          type: 'worklet',
          value: globalThis.moveCtx,
        },
        'main-thread:gesture': {
          type: 'gesture',
          value: [{
            id: 1,
            type: 0,
            config: {enabled: true},
            callbacks: [{name: 'onUpdate', callback: globalThis.gestureCtx}],
            relationMap: {waitFor: [], simultaneous: [], continueWith: []},
          }],
        },
      };
      return {
        spread,
        slots: [spread],
        mutateOrdinary() {
          label[0] = 'mutated';
        },
      };
    })())JS";
    ASSERT_TRUE(context->EvalBuf(source, sizeof(source) - 1, harness,
                                 "spread_mts_storage.js"));

    instance->SetAttributeSlots(harness.GetProperty("slots"));
    EXPECT_TRUE(runtime->CallClosure(harness.GetProperty("mutateOrdinary"))
                    .IsUndefined());

    auto stored_spread = instance->attribute_slots_.GetProperty(0);
    ASSERT_TRUE(stored_spread.IsTable());
    EXPECT_TRUE(stored_spread.GetProperty("main-thread:catchtap")
                    .GetProperty("value")
                    .IsJSValue());
    EXPECT_TRUE(stored_spread.GetProperty("main-thread:catchtap")
                    .GetProperty("value")
                    .IsEqual(runtime->GetGlobalData("tapCtx")));
    EXPECT_TRUE(stored_spread.GetProperty("main-thread:gesture")
                    .GetProperty("value")
                    .GetProperty(0)
                    .GetProperty("callbacks")
                    .GetProperty(0)
                    .GetProperty("callback")
                    .IsEqual(runtime->GetGlobalData("gestureCtx")));

    auto task = instance->CreateElementTreeTask(
        tasm->template_entries_[DEFAULT_ENTRY_NAME].get());
    task->Run();
    auto prepared = task->GetFuture().get();
    auto prepared_spread = prepared.prepared_attribute_slots_.GetProperty(0);
    ASSERT_TRUE(prepared_spread.IsTable());
    EXPECT_TRUE(prepared_spread.GetProperty("main-thread:catchtap").IsEmpty());
    EXPECT_TRUE(
        prepared_spread.GetProperty("main-thread:bindtouchmove").IsEmpty());
    EXPECT_TRUE(prepared_spread.GetProperty("main-thread:gesture").IsEmpty());
    EXPECT_EQ(prepared_spread.GetProperty("class").StdString(), "spread-box");
    EXPECT_EQ(
        prepared_spread.GetProperty("data-label").GetProperty(0).StdString(),
        "initial");
    ASSERT_NE(prepared.result_, nullptr);
    EXPECT_TRUE(prepared.result_->children()[0]->event_map().empty());
    EXPECT_TRUE(prepared.result_->children()[0]->lepus_event_map().empty());
    EXPECT_TRUE(prepared.result_->children()[0]->gesture_map().empty());

    auto root = instance->GetRoot();
    ASSERT_NE(root, nullptr);
    auto* target = static_cast<Element*>(root->children()[0].get());
    const auto* dataset_label = DatasetValue(target, base::String("label"));
    ASSERT_NE(dataset_label, nullptr);
    EXPECT_EQ(dataset_label->GetProperty(0).StdString(), "initial");
    EXPECT_EQ(target->data_model_->attributes().count("main-thread:gesture"),
              0u);
    target->ConsumeAllAttributes();
    EXPECT_FALSE(target->config_flatten_);

    ASSERT_EQ(target->gesture_map().count(1), 1u);
    auto live_gesture_cb = target->gesture_map()
                               .find(1)
                               ->second->gesture_callbacks()[0]
                               .lepus_object_;
    ASSERT_TRUE(live_gesture_cb.IsJSValue());
    live_gesture_cb.SetProperty("state", lepus::Value(19));
    EXPECT_EQ(
        runtime->GetGlobalData("gestureCtx").GetProperty("state").Number(), 19);

    ASSERT_NE(target->lepus_event_map().find("tap"),
              target->lepus_event_map().end());
    EXPECT_TRUE(
        target->lepus_event_map().find("tap")->second->lepus_object().IsEqual(
            runtime->GetGlobalData("tapCtx")));
    ASSERT_NE(target->lepus_event_map().find("touchmove"),
              target->lepus_event_map().end());
    EXPECT_TRUE(target->lepus_event_map()
                    .find("touchmove")
                    ->second->lepus_object()
                    .IsEqual(runtime->GetGlobalData("moveCtx")));
    if (refactored) {
      root->MarkAttached();
      target->MarkAttached();
      event::EventDispatcher::DispatchEvent(
          *target, fml::MakeRefCounted<event::TouchEvent>("tap"));
      event::EventDispatcher::DispatchEvent(
          *target, fml::MakeRefCounted<event::TouchEvent>("touchmove"));
      EXPECT_TRUE(runtime->GetGlobalData("sameTapCtx").Bool());
      EXPECT_TRUE(runtime->GetGlobalData("sameMoveCtx").Bool());
      EXPECT_EQ(runtime->GetGlobalData("tapCtx").GetProperty("count").Number(),
                1);
      EXPECT_EQ(runtime->GetGlobalData("moveCtx").GetProperty("count").Number(),
                1);
    }
  }
}

TEST_P(ElementTemplateInstanceTest,
       SpreadEventMultiSourceOverrideNullClearingAndFallback) {
  for (bool refactored : {false, true}) {
    SCOPED_TRACE(refactored);
    manager->config_->SetEnableEventHandleRefactor(refactored);
    auto runtime = CreatePAPIRuntime();
    auto* context = runtime::MTSRuntime::ToQuickContext(runtime.get());
    ASSERT_NE(context, nullptr);
    auto instance = CreateCompiledSpreadInstance(false);
    const auto& entry = tasm->template_entries_[DEFAULT_ENTRY_NAME];
    entry->SetVm(runtime);
    entry->template_bundle_.element_template_infos_["spread_template"]
        ->elements_[0]
        .attributes_ =
        std::make_shared<const TemplateAttributes>(TemplateAttributes{
            Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC,
                      base::String("main-thread:bindtap"), lepus::Value(), 0},
            Attribute{ATTRIBUTE_BINDING_TYPE_SPREAD, base::String("spread"),
                      lepus::Value(), 1},
            Attribute{ATTRIBUTE_BINDING_TYPE_SPREAD, base::String("spread"),
                      lepus::Value(), 2}});

    lepus::Value harness;
    constexpr char source[] = R"JS((() => {
      globalThis.fired = [];
      globalThis.runWorklet = function(ctx) {
        globalThis.fired.push(ctx.id);
      };
      return {
        directTap: {type: 'worklet', value: {id: 'direct'}},
        spread1Tap: {
          'main-thread:bindtap': {type: 'worklet', value: {id: 'spread1'}},
        },
        spread2Tap: {
          'main-thread:bindtap': {type: 'worklet', value: {id: 'spread2'}},
        },
        spread2Null: {'main-thread:bindtap': null},
        spreadEmpty: {id: 'keep-id'},
      };
    })())JS";
    ASSERT_TRUE(context->EvalBuf(source, sizeof(source) - 1, harness,
                                 "spread_event_override.js"));

    auto slots = lepus::CArray::Create();
    slots->emplace_back(harness.GetProperty("directTap"));
    slots->emplace_back(harness.GetProperty("spread1Tap"));
    slots->emplace_back(harness.GetProperty("spread2Tap"));
    instance->SetAttributeSlots(lepus::Value(slots));

    auto root = instance->GetRoot();
    ASSERT_NE(root, nullptr);
    root->FiberAddEvent("bindEvent", "tap", lepus::Value("btsTapHandler"),
                        DEFAULT_ENTRY_NAME);
    root->MarkAttached();

    auto resolve_active_tap = [&]() {
      const auto installed = root->lepus_event_map().find("tap");
      std::string map_id =
          (installed != root->lepus_event_map().end() &&
           installed->second->lepus_object().IsObject())
              ? installed->second->lepus_object().GetProperty("id").StdString()
              : std::string("none");
      if (!refactored) {
        return map_id;
      }
      event::EventDispatcher::DispatchEvent(
          *root, fml::MakeRefCounted<event::TouchEvent>("tap"));
      auto fired = runtime->GetGlobalData("fired");
      const int len = fired.GetLength();
      std::string last = len > 0 ? fired.GetProperty(len - 1).StdString()
                                 : std::string("none");
      EXPECT_EQ(last, map_id);
      lepus::Value ignored;
      context->EvalBuf("globalThis.fired = []", 21, ignored, "reset.js");
      return last;
    };

    EXPECT_EQ(resolve_active_tap(), "spread2");

    // Deleting the key in spread 2 falls back to spread 1.
    instance->SetAttributeSlot(2, harness.GetProperty("spreadEmpty"));
    EXPECT_EQ(resolve_active_tap(), "spread1");

    // Explicit null in spread 2 overrides earlier sources without dropping BTS.
    instance->SetAttributeSlot(2, harness.GetProperty("spread2Null"));
    EXPECT_EQ(resolve_active_tap(), "none");
    ASSERT_NE(root->event_map().find("tap"), root->event_map().end());
    EXPECT_EQ(root->event_map().find("tap")->second->function().str(),
              "btsTapHandler");

    // Removing spread 2 and clearing spread 1 falls back to direct slot 0.
    instance->SetAttributeSlot(2, lepus::Value());
    instance->SetAttributeSlot(1, lepus::Value());
    EXPECT_EQ(resolve_active_tap(), "direct");
  }
}

TEST_P(ElementTemplateInstanceTest,
       SpreadGestureMultiSourceOverrideFallbackAndInPlaceCallbackRefresh) {
  auto runtime = CreatePAPIRuntime();
  auto instance = CreateCompiledSpreadInstance(true);
  const auto& entry = tasm->template_entries_[DEFAULT_ENTRY_NAME];
  entry->SetVm(runtime);
  auto& target_info =
      entry->template_bundle_.element_template_infos_["spread_template"]
          ->elements_[0]
          .children_[0];
  target_info.attributes_ =
      std::make_shared<const TemplateAttributes>(TemplateAttributes{
          Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC,
                    base::String("main-thread:gesture"), lepus::Value(), 0},
          Attribute{ATTRIBUTE_BINDING_TYPE_SPREAD, base::String("spread"),
                    lepus::Value(), 1},
          Attribute{ATTRIBUTE_BINDING_TYPE_SPREAD, base::String("spread"),
                    lepus::Value(), 2},
          Attribute{ATTRIBUTE_BINDING_TYPE_STATIC, base::String("flatten"),
                    lepus::Value(true), 0},
          Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC, base::String("data-label"),
                    lepus::Value(), 3}});

  auto make_spread = [](const char* cls, const lepus::Value* gesture_opt) {
    auto dict = lepus::Dictionary::Create();
    if (cls != nullptr) {
      dict->SetValue("class", lepus::Value(cls));
    }
    if (gesture_opt != nullptr) {
      dict->SetValue("main-thread:gesture", *gesture_opt);
    }
    return lepus::Value(dict);
  };

  auto slots = lepus::CArray::Create();
  slots->emplace_back(GestureDescriptor({1}, 1));
  slots->emplace_back(make_spread("box-a", nullptr));
  slots->emplace_back(lepus::Value());
  slots->emplace_back(lepus::Value("initial"));
  instance->SetAttributeSlots(lepus::Value(slots));

  auto root = instance->GetRoot();
  ASSERT_NE(root, nullptr);
  auto* target = static_cast<Element*>(root->children()[0].get());
  auto page = manager->CreateFiberPage("page", 0);
  manager->SetFiberPageElement(page);
  page->InsertNode(root);
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options);

  ASSERT_EQ(target->gesture_map().count(1), 1u);
  auto detector1 = target->gesture_map().find(1)->second;
  EXPECT_FALSE(target->config_flatten_);

  // Ordinary spread update without gesture key keeps active direct recognizer.
  instance->SetAttributeSlot(1, make_spread("box-b", nullptr));
  EXPECT_FALSE(target->dirty_ & Element::kDirtyGesture);
  EXPECT_EQ(target->gesture_map().find(1)->second.get(), detector1.get());

  // Spread 1 gesture overrides direct slot 0.
  auto g2_v1 = GestureDescriptor({2}, 1);
  instance->SetAttributeSlot(1, make_spread("box-b", &g2_v1));
  EXPECT_TRUE(target->dirty_ & Element::kDirtyGesture);
  EXPECT_EQ(target->gesture_map().count(1), 0u);
  ASSERT_EQ(target->gesture_map().count(2), 1u);
  auto detector2 = target->gesture_map().find(2)->second;
  manager->OnPatchFinish(options);

  // In-place callback refresh within spread 1 keeps recognizer pointer even
  // when ordinary attributes in the same spread change.
  auto g2_v2 = GestureDescriptor({2}, 2);
  instance->SetAttributeSlot(1, make_spread("box-c", &g2_v2));
  EXPECT_FALSE(target->dirty_ & Element::kDirtyGesture);
  EXPECT_EQ(target->gesture_map().find(2)->second.get(), detector2.get());
  EXPECT_EQ(detector2->gesture_callbacks()[0]
                .lepus_object_.GetProperty("version")
                .Number(),
            2);
  // Unrelated dynamic slot update also keeps spread recognizer untouched.
  instance->SetAttributeSlot(3, lepus::Value("next-label"));
  EXPECT_FALSE(target->dirty_ & Element::kDirtyGesture);
  EXPECT_EQ(target->gesture_map().find(2)->second.get(), detector2.get());

  // Explicit empty/null main-thread:gesture in spread 2 clears active
  // detectors.
  lepus::Value empty_gesture;
  instance->SetAttributeSlot(2, make_spread("box-d", &empty_gesture));
  EXPECT_TRUE(target->dirty_ & Element::kDirtyGesture);
  EXPECT_TRUE(target->gesture_map().empty());
  EXPECT_EQ(target->data_model_->attributes().count("has-react-gesture"), 0u);
  manager->OnPatchFinish(options);

  // Deleting main-thread:gesture from spread 2 falls back to spread 1 (id 2).
  instance->SetAttributeSlot(2, make_spread("box-d", nullptr));
  EXPECT_TRUE(target->dirty_ & Element::kDirtyGesture);
  ASSERT_EQ(target->gesture_map().count(2), 1u);
  EXPECT_EQ(target->data_model_->attributes().count("has-react-gesture"), 1u);
  manager->OnPatchFinish(options);

  // Deleting main-thread:gesture from spread 1 falls back to direct slot 0 (id
  // 1).
  instance->SetAttributeSlot(1, make_spread("box-c", nullptr));
  EXPECT_TRUE(target->dirty_ & Element::kDirtyGesture);
  EXPECT_EQ(target->gesture_map().count(2), 0u);
  ASSERT_EQ(target->gesture_map().count(1), 1u);
  manager->OnPatchFinish(options);

  // Clearing direct slot 0 removes the remaining detector.
  instance->SetAttributeSlot(0, lepus::Value());
  EXPECT_TRUE(target->dirty_ & Element::kDirtyGesture);
  EXPECT_TRUE(target->gesture_map().empty());
  EXPECT_EQ(target->data_model_->attributes().count("has-react-gesture"), 0u);
}

TEST_P(ElementTemplateInstanceTest,
       TypedTemplateLiveEventAndGesturePreservesIdentityAcrossUpdates) {
  for (bool refactored : {false, true}) {
    SCOPED_TRACE(refactored);
    manager->config_->SetEnableEventHandleRefactor(refactored);
    auto runtime = CreatePAPIRuntime();
    auto* context = runtime::MTSRuntime::ToQuickContext(runtime.get());
    ASSERT_NE(context, nullptr);
    tasm->template_entries_[DEFAULT_ENTRY_NAME]->SetVm(runtime);

    lepus::Value harness;
    constexpr char source[] = R"JS((() => {
      globalThis.tapCtxV1 = {kind: 'tap-v1', count: 0, _jsFn: {cb: {_jsFnId: 1}}};
      globalThis.tapCtxV2 = {kind: 'tap-v2', count: 0, _jsFn: {cb: {_jsFnId: 2}}};
      globalThis.gestureCtxV1 = {kind: 'gesture-v1', state: 0};
      globalThis.gestureCtxV2 = {kind: 'gesture-v2', state: 10};
      globalThis.registry = new FinalizationRegistry(function() {});
      globalThis.runWorklet = function(ctx) {
        if (ctx.kind === 'tap-v1') {
          globalThis.sameTapCtxV1 = ctx === globalThis.tapCtxV1;
        } else if (ctx.kind === 'tap-v2') {
          globalThis.sameTapCtxV2 = ctx === globalThis.tapCtxV2;
        }
        globalThis.registry.register(ctx._jsFn.cb, 1);
        ctx.count++;
      };
      const label = ['initial'];
      const makeGesture = (id, cb) => ({
        type: 'gesture',
        value: [{
          id,
          type: 0,
          config: {enabled: true},
          callbacks: [{name: 'onUpdate', callback: cb}],
          relationMap: {waitFor: [], simultaneous: [], continueWith: []},
        }],
      });
      const initialAttrs = {
        class: 'typed-page',
        'data-label': label,
        'main-thread:catchtap': {type: 'worklet', value: globalThis.tapCtxV1},
        'main-thread:gesture': makeGesture(1, globalThis.gestureCtxV1),
      };
      const updatedAttrsSameGesture = {
        class: 'typed-page-updated',
        'data-label': ['updated'],
        'main-thread:catchtap': {type: 'worklet', value: globalThis.tapCtxV2},
        'main-thread:gesture': makeGesture(1, globalThis.gestureCtxV2),
      };
      const clearedAttrs = {
        class: 'typed-page-cleared',
        'main-thread:gesture': null,
      };
      return {
        initialAttrs,
        updatedAttrsSameGesture,
        clearedAttrs,
        mutateOrdinary() {
          label[0] = 'mutated';
        },
      };
    })())JS";
    ASSERT_TRUE(context->EvalBuf(source, sizeof(source) - 1, harness,
                                 "typed_mts_storage.js"));

    lepus::Value page_args[] = {lepus::Value("page"),
                                harness.GetProperty("initialAttrs"),
                                lepus::Value(), lepus::Value(0)};
    auto page_handle = RendererFunctions::FiberCreateTypedElementTemplate(
        context, page_args, 4);
    ASSERT_TRUE(page_handle.IsRefCounted());
    auto page_instance = fml::static_ref_ptr_cast<ElementTemplateInstance>(
        page_handle.RefCounted());
    EXPECT_TRUE(runtime->CallClosure(harness.GetProperty("mutateOrdinary"))
                    .IsUndefined());

    auto stored_attrs = page_instance->attribute_slots_.GetProperty(0);
    ASSERT_TRUE(stored_attrs.IsTable());
    EXPECT_TRUE(stored_attrs.GetProperty("main-thread:catchtap")
                    .GetProperty("value")
                    .IsJSValue());
    EXPECT_TRUE(stored_attrs.GetProperty("main-thread:catchtap")
                    .GetProperty("value")
                    .IsEqual(runtime->GetGlobalData("tapCtxV1")));
    EXPECT_TRUE(stored_attrs.GetProperty("main-thread:gesture")
                    .GetProperty("value")
                    .GetProperty(0)
                    .GetProperty("callbacks")
                    .GetProperty(0)
                    .GetProperty("callback")
                    .IsEqual(runtime->GetGlobalData("gestureCtxV1")));
    EXPECT_EQ(stored_attrs.GetProperty("data-label").GetProperty(0).StdString(),
              "initial");

    // Cross-thread serialization + ShallowCopy must sanitize JSValues without
    // modifying live stored slot 0 descriptors.
    lepus::Value serialize_args[] = {page_handle};
    auto serialized = RendererFunctions::FiberSerializeElementTemplate(
        context, serialize_args, 1);
    auto message = fml::MakeRefCounted<runtime::MessageEvent>(
        runtime::ContextProxy::Type::kCoreContext,
        runtime::ContextProxy::Type::kJSContext,
        std::make_unique<pub::ValueImplLepus>(serialized));
    auto copied_message = runtime::MessageEvent::ShallowCopy(*message);
    auto copied_attrs =
        pub::ValueUtils::ConvertValueToLepusValue(*copied_message->message())
            .GetProperty("attributes");
    EXPECT_FALSE(copied_attrs.GetProperty("main-thread:catchtap")
                     .GetProperty("value")
                     .IsJSValue());
    EXPECT_TRUE(page_instance->attribute_slots_.GetProperty(0)
                    .GetProperty("main-thread:catchtap")
                    .GetProperty("value")
                    .IsJSValue());

    auto* page_root = manager->root();
    ASSERT_NE(page_root, nullptr);
    EXPECT_TRUE(page_root->is_page());
    const auto* dataset_label = DatasetValue(page_root, base::String("label"));
    ASSERT_NE(dataset_label, nullptr);
    EXPECT_EQ(dataset_label->GetProperty(0).StdString(), "initial");
    EXPECT_EQ(page_root->data_model_->attributes().count("main-thread:gesture"),
              0u);

    ASSERT_EQ(page_root->gesture_map().count(1), 1u);
    auto detector1 = page_root->gesture_map().find(1)->second;
    auto live_gesture_cb = detector1->gesture_callbacks()[0].lepus_object_;
    ASSERT_TRUE(live_gesture_cb.IsJSValue());
    live_gesture_cb.SetProperty("state", lepus::Value(19));
    EXPECT_EQ(
        runtime->GetGlobalData("gestureCtxV1").GetProperty("state").Number(),
        19);

    ASSERT_NE(page_root->lepus_event_map().find("tap"),
              page_root->lepus_event_map().end());
    EXPECT_TRUE(page_root->lepus_event_map()
                    .find("tap")
                    ->second->lepus_object()
                    .IsEqual(runtime->GetGlobalData("tapCtxV1")));
    if (refactored) {
      page_root->MarkAttached();
      event::EventDispatcher::DispatchEvent(
          *page_root, fml::MakeRefCounted<event::TouchEvent>("tap"));
      EXPECT_TRUE(runtime->GetGlobalData("sameTapCtxV1").Bool());
      EXPECT_EQ(
          runtime->GetGlobalData("tapCtxV1").GetProperty("count").Number(), 1);
    }

    auto options = std::make_shared<PipelineOptions>();
    manager->OnPatchFinish(options);

    // Slot 0 replacement updates MTS event context and gesture callback in
    // place without recreating the gesture detector for unchanged id 1.
    lepus::Value update_args[] = {
        page_handle, lepus::Value(0),
        harness.GetProperty("updatedAttrsSameGesture")};
    RendererFunctions::FiberSetAttributeOfElementTemplate(context, update_args,
                                                          3);
    EXPECT_FALSE(page_root->dirty_ & Element::kDirtyGesture);
    ASSERT_EQ(page_root->gesture_map().count(1), 1u);
    EXPECT_EQ(page_root->gesture_map().find(1)->second.get(), detector1.get());
    EXPECT_TRUE(detector1->gesture_callbacks()[0].lepus_object_.IsEqual(
        runtime->GetGlobalData("gestureCtxV2")));
    EXPECT_TRUE(page_root->lepus_event_map()
                    .find("tap")
                    ->second->lepus_object()
                    .IsEqual(runtime->GetGlobalData("tapCtxV2")));
    if (refactored) {
      event::EventDispatcher::DispatchEvent(
          *page_root, fml::MakeRefCounted<event::TouchEvent>("tap"));
      EXPECT_TRUE(runtime->GetGlobalData("sameTapCtxV2").Bool());
      EXPECT_EQ(
          runtime->GetGlobalData("tapCtxV2").GetProperty("count").Number(), 1);
    }

    // Explicit null clears gesture detector and omitting catchtap clears tap
    // worklet binding.
    update_args[2] = harness.GetProperty("clearedAttrs");
    RendererFunctions::FiberSetAttributeOfElementTemplate(context, update_args,
                                                          3);
    EXPECT_TRUE(page_root->gesture_map().empty());
    EXPECT_TRUE(page_root->dirty_ & Element::kDirtyGesture);
    const auto cleared_tap = page_root->lepus_event_map().find("tap");
    ASSERT_NE(cleared_tap, page_root->lepus_event_map().end());
    EXPECT_TRUE(cleared_tap->second->lepus_object().IsEmpty());
  }
}

TEST_P(ElementTemplateInstanceTest,
       TypedListTemplatePreservesLiveMtsCallbacksAndExcludesListInternalProps) {
  for (bool refactored : {false, true}) {
    SCOPED_TRACE(refactored);
    manager->config_->SetEnableEventHandleRefactor(refactored);
    auto runtime = CreatePAPIRuntime();
    auto* context = runtime::MTSRuntime::ToQuickContext(runtime.get());
    ASSERT_NE(context, nullptr);
    tasm->template_entries_[DEFAULT_ENTRY_NAME]->SetVm(runtime);

    lepus::Value harness;
    constexpr char source[] = R"JS((() => {
      globalThis.scrollCtx = {kind: 'scroll', count: 0, _jsFn: {cb: {_jsFnId: 3}}};
      globalThis.listGestureCtx = {kind: 'list-gesture', state: 5};
      globalThis.registry = new FinalizationRegistry(function() {});
      globalThis.runWorklet = function(ctx) {
        if (ctx.kind === 'scroll') {
          globalThis.sameScrollCtx = ctx === globalThis.scrollCtx;
        }
        globalThis.registry.register(ctx._jsFn.cb, 1);
        ctx.count++;
      };
      const label = ['list-initial'];
      return {
        attrs: {
          class: 'typed-list',
          'data-label': label,
          'component-at-index': function() {},
          'enqueue-component': function() {},
          'main-thread:bindscroll': {type: 'worklet', value: globalThis.scrollCtx},
          'main-thread:gesture': {
            type: 'gesture',
            value: [{
              id: 7,
              type: 0,
              config: {enabled: true},
              callbacks: [{name: 'onUpdate', callback: globalThis.listGestureCtx}],
              relationMap: {waitFor: [], simultaneous: [], continueWith: []},
            }],
          },
        },
        mutateOrdinary() {
          label[0] = 'mutated';
        },
      };
    })())JS";
    ASSERT_TRUE(context->EvalBuf(source, sizeof(source) - 1, harness,
                                 "typed_list_mts_storage.js"));

    lepus::Value list_args[] = {lepus::Value("list"),
                                harness.GetProperty("attrs"), lepus::Value(),
                                lepus::Value(1)};
    auto list_handle = RendererFunctions::FiberCreateTypedElementTemplate(
        context, list_args, 4);
    ASSERT_TRUE(list_handle.IsRefCounted());
    auto list_instance = fml::static_ref_ptr_cast<ElementTemplateInstance>(
        list_handle.RefCounted());
    EXPECT_TRUE(runtime->CallClosure(harness.GetProperty("mutateOrdinary"))
                    .IsUndefined());

    auto stored_attrs = list_instance->attribute_slots_.GetProperty(0);
    ASSERT_TRUE(stored_attrs.IsTable());
    EXPECT_TRUE(stored_attrs.GetProperty("component-at-index").IsEmpty());
    EXPECT_TRUE(stored_attrs.GetProperty("enqueue-component").IsEmpty());
    EXPECT_TRUE(stored_attrs.GetProperty("main-thread:bindscroll")
                    .GetProperty("value")
                    .IsJSValue());
    EXPECT_TRUE(stored_attrs.GetProperty("main-thread:bindscroll")
                    .GetProperty("value")
                    .IsEqual(runtime->GetGlobalData("scrollCtx")));
    EXPECT_EQ(stored_attrs.GetProperty("data-label").GetProperty(0).StdString(),
              "list-initial");

    auto list_root = list_instance->GetRoot();
    ASSERT_NE(list_root, nullptr);
    EXPECT_TRUE(list_root->is_list());
    EXPECT_EQ(list_root->data_model_->attributes().count("main-thread:gesture"),
              0u);
    EXPECT_EQ(list_root->event_map().count("component-at-index"), 0u);
    ASSERT_EQ(list_root->gesture_map().count(7), 1u);
    EXPECT_TRUE(
        list_root->gesture_map()
            .find(7)
            ->second->gesture_callbacks()[0]
            .lepus_object_.IsEqual(runtime->GetGlobalData("listGestureCtx")));
    ASSERT_NE(list_root->lepus_event_map().find("scroll"),
              list_root->lepus_event_map().end());
    EXPECT_TRUE(list_root->lepus_event_map()
                    .find("scroll")
                    ->second->lepus_object()
                    .IsEqual(runtime->GetGlobalData("scrollCtx")));

    if (refactored) {
      list_root->MarkAttached();
      event::EventDispatcher::DispatchEvent(
          *list_root, fml::MakeRefCounted<event::TouchEvent>("scroll"));
      EXPECT_TRUE(runtime->GetGlobalData("sameScrollCtx").Bool());
      EXPECT_EQ(
          runtime->GetGlobalData("scrollCtx").GetProperty("count").Number(), 1);
    }

    // Plain ConvertTemplateMapForStorage still deep-clones non-spread maps.
    auto plain_copy = ElementTemplateInstance::ConvertTemplateMapForStorage(
        harness.GetProperty("attrs"));
    EXPECT_FALSE(plain_copy.GetProperty("main-thread:bindscroll")
                     .GetProperty("value")
                     .IsJSValue());
  }
}

TEST_P(ElementTemplateInstanceTest,
       PAPIReplaceSlotChildrenReusesCompatibleSubtreesAndClearsOldBindings) {
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
  auto& templates = tasm->template_entries_[DEFAULT_ENTRY_NAME]
                        ->template_bundle_.element_template_infos_;

  auto card_info = std::make_shared<ElementTemplateInfo>();
  card_info->exist_ = true;
  ElementInfo card_root;
  card_root.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  card_root.attributes_ =
      std::make_shared<const TemplateAttributes>(TemplateAttributes{
          Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC, base::String("data-label"),
                    lepus::Value(), 0}});
  ElementInfo child_slot;
  child_slot.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_SLOT;
  child_slot.slot_index_ = 0;
  card_root.children_.emplace_back(std::move(child_slot));
  card_info->elements_.emplace_back(std::move(card_root));
  templates["replace_card"] = std::move(card_info);

  auto leaf_info = std::make_shared<ElementTemplateInfo>();
  leaf_info->exist_ = true;
  ElementInfo leaf_root;
  leaf_root.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_TEXT;
  leaf_root.attributes_ = std::make_shared<const TemplateAttributes>(
      TemplateAttributes{Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC,
                                   base::String("text"), lepus::Value(), 0}});
  leaf_info->elements_.emplace_back(std::move(leaf_root));
  templates["replace_leaf"] = std::move(leaf_info);

  auto make_compiled = [&](const char* key, const char* attr,
                           const lepus::Value& child_slots, int uid) {
    auto attrs = lepus::CArray::Create();
    attrs->emplace_back(lepus::Value(attr));
    lepus::Value args[] = {lepus::Value(key), lepus::Value(),
                           lepus::Value(attrs), child_slots, lepus::Value(uid)};
    return RendererFunctions::FiberCreateElementTemplate(ctx, args, 5);
  };

  lepus::Value page_args[] = {lepus::Value("page"), lepus::Value(),
                              lepus::Value(), lepus::Value(0)};
  auto page_val =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, page_args, 4);
  auto page =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(page_val);
  ASSERT_NE(page, nullptr);
  auto page_root = page->PeekMaterializedRoot();
  ASSERT_NE(page_root, nullptr);

  auto old_leaf_val =
      make_compiled("replace_leaf", "before-leaf", lepus::Value(), -2);
  auto old_slot0 = lepus::CArray::Create();
  old_slot0->emplace_back(old_leaf_val);
  auto old_slots = lepus::CArray::Create();
  old_slots->emplace_back(lepus::Value(old_slot0));
  auto old_card_val =
      make_compiled("replace_card", "before-card", lepus::Value(old_slots), -1);
  auto old_card = ElementTemplateInstance::ResolveElementTemplateInstanceValue(
      old_card_val);
  auto old_leaf = ElementTemplateInstance::ResolveElementTemplateInstanceValue(
      old_leaf_val);

  lepus::Value insert_args[] = {page_val, lepus::Value(0), old_card_val};
  RendererFunctions::FiberInsertNodeToElementTemplate(ctx, insert_args, 3);
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page_root.get());

  auto old_card_el = old_card->PeekMaterializedRoot();
  auto old_leaf_el = old_leaf->PeekMaterializedRoot();
  ASSERT_NE(old_card_el, nullptr);
  ASSERT_NE(old_leaf_el, nullptr);
  const int32_t card_impl_id = old_card_el->impl_id();
  const int32_t leaf_impl_id = old_leaf_el->impl_id();

  auto new_leaf_val =
      make_compiled("replace_leaf", "after-leaf", lepus::Value(), -4);
  auto new_slot0 = lepus::CArray::Create();
  new_slot0->emplace_back(new_leaf_val);
  auto new_slots = lepus::CArray::Create();
  new_slots->emplace_back(lepus::Value(new_slot0));
  auto new_card_val =
      make_compiled("replace_card", "after-card", lepus::Value(new_slots), -3);
  auto new_card = ElementTemplateInstance::ResolveElementTemplateInstanceValue(
      new_card_val);
  auto new_leaf = ElementTemplateInstance::ResolveElementTemplateInstanceValue(
      new_leaf_val);

  auto next_roots = lepus::CArray::Create();
  next_roots->emplace_back(new_card_val);
  lepus::Value replace_args[] = {page_val, lepus::Value(0),
                                 lepus::Value(next_roots)};
  auto ok = RendererFunctions::FiberReplaceElementTemplateSlotChildren(
      ctx, replace_args, 3);
  EXPECT_TRUE(ok.Bool());

  EXPECT_EQ(old_card->PeekMaterializedRoot(), nullptr);
  EXPECT_EQ(old_leaf->PeekMaterializedRoot(), nullptr);
  EXPECT_EQ(old_card->GetLogicalParent(), nullptr);
  EXPECT_EQ(new_card->GetLogicalParent(), page.get());
  ASSERT_NE(new_card->PeekMaterializedRoot(), nullptr);
  ASSERT_NE(new_leaf->PeekMaterializedRoot(), nullptr);
  EXPECT_EQ(new_card->PeekMaterializedRoot()->impl_id(), card_impl_id);
  EXPECT_EQ(new_leaf->PeekMaterializedRoot()->impl_id(), leaf_impl_id);
  const auto* label = DatasetValue(new_card->PeekMaterializedRoot().get(),
                                   base::String("label"));
  ASSERT_NE(label, nullptr);
  EXPECT_EQ(label->StdString(), "after-card");
  EXPECT_EQ(new_leaf->PeekMaterializedRoot()
                ->data_model()
                ->attributes()
                .at(base::String("text"))
                .StdString(),
            "after-leaf");

  lepus::Value ser_args[] = {page_val};
  auto serialized =
      RendererFunctions::FiberSerializeElementTemplate(ctx, ser_args, 1);
  auto ser_roots = serialized.GetProperty("childSlots").GetProperty(0);
  ASSERT_EQ(ser_roots.GetLength(), 1);
  EXPECT_EQ(ser_roots.GetProperty(0).GetProperty("uid").Number(), -3);
  EXPECT_EQ(ser_roots.GetProperty(0)
                .GetProperty("childSlots")
                .GetProperty(0)
                .GetProperty(0)
                .GetProperty("uid")
                .Number(),
            -4);

  // Clear slot with null/empty array detaches physical children and empties
  // slot.
  lepus::Value clear_args[] = {page_val, lepus::Value(0), lepus::Value()};
  EXPECT_TRUE(RendererFunctions::FiberReplaceElementTemplateSlotChildren(
                  ctx, clear_args, 3)
                  .Bool());
  EXPECT_EQ(new_card->PeekMaterializedRoot(), nullptr);
  EXPECT_EQ(new_card->GetLogicalParent(), nullptr);
  EXPECT_TRUE(page_root->children().empty());
  EXPECT_EQ(RendererFunctions::FiberSerializeElementTemplate(ctx, ser_args, 1)
                .GetProperty("childSlots")
                .GetProperty(0)
                .GetLength(),
            0);
}

TEST_P(ElementTemplateInstanceTest,
       PAPIReplaceSlotChildrenRebuildsListWhileReusingSiblings) {
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
  auto& templates = tasm->template_entries_[DEFAULT_ENTRY_NAME]
                        ->template_bundle_.element_template_infos_;

  auto box_info = std::make_shared<ElementTemplateInfo>();
  box_info->exist_ = true;
  ElementInfo box_root;
  box_root.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  box_root.attributes_ =
      std::make_shared<const TemplateAttributes>(TemplateAttributes{
          Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC, base::String("data-name"),
                    lepus::Value(), 0}});
  box_info->elements_.emplace_back(std::move(box_root));
  templates["replace_box"] = std::move(box_info);

  auto make_box = [&](const char* name, int uid) {
    auto attrs = lepus::CArray::Create();
    attrs->emplace_back(lepus::Value(name));
    lepus::Value args[] = {lepus::Value("replace_box"), lepus::Value(),
                           lepus::Value(attrs), lepus::Value(),
                           lepus::Value(uid)};
    return RendererFunctions::FiberCreateElementTemplate(ctx, args, 5);
  };
  auto make_list = [&](int uid) {
    lepus::Value args[] = {lepus::Value("list"), lepus::Value(), lepus::Value(),
                           lepus::Value(uid)};
    return RendererFunctions::FiberCreateTypedElementTemplate(ctx, args, 4);
  };

  lepus::Value page_args[] = {lepus::Value("page"), lepus::Value(),
                              lepus::Value(), lepus::Value(0)};
  auto page_val =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, page_args, 4);
  auto page =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(page_val);
  auto page_root = page->PeekMaterializedRoot();

  auto a1_val = make_box("a1", -1);
  auto l1_val = make_list(-2);
  auto b1_val = make_box("b1", -3);
  auto a1 =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(a1_val);
  auto l1 =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(l1_val);
  auto b1 =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(b1_val);

  auto first_roots = lepus::CArray::Create();
  first_roots->emplace_back(a1_val);
  first_roots->emplace_back(l1_val);
  first_roots->emplace_back(b1_val);
  lepus::Value init_args[] = {page_val, lepus::Value(0),
                              lepus::Value(first_roots)};
  ASSERT_TRUE(RendererFunctions::FiberReplaceElementTemplateSlotChildren(
                  ctx, init_args, 3)
                  .Bool());
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page_root.get());

  ASSERT_EQ(page_root->children().size(), 3u);
  const int32_t a_id = a1->PeekMaterializedRoot()->impl_id();
  const int32_t l1_id = l1->PeekMaterializedRoot()->impl_id();
  const int32_t b_id = b1->PeekMaterializedRoot()->impl_id();

  auto a2_val = make_box("a2", -4);
  auto l2_val = make_list(-5);
  auto b2_val = make_box("b2", -6);
  auto a2 =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(a2_val);
  auto l2 =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(l2_val);
  auto b2 =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(b2_val);

  auto next_roots = lepus::CArray::Create();
  next_roots->emplace_back(a2_val);
  next_roots->emplace_back(l2_val);
  next_roots->emplace_back(b2_val);
  lepus::Value replace_args[] = {page_val, lepus::Value(0),
                                 lepus::Value(next_roots)};
  ASSERT_TRUE(RendererFunctions::FiberReplaceElementTemplateSlotChildren(
                  ctx, replace_args, 3)
                  .Bool());
  manager->OnPatchFinish(options, page_root.get());

  ASSERT_EQ(page_root->children().size(), 3u);
  EXPECT_EQ(a2->PeekMaterializedRoot()->impl_id(), a_id);
  EXPECT_EQ(b2->PeekMaterializedRoot()->impl_id(), b_id);
  EXPECT_NE(l2->PeekMaterializedRoot()->impl_id(), l1_id);
  EXPECT_EQ(page_root->children()[0]->impl_id(), a_id);
  EXPECT_EQ(page_root->children()[1]->impl_id(),
            l2->PeekMaterializedRoot()->impl_id());
  EXPECT_EQ(page_root->children()[2]->impl_id(), b_id);
  EXPECT_EQ(l1->PeekMaterializedRoot(), nullptr);

  // List item ReuseElementsFrom still rejects trees containing nested List.
  auto list_parent1 =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(
          make_list(-7));
  auto list_parent2 =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(
          make_list(-8));
  ASSERT_NE(list_parent1->GetRoot(), nullptr);
  EXPECT_FALSE(list_parent2->ReuseElementsFrom(*list_parent1));
}

TEST_P(ElementTemplateInstanceTest,
       PAPIReplaceSlotChildrenDefersNewCompiledChildrenAndPreservesAnchor) {
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());
  auto& templates = tasm->template_entries_[DEFAULT_ENTRY_NAME]
                        ->template_bundle_.element_template_infos_;

  // Container: <view> [slot 0] [slot 1] <text id="tail" /> </view>
  auto container_info = std::make_shared<ElementTemplateInfo>();
  container_info->exist_ = true;
  ElementInfo container_root;
  container_root.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  ElementInfo slot0;
  slot0.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_SLOT;
  slot0.slot_index_ = 0;
  ElementInfo slot1;
  slot1.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_SLOT;
  slot1.slot_index_ = 1;
  ElementInfo static_tail;
  static_tail.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_TEXT;
  static_tail.attributes_ =
      std::make_shared<const TemplateAttributes>(TemplateAttributes{
          Attribute{ATTRIBUTE_BINDING_TYPE_STATIC, base::String("id"),
                    lepus::Value("tail"), 0}});
  container_root.children_.emplace_back(std::move(slot0));
  container_root.children_.emplace_back(std::move(slot1));
  container_root.children_.emplace_back(std::move(static_tail));
  container_info->elements_.emplace_back(std::move(container_root));
  templates["anchor_container"] = std::move(container_info);

  auto item_info = std::make_shared<ElementTemplateInfo>();
  item_info->exist_ = true;
  ElementInfo item_root;
  item_root.tag_enum_ = ElementBuiltInTagEnum::ELEMENT_VIEW;
  item_root.attributes_ = std::make_shared<const TemplateAttributes>(
      TemplateAttributes{Attribute{ATTRIBUTE_BINDING_TYPE_DYNAMIC,
                                   base::String("id"), lepus::Value(), 0}});
  item_info->elements_.emplace_back(std::move(item_root));
  templates["anchor_item"] = std::move(item_info);

  auto make_item = [&](const char* id, int uid) {
    auto attrs = lepus::CArray::Create();
    attrs->emplace_back(lepus::Value(id));
    lepus::Value args[] = {lepus::Value("anchor_item"), lepus::Value(),
                           lepus::Value(attrs), lepus::Value(),
                           lepus::Value(uid)};
    return RendererFunctions::FiberCreateElementTemplate(ctx, args, 5);
  };

  lepus::Value page_args[] = {lepus::Value("page"), lepus::Value(),
                              lepus::Value(), lepus::Value(0)};
  auto page_val =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, page_args, 4);
  auto page =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(page_val);
  auto page_root = page->PeekMaterializedRoot();

  auto item_b_val = make_item("B", -2);
  auto slot1_arr = lepus::CArray::Create();
  slot1_arr->emplace_back(item_b_val);
  auto container_slots = lepus::CArray::Create();
  container_slots->emplace_back(lepus::Value(lepus::CArray::Create()));
  container_slots->emplace_back(lepus::Value(slot1_arr));
  lepus::Value c_args[] = {lepus::Value("anchor_container"), lepus::Value(),
                           lepus::Value(), lepus::Value(container_slots),
                           lepus::Value(-1)};
  auto container_val =
      RendererFunctions::FiberCreateElementTemplate(ctx, c_args, 5);
  auto container = ElementTemplateInstance::ResolveElementTemplateInstanceValue(
      container_val);

  lepus::Value ins_args[] = {page_val, lepus::Value(0), container_val};
  RendererFunctions::FiberInsertNodeToElementTemplate(ctx, ins_args, 3);
  auto options = std::make_shared<PipelineOptions>();
  manager->OnPatchFinish(options, page_root.get());

  auto container_el = container->PeekMaterializedRoot();
  ASSERT_NE(container_el, nullptr);
  ASSERT_EQ(container_el->children().size(), 2u);
  EXPECT_EQ(container_el->children()[0]->data_model()->idSelector().str(), "B");
  EXPECT_EQ(container_el->children()[1]->data_model()->idSelector().str(),
            "tail");

  // Empty slot 0 replaced with [A1], then replaced again before flush with [A2,
  // A3] where A3 is eagerly materialized via GetElementByAttrSlot (MTRef path).
  auto item_a1_val = make_item("A1", -3);
  auto item_a2_val = make_item("A2", -4);
  auto item_a3_val = make_item("A3", -5);
  auto item_a1 =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(item_a1_val);
  auto item_a2 =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(item_a2_val);
  auto item_a3 =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(item_a3_val);

  auto arr1 = lepus::CArray::Create();
  arr1->emplace_back(item_a1_val);
  lepus::Value rep1[] = {container_val, lepus::Value(0), lepus::Value(arr1)};
  ASSERT_TRUE(
      RendererFunctions::FiberReplaceElementTemplateSlotChildren(ctx, rep1, 3)
          .Bool());
  // Deferred: compiled child not synchronously materialized before flush.
  EXPECT_EQ(item_a1->PeekMaterializedRoot(), nullptr);

  auto arr2 = lepus::CArray::Create();
  arr2->emplace_back(item_a2_val);
  arr2->emplace_back(item_a3_val);
  lepus::Value rep2[] = {container_val, lepus::Value(0), lepus::Value(arr2)};
  ASSERT_TRUE(
      RendererFunctions::FiberReplaceElementTemplateSlotChildren(ctx, rep2, 3)
          .Bool());
  EXPECT_EQ(item_a2->PeekMaterializedRoot(), nullptr);
  EXPECT_EQ(item_a3->PeekMaterializedRoot(), nullptr);

  // Eagerly materialize A3 via __GetElementByAttrSlot before flush.
  lepus::Value get_args[] = {item_a3_val, lepus::Value(0)};
  auto eager_a3 =
      RendererFunctions::FiberGetElementByAttrSlot(ctx, get_args, 2);
  ASSERT_TRUE(eager_a3.IsRefCounted());
  ASSERT_NE(item_a3->PeekMaterializedRoot(), nullptr);

  manager->OnPatchFinish(options, page_root.get());
  ASSERT_EQ(container_el->children().size(), 4u);
  EXPECT_EQ(container_el->children()[0]->data_model()->idSelector().str(),
            "A2");
  EXPECT_EQ(container_el->children()[1]->data_model()->idSelector().str(),
            "A3");
  EXPECT_EQ(container_el->children()[2]->data_model()->idSelector().str(), "B");
  EXPECT_EQ(container_el->children()[3]->data_model()->idSelector().str(),
            "tail");
}

TEST_P(ElementTemplateInstanceTest,
       PAPIReplaceSlotChildrenRejectsInvalidInputsAndTypedList) {
  auto runtime = CreatePAPIRuntime();
  auto* ctx = runtime::MTSRuntime::ToQuickContext(runtime.get());

  lepus::Value page_args[] = {lepus::Value("page"), lepus::Value(),
                              lepus::Value(), lepus::Value(0)};
  auto page_val =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, page_args, 4);
  lepus::Value list_args[] = {lepus::Value("list"), lepus::Value(),
                              lepus::Value(), lepus::Value(-1)};
  auto list_val =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, list_args, 4);
  lepus::Value view_args[] = {lepus::Value("view"), lepus::Value(),
                              lepus::Value(), lepus::Value(-2)};
  auto view_val =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, view_args, 4);

  auto arr = lepus::CArray::Create();
  arr->emplace_back(view_val);
  lepus::Value page_ok[] = {page_val, lepus::Value(0), lepus::Value(arr)};
  ASSERT_TRUE(RendererFunctions::FiberReplaceElementTemplateSlotChildren(
                  ctx, page_ok, 3)
                  .Bool());

  // Typed list parent rejected.
  base::ErrorStorage::GetInstance().Reset();
  lepus::Value list_rep[] = {list_val, lepus::Value(0), lepus::Value()};
  EXPECT_FALSE(RendererFunctions::FiberReplaceElementTemplateSlotChildren(
                   ctx, list_rep, 3)
                   .Bool());

  // Typed page slot != 0 rejected.
  base::ErrorStorage::GetInstance().Reset();
  lepus::Value bad_slot[] = {page_val, lepus::Value(1), lepus::Value()};
  EXPECT_FALSE(RendererFunctions::FiberReplaceElementTemplateSlotChildren(
                   ctx, bad_slot, 3)
                   .Bool());

  // Non-array/non-null children rejected.
  base::ErrorStorage::GetInstance().Reset();
  lepus::Value bad_children[] = {page_val, lepus::Value(0), lepus::Value(123)};
  EXPECT_FALSE(RendererFunctions::FiberReplaceElementTemplateSlotChildren(
                   ctx, bad_children, 3)
                   .Bool());

  // Already-attached handle rejected without mutating original slot.
  auto reused_arr = lepus::CArray::Create();
  reused_arr->emplace_back(view_val);
  lepus::Value attached_rep[] = {page_val, lepus::Value(0),
                                 lepus::Value(reused_arr)};
  EXPECT_FALSE(RendererFunctions::FiberReplaceElementTemplateSlotChildren(
                   ctx, attached_rep, 3)
                   .Bool());

  // Duplicate handle in the same batch rejected without mutating original slot.
  lepus::Value dup_args[] = {lepus::Value("view"), lepus::Value(),
                             lepus::Value(), lepus::Value(-3)};
  auto dup_val =
      RendererFunctions::FiberCreateTypedElementTemplate(ctx, dup_args, 4);
  auto dup_arr = lepus::CArray::Create();
  dup_arr->emplace_back(dup_val);
  dup_arr->emplace_back(dup_val);
  lepus::Value dup_rep[] = {page_val, lepus::Value(0), lepus::Value(dup_arr)};
  EXPECT_FALSE(RendererFunctions::FiberReplaceElementTemplateSlotChildren(
                   ctx, dup_rep, 3)
                   .Bool());
  base::ErrorStorage::GetInstance().Reset();

  auto page =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(page_val);
  auto view =
      ElementTemplateInstance::ResolveElementTemplateInstanceValue(view_val);
  ASSERT_NE(page->PeekMaterializedRoot(), nullptr);
  ASSERT_EQ(page->PeekMaterializedRoot()->children().size(), 1u);
  EXPECT_EQ(page->PeekMaterializedRoot()->children()[0].get(),
            view->PeekMaterializedRoot().get());

  lepus::Value ser_args[] = {page_val};
  auto ser_roots =
      RendererFunctions::FiberSerializeElementTemplate(ctx, ser_args, 1)
          .GetProperty("childSlots")
          .GetProperty(0);
  ASSERT_EQ(ser_roots.GetLength(), 1);
  EXPECT_EQ(ser_roots.GetProperty(0).GetProperty("uid").Number(), -2);
}

INSTANTIATE_TEST_SUITE_P(ElementTemplateInstanceTestModule,
                         ElementTemplateInstanceTest,
                         ::testing::ValuesIn(fiber_element_generation_params));

}  // namespace testing
}  // namespace tasm
}  // namespace lynx
