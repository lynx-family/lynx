// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "platform/harmony/lynx_harmony/src/main/cpp/shadow_node/text_pre_measure.h"

#include "base/include/no_destructor.h"
#include "core/base/threading/task_runner_manufactor.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/text/paragraph_builder_harmony.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/text/style_harmony.h"

namespace lynx {
namespace tasm {
namespace harmony {

namespace {

// Text nodes measured before the layout thread has anything to overlap with.
constexpr size_t kSkippedNodesPerLayout = 16;

// More collections mean less waiting between paragraphs and more memory.
constexpr size_t kFontCollectionCount = 4;

void WarmUpFontCollection(std::shared_ptr<FontCollectionHarmony> fc) {
  ParagraphStyleHarmony paragraph_style;
  TextStyleHarmony text_style;
  ParagraphBuilderHarmony builder(&paragraph_style, fc.get());
  builder.Reset();
  builder.PushTextStyle(text_style);
  builder.AddText("Text pre-measure warm-up 0123");
  builder.PopTextStyle();
  auto paragraph = builder.CreateParagraph(fc, 0);
  if (paragraph) {
    paragraph->Layout(300.f);
  }
}

}  // namespace

TextPreMeasure& TextPreMeasure::Instance() {
  static base::NoDestructor<TextPreMeasure> instance;
  return *instance;
}

TextPreMeasure::TextPreMeasure() {
  for (size_t i = 0; i < kFontCollectionCount; ++i) {
    font_collections_.emplace_back(
        std::make_shared<FontCollectionHarmony>(false));
  }
}

void TextPreMeasure::WarmUp() {
  std::call_once(warm_up_once_, [this] {
    for (const auto& fc : font_collections_) {
      base::TaskRunnerManufactor::PostTaskToConcurrentLoop(
          [fc]() mutable { WarmUpFontCollection(fc); },
          base::ConcurrentTaskType::HIGH_PRIORITY);
    }
  });
}

void TextPreMeasure::BeginLayout() { nodes_this_layout_ = 0; }

bool TextPreMeasure::NextFontCollection(size_t& index) {
  if (nodes_this_layout_++ < kSkippedNodesPerLayout) {
    return false;
  }
  index = round_robin_++ % font_collections_.size();
  return true;
}

const std::shared_ptr<FontCollectionHarmony>& TextPreMeasure::FontCollection(
    size_t index) const {
  return font_collections_[index];
}

void TextPreMeasure::Post(std::function<void()> job) {
  base::TaskRunnerManufactor::PostTaskToConcurrentLoop(
      std::move(job), base::ConcurrentTaskType::HIGH_PRIORITY);
}

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx
