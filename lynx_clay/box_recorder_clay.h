// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef LYNX_CLAY_BOX_RECORDER_CLAY_H_
#define LYNX_CLAY_BOX_RECORDER_CLAY_H_

#include <memory>
#include <variant>
#include <vector>

#include "clay/gfx/picture.h"
#include "skity/geometry/rrect.hpp"

namespace lynx::tasm {

class DisplayList;

// Pictures and child slots are in paint order, in the owning renderer's space.
struct RecordedContentClay {
  struct Child {
    int id;
    float x;
    float y;
    std::vector<skity::RRect> clips;
  };
  using Item = std::variant<std::unique_ptr<clay::Picture>, Child>;
  std::vector<Item> items;
};

// A valid empty recording clears hidden content. A null result means this
// list cannot be rendered by the box backend.
std::shared_ptr<const RecordedContentClay> RecordBoxContent(
    const DisplayList& list, const fml::RefPtr<clay::GPUUnrefQueue>& queue);

}  // namespace lynx::tasm

#endif  // LYNX_CLAY_BOX_RECORDER_CLAY_H_
