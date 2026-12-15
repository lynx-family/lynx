// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <limits>

#include "gfx/public/display_list.h"

namespace lynx::tasm {

void DisplayList::SetRootScrollInfo(const ScrollParent* parents, size_t count,
                                    float width, float height,
                                    bool is_scroll_container,
                                    ScrollClipSplit split) {
  if (!GetContentItemsSize() ||
      (*content_items_)[0].type != DisplayListOpType::kBegin) {
    return;
  }
  auto& begin = (*content_items_)[0].payload.begin;
  begin.is_scroll_container = is_scroll_container;
  begin.split_scroll_clip = static_cast<uint8_t>(split);
  begin.scroll_content_width = width;
  begin.scroll_content_height = height;
  begin.scroll_parent_count = 0;
  begin.scroll_parent_offset = 0;
  if (!count || !parents) return;
  const auto offset = GetContentDataSize();
  constexpr size_t kMax = std::numeric_limits<uint32_t>::max();
  if (count > std::numeric_limits<uint16_t>::max() ||
      offset % alignof(ScrollParent) || offset > kMax ||
      count > (kMax - offset) / sizeof(ScrollParent))
    return;
  begin.scroll_parent_offset = static_cast<uint32_t>(offset);
  begin.scroll_parent_count = static_cast<uint16_t>(count);
  content_data_->append(reinterpret_cast<const uint8_t*>(parents),
                        count * sizeof(ScrollParent));
}

const ScrollParent* DisplayList::GetScrollParents(size_t& count,
                                                  bool* clip_self_only) const {
  count = 0;
  if (clip_self_only) *clip_self_only = false;
  if (!GetContentItemsSize()) return nullptr;
  const auto& root = (*content_items_)[0];
  if (root.type != DisplayListOpType::kBegin) return nullptr;
  const auto& begin = root.payload.begin;
  const size_t offset = begin.scroll_parent_offset;
  if (!begin.scroll_parent_count || offset % alignof(ScrollParent) ||
      offset > GetContentDataSize() ||
      begin.scroll_parent_count >
          (GetContentDataSize() - offset) / sizeof(ScrollParent)) {
    return nullptr;
  }
  if (clip_self_only) {
    *clip_self_only =
        begin.split_scroll_clip == static_cast<uint8_t>(ScrollClipSplit::kAll);
  }
  count = begin.scroll_parent_count;
  return reinterpret_cast<const ScrollParent*>(GetContentData() + offset);
}

}  // namespace lynx::tasm
