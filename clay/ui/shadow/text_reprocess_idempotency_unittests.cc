// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
//
// Regression gate for the vertical-align reprocess path. The historical
// reprocess patch rewrote child align_type / line_height / baseline_shift.
// Repeated layout (same tree, changed width, or updated style) must neither
// accumulate the baseline offset nor irreversibly rewrite the child source
// style. These tests lock the node-level write contract that the TTText
// reprocess consumer must preserve; they exercise the existing
// CalculateBaselineOffset / SetBaselineOffset seam without a laid-out
// paragraph or a page fixture.
//
// The signed-shift oracle is a three-pass round trip A -> B -> A: after a
// second pass over different metrics, returning to the first metrics must
// reproduce the first pass's shift exactly. A pass that accumulated the
// previous shift on top would fail this round-trip equality.

#include <memory>
#include <optional>
#include <string>

#include "base/include/fml/thread.h"
#include "clay/public/value.h"
#include "clay/ui/shadow/inline_text_shadow_node.h"
#include "clay/ui/shadow/shadow_node_owner.h"
#include "clay/ui/shadow/text_shadow_node.h"
#include "clay/ui/shadow/vertical_align_style.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {
namespace {

constexpr double kChildDescent = 3.0;
constexpr double kChildAscent = -6.0;

FontMetrics MetricsA() {
  return FontMetrics{/* ascent */ -8.0,
                     /* descent */ 2.0,
                     /* x_height */ 4.0f,
                     /* line_height */ 12.0f,
                     /* top */ -10.0f,
                     /* bottom */ 3.0f,
                     /* glyph_top */ -7.0f,
                     /* glyph_bottom */ 2.0f};
}

FontMetrics MetricsB() {
  FontMetrics metrics = MetricsA();
  metrics.x_height = 3.2f;
  metrics.line_height = 11.f;
  metrics.glyph_top = -6.2f;
  metrics.glyph_bottom = 2.6f;
  return metrics;
}

// Reproduce the reprocess write path: compute the offset from the parent
// metrics, then apply it through the node's single-arg baseline offset setter.
double ApplyReprocessPass(InlineTextShadowNode& node,
                          const FontMetrics& metrics) {
  const double offset =
      node.CalculateBaselineOffset(metrics, kChildDescent, kChildAscent);
  node.SetBaselineOffset(offset);
  return offset;
}

float CurrentShift(const InlineTextShadowNode& node) {
  return *node.text_style_->baseline_shift;
}

struct ChildSourceStyle {
  std::optional<VerticalAlignType> align_type;
  std::optional<float> line_height;
};

ChildSourceStyle CaptureSourceStyle(const InlineTextShadowNode& node) {
  ChildSourceStyle snapshot;
  if (node.text_style_) {
    snapshot.align_type = node.text_style_->align_type;
    snapshot.line_height = node.text_style_->line_height;
  }
  return snapshot;
}

// Populate both the vertical_align_ routing and the source align_type, the
// same way the attribute-driven layout path does.
void SetAlign(InlineTextShadowNode& node, VerticalAlignType type,
              float length) {
  clay::Value::Array value;
  value.emplace_back(static_cast<int>(type));
  value.emplace_back(length);
  node.SetAttribute("vertical-align", clay::Value(std::move(value)));
}

}  // namespace

class ReprocessIdempotencyTest : public ::testing::Test {
 protected:
  void SetUp() override {
    thread_ = std::make_unique<fml::Thread>("reprocess-test");
    owner_ = new ShadowNodeOwner(thread_->GetTaskRunner());
    text_shadow_node_ =
        std::make_unique<TextShadowNode>(owner_, std::string("text"), -1);
    inline_text_shadow_node_ = std::make_unique<InlineTextShadowNode>(
        owner_, std::string("inline-text"), -1);
    text_shadow_node_->AddChild(inline_text_shadow_node_.get());
  }

  void TearDown() override {
    inline_text_shadow_node_.reset();
    text_shadow_node_.reset();
    delete owner_;
    owner_ = nullptr;
    thread_.reset();
  }

  std::unique_ptr<fml::Thread> thread_;
  ShadowNodeOwner* owner_ = nullptr;
  std::unique_ptr<TextShadowNode> text_shadow_node_;
  std::unique_ptr<InlineTextShadowNode> inline_text_shadow_node_;
};

// Scenario 1: the same tree is laid out twice. The second reprocess pass must
// assign the same offset again, not add to the previous one, and must leave
// align_type / line_height untouched.
TEST_F(ReprocessIdempotencyTest, RepeatLayoutDoesNotAccumulateOffset) {
  SetAlign(*inline_text_shadow_node_, kVerticalAlignMiddle, 0.f);
  const ChildSourceStyle before = CaptureSourceStyle(*inline_text_shadow_node_);

  const FontMetrics metrics = MetricsA();
  const double expected_offset =
      inline_text_shadow_node_->CalculateBaselineOffset(metrics, kChildDescent,
                                                        kChildAscent);

  ApplyReprocessPass(*inline_text_shadow_node_, metrics);
  const float shift_round_one = CurrentShift(*inline_text_shadow_node_);

  ApplyReprocessPass(*inline_text_shadow_node_, metrics);
  const float shift_round_two = CurrentShift(*inline_text_shadow_node_);

  EXPECT_EQ(before.align_type,
            inline_text_shadow_node_->text_style_->align_type);
  EXPECT_EQ(before.line_height,
            inline_text_shadow_node_->text_style_->line_height);
  // Shift is the negated offset; the second pass reproduces the first exactly.
  EXPECT_DOUBLE_EQ(shift_round_one, -static_cast<float>(expected_offset));
  EXPECT_DOUBLE_EQ(shift_round_two, shift_round_one);
  EXPECT_DOUBLE_EQ(shift_round_two, -static_cast<float>(expected_offset));
}

// Scenario 2: layout at a wider width, then a narrower width, then the wide
// metrics again. The narrow pass recomputes its own offset; the final A pass
// must reproduce the first A pass's shift (A -> B -> A round trip), and the
// narrow pass must be a single assignment, not the previous shift stacked on
// the new offset. The child source style stays intact.
TEST_F(ReprocessIdempotencyTest,
       WidthChangeRoundTripsOffsetWithoutAccumulation) {
  SetAlign(*inline_text_shadow_node_, kVerticalAlignMiddle, 0.f);
  const ChildSourceStyle before = CaptureSourceStyle(*inline_text_shadow_node_);

  const FontMetrics metrics_a = MetricsA();
  const FontMetrics metrics_b = MetricsB();

  const double expected_a = inline_text_shadow_node_->CalculateBaselineOffset(
      metrics_a, kChildDescent, kChildAscent);
  const double expected_b = inline_text_shadow_node_->CalculateBaselineOffset(
      metrics_b, kChildDescent, kChildAscent);

  ApplyReprocessPass(*inline_text_shadow_node_, metrics_a);
  const float shift_a_one = CurrentShift(*inline_text_shadow_node_);

  ApplyReprocessPass(*inline_text_shadow_node_, metrics_b);
  const float shift_b = CurrentShift(*inline_text_shadow_node_);

  ApplyReprocessPass(*inline_text_shadow_node_, metrics_a);
  const float shift_a_two = CurrentShift(*inline_text_shadow_node_);

  EXPECT_EQ(before.align_type,
            inline_text_shadow_node_->text_style_->align_type);
  EXPECT_EQ(before.line_height,
            inline_text_shadow_node_->text_style_->line_height);

  EXPECT_DOUBLE_EQ(shift_a_one, -static_cast<float>(expected_a));
  EXPECT_DOUBLE_EQ(shift_b, -static_cast<float>(expected_b));
  // Round trip: returning to A reproduces the first A shift exactly.
  EXPECT_DOUBLE_EQ(shift_a_two, shift_a_one);
  EXPECT_DOUBLE_EQ(shift_a_two, -static_cast<float>(expected_a));

  // An accumulating implementation would stack the previous shift on top of
  // the newly computed offset: shift_b == shift_a_one - expected_b. The narrow
  // pass must not do that.
  EXPECT_NE(shift_b, shift_a_one - static_cast<float>(expected_b));
}

// Scenario 3: a parent style update between passes. Parent line-height changes
// must not overwrite the child's align_type / line_height, and the baseline
// shift must still reflect the current recomputed offset.
TEST_F(ReprocessIdempotencyTest, StyleUpdateDoesNotRewriteChildSourceStyle) {
  SetAlign(*inline_text_shadow_node_, kVerticalAlignTop, 0.f);
  inline_text_shadow_node_->SetLineHeight(18.f);
  const ChildSourceStyle before = CaptureSourceStyle(*inline_text_shadow_node_);

  const FontMetrics metrics = MetricsA();
  ApplyReprocessPass(*inline_text_shadow_node_, metrics);

  text_shadow_node_->SetLineHeight(22.f);
  ApplyReprocessPass(*inline_text_shadow_node_, metrics);

  EXPECT_EQ(before.align_type,
            inline_text_shadow_node_->text_style_->align_type);
  EXPECT_EQ(before.line_height,
            inline_text_shadow_node_->text_style_->line_height);
  EXPECT_TRUE(
      inline_text_shadow_node_->text_style_->baseline_shift.has_value());
}

}  // namespace clay
