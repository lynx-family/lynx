// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef CORE_RENDERER_UI_WRAPPER_PAINTING_PLATFORM_RENDERER_SCROLL_H_
#define CORE_RENDERER_UI_WRAPPER_PAINTING_PLATFORM_RENDERER_SCROLL_H_

#include <memory>
#include <unordered_map>

#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"

namespace lynx::tasm {

// Only scroll sources and cross-scroll paint layers allocate bindings. All
// links are weak: siblings can be removed or reparented in either order.
struct PlatformRendererImpl::ScrollBindings {
  ScrollBindings();
  ~ScrollBindings();

  struct Mask {
    // The last contour in its original space. When the whole chain moves
    // together we can translate it without intersecting the paths again.
    bool Translate(const ScrollProjection& projection);
    std::array<float, 4> bounds{};
    ScrollProjection::Outline origins, points, scratch;
  };
  struct ClipChain : ScrollProjection::RoundedClips {
    std::unique_ptr<Mask> mask;
    bool geometry_dirty{true};
  };
  struct Link {
    ScrollParent geometry;
    fml::WeakPtr<PlatformRenderer> source;
  };
  base::InlineVector<Link, 1> parents;
  std::unordered_map<PlatformRendererImpl*, fml::WeakPtr<PlatformRenderer>>
      dependents;
  std::shared_ptr<ScrollOffsetSnapshot> scroll_offset;
  ScrollProjection projection;
  std::unique_ptr<ClipChain> rounded;
  bool clip_self_only{false};
};

}  // namespace lynx::tasm

#endif  // CORE_RENDERER_UI_WRAPPER_PAINTING_PLATFORM_RENDERER_SCROLL_H_
