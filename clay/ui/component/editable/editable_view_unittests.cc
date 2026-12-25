// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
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

namespace {

struct ScopedCallbackReset {
  explicit ScopedCallbackReset(
      std::function<void(int, const char*, clay::Value::Map)>* callback)
      : callback_(callback) {}
  ~ScopedCallbackReset() { *callback_ = nullptr; }

  std::function<void(int, const char*, clay::Value::Map)>* callback_;
};

class CursorTrackingRenderDelegate : public RenderDelegate {
 public:
  void ScheduleFrame() {}
  void ForceBeginFrame() {}
  void OnFirstMeaningfulLayout() {}
  bool Raster(std::unique_ptr<clay::LayerTree>,
              std::unique_ptr<clay::FrameTimingsRecorder>, bool) {
    return false;
  }
  void ShowSoftInput(int, int) {}
  void HideSoftInput() {}
  std::string ShouldInterceptUrl(const std::string&, bool) { return ""; }
  void MakeRasterSnapshot(std::unique_ptr<LayerTree>,
                          std::function<void(fml::RefPtr<PaintImage>)>) {}
  fml::RefPtr<PaintImage> MakeRasterSnapshot(GrPicturePtr, skity::Vec2) {
    return nullptr;
  }
  void SetClipboardData(const std::u16string&) {}
  std::u16string GetClipboardData() { return {}; }
  void SetTextInputClient(int, const char*, const char*) {}
  void ClearTextInputClient() {}
  void SetEditableTransform(const float[16]) {}
  void SetEditingState(uint64_t, uint64_t, const std::string&,
                       const std::string&, bool, uint64_t, uint64_t) {}
  void SetCaretRect(float, float, float, float) {}
  void UpdateCaretPosition(float, float, float, float) { ++caret_updates; }
  void setMarkedTextRect(float, float, float, float) {}
  void ShowTextInput() {}
  void HideTextInput() {}
  void SetCursorPosition(int position) {
    last_cursor_position = position;
    ++cursor_updates;
  }
  void WindowMove() {}
  void ActivateSystemCursor(int, const std::string&) {}
  void FilterInputAsync(const std::string&, const std::string&,
                        std::function<void(const std::string&)>) {}
  void ReportTiming(const std::unordered_map<std::string, int64_t>&,
                    const std::string&) {}
  BaseView* FindViewById(int) { return nullptr; }
  ShadowNode* FindShadowNodeById(int) { return nullptr; }
  void RegisterDrawableImage(std::shared_ptr<DrawableImage>) {}
  void UnregisterDrawableImage(int64_t) {}

  int last_cursor_position = -1;
  int cursor_updates = 0;
  int caret_updates = 0;
};

}  // namespace

class EditableViewTest : public UITest {
 protected:
  void UISetUp() override {}
  CursorTrackingRenderDelegate cursor_delegate_;

  std::string GetValue(BaseView* view) {
    std::string result;
    int callbacks = 0;
    InvokeUIMethod(view, "getValue", {},
                   [&](LynxUIMethodResult code, const clay::Value& data) {
                     ++callbacks;
                     ASSERT_EQ(code, LynxUIMethodResult::kSuccess);
                     ASSERT_TRUE(data.IsMap());
                     const auto& map = data.GetMap();
                     auto it = map.find("value");
                     ASSERT_NE(it, map.end());
                     ASSERT_TRUE(it->second.IsString());
                     result = it->second.GetString();
                   });
    EXPECT_EQ(callbacks, 1);
    return result;
  }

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

TEST_F_UI(EditableViewTest,
          DefaultValueOnlyAppliesBeforeNodeReadyWithoutEvents) {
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
    ScopedCallbackReset reset_guard(&custom_event_callback_);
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
    EXPECT_EQ(GetValue(view), "initial");
    EXPECT_TRUE(recorded_events.empty());

    view->SetAttribute("default-value", clay::Value("updated"));
    EXPECT_EQ(GetValue(view), "updated");
    EXPECT_TRUE(recorded_events.empty());

    // Non-string values are ignored before OnNodeReady.
    view->SetAttribute("default-value", clay::Value(123));
    view->SetAttribute("default-value", clay::Value(true));
    EXPECT_EQ(GetValue(view), "updated");
    EXPECT_TRUE(recorded_events.empty());

    // Null or none resets default-value before OnNodeReady.
    view->SetAttribute("default-value", clay::Value::Null());
    EXPECT_EQ(GetValue(view), "");
    view->SetAttribute("default-value", clay::Value("before-none"));
    EXPECT_EQ(GetValue(view), "before-none");
    view->SetAttribute("default-value", clay::Value());
    EXPECT_EQ(GetValue(view), "");
    view->SetAttribute("default-value", clay::Value("ready-value"));
    EXPECT_EQ(GetValue(view), "ready-value");
    EXPECT_TRUE(recorded_events.empty());

    view->OnNodeReady();
    view->SetAttribute("default-value", clay::Value("ignored-after-ready"));
    view->SetAttribute("default-value", clay::Value());
    EXPECT_EQ(GetValue(view), "ready-value");
    EXPECT_TRUE(recorded_events.empty());

    // Subsequent edits still trigger bindinput (including clearing to empty).
    set_value(view, "edited");
    EXPECT_EQ(GetValue(view), "edited");
    ASSERT_EQ(recorded_events.size(), 1u);
    EXPECT_EQ(recorded_events[0].first, event_attr::kEventInput);
    EXPECT_EQ(recorded_events[0].second, "edited");

    recorded_events.clear();
    set_value(view, "");
    EXPECT_EQ(GetValue(view), "");
    ASSERT_EQ(recorded_events.size(), 1u);
    EXPECT_EQ(recorded_events[0].first, event_attr::kEventInput);
    EXPECT_EQ(recorded_events[0].second, "");

    view->SetAttribute("default-value", clay::Value("still-ignored"));
    EXPECT_EQ(GetValue(view), "");
  };

  check(new InputView(1, page_.get()));
  check(new InputNGView(2, page_.get()));
  check(new TextAreaView(3, page_.get()));
  check(new TextAreaNGView(4, page_.get()));
}

TEST_F_UI(EditableViewTest,
          DefaultValueMaxLengthSuppressesSelectionAndInputEvents) {
  auto check = [this](BaseView* view) {
    SCOPED_TRACE(view->GetName());
    page_->AddChild(view);
    std::vector<std::string> events;
    ScopedCallbackReset reset_guard(&custom_event_callback_);
    const int expected_id = view->id();
    custom_event_callback_ = [&events, expected_id](int view_id,
                                                    const char* event_name,
                                                    clay::Value::Map) {
      if (view_id != expected_id) {
        return;
      }
      events.emplace_back(event_name);
    };

    // Attributes can arrive in either order. A replacement must also work
    // when the previous default already fills the field.
    view->SetAttribute("default-value", clay::Value("abcdef"));
    view->SetAttribute("maxlength", clay::Value(3));
    EXPECT_EQ(GetValue(view), "abc");
    view->SetAttribute("default-value", clay::Value("new text"));
    view->OnNodeReady();
    EXPECT_EQ(GetValue(view), "new");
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

TEST_F_UI(EditableViewTest, DefaultValueDoesNotReplaceExplicitEdits) {
  auto* input = new InputView(1, page_.get());
  page_->AddChild(input);
  input->SetAttribute("default-value", clay::Value("initial"));
  input->SetAttribute("value", clay::Value("edited"));
  input->SetAttribute("default-value", clay::Value("ignored"));
  input->SetAttribute("maxlength", clay::Value(3));
  input->OnNodeReady();
  EXPECT_EQ(GetValue(input), "edited");

  // Explicit value before default-value takes precedence in any prop order,
  // including when value is explicitly empty.
  BaseView* value_first_views[] = {new InputView(2, page_.get()),
                                   new TextAreaView(3, page_.get())};
  for (auto* view : value_first_views) {
    SCOPED_TRACE(view->GetName());
    page_->AddChild(view);
    view->SetAttribute("value", clay::Value("draft"));
    view->SetAttribute("default-value", clay::Value("template"));
    view->OnNodeReady();
    EXPECT_EQ(GetValue(view), "draft");
  }

  BaseView* empty_value_first_views[] = {new InputView(4, page_.get()),
                                         new TextAreaView(5, page_.get())};
  for (auto* view : empty_value_first_views) {
    SCOPED_TRACE(view->GetName());
    page_->AddChild(view);
    view->SetAttribute("value", clay::Value(""));
    view->SetAttribute("default-value", clay::Value("template"));
    view->OnNodeReady();
    EXPECT_EQ(GetValue(view), "");
  }

  BaseView* empty_value_second_views[] = {new InputView(6, page_.get()),
                                          new TextAreaView(7, page_.get())};
  for (auto* view : empty_value_second_views) {
    SCOPED_TRACE(view->GetName());
    page_->AddChild(view);
    view->SetAttribute("default-value", clay::Value("template"));
    view->SetAttribute("value", clay::Value(""));
    view->SetAttribute("default-value", clay::Value("ignored"));
    view->OnNodeReady();
    EXPECT_EQ(GetValue(view), "");
  }

  // Programmatic setValue before OnNodeReady also permanently consumes
  // default-value on NG views.
  BaseView* method_first_views[] = {new InputNGView(8, page_.get()),
                                    new TextAreaNGView(9, page_.get())};
  for (auto* view : method_first_views) {
    SCOPED_TRACE(view->GetName());
    page_->AddChild(view);
    InvokeUIMethod(view, "setValue", {{"value", clay::Value("")}},
                   [](LynxUIMethodResult code, const clay::Value&) {
                     EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
                   });
    view->SetAttribute("default-value", clay::Value("template"));
    view->OnNodeReady();
    EXPECT_EQ(GetValue(view), "");
  }

  auto* late = new InputNGView(10, page_.get());
  page_->AddChild(late);
  late->OnNodeReady();
  late->SetAttribute("default-value", clay::Value("late"));
  EXPECT_EQ(GetValue(late), "");
}

TEST_F_UI(EditableViewTest,
          MaxLengthAllowsReplacingSelectionAndPreservesSurrogates) {
  auto commit_text = [this](const std::string& text) {
    page_->OnKeyboardEvent(std::make_unique<KeyEvent>(
        0, KeyEventType::kCommitText, PhysicalKeyboardKey::kUnknown,
        LogicalKeyboardKey::kUnknown, false, text));
  };

  auto check_replace = [&](BaseView* view) {
    SCOPED_TRACE(view->GetName());
    page_->AddChild(view);
    view->SetAttribute("maxlength", clay::Value(3));
    view->SetAttribute("default-value", clay::Value("abc"));
    view->OnNodeReady();
    EXPECT_EQ(GetValue(view), "abc");

    InvokeUIMethod(view, "focus", {},
                   [](LynxUIMethodResult code, const clay::Value&) {
                     EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
                   });

    // Collapsed caret in a full field still rejects extra characters.
    commit_text("Z");
    EXPECT_EQ(GetValue(view), "abc");

    // Select-all + paste into a full field replaces with truncated prefix.
    InvokeUIMethod(
        view, "setSelectionRange",
        {{"selectionStart", clay::Value(0)}, {"selectionEnd", clay::Value(3)}},
        [](LynxUIMethodResult code, const clay::Value&) {
          EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
        });
    commit_text("word");
    EXPECT_EQ(GetValue(view), "wor");

    // Partial selection replacement truncates only the inserted middle text.
    InvokeUIMethod(
        view, "setSelectionRange",
        {{"selectionStart", clay::Value(1)}, {"selectionEnd", clay::Value(2)}},
        [](LynxUIMethodResult code, const clay::Value&) {
          EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
        });
    commit_text("123");
    EXPECT_EQ(GetValue(view), "w1r");

    // Surrogate pairs (emoji = 2 UTF-16 code units) are never split in half.
    InvokeUIMethod(
        view, "setSelectionRange",
        {{"selectionStart", clay::Value(0)}, {"selectionEnd", clay::Value(3)}},
        [](LynxUIMethodResult code, const clay::Value&) {
          EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
        });
    commit_text("ab\xF0\x9F\x98\x80");
    EXPECT_EQ(GetValue(view), "ab");
  };

  check_replace(new InputView(21, page_.get()));
  check_replace(new InputNGView(22, page_.get()));
  check_replace(new TextAreaView(23, page_.get()));
  check_replace(new TextAreaNGView(24, page_.get()));

  // Default-value truncation also drops incomplete trailing surrogate pairs.
  auto* emoji_default = new InputNGView(25, page_.get());
  page_->AddChild(emoji_default);
  emoji_default->SetAttribute("maxlength", clay::Value(3));
  emoji_default->SetAttribute("default-value",
                              clay::Value("ab\xF0\x9F\x98\x80"));
  emoji_default->OnNodeReady();
  EXPECT_EQ(GetValue(emoji_default), "ab");
}

TEST_F_UI(EditableViewTest,
          UnfocusedDefaultValueDoesNotOverwriteFocusedHostCursor) {
  cursor_delegate_ = CursorTrackingRenderDelegate{};
  page_->SetRenderDelegate(&cursor_delegate_);

  auto* focused_input = new InputNGView(31, page_.get());
  page_->AddChild(focused_input);
  focused_input->SetContent("hello");
  InvokeUIMethod(focused_input, "focus", {},
                 [](LynxUIMethodResult code, const clay::Value&) {
                   EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
                 });
  InvokeUIMethod(
      focused_input, "setSelectionRange",
      {{"selectionStart", clay::Value(4)}, {"selectionEnd", clay::Value(4)}},
      [](LynxUIMethodResult code, const clay::Value&) {
        EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
      });
  const bool host_tracks_cursor = cursor_delegate_.cursor_updates > 0;
  if (host_tracks_cursor) {
    ASSERT_EQ(cursor_delegate_.last_cursor_position, 4);
  }

  cursor_delegate_.cursor_updates = 0;
  cursor_delegate_.caret_updates = 0;

  auto* unfocused_input = new InputView(32, page_.get());
  page_->AddChild(unfocused_input);
  unfocused_input->SetAttribute("maxlength", clay::Value(3));
  unfocused_input->SetAttribute("default-value", clay::Value("abcdef"));
  unfocused_input->OnNodeReady();

  auto* unfocused_area = new TextAreaNGView(33, page_.get());
  page_->AddChild(unfocused_area);
  unfocused_area->SetAttribute("default-value", clay::Value("xy"));
  unfocused_area->OnNodeReady();

  EXPECT_EQ(cursor_delegate_.cursor_updates, 0);
  EXPECT_EQ(cursor_delegate_.caret_updates, 0);
  if (host_tracks_cursor) {
    EXPECT_EQ(cursor_delegate_.last_cursor_position, 4);
  }

  // Focusing the second input syncs its own cursor position to the host.
  InvokeUIMethod(unfocused_input, "focus", {},
                 [](LynxUIMethodResult code, const clay::Value&) {
                   EXPECT_EQ(code, LynxUIMethodResult::kSuccess);
                 });
  if (host_tracks_cursor) {
    EXPECT_GT(cursor_delegate_.cursor_updates, 0);
    EXPECT_EQ(cursor_delegate_.last_cursor_position, 3);
  }
}

}  // namespace clay
