// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CLAY_LYNX_ADAPTOR_RECORDED_DISPLAY_LIST_BUILDER_H_
#define CLAY_LYNX_ADAPTOR_RECORDED_DISPLAY_LIST_BUILDER_H_

#include <memory>
#include <optional>
#include <variant>
#include <vector>

#include "clay/gfx/picture.h"
#include "gfx/public/display_list.h"
#include "skity/geometry/rrect.hpp"

namespace lynx::tasm {

class SkityContentRecorder;

// Each DrawView splits the surrounding paint into separate pictures.
class RecordedDisplayListBuilder final : public DisplayListRecorder {
 public:
  struct Child {
    int id;
    float x;
    float y;
    std::vector<skity::RRect> clips;
  };
  using Item = std::variant<std::unique_ptr<clay::Picture>, Child>;

  explicit RecordedDisplayListBuilder(
      const fml::RefPtr<clay::GPUUnrefQueue>& queue);
  ~RecordedDisplayListBuilder() override;
  void Record(const DisplayListItem& item) override;
  void Finish(bool clip_bounds) override;

  bool IsValid() const { return valid_; }
  const auto& Items() const { return items_; }
  const auto& RootClip() const { return root_clip_; }

 private:
  void Flush();

  std::unique_ptr<SkityContentRecorder> recorder_;
  std::vector<Item> items_;
  std::optional<skity::RRect> root_clip_;
  bool valid_ = true;
};

}  // namespace lynx::tasm

#endif  // CLAY_LYNX_ADAPTOR_RECORDED_DISPLAY_LIST_BUILDER_H_
