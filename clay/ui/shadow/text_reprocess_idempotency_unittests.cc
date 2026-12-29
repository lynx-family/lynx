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
#include <skity/text/typeface.hpp>
#include <string>

#include "base/include/fml/thread.h"
#include "clay/fml/paths.h"
#include "clay/public/value.h"
#include "clay/testing/testing.h"
#include "clay/third_party/txt/src/tttext/paragraph_tt_text.h"
#include "clay/third_party/txt/src/txt/asset_font_manager_skity.h"
#include "clay/third_party/txt/src/txt/font_collection_skity.h"
#include "clay/third_party/txt/src/txt/typeface_font_asset_provider_skity.h"
#include "clay/ui/resource/font_collection.h"
#include "clay/ui/shadow/inline_text_shadow_node.h"
#include "clay/ui/shadow/raw_text_shadow_node.h"
#include "clay/ui/shadow/shadow_node_owner.h"
#include "clay/ui/shadow/text_render.h"
#include "clay/ui/shadow/text_shadow_node.h"
#include "clay/ui/shadow/vertical_align_style.h"
#include "third_party/googletest/googletest/include/gtest/gtest.h"

namespace clay {
namespace {

constexpr double kChildDescent = 3.0;
constexpr double kChildAscent = -6.0;

constexpr char kFixtureFontFamily[] = "FixtureRoboto";
constexpr char kFixtureFontRelPath[] =
    "lynx/clay/third_party/txt/third_party/fonts/Roboto-Bold.ttf";
// Stored middle-child shift (the negated resolved offset) for a 20px child
// against a 40px parent, measured from the checked-in Roboto-Bold.ttf metrics.
constexpr float kMiddleChildStoredShift = -3.73046875f;
// The 40px parent "x" ink height measured through the tight CAPI probe is
// 21.1328125; sub/super offsets are +/- ink_height * 0.1. The stored shift
// is the negated offset: sub +2.11328125, super -2.11328125. These only apply
// when the backend resolves real ink bounds; otherwise the alignment stays
// native and the shift is 0.
constexpr float kSubChildStoredShift = 2.11328125f;
constexpr float kSuperChildStoredShift = -2.11328125f;
constexpr float kMetricEpsilon = 0.1f;

using StyleGuard =
    std::unique_ptr<textra_style_t,
                    std::integral_constant<decltype(&textra_style_destroy),
                                           &textra_style_destroy>>;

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

std::string FixtureFontPath() {
  return fml::paths::JoinPaths({testing::GetSourcePath(), kFixtureFontRelPath});
}

// Seeds the singleton collection's default manager with the fixture typeface
// and restores the previous manager on destruction, so headless seeding does
// not leak into other tests in the same process.
class FixtureFontGuard {
 public:
  FixtureFontGuard() {
    inner_ = FontCollection::Instance()->GetFontCollection();
    original_ = inner_->GetInstalledDefaultFontManager();
    auto provider = std::make_unique<txt::TypefaceFontAssetProvider>();
    auto typeface = skity::Typeface::MakeFromFile(FixtureFontPath().c_str());
    if (!typeface) {
      return;
    }
    provider->RegisterTypeface(typeface, kFixtureFontFamily);
    inner_->SetDefaultFontManager(
        std::make_shared<txt::AssetFontManager>(std::move(provider)));
  }
  ~FixtureFontGuard() { inner_->SetDefaultFontManager(original_); }

 private:
  std::shared_ptr<txt::FontCollection> inner_;
  std::shared_ptr<skity::FontManager> original_;
};

struct ClosureTree {
  std::unique_ptr<TextShadowNode> root;
  std::unique_ptr<RawTextShadowNode> parent_raw;
  std::unique_ptr<InlineTextShadowNode> inline_node;
  std::unique_ptr<RawTextShadowNode> inline_raw;
};

ClosureTree BuildClosureTree(ShadowNodeOwner* owner) {
  ClosureTree tree;
  tree.root = std::make_unique<TextShadowNode>(owner, "root", 10);
  tree.parent_raw =
      std::make_unique<RawTextShadowNode>(owner, "parent-raw", 11);
  tree.inline_node =
      std::make_unique<InlineTextShadowNode>(owner, "inline", 12);
  tree.inline_raw =
      std::make_unique<RawTextShadowNode>(owner, "inline-raw", 13);
  tree.root->AddChild(tree.parent_raw.get());
  tree.root->AddChild(tree.inline_node.get());
  tree.inline_node->AddChild(tree.inline_raw.get());
  tree.parent_raw->SetText(u"x");
  tree.inline_raw->SetText(u"x");
  tree.root->SetFontSize(40.f);
  tree.inline_node->SetFontSize(20.f);
  tree.root->text_style_->font_family = kFixtureFontFamily;
  tree.inline_node->text_style_->font_family = kFixtureFontFamily;
  tree.root->text_style_->font_weight = FontWeight::kBold;
  tree.inline_node->text_style_->font_weight = FontWeight::kBold;
  return tree;
}

std::unique_ptr<txt::Paragraph> LayoutClosure(ClosureTree& tree, double width) {
  tree.root->CreateTextBundle();
  tree.root->ResetEndIndex();
  TextRender render(tree.root.get());
  return render.LayoutParagraph(width);
}

float ReadRunShift(textra_paragraph_t* paragraph, uint32_t index) {
  textra_style_t* raw_style = nullptr;
  if (textra_paragraph_query_style(paragraph, index, &raw_style) !=
          TEXTRA_STATUS_OK ||
      !raw_style) {
    return 0.f;
  }
  StyleGuard style(raw_style);
  float shift = 0.f;
  textra_style_get_baseline_offset(style.get(), &shift);
  return shift;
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

// The TTText seam carries its resolved offset in a render-only field. It must
// not rewrite the source `baseline_shift` / `align_type` / `line_height`, must
// reassign rather than accumulate on a later pass, and must clear on an
// unresolved pass so no stale offset leaks into native handling.
TEST_F(ReprocessIdempotencyTest,
       ResolvedBaselineShiftDoesNotRewriteSourceOrAccumulate) {
  SetAlign(*inline_text_shadow_node_, kVerticalAlignMiddle, 0.f);
  const ChildSourceStyle before = CaptureSourceStyle(*inline_text_shadow_node_);
  const std::optional<float> source_shift =
      inline_text_shadow_node_->text_style_->baseline_shift;

  inline_text_shadow_node_->SetResolvedBaselineShift(7.5);
  ASSERT_TRUE(inline_text_shadow_node_->resolved_baseline_shift().has_value());
  EXPECT_FLOAT_EQ(*inline_text_shadow_node_->resolved_baseline_shift(), -7.5f);
  EXPECT_EQ(inline_text_shadow_node_->text_style_->baseline_shift,
            source_shift);
  EXPECT_EQ(before.align_type,
            inline_text_shadow_node_->text_style_->align_type);
  EXPECT_EQ(before.line_height,
            inline_text_shadow_node_->text_style_->line_height);

  // A later pass reassigns the offset; it does not stack on the old shift.
  inline_text_shadow_node_->SetResolvedBaselineShift(-3.0);
  EXPECT_FLOAT_EQ(*inline_text_shadow_node_->resolved_baseline_shift(), 3.0f);

  // Unresolved pass: clear the resolved offset, keep the source style intact.
  inline_text_shadow_node_->ClearResolvedBaselineShift();
  EXPECT_FALSE(inline_text_shadow_node_->resolved_baseline_shift().has_value());
  EXPECT_EQ(inline_text_shadow_node_->text_style_->baseline_shift,
            source_shift);
}

// The availability bits default to false: an unset x-height or glyph slot
// must not be read as a real x-height or real ink. The legacy aggregate
// initialization keeps them false so existing backends are unchanged.
TEST_F(ReprocessIdempotencyTest,
       FontMetricsAvailabilityBitsDefaultUnavailable) {
  const FontMetrics defaults;
  EXPECT_FALSE(defaults.x_height_available);
  EXPECT_FALSE(defaults.glyph_bounds_available);

  const FontMetrics legacy = MetricsA();
  EXPECT_FALSE(legacy.x_height_available);
  EXPECT_FALSE(legacy.glyph_bounds_available);

  FontMetrics explicit_metrics = MetricsA();
  explicit_metrics.x_height_available = true;
  explicit_metrics.glyph_bounds_available = true;
  EXPECT_TRUE(explicit_metrics.x_height_available);
  EXPECT_TRUE(explicit_metrics.glyph_bounds_available);
}

txt::ParagraphTTText* TtImpl(const std::unique_ptr<txt::Paragraph>& paragraph) {
  return static_cast<txt::ParagraphTTText*>(paragraph.get());
}

// Production closure: a 40px parent run and a 20px inline middle child are laid
// out through the real TextRender::LayoutParagraph consumer (no page fixture).
// The final TTText paragraph is queried by logical character index and the
// child run's stored baseline shift is compared against the checked-in font
// metric oracle. The parent run must keep a zero shift.
TEST_F(ReprocessIdempotencyTest, RealLayoutParagraphResolvesMiddleChildOracle) {
  FixtureFontGuard fonts;
  auto tree = BuildClosureTree(owner_);
  SetAlign(*tree.inline_node, kVerticalAlignMiddle, 0.f);

  auto paragraph = LayoutClosure(tree, 1000.0);
  ASSERT_NE(paragraph, nullptr);
  ASSERT_GT(paragraph->GetHeight(), 0.0);
  auto* tt = TtImpl(paragraph);

  uint32_t char_count = 0;
  ASSERT_EQ(textra_paragraph_get_char_count(tt->paragraph_.get(), &char_count),
            TEXTRA_STATUS_OK);
  ASSERT_EQ(char_count, 2u);

  EXPECT_FLOAT_EQ(ReadRunShift(tt->paragraph_.get(), 0), 0.f);
  EXPECT_NEAR(ReadRunShift(tt->paragraph_.get(), 1), kMiddleChildStoredShift,
              kMetricEpsilon);
}

// Real-paragraph sub/super resolved from the parent "x" tight ink probe. On a
// backend that cannot resolve ink the child stays native (nullopt, shift 0).
TEST_F(ReprocessIdempotencyTest,
       RealLayoutParagraphResolvesSubSuperChildOracle) {
  FixtureFontGuard fonts;
  auto tree = BuildClosureTree(owner_);

  SetAlign(*tree.inline_node, kVerticalAlignSub, 0.f);
  auto sub = LayoutClosure(tree, 1000.0);
  ASSERT_NE(sub, nullptr);
  auto* sub_tt = TtImpl(sub);
  if (tree.inline_node->resolved_baseline_shift().has_value()) {
    EXPECT_NEAR(ReadRunShift(sub_tt->paragraph_.get(), 1), kSubChildStoredShift,
                kMetricEpsilon);
  } else {
    EXPECT_FLOAT_EQ(ReadRunShift(sub_tt->paragraph_.get(), 1), 0.f);
  }

  SetAlign(*tree.inline_node, kVerticalAlignSuper, 0.f);
  auto super = LayoutClosure(tree, 1000.0);
  ASSERT_NE(super, nullptr);
  auto* super_tt = TtImpl(super);
  if (tree.inline_node->resolved_baseline_shift().has_value()) {
    EXPECT_NEAR(ReadRunShift(super_tt->paragraph_.get(), 1),
                kSuperChildStoredShift, kMetricEpsilon);
  } else {
    EXPECT_FLOAT_EQ(ReadRunShift(super_tt->paragraph_.get(), 1), 0.f);
  }
}

// Repeated, narrowed and widened layouts must reproduce the same resolved
// shift; a second pass neither accumulates nor rewrites the source style.
TEST_F(ReprocessIdempotencyTest, RepeatedAndResizedLayoutKeepsResolvedShift) {
  FixtureFontGuard fonts;
  auto tree = BuildClosureTree(owner_);
  SetAlign(*tree.inline_node, kVerticalAlignMiddle, 0.f);

  auto wide = LayoutClosure(tree, 1000.0);
  const float first = ReadRunShift(TtImpl(wide)->paragraph_.get(), 1);
  EXPECT_NEAR(first, kMiddleChildStoredShift, kMetricEpsilon);

  auto repeat = LayoutClosure(tree, 1000.0);
  EXPECT_NEAR(ReadRunShift(TtImpl(repeat)->paragraph_.get(), 1), first,
              kMetricEpsilon);

  auto narrow = LayoutClosure(tree, 240.0);
  EXPECT_NEAR(ReadRunShift(TtImpl(narrow)->paragraph_.get(), 1), first,
              kMetricEpsilon);

  auto wide_again = LayoutClosure(tree, 1000.0);
  EXPECT_NEAR(ReadRunShift(TtImpl(wide_again)->paragraph_.get(), 1), first,
              kMetricEpsilon);
}

// After a resolved middle pass, switching to a length alignment replaces the
// resolved shift with the length's own offset; the stale middle shift must
// neither be retained nor accumulated, and the source align_type /
// line_height stay untouched. A backend that cannot resolve glyph ink keeps
// native handling, covered by RtlGlyphAlignmentKeepsNative.
TEST_F(ReprocessIdempotencyTest, FallbackClearsStaleResolvedShift) {
  FixtureFontGuard fonts;
  auto tree = BuildClosureTree(owner_);
  SetAlign(*tree.inline_node, kVerticalAlignMiddle, 0.f);
  const ChildSourceStyle before = CaptureSourceStyle(*tree.inline_node);

  auto middle = LayoutClosure(tree, 1000.0);
  EXPECT_NEAR(ReadRunShift(TtImpl(middle)->paragraph_.get(), 1),
              kMiddleChildStoredShift, kMetricEpsilon);

  SetAlign(*tree.inline_node, kVerticalAlignLength, 5.f);
  auto length = LayoutClosure(tree, 1000.0);
  // The length shift replaces the middle shift; an accumulating implementation
  // would stack -5 on top of the stored middle shift.
  EXPECT_NEAR(ReadRunShift(TtImpl(length)->paragraph_.get(), 1), -5.f,
              kMetricEpsilon);
  EXPECT_EQ(before.line_height, tree.inline_node->text_style_->line_height);
}

// A RTL paragraph keeps glyph-dependent alignment on the native path: no
// resolved ink slot is produced and the child carries no stale shift.
TEST_F(ReprocessIdempotencyTest, RtlGlyphAlignmentKeepsNative) {
  FixtureFontGuard fonts;
  auto tree = BuildClosureTree(owner_);
  tree.root->SetTextDirection(TextDirection::kRtl);
  SetAlign(*tree.inline_node, kVerticalAlignSub, 0.f);

  auto paragraph = LayoutClosure(tree, 1000.0);
  ASSERT_NE(paragraph, nullptr);
  EXPECT_FALSE(tree.inline_node->resolved_baseline_shift().has_value());
  EXPECT_FLOAT_EQ(ReadRunShift(TtImpl(paragraph)->paragraph_.get(), 1), 0.f);
}

}  // namespace clay
