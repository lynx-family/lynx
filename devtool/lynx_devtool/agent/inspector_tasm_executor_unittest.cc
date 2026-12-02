// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#define private public
#define protected public

#include "devtool/lynx_devtool/agent/inspector_tasm_executor.h"

#include <sys/wait.h>

#include <chrono>
#include <cstddef>
#include <functional>
#include <future>
#include <initializer_list>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "core/renderer/css/css_fragment_decorator.h"
#include "core/renderer/css/css_parser_token.h"
#include "core/renderer/css/ng/parser/css_parser_token_range.h"
#include "core/renderer/css/ng/parser/css_tokenizer.h"
#include "core/renderer/css/ng/parser/media_query_parser.h"
#include "core/renderer/css/ng/parser/supports_condition_parser.h"
#include "core/renderer/css/ng/selector/css_parser_context.h"
#include "core/renderer/css/ng/selector/css_selector_parser.h"
#include "core/renderer/css/ng/style/condition_rule.h"
#include "core/renderer/css/ng/style/style_rule.h"
#include "core/renderer/css/shared_css_fragment.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/dom/element_manager.h"
#include "core/renderer/dom/fiber/component_element.h"
#include "core/renderer/dom/fiber/page_element.h"
#include "core/renderer/dom/fiber/wrapper_element.h"
#include "core/renderer/dom/vdom/radon/radon_component.h"
#include "core/renderer/tasm/react/testing/mock_painting_context.h"
#include "core/renderer/template_assembler.h"
#include "core/shell/testing/mock_tasm_delegate.h"
#include "core/template_bundle/template_codec/binary_decoder/page_config.h"
#include "devtool/base_devtool/native/public/cdp_responder.h"
#include "devtool/base_devtool/native/public/devtool_status.h"
#include "devtool/base_devtool/native/test/message_sender_mock.h"
#include "devtool/base_devtool/native/test/mock_receiver.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_css_agent_ng.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_dom_agent_ng.h"
#include "devtool/lynx_devtool/agent/domain_agent/inspector_overlay_agent_ng.h"
#include "devtool/lynx_devtool/agent/inspector_ui_executor.h"
#include "devtool/lynx_devtool/agent/inspector_util.h"
#include "devtool/lynx_devtool/agent/lynx_devtool_mediator.h"
#include "devtool/lynx_devtool/element/element_helper.h"
#include "devtool/lynx_devtool/element/element_inspector.h"
#include "devtool/testing/mock/devtool_platform_facade_mock.h"
#include "devtool/testing/mock/lynx_devtool_ng_mock.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"
#include "third_party/jsoncpp/include/json/value.h"

namespace lynx {
namespace testing {

static constexpr int32_t kWidth = 1080;
static constexpr int32_t kHeight = 1920;
static constexpr float kDefaultLayoutsUnitPerPx = 1.f;
static constexpr double kDefaultPhysicalPixelsPerLayoutUnit = 1.f;
static constexpr size_t kBoxModelSize = 34;

static std::vector<double> BuildBoxModel(double start) {
  std::vector<double> box_model(kBoxModelSize);
  for (size_t i = 0; i < box_model.size(); ++i) {
    box_model[i] = start + static_cast<double>(i);
  }
  return box_model;
}

static std::vector<double> BuildBoxModelWithBorder(double left, double top,
                                                   double right,
                                                   double bottom) {
  std::vector<double> box_model(kBoxModelSize, 0.0);
  box_model[0] = 100;
  box_model[1] = 100;
  box_model[18] = 100;
  box_model[10] = box_model[18] + left;
  box_model[12] = 200;
  box_model[20] = box_model[12] + right;
  box_model[19] = 300;
  box_model[11] = box_model[19] + top;
  box_model[17] = 400;
  box_model[25] = box_model[17] + bottom;
  return box_model;
}

class RecordingMessageSender : public devtool::MessageSender {
 public:
  void SendMessage(const std::string& type, const Json::Value& msg) override {
    json_messages_.emplace_back(type, msg);
  }

  void SendMessage(const std::string& type, const std::string& msg) override {
    string_messages_.emplace_back(type, msg);
  }

  std::vector<std::pair<std::string, Json::Value>> json_messages_;
  std::vector<std::pair<std::string, std::string>> string_messages_;
};

std::unique_ptr<css::LynxCSSSelector[]> CreateSelectorArray(
    const std::string& selector) {
  css::CSSParserContext context;
  css::CSSTokenizer tokenizer(selector);
  auto parser_tokens = tokenizer.TokenizeToEOF();
  css::CSSParserTokenRange range(parser_tokens);
  auto selector_vector = css::CSSSelectorParser::ParseSelector(range, &context);
  size_t flattened_size =
      css::CSSSelectorParser::FlattenedSize(selector_vector);
  auto selector_arr = std::make_unique<css::LynxCSSSelector[]>(flattened_size);
  css::CSSSelectorParser::AdoptSelectorVector(
      selector_vector, selector_arr.get(), flattened_size);
  return selector_arr;
}

fml::RefPtr<tasm::CSSParseToken> CreateParseToken(
    const std::string& selector, tasm::CSSPropertyID property_id,
    const std::string& value) {
  tasm::CSSParserConfigs parser_configs;
  auto token = fml::MakeRefCounted<tasm::CSSParseToken>(parser_configs);
  token->raw_attributes_[property_id] =
      tasm::CSSValue::MakePlainString(value.c_str());
  auto sheet = std::make_shared<tasm::CSSSheet>(selector);
  token->sheets().emplace_back(sheet);
  return token;
}

struct MediaRuleForTest {
  std::string selector;
  tasm::CSSPropertyID property_id;
  std::string value;
  std::string media_text;
  std::vector<std::string> layer_path;
};

struct SupportsRuleForTest {
  std::string selector;
  tasm::CSSPropertyID property_id;
  std::string value;
  std::string supports_text;
};

std::shared_ptr<tasm::SharedCSSFragment> CreateMediaCSSFragment(
    std::initializer_list<MediaRuleForTest> rules) {
  tasm::CSSParserTokenMap token_map;
  std::vector<fml::RefPtr<tasm::CSSParseToken>> tokens;
  tokens.reserve(rules.size());

  for (const auto& rule : rules) {
    auto token = CreateParseToken(rule.selector, rule.property_id, rule.value);
    token_map.insert(std::make_pair(rule.selector, token));
    tokens.push_back(std::move(token));
  }

  const std::vector<int32_t> dependent_ids;
  tasm::CSSKeyframesTokenMap keyframes;
  tasm::CSSFontFaceRuleMap font_faces;
  auto fragment = std::make_shared<tasm::SharedCSSFragment>(
      1, dependent_ids, token_map, keyframes, font_faces);
  fragment->SetEnableCSSSelector();

  size_t index = 0;
  for (const auto& rule : rules) {
    css::CascadeLayer* layer = nullptr;
    if (!rule.layer_path.empty()) {
      fragment->SetEnableCSSRule(true);
      layer =
          fragment->GetOrCreateRootLayer()->GetOrAddSubLayer(rule.layer_path);
    }
    auto condition_rule =
        fml::MakeRefCounted<css::ConditionRule>(fragment.get());
    condition_rule->SetMediaQueries(
        css::MediaQueryParser::ParseMediaQuerySet(rule.media_text));
    condition_rule->AddStyleRule(
        fml::MakeRefCounted<css::StyleRule>(CreateSelectorArray(rule.selector),
                                            tokens[index++]),
        layer);
    fragment->AddConditionRule(std::move(condition_rule));
  }

  return fragment;
}

std::shared_ptr<tasm::SharedCSSFragment> CreateSupportsCSSFragment(
    std::initializer_list<SupportsRuleForTest> rules) {
  tasm::CSSParserTokenMap token_map;
  std::vector<fml::RefPtr<tasm::CSSParseToken>> tokens;
  tokens.reserve(rules.size());

  for (const auto& rule : rules) {
    auto token = CreateParseToken(rule.selector, rule.property_id, rule.value);
    token_map.insert(std::make_pair(rule.selector, token));
    tokens.push_back(std::move(token));
  }

  const std::vector<int32_t> dependent_ids;
  tasm::CSSKeyframesTokenMap keyframes;
  tasm::CSSFontFaceRuleMap font_faces;
  auto fragment = std::make_shared<tasm::SharedCSSFragment>(
      1, dependent_ids, token_map, keyframes, font_faces);
  fragment->SetEnableCSSSelector();

  size_t index = 0;
  for (const auto& rule : rules) {
    auto supports_condition =
        css::SupportsConditionParser::Parse(rule.supports_text);
    auto condition_rule =
        fml::MakeRefCounted<css::ConditionRule>(fragment.get());
    condition_rule->SetSupportsCondition(std::move(supports_condition));
    condition_rule->AddStyleRule(fml::MakeRefCounted<css::StyleRule>(
        CreateSelectorArray(rule.selector), tokens[index++]));
    fragment->AddConditionRule(std::move(condition_rule));
  }

  return fragment;
}

struct MediaQueryTestDom {
  fml::RefPtr<tasm::PageElement> page;
  fml::RefPtr<tasm::ComponentElement> component;
  fml::RefPtr<tasm::Element> element;
  tasm::Element* style_value = nullptr;
  std::shared_ptr<tasm::SharedCSSFragment> fragment;
};

std::string FirstMediaText(tasm::SharedCSSFragment* fragment) {
  std::string media_text;
  fragment->rule_set()->ForEachConditionRule(
      [&media_text](const css::ConditionRule& rule) {
        if (media_text.empty() && rule.HasStructuredMediaQuery()) {
          media_text = rule.MediaQueries()->Serialize();
        }
      });
  return media_text;
}

std::string FirstSupportsText(tasm::SharedCSSFragment* fragment) {
  std::string supports_text;
  fragment->rule_set()->ForEachConditionRule(
      [&supports_text](const css::ConditionRule& rule) {
        if (supports_text.empty() && rule.HasStructuredSupportsRules()) {
          supports_text = rule.SupportsCondition()->Serialize();
        }
      });
  return supports_text;
}

void CreateStyleValueElement(tasm::ElementManager* manager,
                             tasm::Element* component, MediaQueryTestDom& dom) {
  auto style_value_ref = manager->CreateFiberElement("stylevalue");
  dom.style_value = style_value_ref.get();
  devtool::ElementInspector::InitForInspector(std::make_tuple(dom.style_value));
  devtool::ElementInspector::InitStyleValueElement(
      std::make_tuple(dom.style_value, component));
  devtool::ElementInspector::SetStyleRoot(
      std::make_tuple(dom.style_value, dom.style_value));
  dom.style_value->set_parent(component);
  style_value_ref.AbandonRef();
}

MediaQueryTestDom BuildMediaQueryTestDom(
    tasm::ElementManager* manager,
    std::initializer_list<MediaRuleForTest> rules) {
  MediaQueryTestDom dom;
  dom.fragment = CreateMediaCSSFragment(rules);
  dom.page = manager->CreateFiberPage("page", 0);
  manager->SetFiberPageElement(dom.page);
  devtool::ElementInspector::InitForInspector(std::make_tuple(dom.page.get()));

  dom.component = manager->CreateFiberComponent(
      lynx::base::String("21"), 100, lynx::base::String("__Card__"),
      lynx::base::String("TestComp"),
      lynx::base::String("/index/components/TestComp"));
  dom.component->style_sheet_ =
      std::make_unique<tasm::CSSFragmentDecorator>(dom.fragment.get(), manager);
  devtool::ElementInspector::InitForInspector(
      std::make_tuple(dom.component.get()));
  dom.page->InsertNode(dom.component);

  dom.element = manager->CreateFiberElement("view");
  dom.element->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(dom.component->impl_id()));
  for (const auto& rule : rules) {
    if (!rule.selector.empty() && rule.selector[0] == '.') {
      const std::string class_name = rule.selector.substr(1);
      dom.element->data_model()->SetClass(class_name.c_str());
    }
  }
  devtool::ElementInspector::InitForInspector(
      std::make_tuple(dom.element.get()));
  CreateStyleValueElement(manager, dom.component.get(), dom);
  devtool::ElementInspector::SetStyleValueElement(
      std::make_tuple(dom.element.get(), dom.style_value));
  devtool::ElementInspector::SetStyleRoot(
      std::make_tuple(dom.element.get(), dom.style_value));
  dom.component->InsertNode(dom.element);
  return dom;
}

MediaQueryTestDom BuildSupportsTestDom(
    tasm::ElementManager* manager,
    std::initializer_list<SupportsRuleForTest> rules) {
  MediaQueryTestDom dom;
  dom.fragment = CreateSupportsCSSFragment(rules);
  dom.page = manager->CreateFiberPage("page", 0);
  manager->SetFiberPageElement(dom.page);
  devtool::ElementInspector::InitForInspector(std::make_tuple(dom.page.get()));

  dom.component = manager->CreateFiberComponent(
      lynx::base::String("21"), 100, lynx::base::String("__Card__"),
      lynx::base::String("TestComp"),
      lynx::base::String("/index/components/TestComp"));
  dom.component->style_sheet_ =
      std::make_unique<tasm::CSSFragmentDecorator>(dom.fragment.get());
  devtool::ElementInspector::InitForInspector(
      std::make_tuple(dom.component.get()));
  dom.page->InsertNode(dom.component);

  dom.element = manager->CreateFiberElement("view");
  dom.element->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(dom.component->impl_id()));
  for (const auto& rule : rules) {
    if (!rule.selector.empty() && rule.selector[0] == '.') {
      const std::string class_name = rule.selector.substr(1);
      dom.element->data_model()->SetClass(class_name.c_str());
    }
  }
  devtool::ElementInspector::InitForInspector(
      std::make_tuple(dom.element.get()));
  CreateStyleValueElement(manager, dom.component.get(), dom);
  devtool::ElementInspector::SetStyleValueElement(
      std::make_tuple(dom.element.get(), dom.style_value));
  devtool::ElementInspector::SetStyleRoot(
      std::make_tuple(dom.element.get(), dom.style_value));
  dom.component->InsertNode(dom.element);
  return dom;
}

class InspectorTasmExecutorTest : public ::testing::Test {
 public:
  InspectorTasmExecutorTest() = default;
  ~InspectorTasmExecutorTest() override {}

  void SetUp() override {
    lynx::tasm::LynxEnvConfig lynx_env_config(
        kWidth, kHeight, kDefaultLayoutsUnitPerPx,
        kDefaultPhysicalPixelsPerLayoutUnit);
    tasm_mediator_ = std::make_shared<
        ::testing::NiceMock<lynx::tasm::test::MockTasmDelegate>>();
    manager_ = std::make_unique<lynx::tasm::ElementManager>(
        std::make_unique<lynx::tasm::MockPaintingContext>(),
        tasm_mediator_.get(), lynx_env_config);
    devtool::MockReceiver::GetInstance().ResetAll();
    devtool_mediator_ = std::make_shared<lynx::devtool::LynxDevToolMediator>();
    devtools_ng_ = std::make_shared<lynx::testing::LynxDevToolNGMock>();
    message_sender_ = std::make_shared<devtool::MessageSenderMock>();
    devtools_ng_->message_sender_ = message_sender_;
    devtool_mediator_->devtool_wp_ = devtools_ng_;
    element_executor_ = std::make_shared<devtool::InspectorTasmExecutor>(
        devtool_mediator_, nullptr, 1);
    ui_thread_ = std::make_unique<fml::Thread>("ui");
    devtool_mediator_->ui_task_runner_ = ui_thread_->GetTaskRunner();
    devtool_mediator_->default_task_runner_ = ui_thread_->GetTaskRunner();
  }

  void FlushDevtoolTasks() {
    std::promise<void> p;
    auto f = p.get_future();
    ASSERT_TRUE(
        devtool_mediator_->RunOnDevToolThread([&p]() { p.set_value(); }, true));
    ASSERT_EQ(f.wait_for(std::chrono::seconds(5)), std::future_status::ready);
  }

  void FlushUITasks() {
    std::promise<void> p;
    auto f = p.get_future();
    ASSERT_TRUE(
        devtool_mediator_->RunOnUIThread([&p]() { p.set_value(); }, true));
    ASSERT_EQ(f.wait_for(std::chrono::seconds(5)), std::future_status::ready);
  }

  Json::Value ReceivedMessage() {
    Json::Value message;
    Json::Reader reader;
    EXPECT_TRUE(reader.parse(
        devtool::MockReceiver::GetInstance().received_message_.second,
        message));
    return message;
  }

  void DispatchCSSCommand(const std::shared_ptr<devtool::MessageSender>& sender,
                          int64_t id, const char* method,
                          const Json::Value& params = Json::Value()) {
    devtool_mediator_->element_executor_ = element_executor_;
    devtool_mediator_->tasm_task_runner_ = ui_thread_->GetTaskRunner();
    devtool::InspectorCSSAgentNG agent(devtool_mediator_);
    Json::Value message(Json::objectValue);
    message["id"] = static_cast<Json::Int64>(id);
    message["method"] = method;
    if (!params.isNull()) {
      message["params"] = params;
    }
    static_cast<devtool::CDPDomainAgentBase&>(agent).CallMethod(
        std::make_shared<devtool::CDPResponder>(sender, id), message);
    FlushUITasks();
  }

  std::unique_ptr<lynx::tasm::TemplateAssembler> CreateTemplateAssembler() {
    lynx::tasm::LynxEnvConfig lynx_env_config(
        kWidth, kHeight, kDefaultLayoutsUnitPerPx,
        kDefaultPhysicalPixelsPerLayoutUnit);
    auto manager = std::make_unique<lynx::tasm::ElementManager>(
        std::make_unique<lynx::tasm::MockPaintingContext>(),
        tasm_mediator_.get(), lynx_env_config);
    return std::make_unique<lynx::tasm::TemplateAssembler>(
        *tasm_mediator_.get(), std::move(manager), tasm_mediator_.get(), 0);
  }

  void InsertTemplateEntry(lynx::tasm::TemplateAssembler* tasm,
                           const std::string& entry_name,
                           const std::string& debug_metadata_url) {
    auto entry = std::make_shared<lynx::tasm::TemplateEntry>();
    entry->template_bundle_.page_configs_ =
        std::make_shared<lynx::tasm::PageConfig>();
    entry->template_bundle_.page_configs_->SetDebugMetadataUrl(
        debug_metadata_url);
    tasm->template_entries_[entry_name] = entry;
  }

  fml::RefPtr<tasm::Element> CreateInlineStyleUpdateTarget() {
    if (element_executor_->element_root_ == nullptr) {
      auto page = manager_->CreateFiberPage("page", 0);
      manager_->SetFiberPageElement(page);
      devtool::ElementInspector::InitForInspector(std::make_tuple(page.get()));
      element_executor_->element_root_ = page.get();
    }
    auto target = manager_->CreateFiberElement("view");
    devtool::ElementInspector::InitForInspector(std::make_tuple(target.get()));
    element_executor_->element_root_->InsertNode(target);
    return target;
  }

 private:
  std::shared_ptr<devtool::InspectorTasmExecutor> element_executor_;
  std::shared_ptr<devtool::LynxDevToolMediator> devtool_mediator_;
  std::shared_ptr<devtool::MessageSender> message_sender_;
  std::shared_ptr<testing::LynxDevToolNGMock> devtools_ng_;
  std::shared_ptr<lynx::tasm::ElementManager> manager_;
  std::unique_ptr<fml::Thread> ui_thread_;
  std::shared_ptr<::testing::NiceMock<lynx::tasm::test::MockTasmDelegate>>
      tasm_mediator_;
};

TEST_F(InspectorTasmExecutorTest, LynxNodeQueriesRejectInvalidNodeId) {
  using Command = std::function<void(
      const std::shared_ptr<devtool::CDPResponder>&, const Json::Value&)>;
  const std::vector<Command> commands = {
      [this](const std::shared_ptr<devtool::CDPResponder>& responder,
             const Json::Value& params) {
        element_executor_->LynxGetProperties(responder, params);
      },
      [this](const std::shared_ptr<devtool::CDPResponder>& responder,
             const Json::Value& params) {
        element_executor_->LynxGetData(responder, params);
      },
      [this](const std::shared_ptr<devtool::CDPResponder>& responder,
             const Json::Value& params) {
        element_executor_->LynxGetComponentId(responder, params);
      },
  };
  const std::vector<Json::Value> invalid_node_ids = {
      Json::Value(Json::nullValue), Json::Value("0"), Json::Value(-1),
      Json::Value(1.5), Json::Value(Json::UInt64{1ULL << 32})};

  int request_id = 1;
  for (const auto& command : commands) {
    for (const auto& node_id : invalid_node_ids) {
      devtool::MockReceiver::GetInstance().ResetAll();
      Json::Value params(Json::objectValue);
      if (!node_id.isNull()) {
        params["nodeId"] = node_id;
      }
      command(
          std::make_shared<devtool::CDPResponder>(message_sender_, request_id),
          params);
      const Json::Value response = ReceivedMessage();
      EXPECT_EQ(response["id"], request_id++);
      EXPECT_EQ(response["error"]["code"].asInt(),
                static_cast<int>(devtool::CDPErrorCode::InvalidParams));
      EXPECT_EQ(response["error"]["message"],
                "nodeId must be a non-negative integer");
    }
  }
}

TEST_F(InspectorTasmExecutorTest, OverlayHighlightSwitchAndHideRestoreStyles) {
  auto first = CreateInlineStyleUpdateTarget();
  auto second = CreateInlineStyleUpdateTarget();
  devtool::ElementHelper::SetInlineStyleTexts(first.get(), "width: 10px;",
                                              devtool::Range());
  devtool::ElementHelper::SetInlineStyleTexts(second.get(), "height: 20px;",
                                              devtool::Range());
  const auto first_style =
      devtool::ElementHelper::GetInlineStyleTexts(first.get()).css_text_;
  const auto second_style =
      devtool::ElementHelper::GetInlineStyleTexts(second.get()).css_text_;
  ASSERT_FALSE(first_style.empty());
  ASSERT_FALSE(second_style.empty());

  auto sender = std::make_shared<RecordingMessageSender>();
  devtool_mediator_->element_executor_ = element_executor_;
  devtool_mediator_->tasm_task_runner_ = ui_thread_->GetTaskRunner();
  devtool::InspectorOverlayAgentNG agent(devtool_mediator_);
  auto dispatch = [&](const std::string& method, int id,
                      const Json::Value& params) {
    Json::Value message(Json::objectValue);
    message["id"] = id;
    message["method"] = method;
    message["params"] = params;
    {
      auto responder = std::make_shared<devtool::CDPResponder>(sender, id);
      agent.CallMethod(responder, message);
    }
    FlushUITasks();
  };
  Json::Value params(Json::objectValue);
  params["nodeId"] = devtool::ElementInspector::NodeId(first.get());
  auto& color = params["highlightConfig"]["contentColor"];
  color["r"] = 255;
  color["g"] = 0;
  color["b"] = 0;
  color["a"] = 0.5;
  dispatch("Overlay.highlightNode", 1, params);
  EXPECT_NE(devtool::ElementHelper::GetInlineStyleTexts(first.get()).css_text_,
            first_style);
  EXPECT_EQ(element_executor_->origin_node_id_,
            devtool::ElementInspector::NodeId(first.get()));

  params["nodeId"] = devtool::ElementInspector::NodeId(second.get());
  dispatch("Overlay.highlightNode", 2, params);
  EXPECT_EQ(devtool::ElementHelper::GetInlineStyleTexts(first.get()).css_text_,
            first_style);
  EXPECT_NE(devtool::ElementHelper::GetInlineStyleTexts(second.get()).css_text_,
            second_style);

  dispatch("Overlay.hideHighlight", 3, Json::Value());
  EXPECT_EQ(devtool::ElementHelper::GetInlineStyleTexts(second.get()).css_text_,
            second_style);
  EXPECT_EQ(element_executor_->origin_node_id_, 0);
  ASSERT_EQ(sender->json_messages_.size(), 3u);
  for (size_t i = 0; i < sender->json_messages_.size(); ++i) {
    const auto& response = sender->json_messages_[i].second;
    EXPECT_EQ(response["id"].asInt(), static_cast<int>(i + 1));
    EXPECT_EQ(response["result"], Json::Value(Json::objectValue));
    EXPECT_FALSE(response.isMember("error"));
  }
}

TEST_F(InspectorTasmExecutorTest,
       OverlayHighlightUpdatesSameNodeAndDefaultsAlpha) {
  auto target = CreateInlineStyleUpdateTarget();
  auto sender = std::make_shared<RecordingMessageSender>();
  Json::Value params(Json::objectValue);
  params["nodeId"] = devtool::ElementInspector::NodeId(target.get());
  auto& color = params["highlightConfig"]["contentColor"];
  color["r"] = 255;
  color["g"] = 0;
  color["b"] = 0;
  element_executor_->HighlightNode(
      std::make_shared<devtool::CDPResponder>(sender, 1), params);
  const auto first_highlight =
      devtool::ElementHelper::GetInlineStyleTexts(target.get()).css_text_;
  EXPECT_NE(first_highlight.find("rgba(255,0,0,1.000)"), std::string::npos);

  color["r"] = 0;
  color["g"] = 255;
  element_executor_->HighlightNode(
      std::make_shared<devtool::CDPResponder>(sender, 2), params);
  const auto second_highlight =
      devtool::ElementHelper::GetInlineStyleTexts(target.get()).css_text_;
  EXPECT_NE(second_highlight.find("rgba(0,255,0,1.000)"), std::string::npos);
  EXPECT_NE(second_highlight, first_highlight);
  ASSERT_EQ(sender->json_messages_.size(), 2u);
}

TEST_F(InspectorTasmExecutorTest,
       OverlayMissingContentColorRestoresTransparentHighlight) {
  auto target = CreateInlineStyleUpdateTarget();
  devtool::ElementHelper::SetInlineStyleTexts(target.get(), "width: 10px;",
                                              devtool::Range());
  const auto original =
      devtool::ElementHelper::GetInlineStyleTexts(target.get()).css_text_;
  auto sender = std::make_shared<RecordingMessageSender>();
  Json::Value params(Json::objectValue);
  params["nodeId"] = devtool::ElementInspector::NodeId(target.get());
  auto& color = params["highlightConfig"]["contentColor"];
  color["r"] = 255;
  color["g"] = 0;
  color["b"] = 0;
  element_executor_->HighlightNode(
      std::make_shared<devtool::CDPResponder>(sender, 1), params);
  ASSERT_NE(devtool::ElementHelper::GetInlineStyleTexts(target.get()).css_text_,
            original);

  params["highlightConfig"].removeMember("contentColor");
  element_executor_->HighlightNode(
      std::make_shared<devtool::CDPResponder>(sender, 2), params);
  EXPECT_EQ(devtool::ElementHelper::GetInlineStyleTexts(target.get()).css_text_,
            original);
  EXPECT_EQ(element_executor_->origin_node_id_, 0);
  ASSERT_EQ(sender->json_messages_.size(), 2u);
  EXPECT_EQ(sender->json_messages_[1].second["result"],
            Json::Value(Json::objectValue));
}

TEST_F(InspectorTasmExecutorTest,
       OverlayInvalidNodeIdDoesNotHighlightRealNode) {
  auto target = CreateInlineStyleUpdateTarget();
  const int node_id = devtool::ElementInspector::NodeId(target.get());
  const auto original =
      devtool::ElementHelper::GetInlineStyleTexts(target.get()).css_text_;
  const std::vector<Json::Value> values = {
      Json::Value(static_cast<Json::Int64>(node_id + (1LL << 32))),
      Json::Value(static_cast<double>(node_id)),
      Json::Value(static_cast<double>(node_id) + 0.5)};
  for (const auto& value : values) {
    Json::Value params(Json::objectValue);
    params["nodeId"] = value;
    auto sender = std::make_shared<RecordingMessageSender>();
    element_executor_->HighlightNode(
        std::make_shared<devtool::CDPResponder>(sender, 1), params);
    ASSERT_EQ(sender->json_messages_.size(), 1u);
    const auto& response = sender->json_messages_[0].second;
    EXPECT_EQ(response["error"]["code"].asInt(),
              static_cast<int>(devtool::CDPErrorCode::InvalidParams));
    EXPECT_FALSE(response.isMember("result"));
    EXPECT_EQ(element_executor_->origin_node_id_, 0);
    EXPECT_EQ(
        devtool::ElementHelper::GetInlineStyleTexts(target.get()).css_text_,
        original);
  }
}

TEST_F(InspectorTasmExecutorTest, OverlayRejectsNodeMarkedForErasure) {
  auto target = CreateInlineStyleUpdateTarget();
  devtool::ElementInspector::SetIsNeedEraseId(target.get(), true);
  Json::Value params(Json::objectValue);
  params["nodeId"] = devtool::ElementInspector::NodeId(target.get());
  auto& color = params["highlightConfig"]["contentColor"];
  color["r"] = 255;
  color["g"] = 0;
  color["b"] = 0;
  auto sender = std::make_shared<RecordingMessageSender>();
  element_executor_->HighlightNode(
      std::make_shared<devtool::CDPResponder>(sender, 1), params);

  ASSERT_EQ(sender->json_messages_.size(), 1u);
  const auto& response = sender->json_messages_[0].second;
  EXPECT_EQ(response["id"], 1);
  EXPECT_EQ(response["error"]["code"].asInt(),
            static_cast<int>(devtool::CDPErrorCode::ServerError));
  EXPECT_EQ(response["error"]["message"], "Node is not an Element");
  EXPECT_FALSE(response.isMember("result"));
}

TEST_F(InspectorTasmExecutorTest, GlobalPropsEnableDisableCase) {
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 1);
  element_executor_->GlobalPropsEnable(responder, Json::Value());
  responder.reset();
  EXPECT_TRUE(element_executor_->IsGlobalPropsEnabled());
  Json::Value response = ReceivedMessage();
  EXPECT_EQ(response["id"], 1);
  EXPECT_TRUE(response["result"].isObject());

  responder = std::make_shared<devtool::CDPResponder>(message_sender_, 2);
  element_executor_->GlobalPropsDisable(responder, Json::Value());
  responder.reset();
  EXPECT_FALSE(element_executor_->IsGlobalPropsEnabled());
}

TEST_F(InspectorTasmExecutorTest, GlobalPropsGetWithoutTasmReturnsEmptyObject) {
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 3);
  element_executor_->GlobalPropsGet(responder, Json::Value());
  responder.reset();

  Json::Value response = ReceivedMessage();
  EXPECT_EQ(response["id"], 3);
  EXPECT_TRUE(response["result"]["globalProps"].isObject());
  EXPECT_TRUE(response["result"]["globalProps"].empty());
  EXPECT_EQ(response["result"]["timestamp"].asUInt64(), 0u);
}

TEST_F(InspectorTasmExecutorTest, GlobalPropsReplaceRejectsInvalidParams) {
  Json::Value params(Json::ValueType::objectValue);
  params["globalProps"] = Json::Value(Json::ValueType::arrayValue);
  auto responder = std::make_shared<devtool::CDPResponder>(message_sender_, 4);
  element_executor_->GlobalPropsReplace(responder, params);
  responder.reset();

  Json::Value response = ReceivedMessage();
  EXPECT_EQ(response["error"]["code"],
            static_cast<int>(devtool::CDPErrorCode::InvalidParams));
  EXPECT_EQ(response["error"]["message"], "globalProps must be an object");
}

TEST_F(InspectorTasmExecutorTest,
       GlobalPropsChangedEmitsReplaceMarkerWithTimestamp) {
  element_executor_->global_props_enabled_ = true;

  element_executor_->GlobalPropsChanged();
  FlushDevtoolTasks();

  Json::Value event = ReceivedMessage();
  EXPECT_EQ(event["method"], "GlobalProps.changed");
  EXPECT_GT(event["params"]["timestamp"].asUInt64(), 0u);
  EXPECT_EQ(event["params"]["changes"].size(), 1u);
  EXPECT_EQ(event["params"]["changes"][0]["operation"], "replace");
}

TEST_F(InspectorTasmExecutorTest,
       InlineStyleUpdatesFlushedReportsFinalValuesPerFlush) {
  auto first_target = CreateInlineStyleUpdateTarget();
  auto second_target = CreateInlineStyleUpdateTarget();
  auto event_sender = std::make_shared<RecordingMessageSender>();
  devtools_ng_->message_sender_ = event_sender;
  auto response_sender = std::make_shared<RecordingMessageSender>();

  element_executor_->DOM_Enable(
      std::make_shared<devtool::CDPResponder>(response_sender, 301), {});

  element_executor_->OnAddInlineStyle(first_target->impl_id(),
                                      tasm::kPropertyIDTransform,
                                      lepus::Value("translateX(4px)"));
  element_executor_->OnAddInlineStyle(first_target->impl_id(),
                                      tasm::kPropertyIDTransform,
                                      lepus::Value("translateX(12px)"));
  element_executor_->OnAddInlineStyle(first_target->impl_id(),
                                      tasm::kPropertyIDOpacity, lepus::Value());
  element_executor_->OnAddInlineStyle(
      first_target->impl_id(), tasm::kPropertyIDWidth, lepus::Value(12.5));
  element_executor_->OnAddInlineStyle(
      second_target->impl_id(), tasm::kPropertyIDOpacity, lepus::Value("0.8"));
  element_executor_->OnFiberFlushElementTree();

  element_executor_->OnAddInlineStyle(
      second_target->impl_id(), tasm::kPropertyIDWidth, lepus::Value("100px"));
  element_executor_->OnFiberFlushElementTree();
  FlushDevtoolTasks();

  ASSERT_EQ(event_sender->json_messages_.size(), 2U);
  const Json::Value& event = event_sender->json_messages_[0].second;
  EXPECT_EQ(event["method"].asString(), "DOM.inlineStyleUpdatesFlushed");
  EXPECT_FALSE(event.isMember("id"));
  EXPECT_GT(event["params"]["timestamp"].asDouble(), 0);
  const Json::Value& node_updates = event["params"]["nodeUpdates"];
  ASSERT_EQ(node_updates.size(), 2U);

  bool saw_transform = false;
  bool saw_opacity_removal = false;
  bool saw_numeric_width = false;
  bool saw_second_target = false;
  for (const Json::Value& node_update : node_updates) {
    if (node_update["backendNodeId"].asInt() == first_target->impl_id()) {
      for (const Json::Value& property : node_update["properties"]) {
        if (property["name"].asString() == "transform") {
          saw_transform = property["value"].asString() == "translateX(12px)";
        } else if (property["name"].asString() == "opacity") {
          saw_opacity_removal =
              property["removed"].asBool() && !property.isMember("value");
        } else if (property["name"].asString() == "width") {
          saw_numeric_width = property["value"].asString() == "12.5";
        }
      }
    } else if (node_update["backendNodeId"].asInt() ==
               second_target->impl_id()) {
      saw_second_target =
          node_update["properties"].size() == 1U &&
          node_update["properties"][0]["value"].asString() == "0.8";
    }
  }
  EXPECT_TRUE(saw_transform);
  EXPECT_TRUE(saw_opacity_removal);
  EXPECT_TRUE(saw_numeric_width);
  EXPECT_TRUE(saw_second_target);

  const Json::Value& second_event = event_sender->json_messages_[1].second;
  ASSERT_EQ(second_event["params"]["nodeUpdates"].size(), 1U);
  EXPECT_EQ(second_event["params"]["nodeUpdates"][0]["backendNodeId"].asInt(),
            second_target->impl_id());
  EXPECT_EQ(second_event["params"]["nodeUpdates"][0]["properties"][0]["value"]
                .asString(),
            "100px");
}

TEST_F(InspectorTasmExecutorTest,
       InlineStyleUpdatesFlushedDropsPendingValuesOnDisableAndNavigation) {
  auto target = CreateInlineStyleUpdateTarget();
  auto template_assembler = CreateTemplateAssembler();
  auto element_executor = std::make_shared<devtool::InspectorTasmExecutor>(
      devtool_mediator_, template_assembler.get(), 1);
  auto event_sender = std::make_shared<RecordingMessageSender>();
  devtools_ng_->message_sender_ = event_sender;
  auto response_sender = std::make_shared<RecordingMessageSender>();

  element_executor->DOM_Enable(
      std::make_shared<devtool::CDPResponder>(response_sender, 311), {});
  element_executor->OnAddInlineStyle(target->impl_id(),
                                     tasm::kPropertyIDTransform,
                                     lepus::Value("translateX(4px)"));
  element_executor->DOM_Disable(
      std::make_shared<devtool::CDPResponder>(response_sender, 312), {});
  element_executor->DOM_Enable(
      std::make_shared<devtool::CDPResponder>(response_sender, 313), {});
  element_executor->OnFiberFlushElementTree();

  element_executor->OnAddInlineStyle(target->impl_id(),
                                     tasm::kPropertyIDTransform,
                                     lepus::Value("translateX(8px)"));
  element_executor->OnDocumentUpdated();
  element_executor->OnFiberFlushElementTree();
  FlushDevtoolTasks();

  for (const auto& event : event_sender->json_messages_) {
    EXPECT_NE(event.second["method"].asString(),
              "DOM.inlineStyleUpdatesFlushed");
  }
}

TEST_F(InspectorTasmExecutorTest, SetDevtoolPlatformAbilityCase) {
  LOGI("InspectorTasmExecutorTest SetDevtoolPlatformAbilityCase start");

  std::shared_ptr<testing::DevToolPlatformFacadeMock> facade =
      std::make_shared<testing::DevToolPlatformFacadeMock>();
  element_executor_->SetDevToolPlatformFacade(facade);
  EXPECT_EQ(element_executor_->devtool_platform_facade_.get(), facade.get());
}

TEST_F(InspectorTasmExecutorTest, LayerTreeEnableCase) {
  auto sender = std::make_shared<RecordingMessageSender>();
  auto responder = std::make_shared<devtool::CDPResponder>(sender, 2);
  element_executor_->LayerTreeEnable(responder, Json::Value());
  responder.reset();

  ASSERT_EQ(sender->json_messages_.size(), 1u);
  const auto& response = sender->json_messages_[0].second;
  EXPECT_EQ(response["id"], 2);
  EXPECT_EQ(response["result"], Json::Value(Json::objectValue));
  EXPECT_TRUE(element_executor_->layer_tree_enabled_);
}

TEST_F(InspectorTasmExecutorTest, LayerTreeDisableCase) {
  element_executor_->layer_tree_enabled_ = true;
  auto sender = std::make_shared<RecordingMessageSender>();
  auto responder = std::make_shared<devtool::CDPResponder>(sender, 6);
  element_executor_->LayerTreeDisable(responder, Json::Value());
  responder.reset();

  ASSERT_EQ(sender->json_messages_.size(), 1u);
  const auto& response = sender->json_messages_[0].second;
  EXPECT_EQ(response["id"], 6);
  EXPECT_EQ(response["result"], Json::Value(Json::objectValue));
  EXPECT_FALSE(element_executor_->layer_tree_enabled_);
}

TEST_F(InspectorTasmExecutorTest, CompositingReasonsReturnsElementPayload) {
  auto element = manager_->CreateFiberElement("view");
  devtool::ElementInspector::InitForInspector(std::make_tuple(element.get()));
  element_executor_->element_root_ = element.get();
  const int node_id = devtool::ElementInspector::NodeId(element.get());
  Json::Value params(Json::objectValue);
  params["layerId"] = std::to_string(node_id);
  auto sender = std::make_shared<RecordingMessageSender>();
  auto responder = std::make_shared<devtool::CDPResponder>(sender, 7);

  element_executor_->CompositingReasons(responder, params);
  responder.reset();

  ASSERT_EQ(sender->json_messages_.size(), 1u);
  const auto& response = sender->json_messages_[0].second;
  EXPECT_EQ(response["id"], 7);
  EXPECT_FALSE(response.isMember("method"));
  Json::Value expected(Json::objectValue);
  expected["compositingReasons"].append("view");
  expected["compositingReasonsIds"].append(node_id);
  EXPECT_EQ(response["result"], expected);
  EXPECT_TRUE(
      devtool::MockReceiver::GetInstance().received_message_.second.empty());
}

TEST_F(InspectorTasmExecutorTest, CSSAgentRejectsUnavailableTargets) {
  for (const char* method :
       {"CSS.enable", "CSS.disable", "CSS.getMatchedStylesForNode",
        "CSS.getLayersForNode", "CSS.getComputedStyleForNode",
        "CSS.getInlineStylesForNode", "CSS.setStyleTexts",
        "CSS.getStyleSheetText", "CSS.getBackgroundColors",
        "CSS.setStyleSheetText", "CSS.createStyleSheet", "CSS.addRule",
        "CSS.startRuleUsageTracking", "CSS.updateRuleUsageTracking",
        "CSS.stopRuleUsageTracking", "CSS.getMediaQueries", "CSS.setMediaText",
        "CSS.setSupportsText"}) {
    SCOPED_TRACE(method);
    for (int unavailable = 0; unavailable < 2; ++unavailable) {
      auto mediator = std::make_shared<devtool::LynxDevToolMediator>();
      if (unavailable == 1) {
        mediator->element_executor_ = element_executor_;
      } else {
        mediator->tasm_task_runner_ = ui_thread_->GetTaskRunner();
      }
      devtool::InspectorCSSAgentNG agent(mediator);
      auto sender = std::make_shared<RecordingMessageSender>();
      Json::Value message;
      message["method"] = method;
      message["id"] = 1;
      constexpr int64_t id = 1LL << 40;
      devtool::CDPDomainAgentBase& base = agent;
      base.CallMethod(std::make_shared<devtool::CDPResponder>(sender, id),
                      message);
      ASSERT_EQ(sender->json_messages_.size(), 1U);
      EXPECT_EQ(sender->json_messages_[0].second["id"].asInt64(), id);
      EXPECT_EQ(sender->json_messages_[0].second["error"]["code"], -32000);
      EXPECT_FALSE(sender->json_messages_[0].second.isMember("result"));
    }
  }
}

TEST_F(InspectorTasmExecutorTest, AttributeEditSendsEventsBeforeResponse) {
  auto node = CreateInlineStyleUpdateTarget();
  ASSERT_FALSE(node->IsDetached());
  auto sender = std::make_shared<RecordingMessageSender>();
  devtools_ng_->message_sender_ = sender;
  constexpr int64_t id = 1LL << 40;
  Json::Value params;
  params["nodeId"] = devtool::ElementInspector::NodeId(node.get());
  params["name"] = "id";
  params["text"] = "id=edited";
  element_executor_->SetAttributesAsText(
      std::make_shared<devtool::CDPResponder>(sender, id), params);

  ASSERT_EQ(sender->json_messages_.size(), 2U);
  const auto& event = sender->json_messages_[0].second;
  EXPECT_EQ(event["method"], "DOM.attributeModified");
  EXPECT_EQ(event["params"]["value"], "#edited");
  EXPECT_FALSE(event.isMember("id"));
  EXPECT_EQ(sender->json_messages_[1].second["id"].asInt64(), id);
  EXPECT_TRUE(sender->json_messages_[1].second["result"].isObject());

  params["name"] = true;
  element_executor_->SetAttributesAsText(
      std::make_shared<devtool::CDPResponder>(sender, id + 1), params);
  ASSERT_EQ(sender->json_messages_.size(), 3U);
  EXPECT_EQ(sender->json_messages_.back().second["error"]["code"], -32602);
}

TEST_F(InspectorTasmExecutorTest,
       DOMAgentKeepsCallerResponderAcrossQueuedEdit) {
  auto node = CreateInlineStyleUpdateTarget();
  devtool_mediator_->element_executor_ = element_executor_;
  devtool_mediator_->tasm_task_runner_ = ui_thread_->GetTaskRunner();
  auto sender = std::make_shared<RecordingMessageSender>();
  auto events = std::make_shared<RecordingMessageSender>();
  devtools_ng_->message_sender_ = events;

  std::promise<void> release;
  auto gate = release.get_future().share();
  ui_thread_->GetTaskRunner()->PostTask([gate] { gate.wait(); });
  constexpr int64_t id = 1LL << 40;
  {
    devtool::InspectorDOMAgentNG agent(devtool_mediator_);
    devtool::CDPDomainAgentBase& base = agent;
    Json::Value message;
    message["id"] = 1;
    message["method"] = "DOM.setAttributesAsText";
    message["params"]["nodeId"] = devtool::ElementInspector::NodeId(node.get());
    message["params"]["name"] = "id";
    message["params"]["text"] = "id=queued";
    base.CallMethod(std::make_shared<devtool::CDPResponder>(sender, id),
                    message);
  }
  release.set_value();
  FlushUITasks();

  ASSERT_EQ(sender->json_messages_.size(), 1U);
  const auto& response = sender->json_messages_[0].second;
  EXPECT_EQ(response["id"].asInt64(), id);
  EXPECT_EQ(response["result"], Json::Value(Json::objectValue));
  EXPECT_FALSE(response.isMember("method"));
  ASSERT_EQ(events->json_messages_.size(), 1U);
  const auto& event = events->json_messages_[0].second;
  EXPECT_EQ(event["method"], "DOM.attributeModified");
  EXPECT_EQ(event["params"]["value"], "#queued");
  EXPECT_FALSE(event.isMember("id"));
}

TEST_F(InspectorTasmExecutorTest, CSSAgentKeepsResponderAcrossQueuedDispatch) {
  auto dom = BuildMediaQueryTestDom(
      manager_.get(), {{".plain", tasm::CSSPropertyID::kPropertyIDWidth, "10px",
                        "(min-width: 1000px)"}});
  element_executor_->element_root_ = dom.style_value;
  devtool_mediator_->element_executor_ = element_executor_;
  devtool_mediator_->tasm_task_runner_ = ui_thread_->GetTaskRunner();
  auto sender = std::make_shared<RecordingMessageSender>();
  auto events = std::make_shared<RecordingMessageSender>();
  devtools_ng_->message_sender_ = events;
  std::promise<void> release;
  auto gate = release.get_future().share();
  ui_thread_->GetTaskRunner()->PostTask([gate] { gate.wait(); });
  constexpr int64_t id = 1LL << 40;
  {
    devtool::InspectorCSSAgentNG agent(devtool_mediator_);
    Json::Value message;
    message["method"] = "CSS.enable";
    message["id"] = 1;
    agent.CallMethod(std::make_shared<devtool::CDPResponder>(sender, id),
                     message);
    message["method"] = "CSS.startRuleUsageTracking";
    agent.CallMethod(std::make_shared<devtool::CDPResponder>(sender, id + 1),
                     message);
    message["method"] = "CSS.updateRuleUsageTracking";
    message["params"]["selector"].append(".plain");
    agent.CallMethod(std::make_shared<devtool::CDPResponder>(sender, id + 2),
                     message);
  }
  release.set_value();
  FlushUITasks();
  ASSERT_EQ(sender->json_messages_.size(), 3U);
  for (size_t index = 0; index < 3; ++index) {
    EXPECT_EQ(sender->json_messages_[index].second["id"].asInt64(),
              id + static_cast<int64_t>(index));
    EXPECT_EQ(sender->json_messages_[index].second["result"],
              Json::Value(Json::objectValue));
    EXPECT_FALSE(sender->json_messages_[index].second.isMember("method"));
  }
  EXPECT_EQ(element_executor_->css_used_selector_.count(".plain"), 1U);
  ASSERT_EQ(events->json_messages_.size(), 1U);
  EXPECT_EQ(events->json_messages_[0].second["method"], "CSS.styleSheetAdded");
  EXPECT_FALSE(events->json_messages_[0].second.isMember("id"));
}

TEST_F(InspectorTasmExecutorTest, CSSAgentReportsUnknownMethod) {
  devtool::InspectorCSSAgentNG agent(devtool_mediator_);
  auto sender = std::make_shared<RecordingMessageSender>();
  Json::Value message;
  message["method"] = "CSS.unknown";
  agent.CallMethod(std::make_shared<devtool::CDPResponder>(sender, 31),
                   message);
  ASSERT_EQ(sender->json_messages_.size(), 1U);
  EXPECT_EQ(sender->json_messages_[0].second["id"], 31);
  EXPECT_EQ(sender->json_messages_[0].second["error"]["code"], -32601);
  EXPECT_EQ(sender->json_messages_[0].second["error"]["message"],
            "'CSS.unknown' wasn't found");
}

TEST_F(InspectorTasmExecutorTest, CSSRuleUsageAcknowledgesAndValidatesUpdates) {
  auto sender = std::make_shared<RecordingMessageSender>();
  constexpr int64_t id = 1LL << 40;
  Json::Value params;
  params["selector"].append(".unused");
  DispatchCSSCommand(sender, id, "CSS.updateRuleUsageTracking", params);
  EXPECT_TRUE(element_executor_->css_used_selector_.empty());
  DispatchCSSCommand(sender, id + 1, "CSS.startRuleUsageTracking");
  DispatchCSSCommand(sender, id + 2, "CSS.updateRuleUsageTracking", params);
  EXPECT_EQ(element_executor_->css_used_selector_.count(".unused"), 1U);

  Json::Value wrong_shape_params;
  wrong_shape_params["selector"] = ".unused";
  DispatchCSSCommand(sender, id + 3, "CSS.updateRuleUsageTracking",
                     wrong_shape_params);
  params["selector"].append(1);
  params["selector"][0] = ".must-not-be-inserted";
  DispatchCSSCommand(sender, id + 4, "CSS.updateRuleUsageTracking", params);
  EXPECT_EQ(element_executor_->css_used_selector_.size(), 1U);

  element_executor_->element_root_ = nullptr;
  DispatchCSSCommand(sender, id + 5, "CSS.stopRuleUsageTracking");
  EXPECT_FALSE(element_executor_->rule_usage_tracking_);
  EXPECT_TRUE(element_executor_->css_used_selector_.empty());

  ASSERT_EQ(sender->json_messages_.size(), 6U);
  EXPECT_TRUE(sender->string_messages_.empty());
  for (size_t index = 0; index < sender->json_messages_.size(); ++index) {
    SCOPED_TRACE(index);
    const auto& [channel, response] = sender->json_messages_[index];
    EXPECT_EQ(channel, "CDP");
    EXPECT_EQ(response["id"].asInt64(), id + static_cast<int64_t>(index));
    EXPECT_EQ(response.size(), 2U);
    if (index < 3) {
      EXPECT_EQ(response["result"], Json::Value(Json::objectValue));
    } else if (index < 5) {
      EXPECT_EQ(response["error"]["code"],
                static_cast<int>(devtool::CDPErrorCode::InvalidParams));
      EXPECT_EQ(response["error"]["message"],
                "selector must be an array of strings");
    } else {
      EXPECT_EQ(response["error"]["code"],
                static_cast<int>(devtool::CDPErrorCode::ServerError));
      EXPECT_EQ(response["error"]["message"], "CSS root is unavailable");
    }
  }
}

TEST_F(InspectorTasmExecutorTest, CSSEnableRepliesBeforeStyleSheetEvents) {
  auto dom = BuildMediaQueryTestDom(
      manager_.get(), {{".plain", tasm::CSSPropertyID::kPropertyIDWidth, "10px",
                        "(min-width: 1000px)"}});
  element_executor_->element_root_ = dom.style_value;
  auto sender = std::make_shared<RecordingMessageSender>();
  devtools_ng_->message_sender_ = sender;
  constexpr int64_t id = 1LL << 40;
  DispatchCSSCommand(sender, id, "CSS.enable");
  DispatchCSSCommand(sender, id + 1, "CSS.disable");
  ASSERT_EQ(sender->json_messages_.size(), 3U);
  EXPECT_TRUE(sender->string_messages_.empty());
  const auto& enable_response = sender->json_messages_[0].second;
  EXPECT_EQ(enable_response["id"].asInt64(), id);
  EXPECT_EQ(enable_response["result"], Json::Value(Json::objectValue));
  EXPECT_FALSE(enable_response.isMember("error"));
  const auto& event = sender->json_messages_[1].second;
  EXPECT_EQ(event["method"], "CSS.styleSheetAdded");
  EXPECT_FALSE(event.isMember("id"));
  const auto& disable_response = sender->json_messages_[2].second;
  EXPECT_EQ(disable_response["id"].asInt64(), id + 1);
  EXPECT_EQ(disable_response["result"], Json::Value(Json::objectValue));
  EXPECT_FALSE(disable_response.isMember("error"));
}

TEST_F(InspectorTasmExecutorTest, CSSRuleUsageStopReturnsTrackedRules) {
  auto dom = BuildMediaQueryTestDom(
      manager_.get(), {{".plain", tasm::CSSPropertyID::kPropertyIDWidth, "10px",
                        "(min-width: 1000px)"}});
  element_executor_->element_root_ = dom.style_value;
  auto sender = std::make_shared<RecordingMessageSender>();
  Json::Value params;
  params["selector"].append(".plain");
  params["selector"].append(".plain");
  DispatchCSSCommand(sender, 1, "CSS.startRuleUsageTracking");
  DispatchCSSCommand(sender, 2, "CSS.updateRuleUsageTracking", params);
  DispatchCSSCommand(sender, 3, "CSS.stopRuleUsageTracking");

  ASSERT_EQ(sender->json_messages_.size(), 3U);
  const auto& response = sender->json_messages_.back().second;
  EXPECT_EQ(response["id"], 3);
  EXPECT_FALSE(response.isMember("error"));
  const auto& rules = response["result"]["ruleUsage"];
  ASSERT_TRUE(rules.isArray());
  ASSERT_EQ(rules.size(), 1U);
  EXPECT_EQ(rules[0]["styleSheetId"],
            std::to_string(devtool::ElementInspector::NodeId(dom.style_value)));
  EXPECT_EQ(rules[0]["used"], true);
  EXPECT_FALSE(element_executor_->rule_usage_tracking_);
  EXPECT_TRUE(element_executor_->css_used_selector_.empty());
}

TEST_F(InspectorTasmExecutorTest, CSSNodeQueriesRejectInvalidAndMissingNodes) {
  for (auto method : {&devtool::InspectorTasmExecutor::GetMatchedStylesForNode,
                      &devtool::InspectorTasmExecutor::GetLayersForNode,
                      &devtool::InspectorTasmExecutor::GetInlineStylesForNode,
                      &devtool::InspectorTasmExecutor::GetBackgroundColors}) {
    auto check = [&](const Json::Value& params, int code) {
      auto sender = std::make_shared<RecordingMessageSender>();
      constexpr int64_t id = 1LL << 40;
      (element_executor_.get()->*method)(
          std::make_shared<devtool::CDPResponder>(sender, id), params);
      ASSERT_EQ(sender->json_messages_.size(), 1U);
      const auto& response = sender->json_messages_[0].second;
      EXPECT_EQ(response["id"].asInt64(), id);
      EXPECT_EQ(response["error"]["code"], code);
      EXPECT_FALSE(response.isMember("result"));
    };
    for (auto params :
         {Json::Value(), Json::Value(1), Json::Value(Json::arrayValue)}) {
      check(params, -32602);
    }
    for (auto node : {Json::Value(), Json::Value("1"), Json::Value(-1),
                      Json::Value(Json::UInt64(1) << 32)}) {
      Json::Value params;
      params["nodeId"] = node;
      check(params, -32602);
    }
    Json::Value params;
    params["nodeId"] = 999999;
    check(params, -32000);
  }
}

TEST_F(InspectorTasmExecutorTest,
       CSSComputedStylePreservesEmptyResultForMissingNodes) {
  auto element = CreateInlineStyleUpdateTarget();
  element_executor_->element_root_ = element.get();
  constexpr int64_t id = 1LL << 40;

  for (const auto& params :
       {Json::Value(), Json::Value(1), Json::Value(Json::arrayValue)}) {
    auto sender = std::make_shared<RecordingMessageSender>();
    element_executor_->GetComputedStyleForNode(
        std::make_shared<devtool::CDPResponder>(sender, id), params);
    ASSERT_EQ(sender->json_messages_.size(), 1U);
    EXPECT_EQ(sender->json_messages_[0].second["id"].asInt64(), id);
    EXPECT_EQ(sender->json_messages_[0].second["error"]["code"], -32602);
  }

  for (const auto& node :
       {Json::Value(), Json::Value("1"), Json::Value(Json::UInt64(1) << 32)}) {
    Json::Value params;
    params["nodeId"] = node;
    auto sender = std::make_shared<RecordingMessageSender>();
    element_executor_->GetComputedStyleForNode(
        std::make_shared<devtool::CDPResponder>(sender, id), params);
    ASSERT_EQ(sender->json_messages_.size(), 1U);
    EXPECT_EQ(sender->json_messages_[0].second["error"]["code"], -32602);
  }

  for (int node_id : {-1, 999999}) {
    Json::Value params;
    params["nodeId"] = node_id;
    auto sender = std::make_shared<RecordingMessageSender>();
    element_executor_->GetComputedStyleForNode(
        std::make_shared<devtool::CDPResponder>(sender, id), params);
    ASSERT_EQ(sender->json_messages_.size(), 1U);
    EXPECT_EQ(sender->json_messages_[0].second["id"].asInt64(), id);
    EXPECT_EQ(sender->json_messages_[0].second["result"],
              Json::Value(Json::objectValue));
    EXPECT_FALSE(sender->json_messages_[0].second.isMember("error"));
  }
}

TEST_F(InspectorTasmExecutorTest, CSSComputedStyleRejectsMissingReplyThread) {
  auto element = manager_->CreateFiberElement("view");
  element->MarkCanBeLayoutOnly(false);
  devtool::ElementInspector::InitForInspector(std::make_tuple(element.get()));
  element->CreateElementContainer(false);
  element->MarkAttached();
  element_executor_->element_root_ = element.get();
  devtool_mediator_->default_task_runner_ = nullptr;

  Json::Value params;
  params["nodeId"] = devtool::ElementInspector::NodeId(element.get());
  auto sender = std::make_shared<RecordingMessageSender>();
  element_executor_->GetComputedStyleForNode(
      std::make_shared<devtool::CDPResponder>(sender, 17), params);
  FlushUITasks();
  ASSERT_EQ(sender->json_messages_.size(), 1U);
  EXPECT_EQ(sender->json_messages_[0].second["id"], 17);
  EXPECT_EQ(sender->json_messages_[0].second["error"]["code"], -32000);
}

TEST_F(InspectorTasmExecutorTest, GetLayersForNodeReturnsCanonicalLayerTree) {
  auto dom = BuildMediaQueryTestDom(manager_.get(),
                                    {{".layered",
                                      tasm::CSSPropertyID::kPropertyIDWidth,
                                      "10px",
                                      "(min-width: 1000px)",
                                      {"framework", "components"}}});
  dom.fragment->GetOrCreateRootLayer()->GetOrAddSubLayer({"unused"});
  element_executor_->element_root_ = dom.element.get();

  auto response_sender = std::make_shared<RecordingMessageSender>();
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 100;
  message["params"]["nodeId"] =
      devtool::ElementInspector::NodeId(dom.element.get());
  element_executor_->GetLayersForNode(
      std::make_shared<devtool::CDPResponder>(response_sender,
                                              message["id"].asInt64()),
      message["params"]);

  ASSERT_EQ(response_sender->json_messages_.size(), 1U);
  const Json::Value& response = response_sender->json_messages_[0].second;
  EXPECT_EQ(response["id"].asInt(), 100);
  EXPECT_TRUE(response["error"].isNull());
  const Json::Value& root_layer = response["result"]["rootLayer"];
  EXPECT_EQ(root_layer["name"].asString(), "implicit outer layer");
  EXPECT_EQ(root_layer["order"].asUInt(), 3U);
  ASSERT_EQ(root_layer["subLayers"].size(), 2U);
  EXPECT_EQ(root_layer["subLayers"][0]["name"].asString(), "framework");
  EXPECT_EQ(root_layer["subLayers"][0]["order"].asUInt(), 1U);
  ASSERT_EQ(root_layer["subLayers"][0]["subLayers"].size(), 1U);
  EXPECT_EQ(root_layer["subLayers"][0]["subLayers"][0]["name"].asString(),
            "components");
  EXPECT_EQ(root_layer["subLayers"][0]["subLayers"][0]["order"].asUInt(), 0U);
  EXPECT_EQ(root_layer["subLayers"][1]["name"].asString(), "unused");
  EXPECT_EQ(root_layer["subLayers"][1]["order"].asUInt(), 2U);
}

TEST_F(InspectorTasmExecutorTest,
       GetLayersForNodeHandlesNodesWithoutLayersAndErrors) {
  auto dom = BuildMediaQueryTestDom(
      manager_.get(), {{".plain", tasm::CSSPropertyID::kPropertyIDWidth, "10px",
                        "(min-width: 1000px)"}});
  element_executor_->element_root_ = dom.element.get();
  auto response_sender = std::make_shared<RecordingMessageSender>();

  Json::Value node_without_layers(Json::ValueType::objectValue);
  node_without_layers["id"] = 101;
  node_without_layers["params"]["nodeId"] =
      devtool::ElementInspector::NodeId(dom.element.get());
  element_executor_->GetLayersForNode(
      std::make_shared<devtool::CDPResponder>(response_sender, 101),
      node_without_layers["params"]);
  ASSERT_EQ(response_sender->json_messages_.size(), 1U);
  const Json::Value& root_layer =
      response_sender->json_messages_[0].second["result"]["rootLayer"];
  EXPECT_EQ(root_layer["name"].asString(), "implicit outer layer");
  EXPECT_EQ(root_layer["order"].asUInt(), 0U);
  EXPECT_FALSE(root_layer.isMember("subLayers"));

  response_sender->json_messages_.clear();
  Json::Value invalid_params(Json::ValueType::objectValue);
  invalid_params["id"] = 102;
  element_executor_->GetLayersForNode(
      std::make_shared<devtool::CDPResponder>(response_sender, 102),
      invalid_params["params"]);
  ASSERT_EQ(response_sender->json_messages_.size(), 1U);
  EXPECT_EQ(response_sender->json_messages_[0].second["error"]["code"].asInt(),
            devtool::kInvalidParams);

  response_sender->json_messages_.clear();
  Json::Value missing_node(Json::ValueType::objectValue);
  missing_node["id"] = 103;
  missing_node["params"]["nodeId"] = 999999;
  element_executor_->GetLayersForNode(
      std::make_shared<devtool::CDPResponder>(response_sender, 103),
      missing_node["params"]);
  ASSERT_EQ(response_sender->json_messages_.size(), 1U);
  EXPECT_EQ(response_sender->json_messages_[0].second["error"]["code"].asInt(),
            devtool::kServerError);
  EXPECT_EQ(
      response_sender->json_messages_[0].second["error"]["message"].asString(),
      "Node is not an Element");
}

TEST_F(InspectorTasmExecutorTest, CSSStyleEditsValidateBatchBeforeMutation) {
  auto element = CreateInlineStyleUpdateTarget();
  auto sender = std::make_shared<RecordingMessageSender>();
  devtools_ng_->message_sender_ = sender;
  Json::Value edit;
  edit["styleSheetId"] =
      std::to_string(devtool::ElementInspector::NodeId(element.get()));
  edit["text"] = "color: red;";
  for (auto key : {"startLine", "endLine", "startColumn", "endColumn"}) {
    edit["range"][key] = 0;
  }
  Json::Value params;
  params["edits"].append(edit);
  params["edits"].append(edit);
  params["edits"][1]["text"] = 42;
  const auto before =
      devtool::ElementHelper::GetInlineStyleTexts(element.get()).css_text_;
  element_executor_->SetStyleTexts(
      std::make_shared<devtool::CDPResponder>(sender, 27), params);
  ASSERT_EQ(sender->json_messages_.size(), 1U);
  EXPECT_EQ(sender->json_messages_[0].second["error"]["code"], -32602);
  EXPECT_EQ(
      devtool::ElementHelper::GetInlineStyleTexts(element.get()).css_text_,
      before);

  sender->json_messages_.clear();
  params["edits"].resize(1);
  constexpr int64_t id = 1LL << 40;
  ui_thread_->GetTaskRunner()->PostSyncTask([&] {
    element_executor_->SetStyleTexts(
        std::make_shared<devtool::CDPResponder>(sender, id), params);
  });
  ASSERT_EQ(sender->json_messages_.size(), 3U);
  EXPECT_EQ(sender->json_messages_[0].second["method"],
            "DOM.attributeModified");
  EXPECT_EQ(sender->json_messages_[1].second["method"],
            "CSS.styleSheetChanged");
  EXPECT_EQ(sender->json_messages_[2].second["id"].asInt64(), id);
  EXPECT_EQ(
      sender->json_messages_[2].second["result"],
      devtool::ElementHelper::GetStyleSheetAsTextOfNode(
          element.get(), edit["styleSheetId"].asString(), devtool::Range()));
  EXPECT_NE(devtool::ElementHelper::GetInlineStyleTexts(element.get())
                .css_text_.find("red"),
            std::string::npos);
}

TEST_F(InspectorTasmExecutorTest, CSSAddRuleReturnsRuleOrTopLevelError) {
  auto document = manager_->CreateFiberElement("doc");
  devtool::ElementInspector::InitForInspector(std::make_tuple(document.get()));
  element_executor_->element_root_ = document.get();
  Json::Value params;
  params["styleSheetId"] =
      std::to_string(devtool::ElementInspector::NodeId(document.get()));
  params["ruleText"] = ".example {}";
  for (auto key : {"startLine", "endLine", "startColumn", "endColumn"}) {
    params["location"][key] = 0;
  }
  auto sender = std::make_shared<RecordingMessageSender>();
  element_executor_->AddRule(
      std::make_shared<devtool::CDPResponder>(sender, 28), params);
  ASSERT_EQ(sender->json_messages_.size(), 1U);
  EXPECT_EQ(sender->json_messages_[0]
                .second["result"]["rule"]["selectorList"]["text"],
            ".example");
  EXPECT_EQ(devtool::ElementInspector::GetCssRules(document.get()).size(), 1U);

  sender->json_messages_.clear();
  params["ruleText"] = "invalid";
  element_executor_->AddRule(
      std::make_shared<devtool::CDPResponder>(sender, 29), params);
  ASSERT_EQ(sender->json_messages_.size(), 1U);
  EXPECT_EQ(sender->json_messages_[0].second["error"]["code"], -32000);
  EXPECT_FALSE(sender->json_messages_[0].second.isMember("result"));
  EXPECT_EQ(devtool::ElementInspector::GetCssRules(document.get()).size(), 1U);
  sender->json_messages_.clear();
  params["location"]["startLine"] = "0";
  element_executor_->AddRule(
      std::make_shared<devtool::CDPResponder>(sender, 30), params);
  ASSERT_EQ(sender->json_messages_.size(), 1U);
  EXPECT_EQ(sender->json_messages_[0].second["error"]["code"], -32602);
}

TEST_F(InspectorTasmExecutorTest,
       CSSStyleSheetCommandsPreserveRepliesAndEvents) {
  auto element = CreateInlineStyleUpdateTarget();
  element_executor_->element_root_ = element.get();
  auto sender = std::make_shared<RecordingMessageSender>();
  devtools_ng_->message_sender_ = sender;
  Json::Value params;
  constexpr int64_t id = 1LL << 40;
  element_executor_->CreateStyleSheet(
      std::make_shared<devtool::CDPResponder>(sender, id), params);
  ASSERT_EQ(sender->json_messages_.size(), 2U);
  EXPECT_EQ(sender->json_messages_[0].second["id"].asInt64(), id);
  const auto sheet = sender->json_messages_[0].second["result"]["styleSheetId"];
  EXPECT_EQ(sender->json_messages_[1].second["method"], "CSS.styleSheetAdded");
  EXPECT_EQ(
      sender->json_messages_[1].second["params"]["header"]["styleSheetId"],
      sheet);

  sender->json_messages_.clear();
  params["styleSheetId"] = sheet;
  element_executor_->GetStyleSheetText(
      std::make_shared<devtool::CDPResponder>(sender, id), params);
  ASSERT_EQ(sender->json_messages_.size(), 1U);
  EXPECT_TRUE(sender->json_messages_[0].second["result"]["text"].isString())
      << sender->json_messages_[0].second;
  params["text"] = ".example {}";
  element_executor_->SetStyleSheetText(
      std::make_shared<devtool::CDPResponder>(sender, id), params);
  ASSERT_EQ(sender->json_messages_.size(), 2U);
  EXPECT_EQ(sender->json_messages_[1].second["result"]["sourceMapURL"], "");
}

TEST_F(InspectorTasmExecutorTest, CSSStyleSheetCommandsRejectBadIdsAndNoRoot) {
  for (auto method : {&devtool::InspectorTasmExecutor::GetStyleSheetText,
                      &devtool::InspectorTasmExecutor::SetStyleSheetText}) {
    for (auto value : {Json::Value(), Json::Value(1), Json::Value(""),
                       Json::Value("1.bad"), Json::Value("1.2tail"),
                       Json::Value("4294967296"), Json::Value("-1")}) {
      auto sender = std::make_shared<RecordingMessageSender>();
      Json::Value params;
      params["styleSheetId"] = value;
      params["text"] = "";
      (element_executor_.get()->*method)(
          std::make_shared<devtool::CDPResponder>(sender, 23), params);
      ASSERT_EQ(sender->json_messages_.size(), 1U);
      EXPECT_EQ(sender->json_messages_[0].second["error"]["code"], -32602);
    }
  }
  auto sender = std::make_shared<RecordingMessageSender>();
  for (const auto& invalid_params :
       {Json::Value(1), Json::Value(Json::arrayValue)}) {
    element_executor_->CreateStyleSheet(
        std::make_shared<devtool::CDPResponder>(sender, 24), invalid_params);
  }
  Json::Value params;
  params["frameId"] = 1;
  element_executor_->CreateStyleSheet(
      std::make_shared<devtool::CDPResponder>(sender, 24), params);
  ASSERT_EQ(sender->json_messages_.size(), 3U);
  for (const auto& message : sender->json_messages_) {
    EXPECT_EQ(message.second["error"]["code"], -32602);
    EXPECT_FALSE(message.second.isMember("result"));
  }

  sender->json_messages_.clear();
  params["frameId"] = "1";
  element_executor_->CreateStyleSheet(
      std::make_shared<devtool::CDPResponder>(sender, 24), params);
  params["styleSheetId"] = "999999";
  element_executor_->GetStyleSheetText(
      std::make_shared<devtool::CDPResponder>(sender, 25), params);
  ASSERT_EQ(sender->json_messages_.size(), 2U);
  for (const auto& message : sender->json_messages_) {
    EXPECT_EQ(message.second["error"]["code"], -32000);
    EXPECT_FALSE(message.second.isMember("result"));
  }
}

TEST_F(InspectorTasmExecutorTest, CSSConditionsRejectMalformedParamsAndNoRoot) {
  for (auto method : {&devtool::InspectorTasmExecutor::SetMediaText,
                      &devtool::InspectorTasmExecutor::SetSupportsText}) {
    auto check = [&](const Json::Value& params, int code) {
      auto sender = std::make_shared<RecordingMessageSender>();
      constexpr int64_t id = 1LL << 40;
      (element_executor_.get()->*method)(
          std::make_shared<devtool::CDPResponder>(sender, id), params);
      ASSERT_EQ(sender->json_messages_.size(), 1U);
      EXPECT_EQ(sender->json_messages_[0].second["id"].asInt64(), id);
      EXPECT_EQ(sender->json_messages_[0].second["error"]["code"], code);
      EXPECT_FALSE(sender->json_messages_[0].second.isMember("result"));
    };
    check(Json::Value(1), -32602);
    Json::Value params;
    params["styleSheetId"] = "1";
    params["text"] = "(display: flex)";
    params["range"]["startLine"] = 0;
    check(params, -32000);
    for (auto line : {Json::Value("0"), Json::Value(-1),
                      Json::Value(Json::UInt64(1) << 32)}) {
      params["range"]["startLine"] = line;
      check(params, -32602);
    }
    params["range"]["startLine"] = 0;
    params["text"] = Json::Value(Json::arrayValue);
    check(params, -32602);
    params["text"] = "(display: flex)";
    params["styleSheetId"] = 1;
    check(params, -32602);
  }
  auto sender = std::make_shared<RecordingMessageSender>();
  element_executor_->GetMediaQueries(
      std::make_shared<devtool::CDPResponder>(sender, 19), Json::Value());
  ASSERT_EQ(sender->json_messages_.size(), 1U);
  EXPECT_EQ(sender->json_messages_[0].second["error"]["code"], -32000);
}

TEST_F(InspectorTasmExecutorTest, GetMediaQueriesReturnsMediaRules) {
  auto dom = BuildMediaQueryTestDom(
      manager_.get(),
      {{".active-media", tasm::CSSPropertyID::kPropertyIDWidth, "10px",
        "(min-width: 1000px)"},
       {".inactive-media", tasm::CSSPropertyID::kPropertyIDHeight, "20px",
        "(max-width: 10px)"}});

  element_executor_->element_root_ = dom.element.get();

  auto response_sender = std::make_shared<RecordingMessageSender>();
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 101;
  element_executor_->GetMediaQueries(
      std::make_shared<devtool::CDPResponder>(response_sender,
                                              message["id"].asInt64()),
      message["params"]);

  ASSERT_EQ(response_sender->json_messages_.size(), 1U);
  const Json::Value& response = response_sender->json_messages_[0].second;
  EXPECT_EQ(response["id"].asInt(), 101);
  ASSERT_TRUE(response["result"]["medias"].isArray());
  const Json::Value& medias = response["result"]["medias"];
  ASSERT_EQ(medias.size(), 2U);
  EXPECT_EQ(medias[0]["text"].asString(), "(min-width: 1000px)");
  EXPECT_EQ(medias[0]["source"].asString(), "mediaRule");
  EXPECT_EQ(medias[0]["styleSheetId"].asString(),
            std::to_string(devtool::ElementInspector::NodeId(dom.style_value)));
  EXPECT_EQ(medias[0]["range"]["startLine"].asInt(), 0);
  EXPECT_EQ(medias[0]["range"]["endLine"].asInt(), 0);
  EXPECT_EQ(medias[0]["range"]["startColumn"].asInt(), 0);
  EXPECT_EQ(medias[0]["range"]["endColumn"].asInt(),
            static_cast<int>(std::string("(min-width: 1000px)").length()));
  EXPECT_EQ(medias[1]["text"].asString(), "(max-width: 10px)");
  EXPECT_EQ(medias[1]["range"]["startLine"].asInt(), 1);
}

TEST_F(InspectorTasmExecutorTest, SetMediaTextUpdatesRuleCacheAndSendsEvents) {
  auto dom = BuildMediaQueryTestDom(
      manager_.get(), {{".active-media", tasm::CSSPropertyID::kPropertyIDWidth,
                        "10px", "(min-width: 1000px)"}});
  element_executor_->element_root_ = dom.element.get();

  auto matched_styles =
      devtool::ElementInspector::GetMatchedStyleSheet(dom.element.get());
  ASSERT_EQ(matched_styles.size(), 1U);
  EXPECT_EQ(matched_styles[0].media_text_, "(min-width: 1000px)");

  auto event_sender = std::make_shared<RecordingMessageSender>();
  devtools_ng_->message_sender_ = event_sender;
  auto response_sender = std::make_shared<RecordingMessageSender>();

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 102;
  message["params"]["styleSheetId"] =
      std::to_string(devtool::ElementInspector::NodeId(dom.style_value));
  message["params"]["range"]["startLine"] = 0;
  message["params"]["range"]["startColumn"] = 0;
  message["params"]["range"]["endLine"] = 0;
  message["params"]["range"]["endColumn"] =
      static_cast<int>(std::string("(min-width: 1000px)").length());
  message["params"]["text"] = "@media (min-width: 100px)";

  element_executor_->SetMediaText(std::make_shared<devtool::CDPResponder>(
                                      response_sender, message["id"].asInt64()),
                                  message["params"]);

  ASSERT_EQ(response_sender->json_messages_.size(), 1U);
  const Json::Value& response = response_sender->json_messages_[0].second;
  EXPECT_EQ(response["id"].asInt(), 102);
  EXPECT_TRUE(response["error"].isNull());
  EXPECT_EQ(response["result"]["media"]["text"].asString(),
            "(min-width: 100px)");
  EXPECT_EQ(FirstMediaText(dom.fragment.get()), "(min-width: 100px)");

  auto updated_sheet = devtool::ElementInspector::GetStyleSheetByName(
      dom.element.get(), ".active-media");
  ASSERT_FALSE(updated_sheet.empty);
  EXPECT_EQ(updated_sheet.media_text_, "(min-width: 100px)");
  EXPECT_EQ(updated_sheet.media_range_.start_line_, 0);
  EXPECT_EQ(updated_sheet.media_range_.end_column_,
            static_cast<int>(std::string("(min-width: 100px)").length()));

  ASSERT_EQ(event_sender->json_messages_.size(), 2U);
  EXPECT_EQ(event_sender->json_messages_[0].second["method"].asString(),
            "CSS.mediaQueryResultChanged");
  EXPECT_EQ(event_sender->json_messages_[1].second["method"].asString(),
            "CSS.styleSheetChanged");
  EXPECT_EQ(event_sender->json_messages_[1]
                .second["params"]["styleSheetId"]
                .asString(),
            std::to_string(devtool::ElementInspector::NodeId(dom.style_value)));
}

TEST_F(InspectorTasmExecutorTest,
       SetMediaTextKeepsOtherStyleSheetCacheWithSameMediaIndex) {
  auto dom = BuildMediaQueryTestDom(
      manager_.get(), {{".active-media", tasm::CSSPropertyID::kPropertyIDWidth,
                        "10px", "(min-width: 1000px)"}});
  element_executor_->element_root_ = dom.element.get();

  auto matched_styles =
      devtool::ElementInspector::GetMatchedStyleSheet(dom.element.get());
  ASSERT_EQ(matched_styles.size(), 1U);

  const std::string target_style_sheet_id =
      std::to_string(devtool::ElementInspector::NodeId(dom.style_value));
  const std::string foreign_style_sheet_id = "foreign-style-sheet";
  const std::string foreign_media_text = "(max-width: 1px)";
  auto foreign_style_sheet = matched_styles[0];
  foreign_style_sheet.style_sheet_id_ = foreign_style_sheet_id;
  foreign_style_sheet.style_name_ = ".foreign-media";
  foreign_style_sheet.media_text_ = foreign_media_text;
  foreign_style_sheet.media_range_ = {
      0, 0, 0, static_cast<int>(foreign_media_text.length())};

  auto& style_sheet_map =
      devtool::ElementInspector::GetStyleSheetMap(dom.style_value);
  style_sheet_map.insert(
      {foreign_style_sheet.style_name_, foreign_style_sheet});

  auto response_sender = std::make_shared<RecordingMessageSender>();
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 105;
  message["params"]["styleSheetId"] = target_style_sheet_id;
  message["params"]["range"]["startLine"] = 0;
  message["params"]["range"]["startColumn"] = 0;
  message["params"]["range"]["endLine"] = 0;
  message["params"]["range"]["endColumn"] =
      static_cast<int>(std::string("(min-width: 1000px)").length());
  message["params"]["text"] = "@media (min-width: 100px)";

  element_executor_->SetMediaText(std::make_shared<devtool::CDPResponder>(
                                      response_sender, message["id"].asInt64()),
                                  message["params"]);

  ASSERT_EQ(response_sender->json_messages_.size(), 1U);
  const Json::Value& response = response_sender->json_messages_[0].second;
  EXPECT_EQ(response["id"].asInt(), 105);
  EXPECT_TRUE(response["error"].isNull());
  EXPECT_EQ(FirstMediaText(dom.fragment.get()), "(min-width: 100px)");

  auto updated_sheet = devtool::ElementInspector::GetStyleSheetByName(
      dom.element.get(), ".active-media");
  ASSERT_FALSE(updated_sheet.empty);
  EXPECT_EQ(updated_sheet.style_sheet_id_, target_style_sheet_id);
  EXPECT_EQ(updated_sheet.media_text_, "(min-width: 100px)");
  EXPECT_EQ(updated_sheet.media_range_.start_line_, 0);

  bool found_foreign_style_sheet = false;
  for (const auto& item : style_sheet_map) {
    const auto& style_sheet = item.second;
    if (style_sheet.style_sheet_id_ != foreign_style_sheet_id) {
      continue;
    }
    found_foreign_style_sheet = true;
    EXPECT_EQ(style_sheet.media_text_, foreign_media_text);
    EXPECT_EQ(style_sheet.media_range_.start_line_, 0);
    EXPECT_EQ(style_sheet.media_range_.end_column_,
              static_cast<int>(foreign_media_text.length()));
  }
  EXPECT_TRUE(found_foreign_style_sheet);
}

TEST_F(InspectorTasmExecutorTest, SetMediaTextReportsErrors) {
  auto dom = BuildMediaQueryTestDom(
      manager_.get(), {{".active-media", tasm::CSSPropertyID::kPropertyIDWidth,
                        "10px", "(min-width: 1000px)"}});
  element_executor_->element_root_ = dom.element.get();

  auto response_sender = std::make_shared<RecordingMessageSender>();
  Json::Value invalid_message(Json::ValueType::objectValue);
  invalid_message["id"] = 103;
  invalid_message["params"]["styleSheetId"] = "";
  invalid_message["params"]["text"] = "(min-width: 100px)";
  element_executor_->SetMediaText(
      std::make_shared<devtool::CDPResponder>(response_sender, 103),
      invalid_message["params"]);

  ASSERT_EQ(response_sender->json_messages_.size(), 1U);
  EXPECT_EQ(response_sender->json_messages_[0].second["error"]["code"].asInt(),
            devtool::kInvalidParams);

  response_sender->json_messages_.clear();
  Json::Value not_found_message(Json::ValueType::objectValue);
  not_found_message["id"] = 104;
  not_found_message["params"]["styleSheetId"] =
      std::to_string(devtool::ElementInspector::NodeId(dom.style_value));
  not_found_message["params"]["range"]["startLine"] = 99;
  not_found_message["params"]["range"]["startColumn"] = 0;
  not_found_message["params"]["range"]["endLine"] = 99;
  not_found_message["params"]["range"]["endColumn"] = 10;
  not_found_message["params"]["text"] = "(min-width: 100px)";
  element_executor_->SetMediaText(
      std::make_shared<devtool::CDPResponder>(response_sender, 104),
      not_found_message["params"]);

  ASSERT_EQ(response_sender->json_messages_.size(), 1U);
  EXPECT_EQ(response_sender->json_messages_[0].second["error"]["code"].asInt(),
            devtool::kServerError);
  EXPECT_EQ(
      response_sender->json_messages_[0].second["error"]["message"].asString(),
      "Media rule not found");
}

TEST_F(InspectorTasmExecutorTest,
       SetSupportsTextUpdatesRuleCacheAndSendsEvents) {
  auto dom = BuildSupportsTestDom(
      manager_.get(),
      {{".active-supports", tasm::CSSPropertyID::kPropertyIDWidth, "10px",
        "(display: flex)"}});
  element_executor_->element_root_ = dom.element.get();

  auto matched_styles =
      devtool::ElementInspector::GetMatchedStyleSheet(dom.element.get());
  ASSERT_EQ(matched_styles.size(), 1U);
  EXPECT_EQ(matched_styles[0].supports_text_, "(display: flex)");
  EXPECT_EQ(matched_styles[0].supports_range_.start_line_, 0);

  Json::Value matched =
      devtool::ElementHelper::GetMatchedStylesForNode(dom.element.get());
  ASSERT_TRUE(matched["matchedCSSRules"].isArray());
  ASSERT_EQ(matched["matchedCSSRules"].size(), 1U);
  const Json::Value& supports =
      matched["matchedCSSRules"][0]["rule"]["supports"];
  ASSERT_TRUE(supports.isArray());
  ASSERT_EQ(supports.size(), 1U);
  EXPECT_EQ(supports[0]["text"].asString(), "(display: flex)");
  EXPECT_TRUE(supports[0]["active"].asBool());

  auto event_sender = std::make_shared<RecordingMessageSender>();
  devtools_ng_->message_sender_ = event_sender;
  auto response_sender = std::make_shared<RecordingMessageSender>();

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 106;
  message["params"]["styleSheetId"] =
      std::to_string(devtool::ElementInspector::NodeId(dom.style_value));
  message["params"]["range"]["startLine"] = 0;
  message["params"]["range"]["startColumn"] = 0;
  message["params"]["range"]["endLine"] = 0;
  message["params"]["range"]["endColumn"] =
      static_cast<int>(std::string("(display: flex)").length());
  message["params"]["text"] = "@supports (color: red)";

  element_executor_->SetSupportsText(
      std::make_shared<devtool::CDPResponder>(response_sender,
                                              message["id"].asInt64()),
      message["params"]);

  ASSERT_EQ(response_sender->json_messages_.size(), 1U);
  const Json::Value& response = response_sender->json_messages_[0].second;
  EXPECT_EQ(response["id"].asInt(), 106);
  EXPECT_TRUE(response["error"].isNull());
  EXPECT_EQ(response["result"]["supports"]["text"].asString(), "(color: red)");
  EXPECT_TRUE(response["result"]["supports"]["active"].asBool());
  EXPECT_EQ(FirstSupportsText(dom.fragment.get()), "(color: red)");

  auto updated_sheet = devtool::ElementInspector::GetStyleSheetByName(
      dom.element.get(), ".active-supports");
  ASSERT_FALSE(updated_sheet.empty);
  EXPECT_EQ(updated_sheet.supports_text_, "(color: red)");
  EXPECT_EQ(updated_sheet.supports_range_.start_line_, 0);
  EXPECT_EQ(updated_sheet.supports_range_.end_column_,
            static_cast<int>(std::string("(color: red)").length()));

  ASSERT_EQ(event_sender->json_messages_.size(), 1U);
  EXPECT_EQ(event_sender->json_messages_[0].second["method"].asString(),
            "CSS.styleSheetChanged");
  EXPECT_EQ(event_sender->json_messages_[0]
                .second["params"]["styleSheetId"]
                .asString(),
            std::to_string(devtool::ElementInspector::NodeId(dom.style_value)));
}

TEST_F(InspectorTasmExecutorTest,
       SetSupportsTextDeactivatesUnsupportedCondition) {
  auto dom = BuildSupportsTestDom(
      manager_.get(),
      {{".active-supports", tasm::CSSPropertyID::kPropertyIDWidth, "10px",
        "(display: flex)"}});
  element_executor_->element_root_ = dom.element.get();

  auto initial_styles =
      devtool::ElementInspector::GetMatchedStyleSheet(dom.element.get());
  ASSERT_EQ(initial_styles.size(), 1U);

  auto response_sender = std::make_shared<RecordingMessageSender>();
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 107;
  message["params"]["styleSheetId"] =
      std::to_string(devtool::ElementInspector::NodeId(dom.style_value));
  message["params"]["range"]["startLine"] = 0;
  message["params"]["range"]["startColumn"] = 0;
  message["params"]["range"]["endLine"] = 0;
  message["params"]["range"]["endColumn"] =
      static_cast<int>(std::string("(display: flex)").length());
  message["params"]["text"] = "(unknown-property: value)";

  element_executor_->SetSupportsText(
      std::make_shared<devtool::CDPResponder>(response_sender,
                                              message["id"].asInt64()),
      message["params"]);

  ASSERT_EQ(response_sender->json_messages_.size(), 1U);
  const Json::Value& response = response_sender->json_messages_[0].second;
  EXPECT_FALSE(response["result"]["supports"]["active"].asBool());
  EXPECT_EQ(response["result"]["supports"]["text"].asString(),
            "(unknown-property: value)");
  EXPECT_EQ(FirstSupportsText(dom.fragment.get()), "(unknown-property: value)");

  auto& style_sheet_map =
      devtool::ElementInspector::GetStyleSheetMap(dom.style_value);
  auto cached_styles = style_sheet_map.equal_range(".active-supports");
  ASSERT_NE(cached_styles.first, cached_styles.second);
  EXPECT_EQ(cached_styles.first->second.supports_text_,
            "(unknown-property: value)");
  EXPECT_TRUE(devtool::ElementInspector::GetMatchedStyleSheet(dom.element.get())
                  .empty());
}

TEST_F(InspectorTasmExecutorTest, SetSupportsTextReportsErrors) {
  auto dom = BuildSupportsTestDom(
      manager_.get(),
      {{".active-supports", tasm::CSSPropertyID::kPropertyIDWidth, "10px",
        "(display: flex)"}});
  element_executor_->element_root_ = dom.element.get();

  auto response_sender = std::make_shared<RecordingMessageSender>();
  Json::Value invalid_location_message(Json::ValueType::objectValue);
  invalid_location_message["id"] = 107;
  invalid_location_message["params"]["styleSheetId"] = "";
  invalid_location_message["params"]["text"] = "(color: red)";
  element_executor_->SetSupportsText(
      std::make_shared<devtool::CDPResponder>(response_sender, 107),
      invalid_location_message["params"]);

  ASSERT_EQ(response_sender->json_messages_.size(), 1U);
  EXPECT_EQ(response_sender->json_messages_[0].second["error"]["code"].asInt(),
            devtool::kInvalidParams);

  response_sender->json_messages_.clear();
  Json::Value invalid_condition_message(Json::ValueType::objectValue);
  invalid_condition_message["id"] = 108;
  invalid_condition_message["params"]["styleSheetId"] =
      std::to_string(devtool::ElementInspector::NodeId(dom.style_value));
  invalid_condition_message["params"]["range"]["startLine"] = 0;
  invalid_condition_message["params"]["range"]["startColumn"] = 0;
  invalid_condition_message["params"]["range"]["endLine"] = 0;
  invalid_condition_message["params"]["range"]["endColumn"] = 15;
  invalid_condition_message["params"]["text"] = "not not (display: flex)";
  element_executor_->SetSupportsText(
      std::make_shared<devtool::CDPResponder>(response_sender, 108),
      invalid_condition_message["params"]);

  ASSERT_EQ(response_sender->json_messages_.size(), 1U);
  EXPECT_EQ(response_sender->json_messages_[0].second["error"]["code"].asInt(),
            devtool::kInvalidParams);
  EXPECT_EQ(
      response_sender->json_messages_[0].second["error"]["message"].asString(),
      "Invalid supports condition");

  response_sender->json_messages_.clear();
  Json::Value not_found_message(Json::ValueType::objectValue);
  not_found_message["id"] = 109;
  not_found_message["params"]["styleSheetId"] =
      std::to_string(devtool::ElementInspector::NodeId(dom.style_value));
  not_found_message["params"]["range"]["startLine"] = 99;
  not_found_message["params"]["range"]["startColumn"] = 0;
  not_found_message["params"]["range"]["endLine"] = 99;
  not_found_message["params"]["range"]["endColumn"] = 10;
  not_found_message["params"]["text"] = "(color: red)";
  element_executor_->SetSupportsText(
      std::make_shared<devtool::CDPResponder>(response_sender, 109),
      not_found_message["params"]);

  ASSERT_EQ(response_sender->json_messages_.size(), 1U);
  EXPECT_EQ(response_sender->json_messages_[0].second["error"]["code"].asInt(),
            devtool::kServerError);
  EXPECT_EQ(
      response_sender->json_messages_[0].second["error"]["message"].asString(),
      "Supports rule not found");
}

TEST_F(InspectorTasmExecutorTest, GetComputedStyleOfNodeStyleOrderCase) {
  auto comp = std::shared_ptr<lynx::tasm::RadonComponent>(
      new lynx::tasm::RadonComponent(nullptr, 0, nullptr, nullptr, 0, 0, 0));
  auto element = manager_->CreateFiberElement("view");
  element->SetAttributeHolder(comp.get()->attribute_holder());
  element->MarkAttached();
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(element.get()));
  element_executor_->element_root_ = element.get();

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 100;
  message["params"]["nodeId"] =
      devtool::ElementInspector::NodeId(element.get());
  element_executor_->GetComputedStyleForNode(
      std::make_shared<devtool::CDPResponder>(message_sender_,
                                              message["id"].asInt64()),
      message["params"]);
  FlushUITasks();

  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));

  const Json::Value& computed_style = response["result"]["computedStyle"];
  ASSERT_TRUE(computed_style.isArray());

  auto find_style_index = [&computed_style](const std::string& name) {
    for (Json::ArrayIndex i = 0; i < computed_style.size(); ++i) {
      if (computed_style[i]["name"].asString() == name) {
        return static_cast<int>(i);
      }
    }
    return -1;
  };

  int caret_gradient = find_style_index("-x-caret-gradient");
  int caret_width = find_style_index("-x-caret-width");
  int caret_height = find_style_index("-x-caret-height");
  int caret_radius = find_style_index("-x-caret-radius");

  ASSERT_GE(caret_gradient, 0);
  ASSERT_GE(caret_width, 0);
  ASSERT_GE(caret_height, 0);
  ASSERT_GE(caret_radius, 0);
  EXPECT_LT(caret_gradient, caret_width);
  EXPECT_LT(caret_width, caret_height);
  EXPECT_LT(caret_height, caret_radius);
}

TEST_F(InspectorTasmExecutorTest, GetComputedStyleUsesResolvedElementStyle) {
  auto comp = std::shared_ptr<lynx::tasm::RadonComponent>(
      new lynx::tasm::RadonComponent(nullptr, 0, nullptr, nullptr, 0, 0, 0));
  auto element = manager_->CreateFiberElement("view");
  element->SetAttributeHolder(comp->attribute_holder());
  element->MarkAttached();
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(element.get()));
  element_executor_->element_root_ = element.get();

  ASSERT_NE(element->computed_css_style(), nullptr);
  ASSERT_TRUE(element->computed_css_style()->SetBackgroundColor(
      lynx::tasm::CSSValue(0xFF262626U, lynx::tasm::CSSValuePattern::NUMBER),
      false));
  element->parsed_styles_map_.insert_or_assign(
      lynx::tasm::CSSPropertyID::kPropertyIDBackgroundColor,
      lynx::tasm::CSSValue(0xFF262626U, lynx::tasm::CSSValuePattern::NUMBER));
  element->computed_css_style()->SetCustomProperty(
      lynx::base::String("--theme"),
      lynx::tasm::CSSValue::MakePlainString("resolved"));
  element->computed_css_style()->FinalizeCustomProperties();

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 110;
  message["params"]["nodeId"] =
      devtool::ElementInspector::NodeId(element.get());
  element_executor_->GetComputedStyleForNode(
      std::make_shared<devtool::CDPResponder>(message_sender_,
                                              message["id"].asInt64()),
      message["params"]);
  FlushUITasks();

  Json::Value response;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, response));
  const Json::Value& computed_style = response["result"]["computedStyle"];
  auto background = std::find_if(
      computed_style.begin(), computed_style.end(), [](const auto& property) {
        return property["name"].asString() == "background-color";
      });
  ASSERT_NE(background, computed_style.end());
  EXPECT_EQ((*background)["value"].asString(), "rgb(38,38,38)");
  auto theme = std::find_if(computed_style.begin(), computed_style.end(),
                            [](const auto& property) {
                              return property["name"].asString() == "--theme";
                            });
  ASSERT_NE(theme, computed_style.end());
  EXPECT_EQ((*theme)["value"].asString(), "resolved");
}

TEST_F(InspectorTasmExecutorTest,
       GetComputedStyleForNodeUsesBoxModelBorderShorthandCase) {
  auto facade = std::make_shared<testing::DevToolPlatformFacadeMock>();
  facade->box_model_response_ = BuildBoxModelWithBorder(3, 3, 5, 8);
  devtool_mediator_->ui_executor_ =
      std::make_shared<devtool::InspectorUIExecutor>(devtool_mediator_);
  devtool_mediator_->ui_executor_->SetDevToolPlatformFacade(facade);

  auto element = manager_->CreateFiberElement("view");
  element->MarkCanBeLayoutOnly(false);
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(element.get()));
  element->CreateElementContainer(false);
  element->MarkAttached();
  element_executor_->element_root_ = element.get();

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 13;
  message["params"]["nodeId"] =
      devtool::ElementInspector::NodeId(element.get());
  element_executor_->GetComputedStyleForNode(
      std::make_shared<devtool::CDPResponder>(message_sender_,
                                              message["id"].asInt64()),
      message["params"]);
  FlushUITasks();

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  const Json::Value& computed_style = res["result"]["computedStyle"];
  ASSERT_TRUE(computed_style.isArray());
  int border_index = -1;
  for (Json::ArrayIndex i = 0; i < computed_style.size(); ++i) {
    if (computed_style[i]["name"].asString() == "border") {
      border_index = static_cast<int>(i);
      break;
    }
  }
  ASSERT_GE(border_index, 0);
  EXPECT_EQ(computed_style[static_cast<Json::ArrayIndex>(border_index)]["value"]
                .asString(),
            "3px 5px 8px 3px");
}

TEST_F(InspectorTasmExecutorTest,
       GetComputedStyleForNodeUsesBoxModelEqualBorderShorthandCase) {
  auto facade = std::make_shared<testing::DevToolPlatformFacadeMock>();
  facade->box_model_response_ = BuildBoxModelWithBorder(4, 4, 4, 4);
  devtool_mediator_->ui_executor_ =
      std::make_shared<devtool::InspectorUIExecutor>(devtool_mediator_);
  devtool_mediator_->ui_executor_->SetDevToolPlatformFacade(facade);

  auto element = manager_->CreateFiberElement("view");
  element->MarkCanBeLayoutOnly(false);
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(element.get()));
  element->CreateElementContainer(false);
  element->MarkAttached();
  element_executor_->element_root_ = element.get();

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 14;
  message["params"]["nodeId"] =
      devtool::ElementInspector::NodeId(element.get());
  element_executor_->GetComputedStyleForNode(
      std::make_shared<devtool::CDPResponder>(message_sender_,
                                              message["id"].asInt64()),
      message["params"]);
  FlushUITasks();

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  const Json::Value& computed_style = res["result"]["computedStyle"];
  ASSERT_TRUE(computed_style.isArray());
  int border_index = -1;
  for (Json::ArrayIndex i = 0; i < computed_style.size(); ++i) {
    if (computed_style[i]["name"].asString() == "border") {
      border_index = static_cast<int>(i);
      break;
    }
  }
  ASSERT_GE(border_index, 0);
  EXPECT_EQ(computed_style[static_cast<Json::ArrayIndex>(border_index)]["value"]
                .asString(),
            "4px");
}

TEST_F(InspectorTasmExecutorTest, GetOriginalNodeSourceInfoCase) {
  auto tasm = CreateTemplateAssembler();
  InsertTemplateEntry(tasm.get(), lynx::tasm::DEFAULT_ENTRY_NAME,
                      "https://example.com/page-debug-metadata.json");
  element_executor_->tasm_ = tasm.get();

  auto element = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(element.get()));
  element->SetNodeIndex(42);
  element_executor_->element_root_ = element.get();

  Json::Value message;
  message["id"] = 21;
  message["params"]["nodeId"] =
      lynx::devtool::ElementInspector::NodeId(element.get());

  element_executor_->GetOriginalNodeSourceInfo(
      std::make_shared<devtool::CDPResponder>(message_sender_,
                                              message["id"].asInt64()),
      message["params"]);

  Json::Value response = ReceivedMessage();
  EXPECT_EQ(response["id"].asInt(), 21);
  EXPECT_EQ(response["result"]["nodeId"].asInt(),
            lynx::devtool::ElementInspector::NodeId(element.get()));
  EXPECT_EQ(response["result"]["tag"].asString(), "view");
  EXPECT_EQ(response["result"]["nodeIndex"].asUInt(), 42U);
  EXPECT_EQ(response["result"]["debugMetadataUrl"].asString(),
            "https://example.com/page-debug-metadata.json");
  EXPECT_TRUE(response["result"]["lazyBundleUrl"].isNull());
}

TEST_F(InspectorTasmExecutorTest,
       GetOriginalNodeSourceInfoReturnsWrapperTagCase) {
  auto tasm = CreateTemplateAssembler();
  InsertTemplateEntry(tasm.get(), lynx::tasm::DEFAULT_ENTRY_NAME,
                      "https://example.com/page-debug-metadata.json");
  element_executor_->tasm_ = tasm.get();

  auto wrapper = manager_->CreateFiberWrapperElement();
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(wrapper.get()));
  element_executor_->element_root_ = wrapper.get();

  Json::Value message;
  message["id"] = 22;
  message["params"]["nodeId"] =
      lynx::devtool::ElementInspector::NodeId(wrapper.get());

  element_executor_->GetOriginalNodeSourceInfo(
      std::make_shared<devtool::CDPResponder>(message_sender_,
                                              message["id"].asInt64()),
      message["params"]);

  Json::Value response = ReceivedMessage();
  EXPECT_EQ(response["id"].asInt(), 22);
  EXPECT_EQ(response["result"]["tag"].asString(), "wrapper");
  EXPECT_EQ(response["result"]["debugMetadataUrl"].asString(),
            "https://example.com/page-debug-metadata.json");
  EXPECT_TRUE(response["result"]["lazyBundleUrl"].isNull());
}

TEST_F(InspectorTasmExecutorTest,
       GetOriginalNodeSourceInfoUsesLazyBundleUrlCase) {
  constexpr const char kLazyBundleUrl[] =
      "https://example.com/lazy-card.template.js";
  auto tasm = CreateTemplateAssembler();
  InsertTemplateEntry(tasm.get(), lynx::tasm::DEFAULT_ENTRY_NAME,
                      "https://example.com/page-debug-metadata.json");
  InsertTemplateEntry(tasm.get(), kLazyBundleUrl,
                      "https://example.com/component-debug-metadata.json");
  element_executor_->tasm_ = tasm.get();

  auto page = manager_->CreateFiberPage("page", 0);
  auto component = manager_->CreateFiberComponent(
      "component-id", 0, kLazyBundleUrl, "Component", "/component");
  page->InsertNode(component);
  auto child = manager_->CreateFiberElement("text");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(child.get()));
  child->SetParentComponentUniqueIdForFiber(
      static_cast<int64_t>(component->impl_id()));
  component->InsertNode(child);
  page->FlushActionsAsRoot();
  child->SetNodeIndex(24);
  element_executor_->element_root_ = child.get();

  Json::Value message;
  message["id"] = 23;
  message["params"]["nodeId"] =
      lynx::devtool::ElementInspector::NodeId(child.get());

  element_executor_->GetOriginalNodeSourceInfo(
      std::make_shared<devtool::CDPResponder>(message_sender_,
                                              message["id"].asInt64()),
      message["params"]);

  Json::Value response = ReceivedMessage();
  EXPECT_EQ(response["id"].asInt(), 23);
  EXPECT_EQ(response["result"]["tag"].asString(), "text");
  EXPECT_EQ(response["result"]["nodeIndex"].asUInt(), 24U);
  EXPECT_EQ(response["result"]["debugMetadataUrl"].asString(),
            "https://example.com/component-debug-metadata.json");
  EXPECT_EQ(response["result"]["lazyBundleUrl"].asString(), kLazyBundleUrl);
}

TEST_F(InspectorTasmExecutorTest,
       GetOriginalNodeSourceInfoMissingNodeReturnsEmptyResultCase) {
  auto element = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(element.get()));
  element_executor_->element_root_ = element.get();

  Json::Value message;
  message["id"] = 24;
  message["params"]["nodeId"] = 99999;

  element_executor_->GetOriginalNodeSourceInfo(
      std::make_shared<devtool::CDPResponder>(message_sender_,
                                              message["id"].asInt64()),
      message["params"]);

  Json::Value response = ReceivedMessage();
  EXPECT_EQ(response["id"].asInt(), 24);
  EXPECT_TRUE(response["error"].isNull());
  EXPECT_TRUE(response["result"].empty());
}

TEST_F(InspectorTasmExecutorTest, SendLayerTreeDidChangeEventCase) {
  element_executor_->layer_tree_enabled_ = true;

  auto element = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(element.get()));
  element->CreateElementContainer(false);
  auto element_container = element->element_container_impl();

  auto child = manager_->CreateFiberElement("view");
  child->MarkCanBeLayoutOnly(true);
  child->computed_css_style()->SetOverflowDefaultVisible(true);
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(child.get()));
  element->AddChildAt(child, 0);
  EXPECT_EQ(child->parent(), element.get());

  child->CreateElementContainer(false);
  auto child_container = child->element_container_impl();
  child_container->InsertSelf();
  EXPECT_EQ(child_container->parent(), element_container);
  EXPECT_EQ(element_container->children().size(), static_cast<size_t>(1));
  element_executor_->element_root_ = element.get();

  element_executor_->SendLayerTreeDidChangeEvent();

  std::string expected_str = R"({
  "method": "LayerTree.layerTreeDidChange",
  "params": {
    "layers": [
      {
        "backendNodeId": 10,
        "drawsContent": true,
        "height": null,
        "invisible": true,
        "layerId": "10",
        "name": "view",
        "offsetX": null,
        "offsetY": null,
        "paintCount": 1,
        "width": null
      },
      {
        "backendNodeId": 11,
        "drawsContent": true,
        "height": null,
        "invisible": true,
        "layerId": "11",
        "name": "view",
        "offsetX": null,
        "offsetY": null,
        "paintCount": 1,
        "parentLayerId": "10",
        "width": null
      }
    ]
  }
})";

  Json::Reader reader;
  Json::Value expected_json;
  bool success = reader.parse(expected_str, expected_json);
  EXPECT_TRUE(success);
  Json::Value res;
  reader.parse(devtool::MockReceiver::GetInstance().received_message_.second,
               res);
  EXPECT_EQ(expected_json, res);
}

TEST_F(InspectorTasmExecutorTest, GetLayerContentFromElementCase) {
  LOGI("InspectorTasmExecutorTest GetLayerContentFromElementCase start");
  auto element = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(std::make_tuple(element));
  auto res = element_executor_->GetLayerContentFromElement(element.get());
  Json::Value layer(Json::ValueType::objectValue);

  layer["layerId"] =
      std::to_string(devtool::ElementInspector::NodeId(element.get()));
  layer["backendNodeId"] = devtool::ElementInspector::NodeId(element.get());
  layer["paintCount"] = 1;
  layer["drawsContent"] = true;
  layer["invisible"] = true;
  layer["name"] = "view";
  Json::Value layout(Json::ValueType::objectValue);
  layer["offsetX"] = layout["offsetX"];
  layer["offsetY"] = layout["offsetY"];
  layer["width"] = layout["width"];
  layer["height"] = layout["height"];

  EXPECT_EQ(layer, res);
}

TEST_F(InspectorTasmExecutorTest, BuildBoxModelQueryWithLayoutOnlyNodeCase) {
  auto root = manager_->CreateFiberElement("view");
  root->MarkCanBeLayoutOnly(false);
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(root.get()));
  root->CreateElementContainer(false);
  root->MarkAttached();

  auto child = manager_->CreateFiberElement("view");
  child->MarkCanBeLayoutOnly(true);
  child->computed_css_style()->SetOverflowDefaultVisible(true);
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(child.get()));
  root->AddChildAt(child, 0);
  child->CreateElementContainer(false);
  child->MarkAttached();

  devtool::InspectorBoxModelQuery query;
  ASSERT_TRUE(element_executor_->BuildBoxModelQuery(child.get(), query));
  EXPECT_FALSE(query.has_ui_primitive);
  EXPECT_EQ(query.layout_object.id, child->impl_id());
  EXPECT_EQ(query.transform_node.id, root->impl_id());
  ASSERT_EQ(query.layout_only_nodes.size(), 1U);
  EXPECT_EQ(query.layout_only_nodes[0].id, child->impl_id());
  EXPECT_FALSE(query.is_overlay);
}

TEST_F(InspectorTasmExecutorTest,
       GetDocumentBodyWithBoxModelStoresPathsOutsideJsonCase) {
  auto root = manager_->CreateFiberElement("view");
  root->MarkCanBeLayoutOnly(false);
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(root.get()));
  root->CreateElementContainer(false);
  root->MarkAttached();

  auto child = manager_->CreateFiberElement("view");
  child->MarkCanBeLayoutOnly(false);
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(child.get()));
  root->AddChildAt(child, 0);
  child->CreateElementContainer(false);
  child->MarkAttached();

  std::vector<devtool::InspectorBoxModelQuery> queries;
  std::vector<std::vector<Json::ArrayIndex>> box_model_paths;
  Json::Value document = element_executor_->GetDocumentBodyFromNodeWithBoxModel(
      root.get(), queries, box_model_paths, {});

  ASSERT_EQ(queries.size(), 2U);
  ASSERT_EQ(box_model_paths.size(), 2U);
  EXPECT_TRUE(box_model_paths[0].empty());
  ASSERT_EQ(box_model_paths[1].size(), 1U);
  EXPECT_EQ(box_model_paths[1][0], 0U);
  EXPECT_TRUE(document["box_model"].isNull());
  ASSERT_TRUE(document["children"].isArray());
  ASSERT_EQ(document["children"].size(), 1U);
  EXPECT_TRUE(document["children"][0]["box_model"].isNull());
  EXPECT_FALSE(document.isMember("box_model_index"));
  EXPECT_FALSE(document["children"][0].isMember("box_model_index"));
}

TEST_F(InspectorTasmExecutorTest,
       DocumentWithBoxModelIncludesPlatformGeometry) {
  auto facade = std::make_shared<testing::DevToolPlatformFacadeMock>();
  facade->box_model_response_ = BuildBoxModel(20);
  devtool_mediator_->ui_executor_ =
      std::make_shared<devtool::InspectorUIExecutor>(devtool_mediator_);
  devtool_mediator_->ui_executor_->SetDevToolPlatformFacade(facade);

  auto root = manager_->CreateFiberElement("view");
  devtool::ElementInspector::InitForInspector(std::make_tuple(root.get()));
  root->MarkCanBeLayoutOnly(false);
  root->CreateElementContainer(false);
  root->MarkAttached();
  element_executor_->element_root_ = root.get();

  auto& status = devtool::DevToolStatus::GetInstance();
  const auto mode =
      status.GetStatus(devtool::DevToolStatus::kDevToolStatusKeyScreenShotMode);
  status.SetStatus(devtool::DevToolStatus::kDevToolStatusKeyScreenShotMode,
                   devtool::DevToolStatus::SCREENSHOT_MODE_FULLSCREEN);
  auto sender = std::make_shared<RecordingMessageSender>();
  constexpr int64_t id = 1LL << 40;
  element_executor_->GetDocumentWithBoxModel(
      std::make_shared<devtool::CDPResponder>(sender, id), {});
  FlushUITasks();
  status.SetStatus(devtool::DevToolStatus::kDevToolStatusKeyScreenShotMode,
                   mode);

  ASSERT_EQ(sender->json_messages_.size(), 1U);
  const auto& response = sender->json_messages_[0].second;
  EXPECT_EQ(response["id"].asInt64(), id);
  EXPECT_EQ(response["result"]["compress"], false);
  const auto& root_result = response["result"]["root"];
  EXPECT_EQ(root_result["nodeId"],
            devtool::ElementInspector::NodeId(root.get()));
  EXPECT_EQ(root_result["box_model"]["width"], 20);
  ASSERT_EQ(facade->box_model_queries_.size(), 1U);
  EXPECT_EQ(facade->box_model_queries_[0].layout_object.id, root->impl_id());
}

TEST_F(InspectorTasmExecutorTest, DOMGetBoxModelRequestsBoxModelOnUICase) {
  auto facade = std::make_shared<testing::DevToolPlatformFacadeMock>();
  facade->box_model_response_ = BuildBoxModel(20);
  devtool_mediator_->ui_executor_ =
      std::make_shared<devtool::InspectorUIExecutor>(devtool_mediator_);
  devtool_mediator_->ui_executor_->SetDevToolPlatformFacade(facade);

  auto element = manager_->CreateFiberElement("view");
  element->MarkCanBeLayoutOnly(false);
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(element.get()));
  element->CreateElementContainer(false);
  element->MarkAttached();
  element_executor_->element_root_ = element.get();
  std::string screen_shot_mode =
      devtool::DevToolStatus::GetInstance().GetStatus(
          devtool::DevToolStatus::kDevToolStatusKeyScreenShotMode);
  devtool::DevToolStatus::GetInstance().SetStatus(
      devtool::DevToolStatus::kDevToolStatusKeyScreenShotMode,
      devtool::DevToolStatus::SCREENSHOT_MODE_FULLSCREEN);

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 9;
  message["params"]["nodeId"] =
      devtool::ElementInspector::NodeId(element.get());
  element_executor_->DOM_GetBoxModel(
      std::make_shared<devtool::CDPResponder>(message_sender_,
                                              message["id"].asInt64()),
      message["params"]);
  FlushUITasks();
  devtool::DevToolStatus::GetInstance().SetStatus(
      devtool::DevToolStatus::kDevToolStatusKeyScreenShotMode,
      screen_shot_mode);

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["id"], 9);
  EXPECT_TRUE(res["error"].isNull());
  ASSERT_TRUE(res["result"]["model"].isObject());
  EXPECT_DOUBLE_EQ(res["result"]["model"]["width"].asDouble(),
                   facade->box_model_response_[0]);
  EXPECT_DOUBLE_EQ(res["result"]["model"]["height"].asDouble(),
                   facade->box_model_response_[1]);
  ASSERT_EQ(facade->box_model_queries_.size(), 1U);
  EXPECT_EQ(facade->box_model_queries_[0].layout_object.id, element->impl_id());
}

TEST_F(InspectorTasmExecutorTest, DOMGetBoxModelAppliesRootOffsetCase) {
  auto facade = std::make_shared<testing::DevToolPlatformFacadeMock>();
  facade->box_model_response_ = BuildBoxModel(20);
  devtool_mediator_->ui_executor_ =
      std::make_shared<devtool::InspectorUIExecutor>(devtool_mediator_);
  devtool_mediator_->ui_executor_->SetDevToolPlatformFacade(facade);

  auto root = manager_->CreateFiberElement("view");
  root->MarkCanBeLayoutOnly(false);
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(root.get()));
  root->CreateElementContainer(false);
  root->MarkAttached();

  auto child = manager_->CreateFiberElement("view");
  child->MarkCanBeLayoutOnly(false);
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(child.get()));
  root->AddChildAt(child, 0);
  child->CreateElementContainer(false);
  child->MarkAttached();
  element_executor_->element_root_ = root.get();

  std::string screen_shot_mode =
      devtool::DevToolStatus::GetInstance().GetStatus(
          devtool::DevToolStatus::kDevToolStatusKeyScreenShotMode);
  devtool::DevToolStatus::GetInstance().SetStatus(
      devtool::DevToolStatus::kDevToolStatusKeyScreenShotMode,
      devtool::DevToolStatus::SCREENSHOT_MODE_LYNXVIEW);

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 10;
  message["params"]["nodeId"] = devtool::ElementInspector::NodeId(child.get());
  element_executor_->DOM_GetBoxModel(
      std::make_shared<devtool::CDPResponder>(message_sender_,
                                              message["id"].asInt64()),
      message["params"]);
  FlushUITasks();
  devtool::DevToolStatus::GetInstance().SetStatus(
      devtool::DevToolStatus::kDevToolStatusKeyScreenShotMode,
      screen_shot_mode);

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["id"], 10);
  ASSERT_TRUE(res["result"]["model"].isObject());
  EXPECT_DOUBLE_EQ(res["result"]["model"]["width"].asDouble(),
                   facade->box_model_response_[0]);
  EXPECT_DOUBLE_EQ(
      res["result"]["model"]["content"][0U].asDouble(),
      facade->box_model_response_[2] - facade->box_model_response_[18]);
  ASSERT_EQ(facade->box_model_queries_.size(), 2U);
  EXPECT_EQ(facade->box_model_queries_[0].layout_object.id, child->impl_id());
  EXPECT_EQ(facade->box_model_queries_[1].layout_object.id, root->impl_id());
}

TEST_F(InspectorTasmExecutorTest,
       DOMGetBoxModelReturnsErrorForMissingNodeCase) {
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 11;
  message["params"]["nodeId"] = 99999;
  element_executor_->DOM_GetBoxModel(
      std::make_shared<devtool::CDPResponder>(message_sender_,
                                              message["id"].asInt64()),
      message["params"]);
  FlushDevtoolTasks();

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["id"], 11);
  EXPECT_EQ(res["result"]["error"]["code"], -32000);
  EXPECT_EQ(res["result"]["error"]["message"].asString(),
            "Could not compute box model.");
}

TEST_F(InspectorTasmExecutorTest, GetComputedStyleForNodeUsesBoxModelCase) {
  auto facade = std::make_shared<testing::DevToolPlatformFacadeMock>();
  facade->box_model_response_ = BuildBoxModel(30);
  devtool_mediator_->ui_executor_ =
      std::make_shared<devtool::InspectorUIExecutor>(devtool_mediator_);
  devtool_mediator_->ui_executor_->SetDevToolPlatformFacade(facade);

  auto element = manager_->CreateFiberElement("view");
  element->MarkCanBeLayoutOnly(false);
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(element.get()));
  element->CreateElementContainer(false);
  element->MarkAttached();
  element_executor_->element_root_ = element.get();

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 12;
  message["params"]["nodeId"] =
      devtool::ElementInspector::NodeId(element.get());
  element_executor_->GetComputedStyleForNode(
      std::make_shared<devtool::CDPResponder>(message_sender_,
                                              message["id"].asInt64()),
      message["params"]);
  FlushUITasks();

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["id"], 12);
  ASSERT_TRUE(res["result"]["computedStyle"].isArray());
  EXPECT_GT(res["result"]["computedStyle"].size(), 0U);
  ASSERT_EQ(facade->box_model_queries_.size(), 1U);
  EXPECT_EQ(facade->box_model_queries_[0].layout_object.id, element->impl_id());
}

TEST_F(InspectorTasmExecutorTest, SendLayerTreeDidChangeAppliesBoxModelsCase) {
  auto facade = std::make_shared<testing::DevToolPlatformFacadeMock>();
  facade->box_model_response_ = BuildBoxModel(40);
  devtool_mediator_->ui_executor_ =
      std::make_shared<devtool::InspectorUIExecutor>(devtool_mediator_);
  devtool_mediator_->ui_executor_->SetDevToolPlatformFacade(facade);

  auto root = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(root.get()));
  auto child = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(child.get()));
  root->AddChildAt(child, 0);
  element_executor_->element_root_ = root.get();
  element_executor_->layer_tree_enabled_ = true;

  element_executor_->SendLayerTreeDidChangeEvent();
  FlushUITasks();

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["method"], "LayerTree.layerTreeDidChange");
  ASSERT_TRUE(res["params"]["layers"].isArray());
  ASSERT_EQ(res["params"]["layers"].size(), 2U);
  EXPECT_DOUBLE_EQ(res["params"]["layers"][0U]["width"].asDouble(), 2.0);
  EXPECT_DOUBLE_EQ(res["params"]["layers"][0U]["offsetX"].asDouble(),
                   facade->box_model_response_[26]);
  EXPECT_DOUBLE_EQ(res["params"]["layers"][1U]["offsetX"].asDouble(), 0.0);
}

TEST_F(InspectorTasmExecutorTest, SendLayerPaintedAppliesBoxModelClipCase) {
  auto facade = std::make_shared<testing::DevToolPlatformFacadeMock>();
  facade->box_model_response_ = BuildBoxModel(50);
  devtool_mediator_->ui_executor_ =
      std::make_shared<devtool::InspectorUIExecutor>(devtool_mediator_);
  devtool_mediator_->ui_executor_->SetDevToolPlatformFacade(facade);

  auto root = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(root.get()));
  element_executor_->element_root_ = root.get();

  element_executor_->SendLayerPaintedEvent();
  FlushUITasks();

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["method"], "LayerTree.layerPainted");
  EXPECT_DOUBLE_EQ(res["params"]["clip"]["x"].asDouble(),
                   facade->box_model_response_[26]);
  EXPECT_DOUBLE_EQ(res["params"]["clip"]["width"].asDouble(), 2.0);
}

TEST_F(InspectorTasmExecutorTest, GetDocumentWithDepthCase) {
  auto root = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(root.get()));

  auto child = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(child.get()));
  auto grandchild = manager_->CreateFiberElement("text");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(grandchild.get()));

  root->AddChildAt(child, 0);
  child->AddChildAt(grandchild, 0);
  element_executor_->element_root_ = root.get();

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 7;
  message["params"]["depth"] = 1;
  element_executor_->GetDocument(std::make_shared<devtool::CDPResponder>(
                                     message_sender_, message["id"].asInt64()),
                                 message["params"]);
  FlushDevtoolTasks();

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["id"], 7);
  EXPECT_TRUE(res["error"].isNull());
  EXPECT_EQ(res["result"]["root"]["nodeId"],
            devtool::ElementInspector::NodeId(root.get()));
  ASSERT_TRUE(res["result"]["root"]["children"].isArray());
  ASSERT_EQ(res["result"]["root"]["children"].size(), 1U);
  EXPECT_EQ(res["result"]["root"]["children"][0]["nodeId"],
            devtool::ElementInspector::NodeId(child.get()));
  EXPECT_TRUE(res["result"]["root"]["children"][0]["children"].isNull());
}

TEST_F(InspectorTasmExecutorTest, GetDocumentDefaultDepthReturnsFullTreeCase) {
  auto root = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(root.get()));

  auto child = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(child.get()));
  auto grandchild = manager_->CreateFiberElement("text");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(grandchild.get()));

  root->AddChildAt(child, 0);
  child->AddChildAt(grandchild, 0);
  element_executor_->element_root_ = root.get();

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 8;
  element_executor_->GetDocument(std::make_shared<devtool::CDPResponder>(
                                     message_sender_, message["id"].asInt64()),
                                 message["params"]);
  FlushDevtoolTasks();

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["id"], 8);
  ASSERT_TRUE(res["result"]["root"]["children"].isArray());
  ASSERT_EQ(res["result"]["root"]["children"].size(), 1U);
  ASSERT_TRUE(res["result"]["root"]["children"][0]["children"].isArray());
  ASSERT_EQ(res["result"]["root"]["children"][0]["children"].size(), 1U);
  EXPECT_EQ(res["result"]["root"]["children"][0]["children"][0]["nodeId"],
            devtool::ElementInspector::NodeId(grandchild.get()));
}

TEST_F(InspectorTasmExecutorTest, DescribeNodeByNodeIdCase) {
  auto root = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(root.get()));
  root->SetAttribute("id", lepus::Value("root"));

  auto child = manager_->CreateFiberElement("text");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(child.get()));
  child->SetAttribute("text", lepus::Value("hello"));
  root->AddChildAt(child, 0);
  element_executor_->element_root_ = root.get();

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 1;
  message["params"]["nodeId"] = devtool::ElementInspector::NodeId(root.get());
  element_executor_->DescribeNode(std::make_shared<devtool::CDPResponder>(
                                      message_sender_, message["id"].asInt64()),
                                  message["params"]);
  FlushDevtoolTasks();

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["id"], 1);
  EXPECT_TRUE(res["error"].isNull());
  EXPECT_EQ(res["result"]["node"]["nodeId"],
            devtool::ElementInspector::NodeId(root.get()));
  EXPECT_EQ(res["result"]["node"]["backendNodeId"],
            devtool::ElementInspector::NodeId(root.get()));
  EXPECT_EQ(res["result"]["node"]["childNodeCount"], 1);
  ASSERT_TRUE(res["result"]["node"]["children"].isArray());
  ASSERT_EQ(res["result"]["node"]["children"].size(), 1U);
  EXPECT_EQ(res["result"]["node"]["children"][0]["nodeId"],
            devtool::ElementInspector::NodeId(child.get()));
}

TEST_F(InspectorTasmExecutorTest, DescribeNodeDepthZeroCase) {
  auto root = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(root.get()));

  auto child = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(child.get()));
  root->AddChildAt(child, 0);
  element_executor_->element_root_ = root.get();

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 2;
  message["params"]["nodeId"] = devtool::ElementInspector::NodeId(root.get());
  message["params"]["depth"] = 0;
  element_executor_->DescribeNode(std::make_shared<devtool::CDPResponder>(
                                      message_sender_, message["id"].asInt64()),
                                  message["params"]);
  FlushDevtoolTasks();

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["result"]["node"]["childNodeCount"], 1);
  EXPECT_TRUE(res["result"]["node"]["children"].isNull());
}

TEST_F(InspectorTasmExecutorTest, DescribeNodeWithFullDepthCase) {
  auto root = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(root.get()));

  auto child = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(child.get()));
  auto grandchild = manager_->CreateFiberElement("text");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(grandchild.get()));

  root->AddChildAt(child, 0);
  child->AddChildAt(grandchild, 0);
  element_executor_->element_root_ = root.get();

  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 3;
  message["params"]["backendNodeId"] =
      devtool::ElementInspector::NodeId(child.get());
  message["params"]["depth"] = -1;
  element_executor_->DescribeNode(std::make_shared<devtool::CDPResponder>(
                                      message_sender_, message["id"].asInt64()),
                                  message["params"]);
  FlushDevtoolTasks();

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["result"]["node"]["nodeId"],
            devtool::ElementInspector::NodeId(child.get()));
  ASSERT_TRUE(res["result"]["node"]["children"].isArray());
  ASSERT_EQ(res["result"]["node"]["children"].size(), 1U);
  EXPECT_EQ(res["result"]["node"]["children"][0]["nodeId"],
            devtool::ElementInspector::NodeId(grandchild.get()));
}

TEST_F(InspectorTasmExecutorTest, DescribeNodeMissingNodeCase) {
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 4;
  message["params"]["nodeId"] = 99999;
  element_executor_->DescribeNode(std::make_shared<devtool::CDPResponder>(
                                      message_sender_, message["id"].asInt64()),
                                  message["params"]);

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["id"], 4);
  EXPECT_TRUE(res["error"].isNull());
  EXPECT_TRUE(res["result"]["node"].isNull());
}

TEST_F(InspectorTasmExecutorTest, DescribeNodeUnsupportedObjectIdCase) {
  Json::Value message(Json::ValueType::objectValue);
  message["id"] = 5;
  message["params"]["objectId"] = "remote-object-id";
  element_executor_->DescribeNode(std::make_shared<devtool::CDPResponder>(
                                      message_sender_, message["id"].asInt64()),
                                  message["params"]);

  Json::Value res;
  Json::Reader reader;
  ASSERT_TRUE(reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res));
  EXPECT_EQ(res["id"], 5);
  EXPECT_TRUE(res["error"].isNull());
  EXPECT_TRUE(res["result"]["node"].isNull());
}
TEST_F(InspectorTasmExecutorTest, SendDOMEventMsgCase) {
  auto element = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(element.get()));
  element->CreateElementContainer(false);
  int node_id = devtool::ElementInspector::NodeId(element.get());
  element_executor_->element_root_ = element.get();
  devtool_mediator_->default_task_runner_ = ui_thread_->GetTaskRunner();

  element_executor_->SendDOMEventMsg(
      devtool::InspectorTasmExecutor::DomCdpEvent::ATTRIBUTE_MODIFIED, node_id,
      "style", -1);
  FlushDevtoolTasks();

  Json::Value res;
  Json::Reader reader;
  bool is_valid = reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res);
  EXPECT_TRUE(is_valid);
  EXPECT_EQ(res["method"], "DOM.attributeModified");
  EXPECT_EQ(res["params"]["nodeId"], node_id);
  EXPECT_EQ(res["params"]["name"], "style");
  EXPECT_TRUE(res["params"]["value"].isString());

  std::string prev =
      devtool::MockReceiver::GetInstance().received_message_.second;
  element_executor_->SendDOMEventMsg(
      devtool::InspectorTasmExecutor::DomCdpEvent::ATTRIBUTE_MODIFIED, -1,
      "style", -1);
  FlushDevtoolTasks();
  EXPECT_EQ(devtool::MockReceiver::GetInstance().received_message_.second,
            prev);

  element_executor_->SendDOMEventMsg(
      devtool::InspectorTasmExecutor::DomCdpEvent::CHILD_NODE_REMOVED, node_id,
      "", node_id);
  FlushDevtoolTasks();
  is_valid = reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res);
  EXPECT_TRUE(is_valid);
  EXPECT_EQ(res["method"], "DOM.childNodeRemoved");
  EXPECT_EQ(res["params"]["nodeId"], node_id);
  EXPECT_EQ(res["params"]["parentNodeId"], node_id);

  element_executor_->SendDOMEventMsg(
      devtool::InspectorTasmExecutor::DomCdpEvent::DOCUMENT_UPDATED, -1, "",
      -1);
  FlushDevtoolTasks();
  is_valid = reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second, res);
  EXPECT_TRUE(is_valid);
  EXPECT_EQ(res["method"], "DOM.documentUpdated");
  EXPECT_TRUE(res["params"].isObject());
}

TEST_F(InspectorTasmExecutorTest, SearchProtocolUsesStringSearchIdCase) {
  auto element = manager_->CreateFiberElement("view");
  lynx::devtool::ElementInspector::InitForInspector(
      std::make_tuple(element.get()));
  element_executor_->element_root_ = element.get();

  Json::Value perform_search_message(Json::ValueType::objectValue);
  perform_search_message["id"] = 1;
  perform_search_message["params"]["query"] = "view";
  element_executor_->PerformSearch(
      std::make_shared<devtool::CDPResponder>(message_sender_, 1),
      perform_search_message["params"]);

  Json::Reader reader;
  Json::Value perform_search_response;
  bool is_valid = reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second,
      perform_search_response);
  EXPECT_TRUE(is_valid);
  EXPECT_TRUE(perform_search_response["result"]["searchId"].isString());
  std::string search_id =
      perform_search_response["result"]["searchId"].asString();
  EXPECT_FALSE(search_id.empty());

  Json::Value get_search_results_message(Json::ValueType::objectValue);
  get_search_results_message["id"] = 2;
  get_search_results_message["params"]["searchId"] = search_id;
  get_search_results_message["params"]["fromIndex"] = 0;
  get_search_results_message["params"]["toIndex"] = 1;
  element_executor_->GetSearchResults(
      std::make_shared<devtool::CDPResponder>(message_sender_, 2),
      get_search_results_message["params"]);

  Json::Value get_search_results_response;
  is_valid = reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second,
      get_search_results_response);
  EXPECT_TRUE(is_valid);
  EXPECT_TRUE(get_search_results_response.isMember("result"));
  EXPECT_TRUE(get_search_results_response["result"]["nodeIds"].isArray());

  Json::Value discard_search_results_message(Json::ValueType::objectValue);
  discard_search_results_message["id"] = 3;
  discard_search_results_message["params"]["searchId"] = search_id;
  element_executor_->DiscardSearchResults(
      std::make_shared<devtool::CDPResponder>(message_sender_, 3),
      discard_search_results_message["params"]);

  Json::Value discard_search_results_response;
  is_valid = reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second,
      discard_search_results_response);
  EXPECT_TRUE(is_valid);
  EXPECT_TRUE(discard_search_results_response.isMember("result"));

  get_search_results_message["id"] = 4;
  element_executor_->GetSearchResults(
      std::make_shared<devtool::CDPResponder>(message_sender_, 4),
      get_search_results_message["params"]);
  Json::Value get_after_discard_response;
  is_valid = reader.parse(
      devtool::MockReceiver::GetInstance().received_message_.second,
      get_after_discard_response);
  EXPECT_TRUE(is_valid);
  EXPECT_TRUE(get_after_discard_response.isMember("error"));
  EXPECT_EQ(get_after_discard_response["error"]["code"],
            static_cast<int>(devtool::CDPErrorCode::ServerError));
}

}  // namespace testing
}  // namespace lynx
