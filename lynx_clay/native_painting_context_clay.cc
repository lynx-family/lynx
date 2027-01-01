// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "lynx_clay/native_painting_context_clay.h"

#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/renderer/ui_wrapper/painting/native_painting_context.h"
#include "core/renderer/ui_wrapper/painting/native_painting_context_platform_ref.h"
#include "core/renderer/ui_wrapper/painting/platform_renderer_impl.h"
#include "gfx/public/display_list_reader.h"
#include "lynx_clay/platform_renderer_clay.h"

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

struct ComponentState {
  uint64_t generation;
  PlatformRendererType type;
};

class NativePaintingContextClayRef final : public NativePaintingCtxPlatformRef {
 public:
  NativePaintingContextClayRef(
      std::unique_ptr<PlatformRendererFactory> factory,
      std::shared_ptr<PaintingCtxPlatformRef> clay,
      std::shared_ptr<RecordedPageContext> page_context)
      : NativePaintingCtxPlatformRef(std::move(factory)),
        clay_(std::move(clay)),
        context_(std::make_shared<PlatformRendererClayContext>(page_context)) {
    if (!view_factory_) {
      view_factory_ = std::make_unique<PlatformRendererClayFactory>(context_);
    }
  }

  RecordedPageContext& page_context() const { return *context_->page; }
  bool Attached() const { return context_ && page_context().Attached(); }
  void FlushViews() { context_->Flush(*clay_); }

  // Only explicit Clay nodes participate in the component tree. Fragment
  // sublayers are attached by NativePaintingCtxPlatformRef::UpdateDisplayList.
  // A new creation can already be queued when the UI thread destroys the
  // previous view with the same id. Retire only the matching generation.
  uint64_t ScheduleComponent(int id) {
    std::lock_guard<std::mutex> guard(lock_);
    scheduled_[id] = ++generation_;
    return generation_;
  }
  bool IsComponent(int id) {
    std::lock_guard<std::mutex> guard(lock_);
    return scheduled_.count(id);
  }
  void ForgetComponent(int id, uint64_t generation = 0) {
    std::lock_guard<std::mutex> guard(lock_);
    auto it = scheduled_.find(id);
    if (it != scheduled_.end() && (!generation || it->second == generation)) {
      scheduled_.erase(it);
    }
  }
  void RegisterComponent(
      int id, uint64_t generation,
      PlatformRendererType type = PlatformRendererType::kUnknown) {
    components_[id] = {generation, type};
    SetMounted(id, type == PlatformRendererType::kPage);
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
    context_.reset();
    components_.clear();
    std::lock_guard<std::mutex> guard(lock_);
    scheduled_.clear();
  }

  void RemovePaintingNode(int parent, int child, int index,
                          bool move) override {
    NativePaintingCtxPlatformRef::RemovePaintingNode(parent, child, index,
                                                     move);
    FlushViews();
  }
  void DestroyPaintingNode(int parent, int child, int index) override {
    if (auto it = components_.find(child); it != components_.end()) {
      const auto& view = it->second;
      ForgetComponent(child, view.generation);
      if (view.type != PlatformRendererType::kPage) {
        for (int id : page_context().DetachChildren(child))
          SetMounted(id, false);
        SetMounted(child, false);
        clay_->DestroyPaintingNode(-1, child, index);
      }
      components_.erase(it);
    }
    NativePaintingCtxPlatformRef::DestroyPaintingNode(parent, child, index);
    FlushViews();
  }
  void UpdateNodeReadyPatching(std::vector<int32_t> ready,
                               std::vector<int32_t> removed,
                               bool cache) override {
    ready.erase(
        std::remove_if(ready.begin(), ready.end(),
                       [this](int id) { return !components_.count(id); }),
        ready.end());
    // Removed nodes may already have been destroyed. Preserve their ids for
    // the existing external memory accounting path.
    clay_->UpdateNodeReadyPatching(std::move(ready), std::move(removed), cache);
  }
  void RequestExternalMemoryReport(int64_t delay) override {
    clay_->RequestExternalMemoryReport(delay);
  }
  void SetNeedMarkPaintEndTiming(const PipelineID& id) override {
    if (Attached()) clay_->SetNeedMarkPaintEndTiming(id);
  }
  void InsertListItemPaintingNode(int list, int child) override {
    clay_->InsertListItemPaintingNode(list, child);
    SetMounted(child, true);
  }
  void RemoveListItemPaintingNode(int list, int child) override {
    clay_->RemoveListItemPaintingNode(list, child);
    SetMounted(child, false);
  }
  void UpdateContentOffsetForListContainer(int32_t id, float size, float dx,
                                           float dy, bool initial,
                                           bool layout) override {
    clay_->UpdateContentOffsetForListContainer(id, size, dx, dy, initial,
                                               layout);
  }
  void UpdateScrollInfo(int32_t id, bool smooth, float offset,
                        bool scrolling) override {
    clay_->UpdateScrollInfo(id, smooth, offset, scrolling);
  }
  void SetGestureDetectorState(int64_t id, int32_t gesture,
                               int32_t state) override {
    clay_->SetGestureDetectorState(id, gesture, state);
  }

 private:
  std::shared_ptr<PaintingCtxPlatformRef> clay_;
  std::shared_ptr<PlatformRendererClayContext> context_;
  std::unordered_map<int, ComponentState> components_;  // UI thread only.
  std::mutex lock_;
  uint64_t generation_ = 0;
  std::unordered_map<int, uint64_t> scheduled_;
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
      auto platform_ref = ref.lock();
      if (platform_ref && platform_ref->Attached()) task(*platform_ref);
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
                            std::shared_ptr<RecordedPageContext> page_context)
      : clay_(std::move(clay)),
        ref_(std::make_shared<NativePaintingContextClayRef>(
            std::move(factory), clay_->GetPlatformRef(),
            std::move(page_context))) {
    platform_ref_ = ref_;
    text_layout_impl_ = std::move(text_layout);
  }

  ~NativePaintingContextClay() override {
    // The shell may already have stopped flushing UI operations at teardown.
    ref_->page_context().Detach();
    fml::TaskRunner::RunNowOrPostTask(
        ref_->page_context().GetUIRunner(),
        [ref = ref_, clay = std::move(clay_)]() mutable {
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
    if (PlatformRendererClay::ShouldCreateView(type, config)) {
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

  void UpdateLayout(int id, float x, float y, float width, float height,
                    const float* paddings, const float* margins,
                    const float* borders, const float* bounds,
                    const float* sticky, float max_height, uint32_t index,
                    bool display_none) override {
    auto padding = CopyEdges(paddings);
    auto margin = CopyEdges(margins);
    auto border = CopyEdges(borders);
    if (ref_->IsComponent(id)) {
      clay_->UpdateLayout(id, x, y, width, height, padding.data(),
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

  // The Box path does not supply a text layout backend yet.
  LayoutResult MeasureText(Element* element, float width, int width_mode,
                           float height, int height_mode) override {
    if (!text_layout_impl_) {
      return {};
    }
    return PaintingCtxPlatformImpl::MeasureText(element, width, width_mode,
                                                height, height_mode);
  }
  void AlignText(Element* element) override {
    if (text_layout_impl_) {
      PaintingCtxPlatformImpl::AlignText(element);
    }
  }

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
  uint64_t ScheduleClayView(int id, const base::String& tag,
                            const fml::RefPtr<PropBundle>& data) {
    // Clay consumes animation and transition properties in SetAttribute.
    // Give it a copy-on-write bundle so the renderer sees the original.
    const auto generation = ref_->ScheduleComponent(id);
    clay_->CreatePaintingNode(
        id, tag.str(), data ? data->ShallowCopy() : nullptr, false, false, 0);
    return generation;
  }

  void RecordContent(DisplayList& list) {
    // Property-only updates keep the previous recording. Hidden subtrees
    // still carry Begin/End so they replace the previous content.
    if (list.GetContentItemsSize() == 0) {
      return;
    }
    auto recorder = ref_->page_context().CreateRecorder();
    for (DisplayListReader reader(list); reader.HasNext();) {
      recorder->Record(reader.Next());
    }
    recorder->Finish(list.RootNeedClipBounds());
    list.SetRecorder(std::move(recorder));
  }

  void EnqueueDisplayList(int id, DisplayList list) override {
    RecordContent(list);
    queue_->EnqueueRenderer([id, list = std::move(list)](auto& ref) mutable {
      ref.UpdateDisplayList(id, std::move(list));
      ref.FlushViews();
    });
  }
  void EnqueueDisplayLists(DisplayListUpdateBatch batch) override {
    for (auto& update : batch) {
      RecordContent(update.display_list);
    }
    queue_->EnqueueRenderer([batch = std::move(batch)](auto& ref) mutable {
      ref.UpdateDisplayLists(std::move(batch));
      ref.FlushViews();
    });
  }
  void EnqueueReconstructEventTargetTreeRecursively() override {
    queue_->EnqueueRenderer(
        [](auto& ref) { ref.ReconstructEventTargetTreeRecursively(); });
  }

  std::unique_ptr<PaintingCtxPlatformImpl> clay_;
  std::shared_ptr<NativePaintingContextClayRef> ref_;
  std::shared_ptr<PageQueue> queue_;
  PathFactory paths_;
};

}  // namespace

std::unique_ptr<PaintingCtxPlatformImpl> CreateNativePaintingContextClay(
    std::unique_ptr<PaintingCtxPlatformImpl> clay_context,
    std::unique_ptr<PlatformRendererFactory> renderer_factory,
    std::unique_ptr<TextLayoutImpl> text_layout,
    std::shared_ptr<RecordedPageContext> page_context) {
  return std::make_unique<NativePaintingContextClay>(
      std::move(clay_context), std::move(renderer_factory),
      std::move(text_layout), std::move(page_context));
}

}  // namespace lynx::tasm
