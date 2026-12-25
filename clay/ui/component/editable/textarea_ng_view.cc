// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/ui/component/editable/textarea_ng_view.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <string>
#include <utility>

#include "clay/ui/common/attribute_utils.h"
#include "clay/ui/component/css_property.h"
#include "clay/ui/component/editable/editable_view.h"
#include "clay/ui/gesture/tap_gesture_recognizer.h"
#include "clay/ui/rendering/render_container.h"
#include "clay/ui/shadow/editable_shadow_node.h"

namespace clay {
namespace {
class TextAreaNGScrollWrapper : public ScrollWrapper {
 public:
  TextAreaNGScrollWrapper(int id, ScrollDirection direction,
                          PageView* page_view)
      : ScrollWrapper(id, direction, page_view) {
    SetRepaintBoundary(false);
  }

  bool IsLayoutRootCandidate() const override { return false; }
};

LYNX_UI_METHOD_BEGIN(TextAreaNGView) {
  LYNX_UI_METHOD(TextAreaNGView, setValue);
  LYNX_UI_METHOD(TextAreaNGView, getValue);
  LYNX_UI_METHOD(TextAreaNGView, blur);
  LYNX_UI_METHOD(TextAreaNGView, focus);
  LYNX_UI_METHOD(TextAreaNGView, setSelectionRange);
}
LYNX_UI_METHOD_END(TextAreaNGView);
}  // namespace

TextAreaNGView::TextAreaNGView(int id, PageView* page_view)
    : WithTypeInfo(id, "textarea-ng", std::make_unique<RenderContainer>(),
                   page_view) {
  editable_view_ = new EditableView(-1, id, "editable", page_view, true, false);
  editable_view_->SetKeyboardAction(KeyboardAction::kMultiLine);
  editable_view_->SetFocusable(true);
  editable_view_->SetMaxLines(std::numeric_limits<uint32_t>::max());
  editable_scroll_wrapper_ =
      new TextAreaNGScrollWrapper(-1, ScrollDirection::kVertical, page_view);
  editable_scroll_ = editable_scroll_wrapper_->GetScrollView();
  editable_scroll_wrapper_->SetOverflow(CSSProperty::OVERFLOW_HIDDEN);
  BaseView::AddChild(editable_scroll_wrapper_);
  editable_scroll_->BaseView::AddChild(editable_view_);
  ResetGestureRecognizers();

#if !defined(OS_ANDROID) && !defined(OS_IOS) && !defined(OS_HARMONY)
  SetCursor({"text"});
#endif
}

TextAreaNGView::~TextAreaNGView() = default;

void TextAreaNGView::OnDestroy() {
  DestroyAllChildren();
  editable_view_ = nullptr;
  editable_scroll_wrapper_ = nullptr;
  editable_scroll_ = nullptr;
}

void TextAreaNGView::SetAttribute(const char* attr_c,
                                  const clay::Value& value) {
  auto kw = GetKeywordID(attr_c);
  if (kw == KeywordID::kLineSpacing) {
    editable_view_->SetLineSpacing(attribute_utils::GetDouble(value));
  } else if (kw == KeywordID::kLineHeight) {
    editable_view_->SetTextAreaLineHeight(attribute_utils::GetDouble(value));
  } else if (kw == KeywordID::kEnableScrollBar) {
    editable_scroll_wrapper_->SetScrollbarEnabled(
        attribute_utils::GetBool(value));
  } else if (editable_view_->MatchNGAttrSettings(kw)) {
    editable_view_->SetAttribute(attr_c, value);
  } else {
    BaseView::SetAttribute(attr_c, value);
  }
}

void TextAreaNGView::OnNodeReady() {
  BaseView::OnNodeReady();
  if (editable_view_) {
    editable_view_->OnNodeReady();
  }
}

void TextAreaNGView::OnLayout(LayoutContext* context) {
  editable_scroll_wrapper_->SetX(ContentInsetLeft());
  editable_scroll_wrapper_->SetY(ContentInsetTop());
  editable_scroll_wrapper_->SetWidth(ContentWidth());
  editable_scroll_wrapper_->SetHeight(ContentHeight());
  editable_view_->SetWidth(ContentWidth());
  BaseView::OnLayout(context);
  editable_view_->SetHeight(
      std::max(ContentHeight(), editable_view_->EstimateHeightWithMaxLines()));
  auto node =
      static_cast<EditableShadowNode*>(page_view()->GetShadowNodeById(id()));
  if (node) {
    node->SetTextHeight(editable_view_->GetParagraph()->GetHeight());
  }
  page_view()->PostUIMethodTask([weak_ptr = GetWeakPtr()] {
    if (weak_ptr) {
      auto editable_text_view = static_cast<TextAreaNGView*>(weak_ptr.get());
      editable_text_view->ScheduleCaretOnScreen();
    }
  });
}

void TextAreaNGView::Measure(const MeasureConstraint& constraint,
                             MeasureResult& result) {
  editable_view_->Measure(constraint, result);
}

void TextAreaNGView::SetBound(float left, float top, float width,
                              float height) {
  BaseView::SetBound(left, top, width, height);
  editable_scroll_wrapper_->SetBound(ContentInsetLeft(), ContentInsetTop(),
                                     ContentWidth(), ContentHeight());
  editable_view_->SetHeight(
      std::max(ContentHeight(), editable_view_->EstimateHeightWithMaxLines()));
  editable_view_->SetWidth(ContentWidth());
}

void TextAreaNGView::SetPaddings(float left, float top, float right,
                                 float bottom) {
  BaseView::SetPaddings(left, top, right, bottom);
  // Padding may change after SetBound without resizing the textarea.
  if (editable_scroll_wrapper_->GetBounds() !=
      FloatRect(ContentInsetLeft(), ContentInsetTop(), ContentWidth(),
                ContentHeight())) {
    MarkNeedsLayout();
  }
}

void TextAreaNGView::SetOverflow(int overflow) {
  BaseView::SetOverflow(overflow);
  if (editable_scroll_wrapper_) {
    editable_scroll_wrapper_->SetOverflow(CSSProperty::OVERFLOW_HIDDEN);
  }
}

void TextAreaNGView::ScheduleCaretOnScreen() {
  FloatRect wrapped = editable_view_->ComputeCaretRect();
  FloatRect current = {0, 0, ContentWidth(), ContentHeight()};
  FloatPoint scroll_offset = editable_scroll_->GetScrollOffset();
  current.MoveBy(scroll_offset);
  FloatPoint offset;
  offset.MoveBy(scroll_offset);
  if (wrapped.y() < current.y()) {
    offset.Move(0.f, wrapped.y() - current.y());
  } else if (wrapped.MaxY() > current.MaxY()) {
    offset.Move(0.f, wrapped.MaxY() - current.MaxY());
  }
  editable_scroll_->ScrollTo(false, offset.y());
}

void TextAreaNGView::ResetGestureRecognizers() {
  RemoveGestureRecognizer(tap_recognizer_);
  std::unique_ptr<TapGestureRecognizer> tap_recognizer =
      std::make_unique<TapGestureRecognizer>(page_view()->gesture_manager());
  tap_recognizer_ = tap_recognizer.get();
  tap_recognizer->SetTapUpCallback(
      [this](auto&& PH1) { OnGestureTap(std::forward<decltype(PH1)>(PH1)); });
  AddGestureRecognizer(std::move(tap_recognizer));
}

void TextAreaNGView::OnGestureTap(const PointerEvent& pointer) {
  editable_view_->OnGestureTap(pointer);
}

void TextAreaNGView::setValue(const LynxModuleValues& args,
                              const LynxUIMethodCallback& callback) {
  editable_view_->setValue(args, callback);
}

void TextAreaNGView::blur(const LynxModuleValues& args,
                          const LynxUIMethodCallback& callback) {
  editable_view_->blur(args, callback);
}

void TextAreaNGView::focus(const LynxModuleValues& args,
                           const LynxUIMethodCallback& callback) {
  editable_view_->focus(args, callback);
}

void TextAreaNGView::setSelectionRange(const LynxModuleValues& args,
                                       const LynxUIMethodCallback& callback) {
  editable_view_->setSelectionRange(args, callback);
}

void TextAreaNGView::getValue(const LynxModuleValues& args,
                              const LynxUIMethodCallback& callback) {
  editable_view_->getValue(args, callback);
}

};  // namespace clay
