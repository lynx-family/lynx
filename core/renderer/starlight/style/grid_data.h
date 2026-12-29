// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

// Copyright 2021 The Lynx Authors. All rights reserved.

#ifndef CORE_RENDERER_STARLIGHT_STYLE_GRID_DATA_H_
#define CORE_RENDERER_STARLIGHT_STYLE_GRID_DATA_H_

#include <vector>

#include "base/include/fml/memory/ref_counted.h"
#include "core/renderer/starlight/style/css_type.h"
#include "core/renderer/starlight/types/nlength.h"

namespace lynx {
namespace starlight {

struct GridTrackLength {
  NLength min_size_;
  NLength max_size_;

  bool operator==(const GridTrackLength& other) const {
    return min_size_ == other.min_size_ && max_size_ == other.max_size_;
  }
};

struct GridTrackList {
  std::vector<GridTrackLength> track_lengths_;

  bool operator!=(const GridTrackList& other) const {
    return track_lengths_ != other.track_lengths_;
  }
};

class GridData : public fml::RefCountedThreadSafeStorage {
 public:
  void ReleaseSelf() const override { delete this; }
  static fml::RefPtr<GridData> Create() {
    return fml::AdoptRef(new GridData());
  }
  fml::RefPtr<GridData> Copy() const {
    return fml::AdoptRef(new GridData(*this));
  }
  GridData();
  LYNX_EXPORT GridData(const GridData& data);
  ~GridData() = default;
  void Reset();

  static const GridTrackList& SL_DEFAULT_GRID_TRACK_LIST();

  GridTrackList grid_template_columns_;
  GridTrackList grid_template_rows_;
  GridTrackList grid_auto_columns_;
  GridTrackList grid_auto_rows_;

  NLength grid_column_gap_;
  NLength grid_row_gap_;

  JustifyType justify_self_;
  JustifyType justify_items_;
  GridAutoFlowType grid_auto_flow_;

  // grid item
  int32_t grid_row_span_;
  int32_t grid_column_span_;
  int32_t grid_column_end_;
  int32_t grid_column_start_;
  int32_t grid_row_end_;
  int32_t grid_row_start_;
};

}  // namespace starlight
}  // namespace lynx

#endif  // CORE_RENDERER_STARLIGHT_STYLE_GRID_DATA_H_
