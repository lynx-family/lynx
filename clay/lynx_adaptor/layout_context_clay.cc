// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/lynx_adaptor/layout_context_clay.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/include/string/string_utils.h"
#include "base/trace/native/trace_event.h"
#include "clay/lynx_adaptor/clay_value.h"
#include "clay/lynx_adaptor/platform_extra_bundle_clay.h"
#include "clay/lynx_adaptor/platform_node_tag_resolver.h"
#include "clay/lynx_adaptor/prop_bundle_impl.h"
#include "clay/ui/common/measure_constraint.h"
#include "core/base/trace/trace_event_def.h"

namespace {

std::string_view TrimFontDelimiter(std::string_view value, char delimiter) {
  while (!value.empty() && value.front() == delimiter) {
    value.remove_prefix(1);
  }
  while (!value.empty() && value.back() == delimiter) {
    value.remove_suffix(1);
  }
  return value;
}

void AppendFontSource(std::vector<std::string>& urls, std::string_view token) {
  auto value = TrimFontDelimiter(token, ' ');
  constexpr std::string_view kUrl = "url(", kLocal = "local(";
  bool local = value.find(kUrl) == std::string_view::npos;
  if (local && value.find(kLocal) == std::string_view::npos) {
    urls.emplace_back(token);
    return;
  }
  value.remove_prefix(local ? kLocal.size() : kUrl.size());
  auto close = value.find(')');
  if (close != std::string_view::npos) {
    value = TrimFontDelimiter(value.substr(0, close), '"');
    value = TrimFontDelimiter(value, '\'');
  }
  if (local) {
    urls.emplace_back("asset://lynx-fonts/").append(value);
  } else {
    urls.emplace_back(value);
  }
}

std::vector<std::string> ParseFontFaceSrcAttr(std::string_view src) {
  std::vector<std::string> urls;
  for (size_t start = 0; start < src.size();) {
    auto end = src.find(',', start);
    // A comma inside a URL (including a data URI) belongs to the source.
    while (end != src.npos && end > 1 && src[end - 1] != ')') {
      end = src.find(',', end + 1);
    }
    if (end == src.npos) {
      auto last = src.find_last_not_of(';');
      auto tail = src.substr(start);
      if (last != src.npos && last >= start) {
        tail = tail.substr(0, last - start + 1);
      }
      AppendFontSource(urls, tail);
      break;
    }
    if (end > start) {
      AppendFontSource(urls, src.substr(start, end - start));
    }
    start = end + 1;
  }
  return urls;
}

}  // namespace

namespace lynx {
namespace tasm {

class MeasureFuncImpl : public MeasureFunc {
 public:
  MeasureFuncImpl(LayoutContextClay* context, int sign)
      : context_(context), sign_(sign) {}

  LayoutResult Measure(float width, int32_t width_mode, float height,
                       int32_t height_mode, bool final_measure) override {
    LayoutResult result =
        context_->MeasureImpl(sign_, width, width_mode, height, height_mode);
    return result;
  }
  void Alignment() override { context_->AlignmentImpl(sign_); }

 private:
  LayoutContextClay* context_ = nullptr;
  int sign_ = -1;
};

LayoutContextClay::LayoutContextClay(clay::ViewContext* view_context)
    : view_context_(view_context) {
  view_context_->SetLayoutDelegate(this);
}

LayoutContextClay::~LayoutContextClay() {
  if (view_context_->GetLayoutDelegate() == this) {
    view_context_->SetLayoutDelegate(nullptr);
  }
}

void LayoutContextClay::SetLayoutNodeManager(
    LayoutNodeManager* layout_node_manager) {
  layout_node_manager_ = layout_node_manager;
}

int LayoutContextClay::CreateLayoutNode(int id, const std::string& tag,
                                        PropBundle* painting_data,
                                        bool allow_inline) {
  auto resolved_tag = ResolveClayPlatformNodeTag(tag, painting_data);
  TRACE_EVENT("clay", CLAY_LAYOUT_CONTEXT_CREATE_LAYOUT_NODE, "id", id, "tag",
              resolved_tag.c_str());
  auto node = view_context_->CreateShadowNode(id, resolved_tag, allow_inline);
  int rule = 0;
  if (node) {
    bool measurable = node->GetMeasurable() || node->GetCustomMeasurable();
    rule = 0x2 | (measurable ? 0x1 : 0x0);
  }

  if (rule & 0x2) {    // is_shadow_node
    if (rule & 0x1) {  // is_measurable
      layout_node_manager_->SetMeasureFunc(
          id, std::make_unique<MeasureFuncImpl>(this, id));
    }
    // update props
    SetAttribute(id, painting_data);
    if (rule & 0x1) {
      return LayoutNodeType::CUSTOM;
    }
    if (node && node->IsVirtual()) {
      return LayoutNodeType::VIRTUAL | LayoutNodeType::CUSTOM;
    }
    return LayoutNodeType::CUSTOM;
  } else if (allow_inline) {
    // update props
    SetAttribute(id, painting_data);
    return LayoutNodeType::INLINE;
  }
  // Set type in LayoutContext::CreateLayoutNodeSync
  return LayoutNodeType::COMMON;
}

void LayoutContextClay::UpdateLayoutNode(int id, PropBundle* painting_data) {
  SetAttribute(id, painting_data);
}

void LayoutContextClay::OnLayoutBefore(int id) {}

void LayoutContextClay::InsertLayoutNode(int parent, int child, int index) {
  view_context_->AddShadowNode(child, parent, index);
}

void LayoutContextClay::RemoveLayoutNode(int parent, int child, int index) {
  view_context_->RemoveShadowNode(child);
}

void LayoutContextClay::OnLayout(int id, float left, float top, float width,
                                 float height,
                                 const std::array<float, 4>& paddings,
                                 const std::array<float, 4>& borders) {
  std::array<float, 4> rounded_paddings;
  std::array<float, 4> rounded_borders;
  rounded_paddings[0] = std::roundf(paddings[0]);
  rounded_paddings[1] = std::roundf(paddings[1]);
  rounded_paddings[2] = std::roundf(paddings[2]);
  rounded_paddings[3] = std::roundf(paddings[3]);
  rounded_borders[0] = std::roundf(borders[0]);
  rounded_borders[1] = std::roundf(borders[1]);
  rounded_borders[2] = std::roundf(borders[2]);
  rounded_borders[3] = std::roundf(borders[3]);
  view_context_->OnLayout(id, std::roundf(width), clay::MeasureMode::kDefinite,
                          std::roundf(height), clay::MeasureMode::kDefinite,
                          rounded_paddings, rounded_borders);
}

void LayoutContextClay::UpdateRootSize(float width, float height) {
  if (width == 0 || height == 0) {
    return;
  }
  view_context_->UpdateRootSize(width, height);
}

void LayoutContextClay::DestroyLayoutNodes(const std::unordered_set<int>& ids) {
  if (view_context_->GetLayoutDelegate() != this) {
    return;
  }
  for (auto& child : ids) {
    view_context_->RemoveShadowNode(child);
  }
  for (auto& child : ids) {
    view_context_->DestroyShadowNode(child);
  }
}

void LayoutContextClay::Destroy() {
  // A newer layout context may already own the reused shadow nodes.
  if (view_context_->GetLayoutDelegate() == this) {
    view_context_->DestroyAllShadowNode();
  }
}

std::unique_ptr<PlatformExtraBundle> LayoutContextClay::GetPlatformExtraBundle(
    int32_t id) {
  auto const& bundle = view_context_->GetTextBundle(id);
  if (bundle == nullptr) {
    return nullptr;
  }
  return std::make_unique<PlatformExtraBundleClay>(id, nullptr,
                                                   std::move(bundle));
}

void LayoutContextClay::SetFontFaces(const CSSFontFaceRuleMap& fontfaces) {
  for (const auto& [font_family, tokens] : fontfaces) {
    if (tokens.empty()) {
      continue;
    }
    const auto& properties = tokens.front()->second;
    auto src_property = properties.find("src");
    if (src_property == properties.end()) {
      continue;
    }

    view_context_->SetFontFace(font_family.c_str(),
                               ParseFontFaceSrcAttr(src_property->second));
  }
}

LayoutResult LayoutContextClay::MeasureImpl(int sign, float width,
                                            int width_mode, float height,
                                            int height_mode) {
  float out_width = 0.f;
  float out_height = 0.f;
  float out_baseline = 0.f;
  view_context_->TextMeasure(
      sign, width, static_cast<clay::MeasureMode>(width_mode), height,
      static_cast<clay::MeasureMode>(height_mode), out_width, out_height);
  out_baseline = view_context_->GetBaseline(sign);
  return LayoutResult{out_width, out_height, out_baseline};
}

void LayoutContextClay::AlignmentImpl(int sign) {
  view_context_->Alignment(sign);
}

void LayoutContextClay::ScheduleLayout() {
  if (has_pending_layout_) {
    view_context_->ScheduleLayout();
    has_pending_layout_ = false;
  }
}

void LayoutContextClay::OnTriggerLayout() {
  layout_proxy_->TriggerLayout();
  has_pending_layout_ = true;
}

void LayoutContextClay::SetAttribute(int sign, PropBundle* attributes) {
  auto pda = static_cast<PropBundleImpl*>(attributes);

  for (auto& event : pda->event_handlers()) {
    view_context_->AddShadowNodeEventProp(sign, event.c_str());
  }

  if (!pda || pda->map().empty()) {
    return;
  }
  auto& map = pda->mutable_map();
  auto iter = map.begin();
  for (; iter != map.end(); iter++) {
    view_context_->SetShadowNodeAttribute(sign, iter->first.c_str(),
                                          iter->second);
  }
}

void LayoutContextClay::OnMarkDirty(int32_t id) {
  layout_node_manager_->MarkDirtyAndRequestLayout(id);
}

void LayoutContextClay::OnAlignNativeNode(int32_t id, float offset_top,
                                          float offset_left) {
  layout_node_manager_->AlignmentByPlatform(id, offset_top, offset_left);
}

ClayMeasureOutput LayoutContextClay::OnMeasureNativeNode(
    int32_t id, float width, int width_mode, float height, int height_mode) {
  auto size = layout_node_manager_->UpdateMeasureByPlatform(
      id, width, width_mode, height, height_mode, true);
  return {size.width_, size.height_, size.baseline_};
}

ClayLayoutStyles LayoutContextClay::OnGetLayoutStyles(int32_t id) {
  ClayLayoutStyles result;
  result.padding_left =
      static_cast<int>(layout_node_manager_->GetPaddingLeft(id));
  result.padding_top =
      static_cast<int>(layout_node_manager_->GetPaddingTop(id));
  result.padding_right =
      static_cast<int>(layout_node_manager_->GetPaddingRight(id));
  result.padding_bottom =
      static_cast<int>(layout_node_manager_->GetPaddingBottom(id));
  result.margin_left =
      static_cast<int>(layout_node_manager_->GetMarginLeft(id));
  result.margin_top = static_cast<int>(layout_node_manager_->GetMarginTop(id));
  result.margin_right =
      static_cast<int>(layout_node_manager_->GetMarginRight(id));
  result.margin_bottom =
      static_cast<int>(layout_node_manager_->GetMarginBottom(id));

  result.width = layout_node_manager_->GetWidth(id);
  result.height = layout_node_manager_->GetHeight(id);

  return result;
}

}  // namespace tasm
}  // namespace lynx
