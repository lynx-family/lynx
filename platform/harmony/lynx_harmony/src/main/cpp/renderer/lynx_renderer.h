// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_RENDERER_LYNX_RENDERER_H_
#define PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_RENDERER_LYNX_RENDERER_H_

#include <arkui/native_node.h>
#include <native_drawing/drawing_canvas.h>

#include <cstdint>
#include <memory>

#include "gfx/public/display_list.h"
#include "platform/harmony/lynx_harmony/src/main/cpp/renderer/lynx_display_list_applier.h"

namespace lynx {
namespace tasm {
struct ScrollProjection;
namespace harmony {
class LynxRendererContext;
class LynxRenderNode;
class UIBase;

class LynxRenderer {
 public:
  LynxRenderer(std::shared_ptr<LynxRendererContext> context, int32_t sign,
               std::weak_ptr<UIBase> host);
  ~LynxRenderer();
  int32_t Sign() const { return sign_; }
  void UpdateDisplayList(const DisplayList* display_list);
  void Draw(OH_Drawing_Canvas* canvas);
  void DrawSegment(size_t index, OH_Drawing_Canvas* canvas);
  void UpdateRenderNodeOrder();
  void InvalidateRenderNodes();
  const DisplayListItem* ScrollContainer() const;
  void SetScrollProjection(const ScrollProjection* projection) {
    scroll_projection_ = projection;
  }
  const ScrollProjection* GetScrollProjection() const {
    return scroll_projection_;
  }

 private:
  void UpdateDrawingBounds();
  std::shared_ptr<LynxRendererContext> context_;
  std::weak_ptr<UIBase> host_;
  int32_t sign_{0};
  std::unique_ptr<LynxDisplayListApplier> display_list_applier_;
  // Owned by PlatformRendererHarmony, which detaches this renderer before
  // destroying the display list.
  const DisplayList* display_list_ = nullptr;
  const ScrollProjection* scroll_projection_ = nullptr;
  base::Vector<DisplayListSegment> segments_;
  base::Vector<std::unique_ptr<LynxRenderNode>> render_nodes_;
  bool draw_first_segment_in_node_{false};
  float drawing_width_{0.f};
  float drawing_height_{0.f};
  float overflow_left_{0.f};
  float overflow_top_{0.f};
  bool updating_node_order_{false};
};

}  // namespace harmony
}  // namespace tasm
}  // namespace lynx

#endif  // PLATFORM_HARMONY_LYNX_HARMONY_SRC_MAIN_CPP_RENDERER_LYNX_RENDERER_H_
