// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "lynx_clay/native_painting_context_clay.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/include/log/logging.h"
#include "core/renderer/dom/element.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"

namespace lynx::tasm {
namespace {

class PathClay final : public gfx::PathImpl {
 public:
  using gfx::PathImpl::PathImpl;
};

class PathFactory final : public gfx::PathImplFactory {
 public:
  std::unique_ptr<gfx::PathImpl> Create(gfx::PathSource source) const override {
    return std::make_unique<PathClay>(std::move(source));
  }
};

std::array<float, 4> CopyEdges(const float* values) {
  return values ? std::array{values[0], values[1], values[2], values[3]}
                : std::array<float, 4>{};
}

struct ScheduledView {
  uint64_t generation;
  // Only the producer reads the parent chain, and only for indirect hosts.
  fml::WeakPtr<Element> layout_parent;
  int host = -1;
};

struct MountedView {
  uint64_t generation;
  PlatformRendererType type;
  int parent = -1;
  std::vector<int> children;
};

class NativePaintingContextClayRef final : public NativePaintingCtxPlatformRef {
 public:
  NativePaintingContextClayRef(std::unique_ptr<PlatformRendererFactory> factory,
                               std::shared_ptr<PaintingCtxPlatformRef> clay)
      : NativePaintingCtxPlatformRef(std::move(factory)),
        clay_(std::move(clay)) {}

  // Core also queues calls directly on the ref. Invalidate synchronously,
  // even when renderer teardown has to wait for the UI thread.
  void Detach() { attached_.store(false); }
  bool Attached() const { return attached_.load(); }

  // Only explicit Clay nodes participate in the component tree. Fragment
  // sublayers are attached by NativePaintingCtxPlatformRef::UpdateDisplayList.
  // A new creation can already be queued when the UI thread destroys the
  // previous view with the same id. Retire only the matching generation.
  uint64_t ScheduleComponent(int id) {
    std::lock_guard<std::mutex> guard(lock_);
    scheduled_[id] = {++generation_, {}};
    return generation_;
  }
  bool IsComponent(int id) {
    std::lock_guard<std::mutex> guard(lock_);
    return scheduled_.count(id);
  }
  void ForgetComponent(int id, uint64_t generation = 0) {
    std::lock_guard<std::mutex> guard(lock_);
    auto it = scheduled_.find(id);
    if (it != scheduled_.end() &&
        (!generation || it->second.generation == generation)) {
      scheduled_.erase(it);
    }
  }
  void RegisterComponent(
      int id, uint64_t generation,
      PlatformRendererType type = PlatformRendererType::kUnknown) {
    components_[id] = {generation, type, -1, {}};
    SetMounted(id, type == PlatformRendererType::kPage);
  }

  bool BindLayoutParent(Element& child, Element* host) {
    std::lock_guard<std::mutex> guard(lock_);
    auto it = scheduled_.find(child.impl_id());
    if (it == scheduled_.end()) return false;
    auto& view = it->second;
    auto* parent = child.render_parent();
    view.host = host ? host->impl_id() : -1;
    view.layout_parent = host && parent != host ? parent->WeakFromThis()
                                                : fml::WeakPtr<Element>();
    return true;
  }

  bool ResolveLayout(int id, float& x, float& y) {
    Element* parent;
    int host;
    {
      std::lock_guard<std::mutex> guard(lock_);
      auto it = scheduled_.find(id);
      if (it == scheduled_.end()) return false;
      parent = it->second.layout_parent.get();
      host = it->second.host;
    }
    // Read current offsets even if only a flattened ancestor moved.
    for (; parent && parent->impl_id() != host;
         parent = parent->render_parent()) {
      if (!parent->is_wrapper() && !parent->IsShadowNodeVirtual()) {
        x += parent->left();
        y += parent->top();
      }
    }
    return true;
  }

  void MountComponents(int parent, const std::vector<int>& ids, int before) {
    auto& host = components_.at(parent);
    if (host.type == PlatformRendererType::kList) return;
    auto& siblings = host.children;
    auto anchor = before < 0
                      ? siblings.end()
                      : std::find(siblings.begin(), siblings.end(), before);
    int index = static_cast<int>(anchor - siblings.begin());
    siblings.insert(anchor, ids.begin(), ids.end());
    for (int id : ids) {
      components_.at(id).parent = parent;
      clay_->InsertPaintingNode(parent, id, index++);
      SetMounted(id, true);
    }
  }

  void UnmountComponents(const std::vector<int>& ids, bool move) {
    for (int id : ids) {
      auto& view = components_.at(id);
      if (view.parent < 0 ||
          components_.at(view.parent).type == PlatformRendererType::kList) {
        continue;
      }
      DetachFromParent(view.parent, id,
                       move ? Removal::kMove : Removal::kDetach);
      view.parent = -1;
      SetMounted(id, false);
    }
  }

  void SetMounted(int id, bool mounted) {
    if (auto it = renderers_.find(id); it != renderers_.end()) {
      it->second->UpdateIsOnTree(mounted);
      MarkEventTargetTreeDirty(id);
    }
  }
  void Shutdown() {
    Destroy();
    view_factory_.reset();
    clay_.reset();
    components_.clear();
    std::lock_guard<std::mutex> guard(lock_);
    scheduled_.clear();
  }

  void InsertPaintingNode(int parent, int child, int index) override {
    if (Attached() && components_.count(child)) {
      clay_->InsertPaintingNode(parent, child, index);
      SetMounted(child, true);
    }
  }
  void RemovePaintingNode(int parent, int child, int index,
                          bool move) override {
    if (!Attached()) return;
    if (components_.count(child)) {
      clay_->RemovePaintingNode(parent, child, index, move);
      SetMounted(child, false);
    }
    NativePaintingCtxPlatformRef::RemovePaintingNode(parent, child, index,
                                                     move);
  }
  void DestroyPaintingNode(int parent, int child, int index) override {
    if (!Attached()) return;
    if (auto it = components_.find(child); it != components_.end()) {
      auto& view = it->second;
      ForgetComponent(child, view.generation);
      // Clay destroys a view recursively, while Core retires each renderer
      // independently. Detach surviving child hosts before deleting a parent.
      for (int id : view.children) {
        if (view.type == PlatformRendererType::kList) {
          clay_->RemoveListItemPaintingNode(child, id);
        } else {
          clay_->RemovePaintingNode(child, id, -1, false);
        }
        components_.at(id).parent = -1;
        SetMounted(id, false);
      }
      DetachFromParent(view.parent, child, Removal::kDestroy);
      // The delegate owns the existing PageView. A negative parent lets
      // Clay detach from the actual host, including anonymous scroll content.
      if (view.type != PlatformRendererType::kPage) {
        clay_->DestroyPaintingNode(-1, child, index);
      }
      components_.erase(it);
    }
    NativePaintingCtxPlatformRef::DestroyPaintingNode(parent, child, index);
  }
  void UpdateNodeReadyPatching(std::vector<int32_t> ready,
                               std::vector<int32_t> removed,
                               bool cache) override {
    if (!Attached()) return;
    ready.erase(
        std::remove_if(ready.begin(), ready.end(),
                       [this](int id) { return !components_.count(id); }),
        ready.end());
    // Removed nodes may already have been destroyed. Preserve their ids for
    // the existing external memory accounting path.
    clay_->UpdateNodeReadyPatching(std::move(ready), std::move(removed), cache);
  }
  void RequestExternalMemoryReport(int64_t delay) override {
    if (Attached()) clay_->RequestExternalMemoryReport(delay);
  }
  void SetNeedMarkPaintEndTiming(const PipelineID& id) override {
    if (Attached()) clay_->SetNeedMarkPaintEndTiming(id);
  }
  void InsertListItemPaintingNode(int list, int child) override {
    if (!Attached()) return;
    auto host = components_.find(list);
    auto item = components_.find(child);
    if (host == components_.end() || item == components_.end()) return;
    if (item->second.parent != list) {
      DetachFromParent(item->second.parent, child, Removal::kMove);
      host->second.children.push_back(child);
      item->second.parent = list;
    }
    clay_->InsertListItemPaintingNode(list, child);
    SetMounted(child, true);
  }
  void RemoveListItemPaintingNode(int list, int child) override {
    if (!Attached()) return;
    auto it = components_.find(child);
    if (it == components_.end() || it->second.parent != list) return;
    DetachFromParent(list, child, Removal::kDetach);
    it->second.parent = -1;
    SetMounted(child, false);
  }
  void UpdateContentOffsetForListContainer(int32_t id, float size, float dx,
                                           float dy, bool initial,
                                           bool layout) override {
    if (Attached())
      clay_->UpdateContentOffsetForListContainer(id, size, dx, dy, initial,
                                                 layout);
  }
  void UpdateScrollInfo(int32_t id, bool smooth, float offset,
                        bool scrolling) override {
    if (Attached()) clay_->UpdateScrollInfo(id, smooth, offset, scrolling);
  }
  void SetGestureDetectorState(int64_t id, int32_t gesture,
                               int32_t state) override {
    if (Attached()) clay_->SetGestureDetectorState(id, gesture, state);
  }

 private:
  enum class Removal { kMove, kDetach, kDestroy };

  void DetachFromParent(int parent, int child, Removal action) {
    if (parent < 0) return;
    auto& host = components_.at(parent);
    if (host.type == PlatformRendererType::kList) {
      clay_->RemoveListItemPaintingNode(parent, child);
    } else if (action != Removal::kDestroy) {
      clay_->RemovePaintingNode(parent, child, -1, action == Removal::kMove);
    }
    auto& children = host.children;
    children.erase(std::remove(children.begin(), children.end(), child),
                   children.end());
  }

  std::atomic_bool attached_{true};
  std::shared_ptr<PaintingCtxPlatformRef> clay_;
  std::unordered_map<int, MountedView> components_;  // UI thread only.
  std::mutex lock_;
  uint64_t generation_ = 0;
  std::unordered_map<int, ScheduledView> scheduled_;
};

// Both the wrapped context and the Fragment producer submit to the same queue.
// A queue transfer during shell reuse must not revive work from the old page.
class PageQueue final : public shell::UIOperationQueueInterface {
 public:
  PageQueue(const std::shared_ptr<NativePaintingContextClayRef>& ref,
            std::shared_ptr<shell::UIOperationQueueInterface> queue)
      : ref_(ref), queue_(std::move(queue)) {}
  void Enqueue(base::closure operation) override {
    queue_->Enqueue(Guard(std::move(operation)));
  }
  base::closure Guard(base::closure operation) const {
    return BindPage([task = std::move(operation)](auto&) mutable { task(); });
  }
  // Bind the page and renderer operation in one closure. Queued operations
  // must not keep a detached renderer tree alive.
  template <typename F>
  void EnqueueRenderer(F operation) {
    queue_->Enqueue(BindPage(std::move(operation)));
  }
  void Flush() override { queue_->Flush(); }

 private:
  template <typename F>
  base::closure BindPage(F operation) const {
    return [ref = ref_, task = std::move(operation)]() mutable {
      auto page = ref.lock();
      if (page && page->Attached()) task(*page);
    };
  }
  std::weak_ptr<NativePaintingContextClayRef> ref_;
  std::shared_ptr<shell::UIOperationQueueInterface> queue_;
};

class NativePaintingContextClay final : public PaintingCtxPlatformImpl,
                                        public NativePaintingContext {
 public:
  NativePaintingContextClay(std::unique_ptr<PaintingCtxPlatformImpl> clay,
                            std::unique_ptr<PlatformRendererFactory> factory,
                            std::unique_ptr<TextLayoutImpl> text_layout,
                            fml::RefPtr<fml::TaskRunner> ui_runner)
      : clay_(std::move(clay)),
        ref_(std::make_shared<NativePaintingContextClayRef>(
            std::move(factory), clay_->GetPlatformRef())),
        ui_runner_(std::move(ui_runner)) {
    platform_ref_ = ref_;
    text_layout_impl_ = std::move(text_layout);
  }

  ~NativePaintingContextClay() override {
    // The shell may already have stopped flushing UI operations at teardown.
    ref_->Detach();
    fml::TaskRunner::RunNowOrPostTask(
        ui_runner_, [ref = ref_, clay = std::move(clay_)]() mutable {
          ref->Shutdown();
          clay.reset();
        });
  }

  NativePaintingContext* CastToNativeCtx() override { return this; }
  const gfx::PathImplFactory& GetPathImplFactory() const override {
    return paths_;
  }
  bool EnableUIOperationQueue() override { return true; }
  void SetUIOperationQueue(
      const std::shared_ptr<shell::UIOperationQueueInterface>& queue) override {
    DCHECK(queue);
    queue_ = std::make_shared<PageQueue>(ref_, queue);
    clay_->SetUIOperationQueue(queue_);
  }
  void Flush() override { queue_->Flush(); }
  base::closure ExecuteOperationSafely(base::closure op) override {
    return queue_->Guard(std::move(op));
  }

  void CreatePlatformRenderer(
      int id, PlatformRendererType type, const fml::RefPtr<PropBundle>& data,
      const PlatformRendererInitConfig& config) override {
    uint64_t generation = 0;
    // The page tag binds the root id to the existing PageView in Clay.
    if (type == PlatformRendererType::kPage ||
        ShouldCreateClayView(type, config)) {
      generation = ScheduleClayView(
          id, PlatformRendererImpl::GetExtendedRendererTagName(type, {}), data);
    } else {
      ref_->ForgetComponent(id);
    }
    queue_->EnqueueRenderer([id, type, data, config, generation](auto& ref) {
      ref.CreatePlatformRenderer(id, type, data, config);
      if (generation) ref.RegisterComponent(id, generation, type);
    });
  }

  void CreatePlatformExtendedRenderer(
      int id, const base::String& tag, const fml::RefPtr<PropBundle>& data,
      const PlatformRendererInitConfig& config) override {
    const auto generation = ScheduleClayView(id, tag, data);
    queue_->EnqueueRenderer([id, tag, data, config, generation](auto& ref) {
      ref.CreatePlatformExtendedRenderer(id, tag, data, config);
      ref.RegisterComponent(id, generation);
    });
  }

  void CreatePaintingNode(int id, const std::string& tag,
                          const fml::RefPtr<PropBundle>& data, bool flatten,
                          bool async, uint32_t index) override {
    const auto generation = ref_->ScheduleComponent(id);
    clay_->CreatePaintingNode(id, tag, data, flatten, async, index);
    queue_->EnqueueRenderer(
        [id, generation](auto& ref) { ref.RegisterComponent(id, generation); });
  }

  void UpdatePaintingNode(int id, bool flatten,
                          const fml::RefPtr<PropBundle>& data) override {
    if (ref_->IsComponent(id)) {
      clay_->UpdatePaintingNode(id, flatten,
                                data ? data->ShallowCopy() : nullptr);
    }
    queue_->EnqueueRenderer(
        [id, data](auto& ref) { ref.UpdateAttributes(id, data); });
  }

  void OnFragmentInserted(Element& child) override {
    if (!child.first_render_child() &&
        !child.element_container()->HasUIPrimitive())
      return;
    auto* host = child.render_parent();
    while (host && !HasClayView(*host)) host = host->render_parent();
    if (!host) return;

    std::vector<int> ids;
    CollectViews(child, host, ids);
    if (ids.empty()) return;
    const int before = NextView(child, *host);
    queue_->EnqueueRenderer(
        [parent = host->impl_id(), ids = std::move(ids), before](auto& ref) {
          ref.MountComponents(parent, ids, before);
        });
  }

  void OnFragmentRemoved(Element& child) override {
    std::vector<int> ids;
    CollectViews(child, nullptr, ids);
    if (ids.empty()) return;
    const bool move = child.parent() && child.IsAttached();
    queue_->EnqueueRenderer([ids = std::move(ids), move](auto& ref) {
      ref.UnmountComponents(ids, move);
    });
  }

  void UpdateLayout(int id, float x, float y, float width, float height,
                    const float* paddings, const float* margins,
                    const float* borders, const float* bounds,
                    const float* sticky, float max_height, uint32_t index,
                    bool display_none) override {
    auto padding = CopyEdges(paddings);
    auto margin = CopyEdges(margins);
    auto border = CopyEdges(borders);
    float host_x = x;
    float host_y = y;
    if (ref_->ResolveLayout(id, host_x, host_y)) {
      clay_->UpdateLayout(id, host_x, host_y, width, height, padding.data(),
                          margin.data(), border.data(), bounds, sticky,
                          max_height, index, display_none);
    }
    queue_->EnqueueRenderer(
        [id, x, y, width, height, padding, margin, border](auto& ref) {
          ref.UpdateLayoutMetrics(id, x, y, width, height, padding.data(),
                                  margin.data(), border.data());
        });
  }

  void UpdatePlatformEventBundle(int id, PlatformEventBundle bundle) override {
    queue_->EnqueueRenderer(
        [id, bundle = std::move(bundle)](auto& ref) mutable {
          ref.UpdatePlatformEventBundle(id, std::move(bundle));
        });
  }
  void UpdateTextEventTargetRanges(
      int id, std::vector<PlatformTextEventTargetRange> ranges) override {
    queue_->EnqueueRenderer(
        [id, ranges = std::move(ranges)](auto& ref) mutable {
          ref.UpdateTextEventTargetRanges(id, std::move(ranges));
        });
  }
  void UpdateTextBundle(int id, intptr_t bundle) override {
    clay_->UpdateTextBundle(id, bundle);
  }
  void DestroyTextBundle(int id) override { clay_->DestroyTextBundle(id); }
  fml::RefPtr<PaintImage> CreateImage(int, base::String, const ImagePaintInfo&,
                                      float, float, int32_t, bool) override {
    // There is no Clay image resource backend for Fragment pages yet.
    return nullptr;
  }

  void SetInstanceId(int32_t id) override { clay_->SetInstanceId(id); }
  void FinishTasmOperation(
      const std::shared_ptr<PipelineOptions>& options) override {
    clay_->FinishTasmOperation(options);
  }
  void FinishLayoutOperation(
      const std::shared_ptr<PipelineOptions>& options) override {
    clay_->FinishLayoutOperation(options);
  }
  void HandleValidate(int id) override { clay_->HandleValidate(id); }
  void OnFirstMeaningfulLayout() override { clay_->OnFirstMeaningfulLayout(); }
  void SetKeyframes(fml::RefPtr<PropBundle> data) override {
    clay_->SetKeyframes(std::move(data));
  }
  void UpdatePlatformExtraBundle(int32_t id,
                                 PlatformExtraBundle* bundle) override {
    clay_->UpdatePlatformExtraBundle(id, bundle);
  }
  std::unique_ptr<pub::Value> GetTextInfo(const std::string& content,
                                          const pub::Value& info) override {
    return clay_->GetTextInfo(content, info);
  }
  void StopExposure(const pub::Value& options) override {
    clay_->StopExposure(options);
  }
  void ResumeExposure() override { clay_->ResumeExposure(); }
  std::vector<float> getBoundingClientOrigin(int id) override {
    return clay_->getBoundingClientOrigin(id);
  }
  std::vector<float> getWindowSize(int id) override {
    return clay_->getWindowSize(id);
  }
  std::vector<float> GetRectToWindow(int id) override {
    return clay_->GetRectToWindow(id);
  }
  std::vector<float> GetRectToLynxView(int64_t id) override {
    return clay_->GetRectToLynxView(id);
  }
  void getAbsolutePosition(int id, float* position) override {
    clay_->getAbsolutePosition(id, position);
  }
  std::vector<float> ScrollBy(int64_t id, float x, float y) override {
    return clay_->ScrollBy(id, x, y);
  }
  void ConsumeGesture(int64_t id, int32_t gesture,
                      const pub::Value& params) override {
    clay_->ConsumeGesture(id, gesture, params);
  }
  void Invoke(int64_t id, const std::string& method, const pub::Value& params,
              const std::function<void(int32_t, const pub::Value&)>& callback)
      override {
    clay_->Invoke(id, method, params, callback);
  }
  void EnqueueInvoke(int64_t id, const std::string& method,
                     const pub::Value& params,
                     const std::function<void(int32_t, const pub::Value&)>&
                         callback) override {
    clay_->EnqueueInvoke(id, method, params, callback);
  }
  void InvokeUIMethod(int32_t id, const std::string& method,
                      fml::RefPtr<PropBundle> args,
                      int32_t callback_id) override {
    clay_->InvokeUIMethod(id, method, std::move(args), callback_id);
  }
  int32_t GetTagInfo(const std::string& tag) override {
    return clay_->GetTagInfo(tag);
  }
  bool IsFlatten(base::MoveOnlyClosure<bool, bool>) override { return false; }
  bool DefaultOverflowAlwaysVisible() override {
    return clay_->DefaultOverflowAlwaysVisible();
  }
  bool NeedAnimationProps() override { return clay_->NeedAnimationProps(); }

 private:
  bool HasClayView(Element& node) const {
    auto* container = node.element_container();
    return container && container->HasUIPrimitive() &&
           ref_->IsComponent(node.impl_id());
  }

  // A subtree moves as a unit at its first native view on each branch.
  // Nested views stay attached to that view.
  void CollectViews(Element& node, Element* host, std::vector<int>& ids) {
    auto* container = node.element_container();
    if (container && container->HasUIPrimitive() &&
        ref_->BindLayoutParent(node, host)) {
      ids.push_back(node.impl_id());
      return;
    }
    for (auto* child = node.first_render_child(); child;
         child = child->next_render_sibling()) {
      CollectViews(*child, host, ids);
    }
  }

  // Find the next native sibling in logical order, across flattened groups.
  int NextView(Element& node, Element& host) const {
    auto* current = &node;
    while (current != &host) {
      while (current != &host && !current->next_render_sibling()) {
        current = current->render_parent();
      }
      if (current == &host) break;
      current = current->next_render_sibling();
      while (true) {
        if (HasClayView(*current)) return current->impl_id();
        if (!current->first_render_child()) break;
        current = current->first_render_child();
      }
    }
    return -1;
  }

  // Extended renderers already supply a tag and always create a Clay view.
  // For built-ins, keep the existing list hosts for item recycling and sticky
  // positioning. A compatible component also needs real views for its children.
  static bool ShouldCreateClayView(PlatformRendererType type,
                                   const PlatformRendererInitConfig& config) {
    switch (type) {
      case PlatformRendererType::kScroll:
      case PlatformRendererType::kList:
      case PlatformRendererType::kListItem:
        return true;
      case PlatformRendererType::kView:
      case PlatformRendererType::kText:
      case PlatformRendererType::kImage:
        return config.is_direct_child_of_compatible_component;
      default:
        return false;
    }
  }

  uint64_t ScheduleClayView(int id, const base::String& tag,
                            const fml::RefPtr<PropBundle>& data) {
    // Clay consumes animation and transition properties in SetAttribute.
    // Give it a copy-on-write bundle so the renderer sees the original.
    const auto generation = ref_->ScheduleComponent(id);
    clay_->CreatePaintingNode(
        id, tag.str(), data ? data->ShallowCopy() : nullptr, false, false, 0);
    return generation;
  }

  void EnqueueDisplayList(int id, DisplayList list) override {
    queue_->EnqueueRenderer([id, list = std::move(list)](auto& ref) mutable {
      ref.UpdateDisplayList(id, std::move(list));
    });
  }
  void EnqueueDisplayLists(DisplayListUpdateBatch batch) override {
    queue_->EnqueueRenderer([batch = std::move(batch)](auto& ref) mutable {
      ref.UpdateDisplayLists(std::move(batch));
    });
  }
  void EnqueueReconstructEventTargetTreeRecursively() override {
    queue_->EnqueueRenderer(
        [](auto& ref) { ref.ReconstructEventTargetTreeRecursively(); });
  }

  std::unique_ptr<PaintingCtxPlatformImpl> clay_;
  std::shared_ptr<NativePaintingContextClayRef> ref_;
  std::shared_ptr<PageQueue> queue_;
  fml::RefPtr<fml::TaskRunner> ui_runner_;
  PathFactory paths_;
};

}  // namespace

std::unique_ptr<PaintingCtxPlatformImpl> CreateNativePaintingContextClay(
    std::unique_ptr<PaintingCtxPlatformImpl> clay_context,
    std::unique_ptr<PlatformRendererFactory> renderer_factory,
    std::unique_ptr<TextLayoutImpl> text_layout,
    fml::RefPtr<fml::TaskRunner> ui_runner) {
  DCHECK(clay_context && clay_context->GetPlatformRef());
  DCHECK(renderer_factory && text_layout && ui_runner);
  return std::make_unique<NativePaintingContextClay>(
      std::move(clay_context), std::move(renderer_factory),
      std::move(text_layout), std::move(ui_runner));
}

}  // namespace lynx::tasm
