// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/ui/component/page_state.h"

#include <utility>

#include "base/include/fml/time/time_delta.h"
#include "clay/fml/logging.h"
#include "clay/gfx/animation/keyframe.h"
#include "clay/gfx/geometry/box_shadow_operations.h"
#include "clay/gfx/geometry/filter_operations.h"
#include "clay/ui/component/base_view.h"
#include "clay/ui/component/keywords.h"

namespace clay {

#define DEBUG_KEYFRAMES 0

void PageState::SetExposureProps(int freq, bool exposure_ui_margin_enabled) {
  if (freq > 0) {
    page_config_.exposure_frequency = freq;
  }
  page_config_.exposure_ui_margin_enabled = exposure_ui_margin_enabled;
}

void PageState::SendGlobalExposureEvent() {
  if (event_delegate_) {
    if (!exposure_batch_.events.empty()) {
      event_delegate_->OnSendGlobalEvent("exposure",
                                         exposure_batch_.TakeEvents());
    }
    if (!disexposure_batch_.events.empty()) {
      event_delegate_->OnSendGlobalEvent("disexposure",
                                         disexposure_batch_.TakeEvents());
    }
  }
}

void PageState::ExposureBatch::Clear() {
  events.clear();
  owners.clear();
}

clay::Value PageState::ExposureBatch::TakeEvents() {
  FML_DCHECK(events.size() == owners.size());
  for (size_t i = 0; i < events.size(); ++i) {
    if (auto* view = owners[i].get()) {
      auto& params = events[i].GetMap();
      params["dataset"] = CloneClayValue(view->GetDataSet());
      params["dataSet"] = CloneClayValue(view->GetDataSet());
    }
  }
  clay::Value result(std::move(events));
  Clear();
  return result;
}

void PageState::AddGlobalExposureEvent(bool exposure, clay::Value::Map params,
                                       BaseView* view) {
  auto& batch = exposure ? exposure_batch_ : disexposure_batch_;
  batch.events.emplace_back(std::move(params));
  batch.owners.push_back(view->GetWeakPtr());
}

void PageState::ClearExposureEvents() {
  exposure_batch_.Clear();
  disexposure_batch_.Clear();
}

void PageState::TriggerFirstPaintCallback() {
  if (!first_paint_ && event_delegate_) {
    first_paint_ = true;
    event_delegate_->OnFirstMeaningfulPaint();
  }
}

void PageState::SetKeyframesData(const Value& keyframes_value) {
  if (!keyframes_value.IsMap()) {
    return;
  }

  const auto& rules_map = keyframes_value.GetMap();
  for (const auto& rule : rules_map) {
    const std::string& anim_name = rule.first;
    const auto& keyframes_val = rule.second;
    if (!keyframes_val.IsMap()) {
      continue;
    }

    KeyframesMap keyframes_map;
    FloatKeyframeSet* opacity = nullptr;
    ColorKeyframeSet* foreground = nullptr;
    ColorKeyframeSet* background = nullptr;
    RawTransformKeyframeSet* transform = nullptr;
    FilterKeyframeSet* filter = nullptr;
    BoxShadowKeyframeSet* shadow = nullptr;
    // Keep the first-seen insertion order. Later offsets can append to the
    // map-owned set without looking up the same property again.
    auto retain = [&keyframes_map](auto owned) {
      auto* set = owned.get();
      keyframes_map[set->Type()] = std::move(owned);
      return set;
    };
    const auto& keyframes_map_val = keyframes_val.GetMap();
    for (const auto& kf : keyframes_map_val) {
      const std::string& fraction_str = kf.first;
      const auto& properties_val = kf.second;
      if (!properties_val.IsMap()) {
        continue;
      }
      const auto keyframe_time =
          fml::TimeDelta::FromSecondsF(std::stof(fraction_str));

      const auto& properties_map = properties_val.GetMap();
      for (const auto& prop : properties_map) {
        const std::string& prop_name = prop.first;
        const auto& prop_value = prop.second;
        auto kw = GetKeywordID(prop_name);
        switch (kw) {
          case KeywordID::kOpacity: {
            if (!opacity) {
              opacity = retain(FloatKeyframeSet::Create(
                  ClayAnimationPropertyType::kOpacity));
            }
            auto keyframe = FloatKeyframe::Create(keyframe_time);
            keyframe->SetValue(static_cast<float>(prop_value.GetDouble()));
            opacity->AddKeyframe(std::move(keyframe));
            break;
          }
          case KeywordID::kBackgroundColor:
          case KeywordID::kColor: {
            auto type = kw == KeywordID::kColor
                            ? ClayAnimationPropertyType::kColor
                            : ClayAnimationPropertyType::kBackgroundColor;
            auto& color_set = kw == KeywordID::kColor ? foreground : background;
            if (!color_set) {
              color_set = retain(ColorKeyframeSet::Create(type));
            }
            auto keyframe = ColorKeyframe::Create(keyframe_time);
            keyframe->SetValue(prop_value.GetUint());
            color_set->AddKeyframe(std::move(keyframe));
            break;
          }
          case KeywordID::kTransform: {
            if (!transform) {
              transform = retain(RawTransformKeyframeSet::Create());
            }
            auto ops = ParseTransformRawValues(prop_value);
            transform->AddKeyframe(
                RawTransformKeyframe::Create(keyframe_time, ops));
            break;
          }
          case KeywordID::kFilter: {
            if (!filter) {
              filter = retain(FilterKeyframeSet::Create());
            }
            auto values = ParseFilterValues(prop_value);
            filter->AddKeyframe(FilterKeyframe::Create(
                keyframe_time, FilterOperations(values)));
            break;
          }
          case KeywordID::kBoxShadow: {
            if (!shadow) {
              shadow = retain(BoxShadowKeyframeSet::Create());
            }
            auto values = ParseBoxShadowValues(prop_value);
            shadow->AddKeyframe(BoxShadowKeyframe::Create(
                keyframe_time, BoxShadowOperations(values)));
            break;
          }
          default: {
            FML_DLOG(ERROR)
                << "SetKeyframes doesn't support property: " << prop_name;
            break;
          }
        }
      }
    }

    if (!keyframes_map.empty()) {
      auto ret =
          keyframes_data_.insert_or_assign(anim_name, std::move(keyframes_map));
      if (!ret.second) {
        FML_DLOG(WARNING) << "SetKeyframesData duplicated name:" << anim_name;
      }
    }
  }

#if (DEBUG_KEYFRAMES)
  FML_LOG(INFO) << "PageView::SetKeyframesData size=" << keyframes_data_.size();
  for (const auto& node : keyframes_data_) {
    FML_LOG(INFO) << "PageView::SetKeyframesData \t name=" << node.first
                  << " property size=" << node.second.size();
    for (const auto& keyframe_set : node.second) {
      FML_LOG(INFO) << "PageView::SetKeyframesData \t\t keyframe_set="
                    << keyframe_set.second->ToString();
    }
  }
#endif
}

void PageState::RemoveKeyframe(const std::string& animation_name) {
  if (animation_name.empty()) {
    return;
  }
  keyframes_data_.erase(animation_name);
}

const KeyframesMap* PageState::GetKeyframesMap(
    const std::string& animation_name) const {
  auto iter = keyframes_data_.find(animation_name);
  if (iter == keyframes_data_.end()) {
    return nullptr;
  }
  return &(iter->second);
}

}  // namespace clay
