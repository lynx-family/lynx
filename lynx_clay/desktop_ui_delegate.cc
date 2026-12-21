// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "lynx_clay/desktop_ui_delegate.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "clay/ui/component/page_view.h"
#include "clay/ui/component/view_context.h"
#include "clay/ui/compositing/pending_effect_layer.h"
#include "clay/ui/compositing/pending_offset_layer.h"
#include "clay/ui/compositing/pending_picture_layer.h"
#include "clay/ui/compositing/pending_transform_layer.h"
#include "clay/ui/rendering/render_page.h"
#include "core/public/text_layout_impl.h"
#include "lynx_clay/box_recorder_clay.h"
#include "lynx_clay/native_painting_context_clay.h"
#include "lynx_clay/platform_renderer_clay.h"

namespace lynx::tasm {
namespace {

using Container = clay::PendingContainerLayer;

// Unattached pending layers are owned and deleted by their parent.
template <class Layer, class... Args>
Layer* Append(Container* parent, Args&&... args) {
  auto* layer = new Layer(std::forward<Args>(args)...);
  parent->AppendChild(layer);
  return layer;
}

Container* Clip(Container* parent, const skity::RRect& clip) {
  auto* effect = Append<clay::PendingEffectLayer>(parent);
  const clay::FloatRect rect(clip.GetRect());
  if (clip.IsRect()) {
    effect->SetClipRect(rect);
  } else {
    const auto* r = clip.Radii();
    effect->SetClipRRect(
        clay::FloatRoundedRect(rect, {r[0].x, r[0].y}, {r[1].x, r[1].y},
                               {r[3].x, r[3].y}, {r[2].x, r[2].y}));
  }
  return effect;
}

class RecordedPage final : public PlatformRendererClayContext,
                           public clay::RenderPage::LayerProvider {
 public:
  explicit RecordedPage(clay::PageView& page)
      : page_(page.GetWeakPtr()), queue_(page.GetUnrefQueue()) {}

  void SetRootRenderer(fml::WeakPtr<PlatformRendererClay> root) override {
    root_ = std::move(root);
  }

  void RequestPaint() override {
    auto* page = static_cast<clay::PageView*>(page_.get());
    if (!page) return;
    auto* render = static_cast<clay::RenderPage*>(page->render_object());
    if (!render->HasLayerProvider(this)) return;

    // Element layout bypasses LayoutContext's first-layout notification.
    if (!page->HasMeaningfulLayout() && root_ && root_->GetRecordedContent()) {
      page->OnFirstMeaningfulLayout();
    }
    render->MarkNeedsPaint();
  }

  std::shared_ptr<const RecordedContentClay> RecordContent(
      const DisplayList& list) override {
    return RecordBoxContent(list, queue_);
  }

  std::unique_ptr<Container> BuildLayers(
      const clay::FloatPoint& offset) override {
    auto layers = std::make_unique<Container>();
    if (!root_ || !Build(*root_, layers.get(), offset)) {
      return nullptr;
    }
    return layers;
  }

 private:
  bool Build(const PlatformRendererClay& renderer, Container* parent,
             const clay::FloatPoint& offset) const {
    const auto& content = renderer.GetRecordedContent();
    if (!content || renderer.GetClipPath() || renderer.GetFilter()) {
      return false;
    }
    if (!offset.IsOrigin()) {
      parent = Append<clay::PendingOffsetLayer>(parent, offset);
    }
    if (const auto* transform = renderer.GetTransform()) {
      skity::Matrix matrix;
      for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
          matrix.Set(row, col, transform->data.transform[col * 4 + row]);
        }
      }
      parent = Append<clay::PendingTransformLayer>(parent, matrix);
    }
    if (renderer.GetOpacity() < 1.f) {
      auto* effect = Append<clay::PendingEffectLayer>(parent);
      effect->SetOpacity(
          std::lround(std::max(0.f, renderer.GetOpacity()) * 255));
      parent = effect;
    }

    // Core maintains the paint children in DrawView order. Never attach a
    // partial subtree if the parent and child updates are still in flight.
    const auto& children = renderer.Children();
    size_t index = 0;
    for (const auto& item : content->items) {
      if (const auto* picture =
              std::get_if<std::unique_ptr<clay::Picture>>(&item)) {
        auto* layer = Append<clay::PendingPictureLayer>(parent);
        layer->set_picture(std::make_unique<clay::Picture>(
            clay::GPUObject((*picture)->picture(), queue_),
            (*picture)->HasLazyImage()));
        continue;
      }
      const auto& slot = std::get<RecordedContentClay::Child>(item);
      if (index == children.size() || children[index]->GetId() != slot.id) {
        return false;
      }
      auto* target = parent;
      for (const auto& clip : slot.clips) {
        target = Clip(target, clip);
      }
      const auto* child =
          static_cast<const PlatformRendererClay*>(children[index++].get());
      if (!Build(*child, target, {slot.x, slot.y})) {
        return false;
      }
    }
    return true;
  }

  fml::WeakPtr<clay::BaseView> page_;
  fml::RefPtr<clay::GPUUnrefQueue> queue_;
  fml::WeakPtr<PlatformRendererClay> root_;
};

// The desktop fragment path currently targets box-only pages.
class BoxTextLayout final : public TextLayoutImpl {
 public:
  void DispatchLayoutBefore(Element*) override {}
  LayoutResult Measure(Element*, float, int, float, int) override {
    return {0, 0};
  }
  void Align(Element*) override {}
};

class FragmentUIDelegate final : public UIDelegateClay {
 public:
  using UIDelegateClay::UIDelegateClay;

  std::unique_ptr<PaintingCtxPlatformImpl> CreatePaintingContext() override {
    auto legacy = UIDelegateClay::CreatePaintingContext();
    auto* page = GetViewContext()->GetPageView();
    auto recording = std::make_shared<RecordedPage>(*page);
    static_cast<clay::RenderPage*>(page->render_object())
        ->SetLayerProvider(recording);
    return CreateNativePaintingContextClay(
        std::move(legacy),
        std::make_unique<PlatformRendererClayFactory>(recording),
        std::make_unique<BoxTextLayout>(), page->GetTaskRunner());
  }
};

}  // namespace

std::unique_ptr<UIDelegateClay> CreateDesktopUIDelegate(
    clay::ViewContext* view,
    std::unique_ptr<runtime::NativeModuleFactory> modules, EmbeddedMode mode) {
  if (mode ==
      (EMBEDDED_MODE_BASE | LAYOUT_IN_ELEMENT | FRAGMENT_LAYER_RENDER)) {
    return std::make_unique<FragmentUIDelegate>(view, std::move(modules));
  }
  return std::make_unique<UIDelegateClay>(view, std::move(modules));
}

}  // namespace lynx::tasm
