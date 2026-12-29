// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_UI_SHADOW_BASE_TEXT_SHADOW_NODE_H_
#define CLAY_UI_SHADOW_BASE_TEXT_SHADOW_NODE_H_

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "clay/third_party/txt/src/txt/paragraph.h"
#include "clay/ui/component/component_constants.h"
#include "clay/ui/component/keywords.h"
#include "clay/ui/component/text/text_style.h"
#include "clay/ui/shadow/shadow_node.h"
#include "clay/ui/shadow/shadow_node_owner.h"
#include "clay/ui/shadow/vertical_align_style.h"

namespace clay {

class BaseTextShadowNode : public ShadowNode {
  enum class RichType { kNone, kBracket };

 public:
  BaseTextShadowNode(ShadowNodeOwner* owner, std::string tag, int id);
  ~BaseTextShadowNode() override;

  void OnLayout(float width, TextMeasureMode width_mode, float height,
                TextMeasureMode height_mode,
                const std::array<float, 4>& paddings,
                const std::array<float, 4>& borders) override;

  void AddChild(ShadowNode* node) override;
  void AddChild(ShadowNode* child, int index) override;

  void RemoveChild(ShadowNode* child) override;

  bool IsBaseTextShadowNode() override { return true; }

  void SetAttribute(const char* attr_c, const clay::Value& value) override;

  void SetEnableFontScaling(bool enabled);
  void SetFontSize(float font_size);
  void SetLineHeight(float line_height);
  // Not supported by the underlining layout engine.
  void SetLineSpacing(float line_spacing);
  void SetLetterSpacing(float letter_spacing);
  void SetTextAlign(TextAlignment text_align);
  void SetFontWeight(FontWeight font_weight);
  void SetFontStyle(FontStyle font_style);
  void SetFontVariations(const clay::Value& value);
  void SetFontOpticalSizing(const clay::Value& value);
  void SetTextColor(const Color& text_color);
  void SetTextBackgroundColor(const Color& color);
  void SetFontFamily(const std::string& font_family);
#if defined(OS_WIN) && defined(ENABLE_SKITY)
  bool ApplyPendingFontFamily();
#endif
  std::optional<TextDecoration> GetTextDecoration() const {
    return text_style_ ? std::nullopt : text_style_->text_decoration;
  }
  void SetTextDirection(TextDirection text_direction);
  void SetTextDecoration(const TextDecoration& text_decoration);
  void AppendTextShadow(Shadow&& text_shadow);
  void SetTextShadows(std::vector<Shadow>&& text_shadows);
  void SetTextStrokeColor(Color color);
  void SetTextStrokeWidth(double width);
  void SetTextGradient(const Gradient& gradient);
  void SetTextMaxLine(uint32_t max_lines);
  void SetTextOverflow(TextOverflow overflow);
  void SetTextEllipsis(std::u16string ellipsis);
  void SetWordBreak(WordBreak break_type);
  void SetTextSingleLineVerticalAlign(const clay::Value& value);
  void SetRichType(const std::string& type);
  bool IsBracketRichType() const { return rich_type_ == RichType::kBracket; }

  void RelayoutWhenSetFontFamily(const std::string& font_family);

  void TextLayout(LayoutContext* context) override;
  void PreLayout(PreLayoutContext* context) override;
  void ProcessChildLayout(LayoutContext* context);

  void MeasureInlineView(const MeasureConstraint& constraint);

  void AlignNativeNode(txt::Paragraph* paragraph);

  void AlignInlineViewsToOrigin();

  // Used for calculate skia paragraph line_height multiplier.
  // Retrieve the maximum line height and font size.
  void CollectMaxLineHeight(float& line_height, float& font_size);

  void SetBaselineOffset(double baseline_offset) override {
    EnsureDefaultStyle();
    text_style_->baseline_shift = -baseline_offset;
  }

  // Render-only resolved baseline shift written by the TTText vertical-align
  // seam. It is kept separate from the source `baseline_shift` attribute: at
  // PushStyle it is consumed once as a baseline-only effective style, and it
  // is cleared on an unresolved pass so a previous shift can never leak into a
  // native fallback. Source `align_type` / `line_height` / `baseline_shift` are
  // never rewritten by this path.
  void SetResolvedBaselineShift(double baseline_offset) {
    EnsureDefaultStyle();
    resolved_baseline_shift_ = static_cast<float>(-baseline_offset);
  }
  void ClearResolvedBaselineShift() { resolved_baseline_shift_.reset(); }
  const std::optional<float>& resolved_baseline_shift() const {
    return resolved_baseline_shift_;
  }

  void SetWhiteSpaceType(WhiteSpace white_space);
  void SetTextIndent(double indent);

  std::u16string GetRawText();
  // The absolute line height.
  std::optional<float> line_height_;
  std::optional<uint32_t> max_length_;

  double stroke_width_ = 0.0;
  std::optional<Color> stroke_color_;

  bool enable_auto_font_size_ = false;
  double auto_font_size_max_size_ = 0.;
  double auto_font_size_min_size_ = 0.;
  double auto_font_size_step_granularity_ = 1.;
  std::vector<double> auto_font_size_preset_sizes_;
  bool text_indent_use_percent_ = false;
  float text_indent_ = 0.f;
  TextMeasureMode width_mode_ = TextMeasureMode::kDefinite;
  void SetAttribute(KeywordID attr, const char* attr_c,
                    const clay::Value&) override;
  void CreateRawTextNodeIfNeed(std::string text);

 protected:
 private:
  void CancelPendingFontCallbacks();
  void ResetTextColorAndGradient();
#if defined(OS_WIN) && defined(ENABLE_SKITY)
  std::optional<std::string> pending_font_family_;
#endif

  std::optional<float> resolved_baseline_shift_;

  fml::WeakPtrFactory<BaseTextShadowNode> weak_factory_;
  std::string requested_font_family_;
  std::vector<uint64_t> pending_font_callback_ids_;
  RichType rich_type_ = RichType::kNone;
};

}  // namespace clay

#endif  // CLAY_UI_SHADOW_BASE_TEXT_SHADOW_NODE_H_
