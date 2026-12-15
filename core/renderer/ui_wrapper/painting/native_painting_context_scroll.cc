// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <utility>

#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"

namespace lynx::tasm {

void NativePaintingCtxPlatformRef::UpdateProjectedDisplayList(
    PlatformRendererImpl &target, DisplayList &&display_list) {
  size_t count = 0;
  bool clip_self_only = false;
  const auto *parents = display_list.GetScrollParents(count, &clip_self_only);
  const bool update_scroll = parents || (display_list.GetContentItemsSize() &&
                                         target.HasScrollParents());
  if (update_scroll) {
    base::InlineVector<PlatformRendererImpl *, 2> sources;
    for (size_t i = 0; i < count; ++i) {
      if (!parents[i].NeedsSource()) {
        sources.push_back(nullptr);
        continue;
      }
      auto source = renderers_.find(parents[i].id);
      auto *scroll =
          source == renderers_.end()
              ? nullptr
              : static_cast<PlatformRendererImpl *>(source->second.get());
      sources.push_back(scroll);
      if (scroll && !scroll->GetPlatformState()->scroll_offset) {
        float offset[2] = {};
        GetPlatformRendererScrollOffset(parents[i].id, offset);
        scroll->UpdateScrollOffset(offset[0], offset[1]);
      }
    }
    target.SetScrollParents(parents, sources.data(), count, clip_self_only);
  }
  target.UpdateDisplayList(std::move(display_list));
  if (update_scroll) target.ApplyScrollProjection();
}

}  // namespace lynx::tasm
