// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_DOM_FRAGMENT_LAYOUT_INFO_H_
#define CORE_RENDERER_DOM_FRAGMENT_LAYOUT_INFO_H_

#include <algorithm>

#include "base/include/flex_optional.h"
#include "core/renderer/starlight/types/layout_directions.h"
#include "core/renderer/starlight/types/layout_result.h"
#include "gfx/public/rounded_rectangle.h"

namespace lynx {
namespace tasm {

struct BorderRadiusInfo {
  float x_top_left = 0.f;
  float y_top_left = 0.f;
  float x_top_right = 0.f;
  float y_top_right = 0.f;
  float x_bottom_right = 0.f;
  float y_bottom_right = 0.f;
  float x_bottom_left = 0.f;
  float y_bottom_left = 0.f;

  bool operator==(const BorderRadiusInfo& other) const {
    return x_top_left == other.x_top_left && y_top_left == other.y_top_left &&
           x_top_right == other.x_top_right &&
           y_top_right == other.y_top_right &&
           x_bottom_right == other.x_bottom_right &&
           y_bottom_right == other.y_bottom_right &&
           x_bottom_left == other.x_bottom_left &&
           y_bottom_left == other.y_bottom_left;
  }

  bool operator!=(const BorderRadiusInfo& other) const {
    return !(*this == other);
  }
};

struct LayoutInfoForDraw {
  starlight::LayoutResultForRendering layout_result;
  // Border radii normalized against the border box.
  base::flex_optional<BorderRadiusInfo> border_radius_info;

  void SetBorderRadiusInfo(BorderRadiusInfo radii);

  float GetBorderBoxX() const { return 0; }

  float GetBorderBoxY() const { return 0; }

  float GetBorderBoxWidth() const { return layout_result.size_.width_; }

  float GetBorderBoxHeight() const { return layout_result.size_.height_; }

  float GetPaddingBoxX() const {
    return GetBorderBoxX() + layout_result.border_[starlight::Direction::kLeft];
  }

  float GetPaddingBoxY() const {
    return GetBorderBoxY() + layout_result.border_[starlight::Direction::kTop];
  }

  float GetPaddingBoxWidth() const {
    return std::max(GetBorderBoxWidth() -
                        layout_result.border_[starlight::Direction::kLeft] -
                        layout_result.border_[starlight::Direction::kRight],
                    0.f);
  }

  float GetPaddingBoxHeight() const {
    return std::max(GetBorderBoxHeight() -
                        layout_result.border_[starlight::Direction::kTop] -
                        layout_result.border_[starlight::Direction::kBottom],
                    0.f);
  }

  float GetContentBoxX() const {
    return GetPaddingBoxX() +
           layout_result.padding_[starlight::Direction::kLeft];
  }

  float GetContentBoxY() const {
    return GetPaddingBoxY() +
           layout_result.padding_[starlight::Direction::kTop];
  }

  float GetContentBoxWidth() const {
    return std::max(GetPaddingBoxWidth() -
                        layout_result.padding_[starlight::Direction::kLeft] -
                        layout_result.padding_[starlight::Direction::kRight],
                    0.f);
  }

  float GetContentBoxHeight() const {
    return std::max(GetPaddingBoxHeight() -
                        layout_result.padding_[starlight::Direction::kTop] -
                        layout_result.padding_[starlight::Direction::kBottom],
                    0.f);
  }

  RoundedRectangle GenerateContentRectangle() const;
  RoundedRectangle GeneratePaddingRectangle() const;
  RoundedRectangle GenerateBorderRectangle() const;
};

}  // namespace tasm
}  // namespace lynx

#endif  // CORE_RENDERER_DOM_FRAGMENT_LAYOUT_INFO_H_
