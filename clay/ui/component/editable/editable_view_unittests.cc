// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cstring>
#include <functional>
#include <string>

#include "base/include/fml/message_loop.h"
#include "clay/ui/component/editable/input_ng_view.h"
#include "clay/ui/component/editable/input_view.h"
#include "clay/ui/component/editable/textarea_ng_view.h"
#include "clay/ui/component/editable/textarea_view.h"
#include "clay/ui/resource/font_collection.h"
#include "clay/ui/testing/ui_test.h"
#include "gtest/gtest.h"

namespace clay {

namespace {

struct ScopedCallbackReset {
  explicit ScopedCallbackReset(
      std::function<void(int, const char*, clay::Value::Map)>* callback)
      : callback_(callback) {}
  ~ScopedCallbackReset() { *callback_ = nullptr; }

  std::function<void(int, const char*, clay::Value::Map)>* callback_;
};

}  // namespace

class EditableViewTest : public UITest {
 protected:
  void UISetUp() override {}

  void LoadDataUriFont(const std::string& family_name) {
    auto task_runner = fml::MessageLoop::GetCurrent().GetTaskRunner();
    FontCollection::Instance()->PreLoadFontOnMem(task_runner, task_runner,
                                                 nullptr, nullptr, family_name,
                                                 {"data:font/ttf;base64,AA=="});
  }
};

TEST_F_UI(EditableViewTest, TextAreaViewportTracksContentBox) {
  BaseView* areas[] = {new TextAreaView(1, page_.get()),
                       new TextAreaNGView(2, page_.get())};
  for (auto* area : areas) {
    SCOPED_TRACE(area->GetName());
    page_->AddChild(area);
    area->SetBorderWidth({Side::kAll}, {1});
    area->SetBound(0, 0, 180, 32);
    area->SetPaddings(10, 6, 4, 2);
    Layout();

    ASSERT_EQ(area->child_count(), 1u);
    auto* viewport = area->GetChildren().front();
    EXPECT_EQ(viewport->GetBounds(), FloatRect(11, 7, 164, 22));

    // A layout update supplies bounds before padding, even at the same size.
    area->SetBound(0, 0, 180, 32);
    area->SetPaddings(20, 10, 4, 2);
    Layout();
    EXPECT_EQ(viewport->GetBounds(), FloatRect(21, 11, 154, 18));
    area->SetBound(0, 0, 180, 32);
    EXPECT_EQ(viewport->GetBounds(), FloatRect(21, 11, 154, 18));

    Layout();
    area->SetPaddings(0, 0, 4, 2);
    Layout();
    EXPECT_EQ(viewport->GetBounds(), FloatRect(1, 1, 174, 28));
  }
}

TEST_F_UI(EditableViewTest, TextAreaUsesLineHeightForPlaceholderAndValue) {
  auto check = [this](auto* area) {
    SCOPED_TRACE(area->GetName());
    page_->AddChild(area);
    area->SetAttribute("maxlines", clay::Value(1));
    area->SetAttribute("line-height", clay::Value(18.0));
    area->SetAttribute("font-size", clay::Value(12.0));
    area->SetAttribute("placeholder-font-size", clay::Value(10.0));
    area->SetAttribute("placeholder", clay::Value("Hxg"));
    area->SetBound(0, 0, 180, 32);
    Layout();
    ASSERT_NE(area->GetParagraph(), nullptr);
    EXPECT_NEAR(area->GetParagraph()->GetHeight(), 18, 0.01);
    const auto placeholder_baseline =
        area->GetParagraph()->GetAlphabeticBaseline();
    area->SetAttribute("line-height", clay::Value(40.0));
    Layout();
    EXPECT_NEAR(
        area->GetParagraph()->GetAlphabeticBaseline() - placeholder_baseline,
        11, 0.5);

    area->SetAttribute("line-height", clay::Value(18.0));
    InvokeUIMethod(area, "setValue", {{"value", clay::Value("Hxg")}},
                   [](LynxUIMethodResult code, const clay::Value&) {
                     EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
                   });
    Layout();
    EXPECT_NEAR(area->GetParagraph()->GetHeight(), 18, 0.01);
    const auto baseline = area->GetParagraph()->GetAlphabeticBaseline();
    area->SetAttribute("line-height", clay::Value(40.0));
    Layout();
    EXPECT_NEAR(area->GetParagraph()->GetHeight(), 40, 0.01);
    EXPECT_NEAR(area->GetParagraph()->GetAlphabeticBaseline() - baseline, 11,
                0.5);
    area->SetAttribute("line-height", clay::Value());
    Layout();
    EXPECT_NEAR(area->GetParagraph()->GetHeight(), 12 * 1.2, 0.5);
  };
  check(new TextAreaView(1, page_.get()));
  check(new TextAreaNGView(2, page_.get()));
}

TEST_F_UI(EditableViewTest, TextAreaUsesLineHeightBetweenLines) {
  auto check = [this](auto* area) {
    SCOPED_TRACE(area->GetName());
    page_->AddChild(area);
    area->SetAttribute("font-size", clay::Value(12.0));
    area->SetAttribute("line-height", clay::Value(40.0));
    area->SetBound(0, 0, 180, 120);
    InvokeUIMethod(area, "setValue", {{"value", clay::Value("Hxg\nHxg\nHxg")}},
                   [](LynxUIMethodResult code, const clay::Value&) {
                     EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
                   });
    Layout();
    auto* paragraph = area->GetParagraph();
    ASSERT_NE(paragraph, nullptr);
    EXPECT_NEAR(paragraph->GetHeight(), 120, 0.01);
    const auto& lines = paragraph->GetLineMetrics();
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_NEAR(lines[1].baseline - lines[0].baseline, 40, 0.01);
    EXPECT_NEAR(lines[2].baseline - lines[1].baseline, 40, 0.01);
  };
  check(new TextAreaView(1, page_.get()));
  check(new TextAreaNGView(2, page_.get()));
}

TEST_F_UI(EditableViewTest, AsyncFontLoadRequestsRelayout) {
  const std::string family_name = "editable_font_loaded_after_layout";
  auto* input = new InputView(-1, page_.get());
  page_->AddChild(input);
  input->SetContent("existing content");
  input->SetFontFamily(family_name);
  input->SetBound(0, 0, 200, 80);

  Layout();
  ASSERT_FALSE(input->NeedsLayout());

  LoadDataUriFont(family_name);

  EXPECT_TRUE(input->NeedsLayout());
}

TEST_F_UI(EditableViewTest, InputDeletionRespectsLengthAndSingleDeleteAction) {
  auto* input = new InputView(1, page_.get());
  page_->AddChild(input);
  input->SetContent("abcd");
  int callbacks = 0;
  auto expect_success = [&callbacks](LynxUIMethodResult code,
                                     const clay::Value&) {
    EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
    ++callbacks;
  };
  InvokeUIMethod(
      input, "setSelectionRange",
      {{"selectionStart", clay::Value(4)}, {"selectionEnd", clay::Value(4)}},
      expect_success);
  InvokeUIMethod(input, "sendDelEvent",
                 {{"action", clay::Value(0)}, {"length", clay::Value(2)}},
                 expect_success);
  EXPECT_EQ(input->GetTextEditingValue().GetText(), "ab");
  InvokeUIMethod(input, "sendDelEvent",
                 {{"action", clay::Value(1)}, {"length", clay::Value(99)}},
                 expect_success);
  EXPECT_EQ(input->GetTextEditingValue().GetText(), "a");
  EXPECT_EQ(callbacks, 3);
}

TEST_F_UI(EditableViewTest, InputSelectionUsesUtf16Offsets) {
  auto* input = new InputView(1, page_.get());
  page_->AddChild(input);
  input->SetContent(
      "A\xF0\x9F\x98\x80"
      "B");
  int callbacks = 0;
  InvokeUIMethod(
      input, "setSelectionRange",
      {{"selectionStart", clay::Value(1)}, {"selectionEnd", clay::Value(3)}},
      [&callbacks](LynxUIMethodResult code, const clay::Value&) {
        EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
        ++callbacks;
      });
  EXPECT_EQ(callbacks, 1);
  EXPECT_EQ(input->GetTextEditingValue().selection().base(), 1u);
  EXPECT_EQ(input->GetTextEditingValue().selection().extent(), 3u);
  EXPECT_EQ(input->GetTextEditingValue().GetText(),
            "A\xF0\x9F\x98\x80"
            "B");
}

TEST_F_UI(EditableViewTest, CharacterBoundaryUsesLatestEditBeforeLayout) {
  auto* input = new InputView(1, page_.get());
  page_->AddChild(input);
  input->SetBound(0, 0, 200, 80);
  input->SetContent("abcd");
  Layout();

  // Replace two ASCII characters with one UTF-16 surrogate pair. The old
  // paragraph has the same length but a different grapheme boundary.
  input->SetContent(
      "a\xF0\x9F\x9A\x80"
      "d");
  InvokeUIMethod(
      input, "setSelectionRange",
      {{"selectionStart", clay::Value(3)}, {"selectionEnd", clay::Value(3)}},
      [](LynxUIMethodResult code, const clay::Value&) {
        EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
      });
  const auto range = input->FindNextOrPrevCharacterSelection(true);
  EXPECT_EQ(range.start(), 1u);
  EXPECT_EQ(range.end(), 3u);
}

TEST_F_UI(EditableViewTest, InputNGGetValueReturnsTextAndEditingState) {
  auto* input = new InputNGView(1, page_.get());
  page_->AddChild(input);

  auto expect_value = [&](const std::string& value, int start, int end,
                          bool composing) {
    bool called = false;
    InvokeUIMethod(input, "getValue", {},
                   [&](LynxUIMethodResult code, const clay::Value& data) {
                     called = true;
                     ASSERT_EQ(code, LynxUIMethodResult::kSuccess);
                     ASSERT_TRUE(data.IsMap());
                     const auto& result = data.GetMap();
                     EXPECT_EQ(result.at("value").GetString(), value);
                     EXPECT_EQ(result.at("selectionStart").GetInt(), start);
                     EXPECT_EQ(result.at("selectionEnd").GetInt(), end);
                     EXPECT_EQ(result.at("isComposing").GetBool(), composing);
                   });
    EXPECT_TRUE(called);
  };

  expect_value("", -1, -1, false);
  input->SetContent("1234");
  expect_value("1234", -1, -1, false);

  input->RequestFocus();
  ASSERT_TRUE(input->IsFocused());
  input->UpdateEditingState("1234", TextSelection(3, 1, Affinity::kDownstream),
                            TextRange(1, 3), Affinity::kDownstream);
  expect_value("1234", 1, 3, true);
}

TEST_F_UI(EditableViewTest, InputKeyboardFocusAndBlurActions) {
  auto* input = new InputView(1, page_.get());
  page_->AddChild(input);
  int callbacks = 0;
  auto expect_success = [&callbacks](LynxUIMethodResult code,
                                     const clay::Value&) {
    EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
    ++callbacks;
  };
  InvokeUIMethod(input, "controlKeyBoard", {{"action", clay::Value(2)}},
                 expect_success);
  EXPECT_TRUE(input->IsFocused());
  InvokeUIMethod(input, "controlKeyBoard", {{"action", clay::Value(3)}},
                 expect_success);
  EXPECT_FALSE(input->IsFocused());
  EXPECT_EQ(callbacks, 2);
}

TEST_F_UI(EditableViewTest, InputConfirmDeliversExactValueOnce) {
  auto* input = new InputView(1, page_.get());
  page_->AddChild(input);
  input->SetContent("confirmed value");
  input->SetKeyboardAction(KeyboardAction::kDone);
  int events = 0;
  custom_event_callback_ = [&events](int view_id, const char* event_name,
                                     clay::Value::Map params) {
    EXPECT_EQ(view_id, 1);
    EXPECT_STREQ(event_name, event_attr::kEventConfirm);
    ASSERT_EQ(params.size(), 1u);
    ASSERT_NE(params.find("value"), params.end());
    EXPECT_EQ(params.at("value").GetString(), "confirmed value");
    ++events;
  };
  input->PerformAction();
  EXPECT_EQ(events, 1);
}

TEST_F_UI(EditableViewTest, InputConfirmEnterControlsFocusOnConfirm) {
  auto check = [this](EditableView* input, int expected_id) {
    SCOPED_TRACE(input->GetName());
    page_->AddChild(input);
    input->SetContent("confirmed value");
    input->SetAttribute("confirm-type", clay::Value("done"));
    input->SetAttribute("confirm-enter", clay::Value(true));

    int confirm_events = 0;
    int blur_events = 0;
    ScopedCallbackReset reset_callback(&custom_event_callback_);
    custom_event_callback_ = [&](int view_id, const char* event_name,
                                 clay::Value::Map params) {
      if (view_id != expected_id) {
        return;
      }
      if (std::strcmp(event_name, event_attr::kEventConfirm) == 0) {
        ASSERT_NE(params.find("value"), params.end());
        EXPECT_EQ(params.at("value").GetString(), "confirmed value");
        ++confirm_events;
      } else if (std::strcmp(event_name, event_attr::kEventBlur) == 0) {
        ++blur_events;
      }
    };

    InvokeUIMethod(input, "focus", {},
                   [](LynxUIMethodResult code, const clay::Value&) {
                     EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
                   });
    ASSERT_TRUE(input->IsFocused());

    input->PerformAction();
    EXPECT_EQ(confirm_events, 1);
    EXPECT_EQ(blur_events, 0);
    EXPECT_TRUE(input->IsFocused());

    input->SetAttribute("confirm-enter", clay::Value(false));
    input->PerformAction();
    EXPECT_EQ(confirm_events, 2);
    EXPECT_EQ(blur_events, 1);
    EXPECT_FALSE(input->IsFocused());
  };
  check(new InputView(1, page_.get()), 1);
  check(new InputNGView(2, page_.get()), 2);
}

TEST_F_UI(EditableViewTest, TextAreaConfirmEnterControlsFocusOnConfirm) {
  auto check = [this](BaseView* area, int expected_id) {
    SCOPED_TRACE(area->GetName());
    page_->AddChild(area);
    area->SetAttribute("confirm-type", clay::Value("send"));
    area->SetAttribute("confirm-enter", clay::Value(true));
    InvokeUIMethod(area, "setValue", {{"value", clay::Value("area value")}},
                   [](LynxUIMethodResult code, const clay::Value&) {
                     EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
                   });

    int confirm_events = 0;
    int blur_events = 0;
    ScopedCallbackReset reset_callback(&custom_event_callback_);
    custom_event_callback_ = [&](int view_id, const char* event_name,
                                 clay::Value::Map params) {
      if (view_id != expected_id) {
        return;
      }
      if (std::strcmp(event_name, event_attr::kEventConfirm) == 0) {
        ASSERT_NE(params.find("value"), params.end());
        EXPECT_EQ(params.at("value").GetString(), "area value");
        ++confirm_events;
      } else if (std::strcmp(event_name, event_attr::kEventBlur) == 0) {
        ++blur_events;
      }
    };

    InvokeUIMethod(area, "focus", {},
                   [](LynxUIMethodResult code, const clay::Value&) {
                     EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
                   });
    FocusNode* focused_node = page_->GetFocusManager()->GetLeafFocusedNode();
    ASSERT_NE(focused_node, nullptr);
    EXPECT_FALSE(focused_node->IsFocusScope());
    EXPECT_TRUE(focused_node->IsFocused());

    page_->OnPerformAction(KeyboardAction::kSend);
    EXPECT_EQ(confirm_events, 1);
    EXPECT_EQ(blur_events, 0);
    EXPECT_TRUE(focused_node->IsFocused());
    EXPECT_EQ(page_->GetFocusManager()->GetLeafFocusedNode(), focused_node);

    area->SetAttribute("confirm-enter", clay::Value(false));
    page_->OnPerformAction(KeyboardAction::kSend);
    EXPECT_EQ(confirm_events, 2);
    EXPECT_EQ(blur_events, 1);
    EXPECT_FALSE(focused_node->IsFocused());
    EXPECT_NE(page_->GetFocusManager()->GetLeafFocusedNode(), focused_node);
  };
  check(new TextAreaView(1, page_.get()), 1);
  check(new TextAreaNGView(2, page_.get()), 2);
}

}  // namespace clay
