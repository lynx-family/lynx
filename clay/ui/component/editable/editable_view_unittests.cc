// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <string>
#include <utility>
#include <vector>

#include "base/include/fml/message_loop.h"
#include "clay/ui/component/component_constants.h"
#include "clay/ui/component/editable/input_ng_view.h"
#include "clay/ui/component/editable/input_view.h"
#include "clay/ui/component/editable/textarea_ng_view.h"
#include "clay/ui/component/editable/textarea_view.h"
#include "clay/ui/resource/font_collection.h"
#include "clay/ui/testing/ui_test.h"
#include "gtest/gtest.h"

namespace clay {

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

TEST_F_UI(EditableViewTest,
          DefaultValueAppliesOnceBeforeNodeReadyWithoutEvents) {
  struct ScopedCallbackReset {
    std::function<void(int, const char*, clay::Value::Map)>* callback;
    ~ScopedCallbackReset() { *callback = nullptr; }
  };

  auto get_value = [this](BaseView* view) {
    std::string result;
    int callbacks = 0;
    InvokeUIMethod(view, "getValue", {},
                   [&result, &callbacks](LynxUIMethodResult code,
                                         const clay::Value& data) {
                     EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
                     EXPECT_TRUE(data.IsString());
                     if (data.IsString()) {
                       result = data.GetString();
                     }
                     ++callbacks;
                   });
    EXPECT_EQ(callbacks, 1);
    return result;
  };

  auto set_value = [this](BaseView* view, const std::string& value) {
    int callbacks = 0;
    InvokeUIMethod(view, "setValue", {{"value", clay::Value(value)}},
                   [&callbacks](LynxUIMethodResult code, const clay::Value&) {
                     EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
                     ++callbacks;
                   });
    EXPECT_EQ(callbacks, 1);
  };

  auto check = [&](BaseView* view) {
    SCOPED_TRACE(view->GetName());
    page_->AddChild(view);
    std::vector<std::pair<std::string, std::string>> recorded_events;
    ScopedCallbackReset reset_guard{&custom_event_callback_};
    const int expected_id = view->id();
    custom_event_callback_ = [&recorded_events, expected_id](
                                 int view_id, const char* event_name,
                                 clay::Value::Map params) {
      if (view_id != expected_id) {
        return;
      }
      std::string value;
      auto it = params.find("value");
      if (it != params.end() && it->second.IsString()) {
        value = it->second.GetString();
      }
      recorded_events.emplace_back(event_name, std::move(value));
    };

    view->SetAttribute("readonly", clay::Value(true));
    view->SetAttribute("default-value", clay::Value("initial"));
    EXPECT_EQ(get_value(view), "initial");
    EXPECT_TRUE(recorded_events.empty());

    view->SetAttribute("default-value", clay::Value("updated"));
    EXPECT_EQ(get_value(view), "updated");
    EXPECT_TRUE(recorded_events.empty());

    // Non-string values are ignored before OnNodeReady.
    view->SetAttribute("default-value", clay::Value(123));
    view->SetAttribute("default-value", clay::Value(true));
    EXPECT_EQ(get_value(view), "updated");
    EXPECT_TRUE(recorded_events.empty());

    // Null or none resets default-value before OnNodeReady.
    view->SetAttribute("default-value", clay::Value::Null());
    EXPECT_EQ(get_value(view), "");
    view->SetAttribute("default-value", clay::Value("before-none"));
    EXPECT_EQ(get_value(view), "before-none");
    view->SetAttribute("default-value", clay::Value());
    EXPECT_EQ(get_value(view), "");
    view->SetAttribute("default-value", clay::Value("ready-value"));
    EXPECT_EQ(get_value(view), "ready-value");
    EXPECT_TRUE(recorded_events.empty());

    view->OnNodeReady();
    view->SetAttribute("default-value", clay::Value("ignored-after-ready"));
    view->SetAttribute("default-value", clay::Value());
    EXPECT_EQ(get_value(view), "ready-value");
    EXPECT_TRUE(recorded_events.empty());

    // Subsequent edits still trigger bindinput (including clearing to empty).
    set_value(view, "edited");
    EXPECT_EQ(get_value(view), "edited");
    ASSERT_EQ(recorded_events.size(), 1u);
    EXPECT_EQ(recorded_events[0].first, event_attr::kEventInput);
    EXPECT_EQ(recorded_events[0].second, "edited");

    recorded_events.clear();
    set_value(view, "");
    EXPECT_EQ(get_value(view), "");
    ASSERT_EQ(recorded_events.size(), 1u);
    EXPECT_EQ(recorded_events[0].first, event_attr::kEventInput);
    EXPECT_EQ(recorded_events[0].second, "");

    view->SetAttribute("default-value", clay::Value("still-ignored"));
    EXPECT_EQ(get_value(view), "");
  };

  check(new InputView(1, page_.get()));
  check(new InputNGView(2, page_.get()));
  check(new TextAreaView(3, page_.get()));
  check(new TextAreaNGView(4, page_.get()));
}

TEST_F_UI(EditableViewTest,
          DefaultValueMaxLengthSuppressesSelectionAndInputEvents) {
  struct ScopedCallbackReset {
    std::function<void(int, const char*, clay::Value::Map)>* callback;
    ~ScopedCallbackReset() { *callback = nullptr; }
  };

  auto check = [this](BaseView* view) {
    SCOPED_TRACE(view->GetName());
    page_->AddChild(view);
    std::vector<std::string> events;
    ScopedCallbackReset reset_guard{&custom_event_callback_};
    const int expected_id = view->id();
    custom_event_callback_ = [&events, expected_id](int view_id,
                                                    const char* event_name,
                                                    clay::Value::Map) {
      if (view_id != expected_id) {
        return;
      }
      events.emplace_back(event_name);
    };

    view->SetAttribute("maxlength", clay::Value(3));
    view->SetAttribute("default-value", clay::Value("abcdef"));
    view->OnNodeReady();

    std::string value;
    InvokeUIMethod(view, "getValue", {},
                   [&value](LynxUIMethodResult code, const clay::Value& data) {
                     EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
                     if (data.IsString()) {
                       value = data.GetString();
                     }
                   });
    EXPECT_EQ(value, "abc");
    EXPECT_TRUE(events.empty());

    // After default-value finishes, selection changes emit normally again.
    InvokeUIMethod(
        view, "setSelectionRange",
        {{"selectionStart", clay::Value(1)}, {"selectionEnd", clay::Value(2)}},
        [](LynxUIMethodResult code, const clay::Value&) {
          EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
        });
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0], event_attr::kEventSelectionChange);
  };

  check(new InputView(11, page_.get()));
  check(new InputNGView(12, page_.get()));
  check(new TextAreaView(13, page_.get()));
  check(new TextAreaNGView(14, page_.get()));
}

}  // namespace clay
