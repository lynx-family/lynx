// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "clay/lynx_adaptor/recorded_page_clay.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "clay/lynx_adaptor/painting_context_clay.h"
#include "clay/lynx_adaptor/recorded_display_list_builder.h"
#include "clay/ui/component/list/list_container/list_container_view.h"
#include "clay/ui/component/page_view.h"
#include "clay/ui/compositing/pending_effect_layer.h"
#include "clay/ui/compositing/pending_offset_layer.h"
#include "clay/ui/compositing/pending_picture_layer.h"
#include "clay/ui/compositing/pending_transform_layer.h"
#include "clay/ui/rendering/render_page.h"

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

class RecordedPage final : public RecordedPageContext,
                           public clay::RenderPage::LayerProvider,
                           public std::enable_shared_from_this<RecordedPage> {
 public:
  explicit RecordedPage(clay::PageView& page)
      : page_(page.GetWeakPtr()),
        owner_(page.GetUIComponentDelegate()),
        queue_(page.GetUnrefQueue()),
        runner_(page.GetTaskRunner()) {}

  fml::RefPtr<fml::TaskRunner> GetUIRunner() const override { return runner_; }

  std::vector<int> DetachChildren(int id) override {
    auto* page = GetBoundPage();
    auto* view = page ? page->FindViewByViewId(id) : nullptr;
    if (!view) return {};

    std::vector<int> detached;
    auto detach = [&](auto& self, clay::BaseView* host) -> void {
      auto& children = host->GetChildren();
      for (size_t i = children.size(); i > 0; --i) {
        auto* child = children[i - 1];
        if (child->IsAnonymousView()) {
          self(self, child);
          continue;
        }
        detached.push_back(child->id());
        if (host->Is<clay::ListContainerView>()) {
          static_cast<clay::ListContainerView*>(host)
              ->RemoveListItemPaintingNode(child);
        } else {
          host->RemoveChild(child);
        }
      }
    };
    auto* parent = view->Parent();
    if (parent && parent->Is<clay::ListContainerView>()) {
      static_cast<clay::ListContainerView*>(parent)->RemoveListItemPaintingNode(
          view);
    }
    detach(detach, view);
    return detached;
  }

  void SetRootRenderer(fml::WeakPtr<RecordedLayerClay> root) override {
    // A delayed root from a recycled page must not replace the new binding.
    auto* page = GetBoundPage();
    if (!page) return;
    root_ = std::move(root);
    static_cast<clay::RenderPage*>(page->render_object())
        ->SetLayerProvider(shared_from_this());
  }

  void RequestPaint() override {
    auto* page = GetBoundPage();
    if (!page) return;
    auto* render = static_cast<clay::RenderPage*>(page->render_object());
    if (!render->HasLayerProvider(this)) return;

    render->MarkNeedsPaint();
    // Element layout bypasses LayoutContext's first-layout notification.
    if (!page->HasMeaningfulLayout() && root_ && RecordingFor(*root_)) {
      page->OnFirstMeaningfulLayout();
    }
  }

  std::unique_ptr<DisplayListRecorder> CreateRecorder() const override {
    return std::make_unique<RecordedDisplayListBuilder>(queue_);
  }

  std::unique_ptr<Container> BuildLayers(
      const clay::FloatPoint& offset) override {
    auto layers = std::make_unique<Container>();
    if (!GetBoundPage() || !root_ || !Build(*root_, layers.get(), offset)) {
      return nullptr;
    }
    return layers;
  }

 private:
  static const RecordedDisplayListBuilder* RecordingFor(
      const RecordedLayerClay& renderer) {
    // The page creates every recorder consumed by this layer tree.
    const auto* content =
        static_cast<const RecordedDisplayListBuilder*>(renderer.GetRecording());
    return content && content->IsValid() ? content : nullptr;
  }

  clay::PageView* GetBoundPage() const {
    if (!Attached()) return nullptr;
    auto* page = static_cast<clay::PageView*>(page_.get());
    return page && page->GetUIComponentDelegate() == owner_ ? page : nullptr;
  }

  bool Build(const RecordedLayerClay& renderer, Container* parent,
             const clay::FloatPoint& offset) const {
    const auto* content = RecordingFor(renderer);
    if (!content) return false;
    if (!offset.IsOrigin()) {
      parent = Append<clay::PendingOffsetLayer>(parent, offset);
    }
    if (const auto* transform = renderer.GetLayerTransform()) {
      skity::Matrix matrix;
      for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
          matrix.Set(row, col, transform[col * 4 + row]);
        }
      }
      parent = Append<clay::PendingTransformLayer>(parent, matrix);
    }
    if (const float opacity = renderer.GetOpacity(); opacity < 1.f) {
      auto* effect = Append<clay::PendingEffectLayer>(parent);
      effect->SetOpacity(std::lround(std::max(0.f, opacity) * 255));
      parent = effect;
    }

    if (content->RootClip()) parent = Clip(parent, *content->RootClip());

    // Core maintains the paint children in DrawView order. Never attach a
    // partial subtree if the parent and child updates are still in flight.
    size_t index = 0;
    for (const auto& item : content->Items()) {
      if (const auto* picture =
              std::get_if<std::unique_ptr<clay::Picture>>(&item)) {
        auto* layer = Append<clay::PendingPictureLayer>(parent);
        layer->set_picture(std::make_unique<clay::Picture>(
            clay::GPUObject((*picture)->picture(), queue_),
            (*picture)->HasLazyImage()));
        continue;
      }
      const auto& slot = std::get<RecordedDisplayListBuilder::Child>(item);
      const auto* child = renderer.GetPaintChild(index++, slot.id);
      if (!child) return false;
      auto* target = parent;
      for (const auto& clip : slot.clips) {
        target = Clip(target, clip);
      }
      if (!Build(*child, target, {slot.x, slot.y})) return false;
    }
    return true;
  }

  fml::WeakPtr<clay::BaseView> page_;
  const clay::UIComponentDelegate* owner_;
  fml::RefPtr<clay::GPUUnrefQueue> queue_;
  fml::RefPtr<fml::TaskRunner> runner_;
  fml::WeakPtr<RecordedLayerClay> root_;
};

}  // namespace

std::shared_ptr<RecordedPageContext>
PaintingContextClay::CreateRecordedPageContext() {
  if (!fragment_layer_render_enabled_) {
    return nullptr;
  }
  return std::make_shared<RecordedPage>(*view_context_->GetPageView());
}

}  // namespace lynx::tasm
